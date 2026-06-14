#ifndef FLASH_CORE_H
#define FLASH_CORE_H

#include "flash_event.h"
#include "flash_hardware.h"

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

// Bad Block Management LUT 条目。
//
// W25N 的 A1h 可以建立 LBA -> PBA 映射，A5h 读取 LUT。
// 当前模型只保存映射关系和 enabled/invalid 标志，不实现更复杂的替换策略。
struct BBMEntry {
    bool enabled = false;
    bool invalid = false;
    std::uint16_t lba = 0;
    std::uint16_t pba = 0;
};

// W25N01GVZEIG 命令级核心模型。
//
// 这个类模拟 SPI NAND 软件可见行为：
// - Data Buffer 两阶段读写
// - SR1/SR2/SR3 状态寄存器
// - BUSY/WEL/P_FAIL/E_FAIL/ECC 状态位
// - 默认全阵列保护和 /WP 保护
// - 页顺序编程与 partial program 次数限制
// - Block Erase、BBM LUT、Reset
class FlashCore {
public:
    FlashCore(FlashChip& chip, const FlashConfig& cfg);
    ~FlashCore();

    // 统一命令入口，按 EventType 分派到 handle_*。
    void execute(FlashEvent& event);

    // 当前命令级仿真时间，单位 us。
    double get_time() const;

    // 是否处于 busy 状态。
    bool is_busy() const;

    // 三个状态寄存器快照。
    std::uint8_t status_reg1() const;
    std::uint8_t status_reg2() const;
    std::uint8_t status_reg3() const;

private:
    // 记录当前 busy 来源。当前 set_busy() 是同步推进时间，
    // 这个枚举主要用于日志和后续扩展异步 busy 模型。
    enum class ActiveOperation {
        NONE,
        READ,
        PROGRAM,
        ERASE,
        RESET
    };

    FlashChip& chip_;
    FlashConfig cfg_;

    // 后端阵列文件：每页保存 main+spare 共 page_size 字节。
    std::fstream storage_;

    // SPI NAND 内部 Data Buffer。读写都必须经过它：
    // Page Data Read: array -> buffer
    // Read Data: buffer -> host
    // Program Load: host -> buffer
    // Program Execute: buffer -> array
    std::vector<std::uint8_t> data_buffer_;
    bool buffer_valid_ = false;
    std::uint32_t buffer_page_ = 0;
    bool program_buffer_dirty_ = false;
    double current_time_us_ = 0.0;
    ActiveOperation active_operation_ = ActiveOperation::NONE;

    // 状态寄存器：
    // SR1: block protect / WP-E
    // SR2: OTP/ECC/BUF 等配置
    // SR3: BUSY/WEL/P_FAIL/E_FAIL/ECC status/LUT-F
    std::uint8_t sr1_ = 0;
    std::uint8_t sr2_ = 0;
    std::uint8_t sr3_ = 0;
    std::uint32_t last_ecc_fail_page_ = 0;
    std::vector<BBMEntry> bbm_lut_;

    // 文件生命周期和上电/复位状态。
    void init_storage();
    void initialize_power_up_state();
    void reset_volatile_state();
    void close_storage();

    // 地址换算：page address <-> block/page-in-block/storage offset。
    std::uint64_t array_size_bytes() const;
    std::uint64_t page_offset(std::uint32_t page_addr) const;
    std::uint32_t block_of_page(std::uint32_t page_addr) const;
    std::uint32_t page_in_block(std::uint32_t page_addr) const;

    // 后端 storage 文件读写。
    void read_page_from_storage(std::uint32_t page_addr, std::vector<std::uint8_t>& out);
    void write_page_to_storage(std::uint32_t page_addr, const std::vector<std::uint8_t>& in);
    void erase_block_storage(std::uint32_t block_addr);

    // 时间与 busy 状态管理。
    void advance_time(double delta_us);
    void set_busy(double duration_us, ActiveOperation operation);
    void clear_busy();

    bool command_allowed_while_busy(EventType type) const;
    bool check_busy_guard(EventType type);

    // 命令前置条件和保护判断。
    bool require_wel(const char* op_name);
    bool write_protect_active() const;
    bool quad_instruction_disabled() const;
    bool is_protected_block(std::uint32_t block_addr) const;
    bool is_protected_page(std::uint32_t page_addr) const;
    int protected_block_count() const;

    // 状态寄存器位操作。
    void set_wel(bool enabled);
    void set_fail_bits(bool program_fail, bool erase_fail);
    void clear_fail_bits();
    void update_ecc_status(std::uint8_t ecc_bits);

    // 各类命令处理函数。
    void handle_read_jedec(FlashEvent& event);
    void handle_read_status(FlashEvent& event, int reg_index);
    void handle_write_status(FlashEvent& event, int reg_index);
    void handle_write_enable();
    void handle_write_disable();
    void handle_page_data_read(FlashEvent& event);
    void handle_read_data(FlashEvent& event);
    void handle_program_load(FlashEvent& event, bool random_load, bool quad_load);
    void handle_program_execute(FlashEvent& event);
    void handle_block_erase(FlashEvent& event);
    void handle_bbm_manage(FlashEvent& event);
    void handle_read_bbm_lut(FlashEvent& event);
    void handle_read_last_ecc_fail_page(FlashEvent& event);
    void handle_reset();
    void handle_wait(FlashEvent& event);

    // 日志中打印数据前 16 字节。
    void print_data_preview(const std::string& label,
                            const std::vector<std::uint8_t>& data,
                            std::size_t length) const;
};

#endif
