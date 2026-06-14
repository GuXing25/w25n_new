#include "flash_core.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace {

// SR3 状态寄存器位。SR3 是运行时状态寄存器，包含 BUSY/WEL/FAIL/ECC/LUT-F。
const std::uint8_t SR3_LUT_F = 0x40;
const std::uint8_t SR3_ECC_MASK = 0x30;
const std::uint8_t SR3_P_FAIL = 0x08;
const std::uint8_t SR3_E_FAIL = 0x04;
const std::uint8_t SR3_WEL = 0x02;
const std::uint8_t SR3_BUSY = 0x01;

// SR2 配置寄存器位。当前模型重点使用 ECC-E 和 BUF。
const std::uint8_t SR2_OTP_L = 0x80;
const std::uint8_t SR2_OTP_E = 0x40;
const std::uint8_t SR2_SR1_L = 0x20;
const std::uint8_t SR2_ECC_E = 0x10;
const std::uint8_t SR2_BUF = 0x08;

// SR1 中的 WP-E 位。WP-E 配合外部 /WP 引脚决定硬件写保护。
const std::uint8_t SR1_WP_E = 0x02;

// 日志中把 us 四舍五入为整数，便于阅读。
long long us(double value)
{
    return static_cast<long long>(value + 0.5);
}

} // namespace

FlashCore::FlashCore(FlashChip& chip, const FlashConfig& cfg)
    : chip_(chip),
      cfg_(cfg),
      data_buffer_(static_cast<std::size_t>(cfg.page_size), 0xFF),
      bbm_lut_(static_cast<std::size_t>(cfg.max_bbm_entries))
{
    // 构造时先挂载/创建完整 NAND 阵列文件，然后执行上电状态初始化。
    init_storage();
    initialize_power_up_state();
}

FlashCore::~FlashCore()
{
    close_storage();
}

void FlashCore::close_storage()
{
    // 析构时确保镜像文件落盘。
    if (storage_.is_open()) {
        storage_.flush();
        storage_.close();
    }
}

std::uint64_t FlashCore::array_size_bytes() const
{
    // 后端文件保存 total_pages 个 physical page，每页 main+spare。
    return static_cast<std::uint64_t>(cfg_.total_pages) *
           static_cast<std::uint64_t>(cfg_.page_size);
}

std::uint64_t FlashCore::page_offset(std::uint32_t page_addr) const
{
    return static_cast<std::uint64_t>(page_addr) *
           static_cast<std::uint64_t>(cfg_.page_size);
}

std::uint32_t FlashCore::block_of_page(std::uint32_t page_addr) const
{
    return page_addr / static_cast<std::uint32_t>(cfg_.pages_per_block);
}

std::uint32_t FlashCore::page_in_block(std::uint32_t page_addr) const
{
    return page_addr % static_cast<std::uint32_t>(cfg_.pages_per_block);
}

void FlashCore::init_storage()
{
    // reset_storage_on_start=1 用于可重复测试：每次启动都重建全 0xFF 阵列。
    if (cfg_.reset_storage_on_start) {
        std::remove(cfg_.storage_file.c_str());
    }

    std::ifstream probe(cfg_.storage_file.c_str(), std::ios::binary | std::ios::ate);
    const bool needs_create =
        !probe.good() ||
        static_cast<std::uint64_t>(probe.tellg()) != array_size_bytes();
    probe.close();

    if (needs_create) {
        // SPI NAND 擦除态同样是 0xFF。
        std::cout << "[信息] 创建 W25N 存储文件: " << cfg_.storage_file
                  << " (" << array_size_bytes() << " bytes)\n";
        std::ofstream out(cfg_.storage_file.c_str(),
                          std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            throw std::runtime_error("cannot create storage file");
        }

        const std::size_t chunk_size = 1024 * 1024;
        std::vector<std::uint8_t> ff(chunk_size, 0xFF);
        std::uint64_t remaining = array_size_bytes();
        while (remaining > 0) {
            const std::size_t n =
                static_cast<std::size_t>(std::min<std::uint64_t>(remaining, chunk_size));
            out.write(reinterpret_cast<const char*>(ff.data()),
                      static_cast<std::streamsize>(n));
            remaining -= n;
        }
        out.close();
    }

    storage_.open(cfg_.storage_file.c_str(),
                  std::ios::binary | std::ios::in | std::ios::out);
    if (!storage_.is_open()) {
        throw std::runtime_error("cannot open storage file");
    }

    std::cout << "[信息] 存储文件已挂载: " << cfg_.storage_file << "\n";
}

void FlashCore::initialize_power_up_state()
{
    // 上电后恢复默认寄存器，并默认把 page 0 加载到 Data Buffer。
    // tVSL + tPOWER_INIT 用 busy 时间表示上电初始化窗口。
    std::cout << "[时间] 初始时间: " << us(current_time_us_) << "us\n";
    reset_volatile_state();
    read_page_from_storage(0, data_buffer_);
    buffer_valid_ = true;
    buffer_page_ = 0;

    set_busy(cfg_.t_vsl_us + cfg_.t_power_init_us, ActiveOperation::RESET);
    std::cout << "[硬件(W25N)] 上电初始化完成，默认加载 Page=0 到 Data Buffer\n";
    std::cout << "[时间] 当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::reset_volatile_state()
{
    // Reset/上电只恢复易失状态和状态寄存器，不擦除阵列文件。
    sr1_ = cfg_.sr1_default;
    sr2_ = cfg_.sr2_default;
    sr3_ = 0;
    buffer_valid_ = false;
    buffer_page_ = 0;
    program_buffer_dirty_ = false;
    std::fill(data_buffer_.begin(), data_buffer_.end(), 0xFF);
}

void FlashCore::advance_time(double delta_us)
{
    current_time_us_ += delta_us;
    chip_.current_time_us = current_time_us_;
}

void FlashCore::set_busy(double duration_us, ActiveOperation operation)
{
    // 当前模型采用同步 busy：置 BUSY 后立即推进 duration_us，再清 BUSY。
    // 如果将来要做异步队列，可以把 complete_time 加到这里。
    chip_.busy = true;
    chip_.state = ChipState::BUSY;
    active_operation_ = operation;
    sr3_ |= SR3_BUSY;
    advance_time(duration_us);
    clear_busy();
}

void FlashCore::clear_busy()
{
    chip_.busy = false;
    chip_.state = ChipState::DATA_READY;
    active_operation_ = ActiveOperation::NONE;
    sr3_ &= static_cast<std::uint8_t>(~SR3_BUSY);
}

bool FlashCore::command_allowed_while_busy(EventType type) const
{
    // BUSY 期间仍允许读状态和读 ID，符合常见 SPI NAND 轮询方式。
    return type == EventType::READ_STATUS_1 ||
           type == EventType::READ_STATUS_2 ||
           type == EventType::READ_STATUS_3 ||
           type == EventType::READ_JEDEC_ID;
}

bool FlashCore::check_busy_guard(EventType type)
{
    // 所有命令入口先过 busy guard，避免 busy 期间错误修改阵列。
    if (!chip_.busy || command_allowed_while_busy(type)) {
        return true;
    }
    std::cout << "[警告] BUSY=1，忽略命令: " << event_type_name(type) << "\n";
    return false;
}

void FlashCore::read_page_from_storage(std::uint32_t page_addr,
                                       std::vector<std::uint8_t>& out)
{
    // 从后端文件读取一个完整 physical page，包括 main + spare。
    if (!chip_.valid_page(page_addr)) {
        throw std::out_of_range("page address out of range");
    }
    out.assign(static_cast<std::size_t>(cfg_.page_size), 0xFF);
    storage_.clear();
    storage_.seekg(static_cast<std::streamoff>(page_offset(page_addr)), std::ios::beg);
    storage_.read(reinterpret_cast<char*>(out.data()),
                  static_cast<std::streamsize>(out.size()));
    if (!storage_) {
        throw std::runtime_error("read page from storage failed");
    }
}

void FlashCore::write_page_to_storage(std::uint32_t page_addr,
                                      const std::vector<std::uint8_t>& in)
{
    // 写回一个完整 physical page。调用方负责保证 NAND old & new 语义。
    if (!chip_.valid_page(page_addr)) {
        throw std::out_of_range("page address out of range");
    }
    storage_.clear();
    storage_.seekp(static_cast<std::streamoff>(page_offset(page_addr)), std::ios::beg);
    storage_.write(reinterpret_cast<const char*>(in.data()),
                   static_cast<std::streamsize>(cfg_.page_size));
    storage_.flush();
    if (!storage_) {
        throw std::runtime_error("write page to storage failed");
    }
}

void FlashCore::erase_block_storage(std::uint32_t block_addr)
{
    // Block Erase 把该 block 内所有 physical page 写回 0xFF。
    if (!chip_.valid_block(block_addr)) {
        throw std::out_of_range("block address out of range");
    }
    std::vector<std::uint8_t> ff(static_cast<std::size_t>(cfg_.page_size), 0xFF);
    const std::uint32_t first_page =
        block_addr * static_cast<std::uint32_t>(cfg_.pages_per_block);

    for (int i = 0; i < cfg_.pages_per_block; ++i) {
        write_page_to_storage(first_page + static_cast<std::uint32_t>(i), ff);
    }
}

bool FlashCore::require_wel(const char* op_name)
{
    // Program/Erase/Write Status/BBM 都要求 WEL=1。
    if ((sr3_ & SR3_WEL) != 0) {
        return true;
    }
    std::cout << "[错误] " << op_name << " 失败: WEL=0，需要先执行 Write Enable(06h)\n";
    return false;
}

bool FlashCore::write_protect_active() const
{
    // WP-E=1 且外部 /WP 拉低时，硬件写保护有效。
    return (sr1_ & SR1_WP_E) != 0 && cfg_.wp_pin_low;
}

bool FlashCore::quad_instruction_disabled() const
{
    // 当前简化模型用 WP-E 表示 IO2 被 /WP 复用时 Quad 指令不可用。
    return (sr1_ & SR1_WP_E) != 0;
}

int FlashCore::protected_block_count() const
{
    // SR1 中 BP[3:0] 决定被保护的 block 数。默认 0x7C 表示全阵列保护。
    const int bp = (sr1_ >> 3) & 0x0F;
    switch (bp) {
    case 0x0:
        return 0;
    case 0x1:
        return 2;
    case 0x2:
        return 4;
    case 0x3:
        return 8;
    case 0x4:
        return 16;
    case 0x5:
        return 32;
    case 0x6:
        return 64;
    case 0x7:
        return 128;
    case 0x8:
        return 256;
    case 0x9:
        return 512;
    default:
        return cfg_.blocks;
    }
}

bool FlashCore::is_protected_block(std::uint32_t block_addr) const
{
    // TB 位决定保护区域从底部还是顶部开始。
    const int count = protected_block_count();
    if (count <= 0) {
        return false;
    }
    if (count >= cfg_.blocks) {
        return true;
    }

    const bool bottom = (sr1_ & 0x04) != 0;
    if (bottom) {
        return block_addr < static_cast<std::uint32_t>(count);
    }
    return block_addr >= static_cast<std::uint32_t>(cfg_.blocks - count);
}

bool FlashCore::is_protected_page(std::uint32_t page_addr) const
{
    return is_protected_block(block_of_page(page_addr));
}

void FlashCore::set_wel(bool enabled)
{
    // WEL 位保存在 SR3。
    if (enabled) {
        sr3_ |= SR3_WEL;
    } else {
        sr3_ &= static_cast<std::uint8_t>(~SR3_WEL);
    }
}

void FlashCore::set_fail_bits(bool program_fail, bool erase_fail)
{
    // Program/Erase 失败位在后续成功操作或 clear_fail_bits() 中清除。
    if (program_fail) {
        sr3_ |= SR3_P_FAIL;
    }
    if (erase_fail) {
        sr3_ |= SR3_E_FAIL;
    }
}

void FlashCore::clear_fail_bits()
{
    sr3_ &= static_cast<std::uint8_t>(~(SR3_P_FAIL | SR3_E_FAIL));
}

void FlashCore::update_ecc_status(std::uint8_t ecc_bits)
{
    // ECC status 占 SR3[5:4]。当前模型不做真实纠错，只预留状态框架。
    sr3_ &= static_cast<std::uint8_t>(~SR3_ECC_MASK);
    sr3_ |= static_cast<std::uint8_t>((ecc_bits << 4) & SR3_ECC_MASK);
}

void FlashCore::execute(FlashEvent& event)
{
    // 统一命令入口。所有命令先检查 BUSY 规则，再打印事件并分派。
    if (!check_busy_guard(event.type())) {
        return;
    }

    event.print_info();

    switch (event.type()) {
    case EventType::WRITE_ENABLE:
        handle_write_enable();
        break;
    case EventType::WRITE_DISABLE:
        handle_write_disable();
        break;
    case EventType::READ_JEDEC_ID:
        handle_read_jedec(event);
        break;
    case EventType::READ_STATUS_1:
        handle_read_status(event, 1);
        break;
    case EventType::READ_STATUS_2:
        handle_read_status(event, 2);
        break;
    case EventType::READ_STATUS_3:
        handle_read_status(event, 3);
        break;
    case EventType::WRITE_STATUS_1:
        handle_write_status(event, 1);
        break;
    case EventType::WRITE_STATUS_2:
        handle_write_status(event, 2);
        break;
    case EventType::PAGE_DATA_READ:
        handle_page_data_read(event);
        break;
    case EventType::READ_DATA:
    case EventType::FAST_READ:
    case EventType::FAST_READ_DUAL_OUTPUT:
    case EventType::FAST_READ_QUAD_OUTPUT:
    case EventType::FAST_READ_DUAL_IO:
    case EventType::FAST_READ_QUAD_IO:
        handle_read_data(event);
        break;
    case EventType::PROGRAM_DATA_LOAD:
        handle_program_load(event, false, false);
        break;
    case EventType::RANDOM_PROGRAM_DATA_LOAD:
        handle_program_load(event, true, false);
        break;
    case EventType::QUAD_PROGRAM_DATA_LOAD:
        handle_program_load(event, false, true);
        break;
    case EventType::RANDOM_QUAD_PROGRAM_DATA_LOAD:
        handle_program_load(event, true, true);
        break;
    case EventType::PROGRAM_EXECUTE:
        handle_program_execute(event);
        break;
    case EventType::BLOCK_ERASE:
        handle_block_erase(event);
        break;
    case EventType::BBM_MANAGE:
        handle_bbm_manage(event);
        break;
    case EventType::READ_BBM_LUT:
        handle_read_bbm_lut(event);
        break;
    case EventType::READ_LAST_ECC_FAIL_PAGE:
        handle_read_last_ecc_fail_page(event);
        break;
    case EventType::RESET_DEVICE:
        handle_reset();
        break;
    case EventType::WAIT_US:
        handle_wait(event);
        break;
    }
}

void FlashCore::handle_write_enable()
{
    // 上电写禁止窗口 tPUW 内，WREN 应被忽略。
    if (current_time_us_ < cfg_.t_puw_us) {
        std::cout << "[警告] tPUW 未满足，Write Enable 被忽略。当前时间: "
                  << us(current_time_us_) << "us, tPUW=" << us(cfg_.t_puw_us) << "us\n";
        return;
    }
    if (write_protect_active()) {
        std::cout << "[错误] /WP=LOW 且 WP-E=1，写使能被硬件保护阻止\n";
        return;
    }
    set_wel(true);
    std::cout << "[硬件(W25N)] Write Enable 完成: WEL=1\n";
}

void FlashCore::handle_write_disable()
{
    set_wel(false);
    std::cout << "[硬件(W25N)] Write Disable 完成: WEL=0\n";
}

void FlashCore::handle_read_jedec(FlashEvent& event)
{
    const std::uint8_t id[3] = {0xEF, 0xAA, 0x21};
    const std::size_t n = std::min<std::size_t>(event.output_length(), 3);
    if (event.output_buffer() != nullptr) {
        std::memcpy(event.output_buffer(), id, n);
    }
    std::cout << "[硬件(W25N)] JEDEC ID: EF AA 21\n";
}

void FlashCore::handle_read_status(FlashEvent& event, int reg_index)
{
    std::uint8_t value = 0;
    if (reg_index == 1) {
        value = sr1_;
    } else if (reg_index == 2) {
        value = sr2_;
    } else {
        value = sr3_;
    }

    if (event.output_buffer() != nullptr && event.output_length() > 0) {
        event.output_buffer()[0] = value;
    }

    std::cout << "[硬件(W25N)] 读取 SR" << reg_index << ": 0x"
              << std::right << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
              << static_cast<int>(value) << std::dec << std::setfill(' ') << "\n";
}

void FlashCore::handle_write_status(FlashEvent& event, int reg_index)
{
    // 写状态寄存器需要 WEL，并且会受到 /WP 硬件保护影响。
    if (!require_wel("Write Status Register")) {
        return;
    }
    if (write_protect_active()) {
        std::cout << "[错误] Write Status Register 失败: /WP 保护有效\n";
        set_wel(false);
        return;
    }

    if (reg_index == 1) {
        // SR1 可能被 SR2.SR1-L 锁定。
        if ((sr2_ & SR2_SR1_L) != 0) {
            std::cout << "[错误] SR1-L=1，SR1 已锁定\n";
        } else {
            sr1_ = event.value();
            std::cout << "[硬件(W25N)] 写 SR1=0x" << std::hex << std::uppercase
                      << static_cast<int>(sr1_) << std::dec << "\n";
        }
    } else if (reg_index == 2) {
        // SR2 只保留模型关心的高 5 位：OTP/SR1-L/ECC-E/BUF 等。
        sr2_ = static_cast<std::uint8_t>(event.value() & 0xF8);
        std::cout << "[硬件(W25N)] 写 SR2=0x" << std::hex << std::uppercase
                  << static_cast<int>(sr2_) << std::dec
                  << " (ECC=" << (((sr2_ & SR2_ECC_E) != 0) ? "ON" : "OFF")
                  << ", BUF=" << (((sr2_ & SR2_BUF) != 0) ? "ON" : "OFF") << ")\n";
    }

    set_wel(false);
}

void FlashCore::handle_page_data_read(FlashEvent& event)
{
    // 两阶段读第一步：Page Data Read(13h) 把阵列页读入内部 Data Buffer。
    const std::uint32_t page_addr = event.address();
    if (!chip_.valid_page(page_addr)) {
        std::cout << "[错误] Page Data Read 失败: PA 越界 " << page_addr << "\n";
        buffer_valid_ = false;
        return;
    }

    read_page_from_storage(page_addr, data_buffer_);
    buffer_valid_ = true;
    buffer_page_ = page_addr;
    // 当前没有真实 ECC 计算，读成功时 ECC 状态置 0。
    update_ecc_status(0);
    set_wel(false);

    const double t_rd = ((sr2_ & SR2_ECC_E) != 0)
        ? cfg_.t_read_ecc_on_us
        : cfg_.t_read_ecc_off_us;
    // ECC 开启时使用较长读延时。
    set_busy(t_rd, ActiveOperation::READ);

    std::cout << "[硬件(W25N)] Page Data Read 完成: Block="
              << block_of_page(page_addr) << ", Page="
              << page_in_block(page_addr)
              << ", Data Buffer 有效\n";
    std::cout << "[时间] 读取阵列到 Data Buffer 完成，当前时间: "
              << us(current_time_us_) << "us\n";
}

void FlashCore::handle_read_data(FlashEvent& event)
{
    // 两阶段读第二步：从 Data Buffer 输出数据。
    if (event.output_buffer() == nullptr || event.output_length() == 0) {
        return;
    }

    std::vector<std::uint8_t> out(event.output_length(), 0xFF);
    const bool buffer_mode = (sr2_ & SR2_BUF) != 0;

    if (quad_instruction_disabled() &&
        (event.type() == EventType::FAST_READ_QUAD_OUTPUT ||
         event.type() == EventType::FAST_READ_QUAD_IO)) {
        std::cout << "[错误] Quad Read 被 WP-E=1 禁止\n";
        std::memcpy(event.output_buffer(), out.data(), out.size());
        return;
    }

    if (buffer_mode) {
        // BUF=1：只从当前 Data Buffer 读取，不自动跨页。
        if (!buffer_valid_) {
            std::cout << "[警告] Data Buffer 无效，读出 FF\n";
        } else {
            const std::size_t column = event.column();
            if (column < data_buffer_.size()) {
                const std::size_t n =
                    std::min<std::size_t>(out.size(), data_buffer_.size() - column);
                std::copy(data_buffer_.begin() + static_cast<std::ptrdiff_t>(column),
                          data_buffer_.begin() + static_cast<std::ptrdiff_t>(column + n),
                          out.begin());
            }
        }
    } else {
        // BUF=0：continuous read 模式。当前模型从 buffer_page_ 或 address
        // 开始连续读取 main 区，读完后 Data Buffer 失效并产生额外 busy。
        std::uint32_t page = buffer_valid_ ? buffer_page_ : event.address();
        std::size_t column = event.column();
        std::size_t produced = 0;
        std::vector<std::uint8_t> page_data;

        while (produced < out.size() && chip_.valid_page(page)) {
            read_page_from_storage(page, page_data);
            if (column >= static_cast<std::size_t>(cfg_.main_size)) {
                ++page;
                column = 0;
                continue;
            }
            const std::size_t n = std::min<std::size_t>(
                out.size() - produced,
                static_cast<std::size_t>(cfg_.main_size) - column);
            std::copy(page_data.begin() + static_cast<std::ptrdiff_t>(column),
                      page_data.begin() + static_cast<std::ptrdiff_t>(column + n),
                      out.begin() + static_cast<std::ptrdiff_t>(produced));
            produced += n;
            ++page;
            column = 0;
        }
        buffer_valid_ = false;
        set_busy(cfg_.t_cont_read_busy_us, ActiveOperation::READ);
        std::cout << "[硬件(W25N)] Continuous Read 结束，Data Buffer 失效\n";
    }

    std::memcpy(event.output_buffer(), out.data(), out.size());
    std::cout << "[硬件(W25N)] 读取 Data Buffer: Column=" << event.column()
              << ", Len=" << out.size() << "\n";
    print_data_preview("[数据] W25N读取内容", out, out.size());
}

void FlashCore::handle_program_load(FlashEvent& event, bool random_load, bool quad_load)
{
    // 两阶段写第一步：Program Data Load 把主机数据写入 Data Buffer。
    if (!require_wel("Program Data Load")) {
        return;
    }
    if (quad_load && quad_instruction_disabled()) {
        std::cout << "[错误] Quad Program Load 被 WP-E=1 禁止\n";
        return;
    }
    if (event.column() >= static_cast<std::uint16_t>(cfg_.page_size)) {
        std::cout << "[错误] Program Load 失败: Column 越界\n";
        return;
    }

    if (!random_load) {
        // 普通 Program Load 会先把整个 buffer 置为 0xFF；
        // Random Program Load 则保留已有 buffer，只覆盖指定 column。
        std::fill(data_buffer_.begin(), data_buffer_.end(), 0xFF);
    }

    const std::size_t column = event.column();
    const std::size_t n = std::min<std::size_t>(
        event.payload().size(),
        data_buffer_.size() - column);
    std::copy(event.payload().begin(),
              event.payload().begin() + static_cast<std::ptrdiff_t>(n),
              data_buffer_.begin() + static_cast<std::ptrdiff_t>(column));
    program_buffer_dirty_ = true;
    buffer_valid_ = true;

    std::cout << "[硬件(W25N)] "
              << (quad_load ? "Quad " : "")
              << (random_load ? "Random Program Load" : "Program Load")
              << " 写入 Data Buffer: Column=" << column
              << ", Len=" << n << "\n";
    print_data_preview("[数据] Program Load 内容", event.payload(), n);
}

void FlashCore::handle_program_execute(FlashEvent& event)
{
    // 两阶段写第二步：Program Execute 把 Data Buffer 编程到目标页。
    if (!require_wel("Program Execute")) {
        return;
    }
    clear_fail_bits();

    const std::uint32_t page_addr = event.address();
    if (!chip_.valid_page(page_addr)) {
        std::cout << "[错误] Program Execute 失败: PA 越界 " << page_addr << "\n";
        set_fail_bits(true, false);
        set_wel(false);
        return;
    }

    const std::uint32_t block_addr = block_of_page(page_addr);
    const int page_idx = static_cast<int>(page_in_block(page_addr));
    Block& block = chip_.block(block_addr);

    if (is_protected_page(page_addr) || write_protect_active()) {
        // 默认 SR1 会保护全阵列，测试必须先写 SR1=0 解保护。
        std::cout << "[错误] Program Execute 失败: 目标页处于保护区域 | Block="
                  << block_addr << ", Page=" << page_idx << "\n";
        set_fail_bits(true, false);
        set_wel(false);
        return;
    }

    if (!block.can_program_page(page_idx, cfg_.max_partial_programs)) {
        // NAND 编程顺序和 NoP 限制：不能跳页，不能超过 partial program 次数。
        std::cout << "[错误] Program Execute 失败: 违反顺序编程或 NoP 限制 | Block="
                  << block_addr << ", Page=" << page_idx
                  << ", next_program_page=" << block.next_program_page
                  << ", last_program_page=" << block.last_program_page << "\n";
        set_fail_bits(true, false);
        set_wel(false);
        return;
    }

    std::vector<std::uint8_t> old_data;
    read_page_from_storage(page_addr, old_data);
    std::vector<std::uint8_t> programmed(old_data.size(), 0xFF);
    for (std::size_t i = 0; i < programmed.size(); ++i) {
        // NAND/SPI NAND 编程不能把 0 写回 1，用 old & buffer 建模。
        programmed[i] = static_cast<std::uint8_t>(old_data[i] & data_buffer_[i]);
    }
    write_page_to_storage(page_addr, programmed);
    block.note_program(page_idx);
    buffer_page_ = page_addr;
    buffer_valid_ = true;
    program_buffer_dirty_ = false;

    set_busy(cfg_.use_max_time ? cfg_.t_prog_max_us : cfg_.t_prog_us,
             ActiveOperation::PROGRAM);
    set_wel(false);

    std::cout << "[硬件(W25N)] Program Execute 完成: Block="
              << block_addr << ", Page=" << page_idx
              << ", partial_count=" << block.pages[static_cast<std::size_t>(page_idx)].program_count
              << "\n";
    std::cout << "[时间] 编程操作完成，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::handle_block_erase(FlashEvent& event)
{
    // 块擦除以 block 为单位；如果传入的是 page address，则转换到所属 block。
    if (!require_wel("Block Erase")) {
        return;
    }
    clear_fail_bits();

    const std::uint32_t block_addr =
        event.address() < static_cast<std::uint32_t>(cfg_.blocks)
            ? event.address()
            : block_of_page(event.address());

    if (!chip_.valid_block(block_addr)) {
        std::cout << "[错误] Block Erase 失败: Block 越界 " << block_addr << "\n";
        set_fail_bits(false, true);
        set_wel(false);
        return;
    }

    if (is_protected_block(block_addr) || write_protect_active()) {
        // 受保护 block 擦除失败，并置 E_FAIL。
        std::cout << "[错误] Block Erase 失败: Block 受保护 " << block_addr << "\n";
        set_fail_bits(false, true);
        set_wel(false);
        return;
    }

    erase_block_storage(block_addr);
    chip_.block(block_addr).erase(cfg_);
    set_busy(cfg_.use_max_time ? cfg_.t_erase_max_us : cfg_.t_erase_us,
             ActiveOperation::ERASE);
    set_wel(false);

    std::cout << "[硬件(W25N)] Block擦除完成: Block=" << block_addr << "\n";
    std::cout << "[时间] 擦除操作完成，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::handle_bbm_manage(FlashEvent& event)
{
    // A1h Bad Block Management：记录 LBA -> PBA 映射，并把 LBA 标记为 bad。
    if (!require_wel("Bad Block Management")) {
        return;
    }
    clear_fail_bits();

    const std::uint32_t lba = event.address();
    const std::uint32_t pba = event.aux();
    if (!chip_.valid_block(lba) || !chip_.valid_block(pba)) {
        std::cout << "[错误] BBM 失败: LBA/PBA 越界 | LBA=" << lba
                  << ", PBA=" << pba << "\n";
        set_fail_bits(true, false);
        set_wel(false);
        return;
    }

    for (const BBMEntry& entry : bbm_lut_) {
        // 当前模型不允许同一个 LBA 或 PBA 被重复映射。
        if (entry.enabled && (entry.pba == pba || entry.lba == lba)) {
            std::cout << "[错误] BBM 失败: LBA/PBA 已存在映射\n";
            set_fail_bits(true, false);
            set_wel(false);
            return;
        }
    }

    for (BBMEntry& entry : bbm_lut_) {
        if (!entry.enabled) {
            // 找到空槽写入 LUT。
            entry.enabled = true;
            entry.invalid = false;
            entry.lba = static_cast<std::uint16_t>(lba);
            entry.pba = static_cast<std::uint16_t>(pba);
            chip_.block(lba).factory_bad = true;
            set_busy(cfg_.use_max_time ? cfg_.t_prog_max_us : cfg_.t_prog_us,
                     ActiveOperation::PROGRAM);
            set_wel(false);
            std::cout << "[硬件(W25N)] BBM 映射完成: LBA=" << lba
                      << " -> PBA=" << pba << "\n";
            return;
        }
    }

    sr3_ |= SR3_LUT_F;
    // LUT 满时置 LUT-F。
    std::cout << "[错误] BBM 失败: LUT 已满，LUT-F=1\n";
    set_fail_bits(true, false);
    set_wel(false);
}

void FlashCore::handle_read_bbm_lut(FlashEvent& event)
{
    // A5h 读取 BBM LUT。每个 entry 输出 4 字节：LBA flags + PBA。
    if (event.output_buffer() == nullptr || event.output_length() == 0) {
        return;
    }

    std::vector<std::uint8_t> out(event.output_length(), 0x00);
    std::size_t pos = 0;
    for (const BBMEntry& entry : bbm_lut_) {
        if (pos + 3 >= out.size()) {
            break;
        }
        std::uint16_t lba = entry.lba;
        if (entry.enabled) {
            lba |= 0x8000;
        }
        if (entry.invalid) {
            lba |= 0x4000;
        }
        out[pos++] = static_cast<std::uint8_t>((lba >> 8) & 0xFF);
        out[pos++] = static_cast<std::uint8_t>(lba & 0xFF);
        out[pos++] = static_cast<std::uint8_t>((entry.pba >> 8) & 0xFF);
        out[pos++] = static_cast<std::uint8_t>(entry.pba & 0xFF);
    }

    std::memcpy(event.output_buffer(), out.data(), out.size());
    std::cout << "[硬件(W25N)] 读取 BBM LUT，条目容量="
              << cfg_.max_bbm_entries << "\n";
    print_data_preview("[数据] BBM LUT", out, out.size());
}

void FlashCore::handle_read_last_ecc_fail_page(FlashEvent& event)
{
    // 当前模型不做真实 ECC 纠错，保留最后 ECC 失败页地址接口。
    if (event.output_buffer() == nullptr || event.output_length() == 0) {
        return;
    }
    std::vector<std::uint8_t> out(event.output_length(), 0x00);
    if (out.size() >= 2) {
        out[0] = static_cast<std::uint8_t>((last_ecc_fail_page_ >> 8) & 0xFF);
        out[1] = static_cast<std::uint8_t>(last_ecc_fail_page_ & 0xFF);
    }
    std::memcpy(event.output_buffer(), out.data(), out.size());
    std::cout << "[硬件(W25N)] Last ECC Failure Page Address="
              << last_ecc_fail_page_ << "\n";
}

void FlashCore::handle_reset()
{
    // Reset 恢复易失寄存器和 Data Buffer 默认状态，并重新加载 page 0。
    reset_volatile_state();
    read_page_from_storage(0, data_buffer_);
    buffer_valid_ = true;
    buffer_page_ = 0;
    set_busy(cfg_.t_reset_read_us, ActiveOperation::RESET);
    std::cout << "[硬件(W25N)] Reset 完成: SR 恢复默认值，Data Buffer 重新加载 Page=0\n";
    std::cout << "[时间] Reset 完成，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::handle_wait(FlashEvent& event)
{
    // WAIT_US 用 address 字段表示等待微秒数。
    advance_time(static_cast<double>(event.address()));
    std::cout << "[时间] 等待 " << event.address()
              << "us，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::print_data_preview(const std::string& label,
                                   const std::vector<std::uint8_t>& data,
                                   std::size_t length) const
{
    // 只打印前 16 字节，避免 2KiB/2KiB+spare 的页数据刷屏。
    const std::size_t n = std::min<std::size_t>(length, 16);
    std::cout << label << " (" << length << " bytes):\n";
    for (std::size_t i = 0; i < n; ++i) {
        std::cout << std::right << std::hex << std::uppercase << std::setw(2)
                  << std::setfill('0') << static_cast<int>(data[i]) << ' ';
    }
    std::cout << std::dec << std::setfill(' ') << "\n";
}

double FlashCore::get_time() const
{
    return current_time_us_;
}

bool FlashCore::is_busy() const
{
    return chip_.busy;
}

std::uint8_t FlashCore::status_reg1() const
{
    return sr1_;
}

std::uint8_t FlashCore::status_reg2() const
{
    return sr2_;
}

std::uint8_t FlashCore::status_reg3() const
{
    return sr3_;
}
