#include "flash_hardware.h"

#include <stdexcept>

Block::Block() = default;

Block::Block(int block_id, const FlashConfig& cfg)
    : id(block_id), pages(static_cast<std::size_t>(cfg.pages_per_block))
{
}

void Block::erase(const FlashConfig& cfg)
{
    // 擦除后页内容回到 0xFF，对应元数据也回到 ERASED。
    // NAND 顺序编程约束从页 0 重新开始。
    pages.assign(static_cast<std::size_t>(cfg.pages_per_block), Page());
    next_program_page = 0;
    last_program_page = -1;
}

bool Block::can_program_page(int page_in_block, int max_partial_programs) const
{
    if (page_in_block < 0 || page_in_block >= static_cast<int>(pages.size())) {
        return false;
    }

    const Page& page = pages[static_cast<std::size_t>(page_in_block)];
    // 坏页不可写；同页 partial program 次数不能超过 NoP 限制。
    if (page.status == PageStatus::BAD || page.program_count >= max_partial_programs) {
        return false;
    }

    const bool same_page_partial =
        page_in_block == last_program_page && page.program_count > 0;
    const bool next_sequential_page =
        page_in_block == next_program_page && page.program_count == 0;

    // 允许两种情况：
    // 1. 对上一页继续 partial program；
    // 2. 按顺序写下一页。
    return same_page_partial || next_sequential_page;
}

void Block::note_program(int page_in_block)
{
    // 编程成功后记录页状态，并推进块内顺序编程游标。
    Page& page = pages[static_cast<std::size_t>(page_in_block)];
    page.status = PageStatus::PROGRAMMED;
    ++page.program_count;

    if (page_in_block == next_program_page) {
        next_program_page = page_in_block + 1;
    }
    last_program_page = page_in_block;
}

FlashChip::FlashChip(const FlashConfig& config)
    : cfg(config)
{
    // 只初始化元数据；真实页内容在 FlashCore 的 storage 文件中。
    blocks.reserve(static_cast<std::size_t>(cfg.blocks));
    for (int i = 0; i < cfg.blocks; ++i) {
        blocks.push_back(Block(i, cfg));
    }
}

bool FlashChip::valid_block(std::uint32_t block_id) const
{
    return block_id < blocks.size();
}

bool FlashChip::valid_page(std::uint32_t page_addr) const
{
    return page_addr < static_cast<std::uint32_t>(cfg.total_pages);
}

Block& FlashChip::block(std::uint32_t block_id)
{
    // 越界直接抛异常，比静默访问错误 block 更适合模型调试。
    if (!valid_block(block_id)) {
        throw std::out_of_range("block address out of range");
    }
    return blocks[static_cast<std::size_t>(block_id)];
}

const Block& FlashChip::block(std::uint32_t block_id) const
{
    if (!valid_block(block_id)) {
        throw std::out_of_range("block address out of range");
    }
    return blocks[static_cast<std::size_t>(block_id)];
}

const char* page_status_name(PageStatus status)
{
    switch (status) {
    case PageStatus::ERASED:
        return "ERASED";
    case PageStatus::PROGRAMMED:
        return "PROGRAMMED";
    case PageStatus::BAD:
        return "BAD";
    }
    return "UNKNOWN";
}

const char* chip_state_name(ChipState state)
{
    switch (state) {
    case ChipState::IDLE:
        return "IDLE";
    case ChipState::BUSY:
        return "BUSY";
    case ChipState::DATA_READY:
        return "DATA_READY";
    }
    return "UNKNOWN";
}
