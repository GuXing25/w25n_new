#include "flash_test.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {

// 简单断言工具：打印 got/expected，并返回是否通过。
bool expect_equal(const char* label, std::uint32_t got, std::uint32_t expected)
{
    const bool ok = got == expected;
    std::cout << (ok ? "[OK] " : "[FAIL] ") << label
              << " got=0x" << std::hex << std::uppercase << got
              << " expected=0x" << expected << std::dec << "\n";
    return ok;
}

// 检查一段读回数据是否全等于同一个字节。
bool expect_all(const char* label,
                const std::vector<std::uint8_t>& data,
                std::uint8_t expected)
{
    const bool ok = std::all_of(data.begin(), data.end(),
                                [expected](std::uint8_t v) { return v == expected; });
    std::cout << (ok ? "[OK] " : "[FAIL] ") << label
              << " expected byte=0x" << std::hex << std::uppercase
              << static_cast<int>(expected) << std::dec << "\n";
    return ok;
}

// 打印一行十六进制预览，避免日志太长。
void print_hex_line(const char* label, const std::vector<std::uint8_t>& data)
{
    std::cout << label << "\n";
    const std::size_t n = std::min<std::size_t>(data.size(), 16);
    for (std::size_t i = 0; i < n; ++i) {
        std::cout << std::right << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
                  << static_cast<int>(data[i]) << ' ';
    }
    std::cout << std::dec << std::setfill(' ') << "\n";
}

} // namespace

bool run_flash_test(FTL& ftl, const FlashConfig& cfg)
{
    bool ok = true;

    std::cout << "\n=== Run W25N01GV Simulation ===\n";

    // 1. 读取 JEDEC ID，并确认默认 SR1/SR2。
    std::vector<std::uint8_t> jedec(3, 0x00);
    ftl.read_jedec(jedec);
    print_hex_line("[数据] JEDEC ID:", jedec);
    ok &= expect_equal("JEDEC MF ID", jedec[0], 0xEF);
    ok &= expect_equal("JEDEC dev ID 1", jedec[1], 0xAA);
    ok &= expect_equal("JEDEC dev ID 2", jedec[2], 0x21);

    const std::uint8_t sr1_default = ftl.read_status(1);
    const std::uint8_t sr2_default = ftl.read_status(2);
    ok &= expect_equal("SR1 default protection", sr1_default, cfg.sr1_default);
    ok &= expect_equal("SR2 default ECC/BUF", sr2_default, cfg.sr2_default);

    // 2. 等待 tPUW 后，先解除默认全阵列保护。
    ftl.wait_us(static_cast<std::uint32_t>(cfg.t_puw_us));

    ftl.write_enable();
    ftl.write_status(1, 0x00);
    const std::uint8_t sr1_unlocked = ftl.read_status(1);
    ok &= expect_equal("SR1 unlocked", sr1_unlocked, 0x00);

    const std::uint32_t test_block = 2;
    const std::uint32_t test_page = test_block * cfg.pages_per_block;
    const std::uint32_t second_page = test_page + 1;

    // 3. 擦除测试块，再写入第一页并读回验证。
    ftl.write_enable();
    ftl.block_erase(test_block);

    std::vector<std::uint8_t> data256(256, 0x55);
    ftl.write_enable();
    ftl.program_load(0, data256);
    ftl.program_execute(test_page);

    ftl.page_data_read(test_page);
    std::vector<std::uint8_t> read256(256, 0x00);
    ftl.read_data(0, read256, EventType::READ_DATA);
    ok &= expect_all("Program/read 0x55", read256, 0x55);

    // 4. 对同一页做 random partial program，验证 NAND old & new 语义。
    std::vector<std::uint8_t> patch16(16, 0xF0);
    ftl.write_enable();
    ftl.program_load(0, patch16, true);
    ftl.program_execute(test_page);

    ftl.page_data_read(test_page);
    std::vector<std::uint8_t> patched16(16, 0x00);
    ftl.read_data(0, patched16, EventType::FAST_READ);
    ok &= expect_all("Random partial program uses NAND old&new", patched16, 0x50);

    // 5. 跳过 page+2 直接编程 page+3，应触发顺序编程失败 P-FAIL。
    std::vector<std::uint8_t> seq_data(32, 0xAA);
    ftl.write_enable();
    ftl.program_load(0, seq_data);
    ftl.program_execute(test_page + 3);
    const std::uint8_t sr3_after_seq_fail = ftl.read_status(3);
    ok &= expect_equal("Out-of-sequence program sets P-FAIL",
                       static_cast<std::uint8_t>(sr3_after_seq_fail & 0x08),
                       0x08);

    // 6. Quad Program Load + Quad I/O Read 路径。
    std::vector<std::uint8_t> quad_data(128, 0x3C);
    ftl.write_enable();
    ftl.program_load(0, quad_data, false, true);
    ftl.program_execute(second_page);

    ftl.page_data_read(second_page);
    std::vector<std::uint8_t> quad_read(128, 0x00);
    ftl.read_data(0, quad_read, EventType::FAST_READ_QUAD_IO);
    ok &= expect_all("Quad load/read", quad_read, 0x3C);

    // 7. 建立一个 BBM LBA->PBA 映射，并读取 LUT 验证编码。
    ftl.write_enable();
    ftl.bbm_manage(10, 900);
    std::vector<std::uint8_t> lut(16, 0x00);
    ftl.read_bbm_lut(lut);
    ok &= expect_equal("BBM LUT enabled LBA high byte", lut[0], 0x80);
    ok &= expect_equal("BBM LUT LBA low byte", lut[1], 0x0A);
    ok &= expect_equal("BBM LUT PBA high byte", lut[2], 0x03);
    ok &= expect_equal("BBM LUT PBA low byte", lut[3], 0x84);

    // 8. Reset 后，状态寄存器应回到默认保护/ECC/BUF 状态。
    ftl.reset();
    ok &= expect_equal("SR1 default after reset", ftl.read_status(1), cfg.sr1_default);
    ok &= expect_equal("SR2 default after reset", ftl.read_status(2), cfg.sr2_default);

    return ok;
}
