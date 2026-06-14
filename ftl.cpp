#include "ftl.h"

#include <iostream>

FTL::FTL(FlashCore& core, const FlashConfig& cfg)
    : core_(core), cfg_(cfg)
{
}

void FTL::submit(FlashEvent& event)
{
    // 当前 FTL 是薄封装：不重排、不异步调度，直接把事件交给 FlashCore。
    core_.execute(event);
}

double FTL::time_us() const
{
    return core_.get_time();
}

void FTL::wait_us(std::uint32_t us)
{
    // WAIT_US 是仿真辅助事件，用来推进命令级时间。
    FlashEvent event(EventType::WAIT_US, us, core_.get_time(), cfg_);
    submit(event);
}

void FTL::write_enable()
{
    FlashEvent event(EventType::WRITE_ENABLE, 0, core_.get_time(), cfg_);
    submit(event);
}

void FTL::write_disable()
{
    FlashEvent event(EventType::WRITE_DISABLE, 0, core_.get_time(), cfg_);
    submit(event);
}

void FTL::reset()
{
    FlashEvent event(EventType::RESET_DEVICE, 0, core_.get_time(), cfg_);
    submit(event);
}

void FTL::read_jedec(std::vector<std::uint8_t>& out)
{
    FlashEvent event(EventType::READ_JEDEC_ID,
                     0,
                     core_.get_time(),
                     cfg_,
                     out.data(),
                     out.size());
    submit(event);
}

std::uint8_t FTL::read_status(int reg_index)
{
    std::uint8_t value = 0;
    EventType type = EventType::READ_STATUS_3;
    if (reg_index == 1) {
        type = EventType::READ_STATUS_1;
    } else if (reg_index == 2) {
        type = EventType::READ_STATUS_2;
    }
    // 读状态寄存器把结果写入 value，execute 返回后直接返回该值。
    FlashEvent event(type, 0, core_.get_time(), cfg_, &value, 1);
    submit(event);
    return value;
}

void FTL::write_status(int reg_index, std::uint8_t value)
{
    // 当前模型支持写 SR1/SR2；SR3 是状态寄存器，通常由硬件状态更新。
    EventType type = reg_index == 1 ? EventType::WRITE_STATUS_1 : EventType::WRITE_STATUS_2;
    FlashEvent event(type, 0, core_.get_time(), cfg_, nullptr, 0, 0, 0, value);
    submit(event);
}

void FTL::block_erase(std::uint32_t block_addr)
{
    FlashEvent event(EventType::BLOCK_ERASE, block_addr, core_.get_time(), cfg_);
    submit(event);
}

void FTL::page_data_read(std::uint32_t page_addr)
{
    // SPI NAND 两阶段读第一步：array page -> internal Data Buffer。
    FlashEvent event(EventType::PAGE_DATA_READ, page_addr, core_.get_time(), cfg_);
    submit(event);
}

void FTL::program_load(std::uint16_t column,
                       const std::vector<std::uint8_t>& data,
                       bool random_load,
                       bool quad_load)
{
    // SPI NAND 两阶段写第一步：host data -> internal Data Buffer。
    // random_load=true 表示不清空 buffer，只覆盖指定 column 之后的数据。
    EventType type = EventType::PROGRAM_DATA_LOAD;
    if (random_load && quad_load) {
        type = EventType::RANDOM_QUAD_PROGRAM_DATA_LOAD;
    } else if (random_load) {
        type = EventType::RANDOM_PROGRAM_DATA_LOAD;
    } else if (quad_load) {
        type = EventType::QUAD_PROGRAM_DATA_LOAD;
    }

    std::vector<std::uint8_t> copy = data;
    // FlashEvent 会复制 payload；这里传入 copy.data() 只是为了构造事件。
    FlashEvent event(type,
                     0,
                     core_.get_time(),
                     cfg_,
                     copy.data(),
                     copy.size(),
                     column);
    submit(event);
}

void FTL::program_execute(std::uint32_t page_addr)
{
    // SPI NAND 两阶段写第二步：Data Buffer -> array page。
    FlashEvent event(EventType::PROGRAM_EXECUTE, page_addr, core_.get_time(), cfg_);
    submit(event);
}

void FTL::read_data(std::uint16_t column,
                    std::vector<std::uint8_t>& out,
                    EventType read_type)
{
    // SPI NAND 两阶段读第二步：internal Data Buffer -> host buffer。
    FlashEvent event(read_type,
                     0,
                     core_.get_time(),
                     cfg_,
                     out.data(),
                     out.size(),
                     column);
    submit(event);
}

void FTL::bbm_manage(std::uint16_t lba, std::uint16_t pba)
{
    // A1h Bad Block Management：建立 LBA -> PBA 映射。
    FlashEvent event(EventType::BBM_MANAGE,
                     lba,
                     core_.get_time(),
                     cfg_,
                     nullptr,
                     0,
                     0,
                     pba);
    submit(event);
}

void FTL::read_bbm_lut(std::vector<std::uint8_t>& out)
{
    FlashEvent event(EventType::READ_BBM_LUT,
                     0,
                     core_.get_time(),
                     cfg_,
                     out.data(),
                     out.size());
    submit(event);
}

void FTL::read_last_ecc_fail_page(std::vector<std::uint8_t>& out)
{
    FlashEvent event(EventType::READ_LAST_ECC_FAIL_PAGE,
                     0,
                     core_.get_time(),
                     cfg_,
                     out.data(),
                     out.size());
    submit(event);
}
