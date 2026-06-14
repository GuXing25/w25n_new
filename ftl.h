#ifndef FTL_H
#define FTL_H

#include "flash_core.h"

#include <cstdint>
#include <vector>

class FTL {
public:
    FTL(FlashCore& core, const FlashConfig& cfg);

    void submit(FlashEvent& event);
    double time_us() const;

    void wait_us(std::uint32_t us);
    void write_enable();
    void write_disable();
    void reset();

    void read_jedec(std::vector<std::uint8_t>& out);
    std::uint8_t read_status(int reg_index);
    void write_status(int reg_index, std::uint8_t value);

    void block_erase(std::uint32_t block_addr);
    void page_data_read(std::uint32_t page_addr);
    void program_load(std::uint16_t column,
                      const std::vector<std::uint8_t>& data,
                      bool random_load = false,
                      bool quad_load = false);
    void program_execute(std::uint32_t page_addr);
    void read_data(std::uint16_t column,
                   std::vector<std::uint8_t>& out,
                   EventType read_type = EventType::READ_DATA);

    void bbm_manage(std::uint16_t lba, std::uint16_t pba);
    void read_bbm_lut(std::vector<std::uint8_t>& out);
    void read_last_ecc_fail_page(std::vector<std::uint8_t>& out);

private:
    FlashCore& core_;
    const FlashConfig& cfg_;
};

#endif
