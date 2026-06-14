#ifndef FLASH_HARDWARE_H
#define FLASH_HARDWARE_H

#include "config_parser.h"

#include <cstdint>
#include <vector>

// 页级状态元数据。真实页内容保存在后端 storage 文件中；
// 这里记录擦除/已编程/坏页和 partial program 次数。
enum class PageStatus {
    ERASED,
    PROGRAMMED,
    BAD
};

struct Page {
    PageStatus status = PageStatus::ERASED;
    int program_count = 0;
};

// Block 元数据。
//
// W25N 对同一个物理页的 partial program 次数有限制，并要求块内页按
// 低地址到高地址顺序编程。next_program_page/last_program_page 用来建模
// 这些约束。
struct Block {
    int id = 0;
    bool factory_bad = false;
    int next_program_page = 0;
    int last_program_page = -1;
    std::vector<Page> pages;

    Block();
    Block(int block_id, const FlashConfig& cfg);

    // 块擦除后，所有页回到 ERASED，编程顺序计数也重置。
    void erase(const FlashConfig& cfg);

    // 检查是否允许对 page_in_block 执行 Program Execute。
    bool can_program_page(int page_in_block, int max_partial_programs) const;

    // 编程成功后更新页状态、program_count 和顺序编程游标。
    void note_program(int page_in_block);
};

// 芯片粗粒度状态。DATA_READY 表示 Data Buffer 中已有可读页面。
enum class ChipState {
    IDLE,
    BUSY,
    DATA_READY
};

// FlashChip 是 NAND 阵列的元数据外壳。
// 真正的 main+spare 字节保存在 FlashCore 管理的 storage 文件中。
struct FlashChip {
    FlashConfig cfg;
    std::vector<Block> blocks;
    ChipState state = ChipState::IDLE;
    bool busy = false;
    double current_time_us = 0.0;

    explicit FlashChip(const FlashConfig& config);

    // 地址合法性检查与 block 访问。
    bool valid_block(std::uint32_t block) const;
    bool valid_page(std::uint32_t page_addr) const;
    Block& block(std::uint32_t block);
    const Block& block(std::uint32_t block) const;
};

const char* page_status_name(PageStatus status);
const char* chip_state_name(ChipState state);

#endif
