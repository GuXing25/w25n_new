#include "flash_event.h"

#include <iostream>

namespace {

// Program Load 类命令携带主机写入的数据，需要在事件构造时复制。
bool is_payload_command(EventType type)
{
    switch (type) {
    case EventType::PROGRAM_DATA_LOAD:
    case EventType::RANDOM_PROGRAM_DATA_LOAD:
    case EventType::QUAD_PROGRAM_DATA_LOAD:
    case EventType::RANDOM_QUAD_PROGRAM_DATA_LOAD:
        return true;
    default:
        return false;
    }
}

// 估算命令持续时间，主要用于事件日志中的 end_time。
// 真正的状态变化仍由 FlashCore 中的 set_busy()/advance_time() 完成。
double estimate_duration(EventType type, const FlashConfig& cfg, std::uint32_t address)
{
    switch (type) {
    case EventType::PAGE_DATA_READ:
        return cfg.ecc_enable ? cfg.t_read_ecc_on_us : cfg.t_read_ecc_off_us;
    case EventType::PROGRAM_EXECUTE:
    case EventType::BBM_MANAGE:
        return cfg.use_max_time ? cfg.t_prog_max_us : cfg.t_prog_us;
    case EventType::BLOCK_ERASE:
        return cfg.use_max_time ? cfg.t_erase_max_us : cfg.t_erase_us;
    case EventType::RESET_DEVICE:
        return cfg.t_reset_read_us;
    case EventType::WAIT_US:
        return static_cast<double>(address);
    default:
        return 0.0;
    }
}

} // namespace

FlashEvent::FlashEvent(EventType type,
                       std::uint32_t address,
                       double start_time_us,
                       const FlashConfig& cfg,
                       std::uint8_t* buffer,
                       std::size_t length,
                       std::uint16_t column,
                       std::uint32_t aux,
                       std::uint8_t value)
    : type_(type),
      address_(address),
      column_(column),
      aux_(aux),
      value_(value),
      start_time_us_(start_time_us),
      duration_us_(estimate_duration(type, cfg, address)),
      end_time_us_(start_time_us + duration_us_),
      output_(buffer),
      output_length_(length)
{
    // 写入类命令复制 payload 后，不再把 buffer 当作输出缓冲区使用。
    if (buffer != nullptr && length > 0 && is_payload_command(type)) {
        payload_.assign(buffer, buffer + length);
        output_ = nullptr;
        output_length_ = 0;
    }
}

EventType FlashEvent::type() const { return type_; }
std::uint32_t FlashEvent::address() const { return address_; }
std::uint16_t FlashEvent::column() const { return column_; }
std::uint32_t FlashEvent::aux() const { return aux_; }
std::uint8_t FlashEvent::value() const { return value_; }
double FlashEvent::start_time_us() const { return start_time_us_; }
double FlashEvent::duration_us() const { return duration_us_; }
double FlashEvent::end_time_us() const { return end_time_us_; }
std::uint8_t* FlashEvent::output_buffer() const { return output_; }
std::size_t FlashEvent::output_length() const { return output_length_; }
const std::vector<std::uint8_t>& FlashEvent::payload() const { return payload_; }

void FlashEvent::print_info() const
{
    // 每条命令执行前打印统一事件摘要，帮助对照测试脚本。
    std::cout << "[事件] " << event_type_name(type_)
              << " Addr=" << address_
              << " Col=" << column_
              << " Start=" << start_time_us_
              << " End=" << end_time_us_ << "us\n";
}

const char* event_type_name(EventType type)
{
    // 命令名中保留 opcode，读日志时能直接对应数据手册。
    switch (type) {
    case EventType::WRITE_ENABLE:
        return "WRITE_ENABLE(06h)";
    case EventType::WRITE_DISABLE:
        return "WRITE_DISABLE(04h)";
    case EventType::READ_JEDEC_ID:
        return "READ_JEDEC_ID(9Fh)";
    case EventType::READ_STATUS_1:
        return "READ_STATUS_REG1(Axh)";
    case EventType::READ_STATUS_2:
        return "READ_STATUS_REG2(Bxh)";
    case EventType::READ_STATUS_3:
        return "READ_STATUS_REG3(Cxh)";
    case EventType::WRITE_STATUS_1:
        return "WRITE_STATUS_REG1(1Fh/01h Axh)";
    case EventType::WRITE_STATUS_2:
        return "WRITE_STATUS_REG2(1Fh/01h Bxh)";
    case EventType::PAGE_DATA_READ:
        return "PAGE_DATA_READ(13h)";
    case EventType::READ_DATA:
        return "READ_DATA(03h)";
    case EventType::FAST_READ:
        return "FAST_READ(0Bh)";
    case EventType::FAST_READ_DUAL_OUTPUT:
        return "FAST_READ_DUAL_OUTPUT(3Bh/3Ch)";
    case EventType::FAST_READ_QUAD_OUTPUT:
        return "FAST_READ_QUAD_OUTPUT(6Bh/6Ch)";
    case EventType::FAST_READ_DUAL_IO:
        return "FAST_READ_DUAL_IO(BBh/BCh)";
    case EventType::FAST_READ_QUAD_IO:
        return "FAST_READ_QUAD_IO(EBh/ECh)";
    case EventType::PROGRAM_DATA_LOAD:
        return "PROGRAM_DATA_LOAD(02h)";
    case EventType::RANDOM_PROGRAM_DATA_LOAD:
        return "RANDOM_PROGRAM_DATA_LOAD(84h)";
    case EventType::QUAD_PROGRAM_DATA_LOAD:
        return "QUAD_PROGRAM_DATA_LOAD(32h)";
    case EventType::RANDOM_QUAD_PROGRAM_DATA_LOAD:
        return "RANDOM_QUAD_PROGRAM_DATA_LOAD(34h)";
    case EventType::PROGRAM_EXECUTE:
        return "PROGRAM_EXECUTE(10h)";
    case EventType::BLOCK_ERASE:
        return "BLOCK_ERASE(D8h)";
    case EventType::BBM_MANAGE:
        return "BAD_BLOCK_MANAGEMENT(A1h)";
    case EventType::READ_BBM_LUT:
        return "READ_BBM_LUT(A5h)";
    case EventType::READ_LAST_ECC_FAIL_PAGE:
        return "READ_LAST_ECC_FAIL_PAGE(A9h)";
    case EventType::RESET_DEVICE:
        return "RESET_DEVICE(FFh)";
    case EventType::WAIT_US:
        return "WAIT_US";
    }
    return "UNKNOWN";
}
