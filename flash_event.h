#ifndef FLASH_EVENT_H
#define FLASH_EVENT_H

#include "config_parser.h"

#include <cstddef>
#include <cstdint>
#include <vector>

// 上层控制器提交给 FlashCore 的命令类型。
//
// 这里的事件名称对应 SPI NAND 常见指令，但模型运行在“命令级”，
// 不模拟 opcode 后每一拍 SPI 线上的具体波形。
enum class EventType {
    // 写使能锁存器。
    WRITE_ENABLE,
    WRITE_DISABLE,

    // 识别信息与状态寄存器。
    READ_JEDEC_ID,
    READ_STATUS_1,
    READ_STATUS_2,
    READ_STATUS_3,
    WRITE_STATUS_1,
    WRITE_STATUS_2,

    // 两阶段读的第一阶段：从 NAND 阵列读一页到内部 Data Buffer。
    PAGE_DATA_READ,

    // 两阶段读的第二阶段：从 Data Buffer 输出数据。
    READ_DATA,
    FAST_READ,
    FAST_READ_DUAL_OUTPUT,
    FAST_READ_QUAD_OUTPUT,
    FAST_READ_DUAL_IO,
    FAST_READ_QUAD_IO,

    // 两阶段写的第一阶段：把主机数据装入 Data Buffer。
    PROGRAM_DATA_LOAD,
    RANDOM_PROGRAM_DATA_LOAD,
    QUAD_PROGRAM_DATA_LOAD,
    RANDOM_QUAD_PROGRAM_DATA_LOAD,

    // 两阶段写的第二阶段：把 Data Buffer 编程到目标页。
    PROGRAM_EXECUTE,

    // 块擦除与坏块管理。
    BLOCK_ERASE,
    BBM_MANAGE,
    READ_BBM_LUT,
    READ_LAST_ECC_FAIL_PAGE,
    RESET_DEVICE,
    WAIT_US
};

// 一条 Flash 命令事件。
//
// address 的含义随命令变化：
// - PAGE_DATA_READ / PROGRAM_EXECUTE: page address
// - BLOCK_ERASE / BBM_MANAGE: block address 或 LBA
// - WAIT_US: 等待的微秒数
// column 用于 Data Buffer 内偏移；aux 用于 BBM 的 PBA 等附加字段。
class FlashEvent {
public:
    FlashEvent(EventType type,
               std::uint32_t address,
               double start_time_us,
               const FlashConfig& cfg,
               std::uint8_t* buffer = nullptr,
               std::size_t length = 0,
               std::uint16_t column = 0,
               std::uint32_t aux = 0,
               std::uint8_t value = 0);

    // 基本命令字段。
    EventType type() const;
    std::uint32_t address() const;
    std::uint16_t column() const;
    std::uint32_t aux() const;
    std::uint8_t value() const;
    double start_time_us() const;
    double duration_us() const;
    double end_time_us() const;

    // 读命令使用 output_buffer/output_length 接收结果；
    // Program Load 类命令会复制输入数据到 payload()，避免上层 buffer 生命周期问题。
    std::uint8_t* output_buffer() const;
    std::size_t output_length() const;
    const std::vector<std::uint8_t>& payload() const;

    // 打印事件摘要，方便跟踪测试流程。
    void print_info() const;

private:
    EventType type_;
    std::uint32_t address_;
    std::uint16_t column_;
    std::uint32_t aux_;
    std::uint8_t value_;
    double start_time_us_;
    double duration_us_;
    double end_time_us_;
    std::uint8_t* output_;
    std::size_t output_length_;
    std::vector<std::uint8_t> payload_;
};

// 日志用命令名称。
const char* event_type_name(EventType type);

#endif
