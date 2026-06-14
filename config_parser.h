#ifndef CONFIG_PARSER_H
#define CONFIG_PARSER_H

#include <cstdint>
#include <string>

// W25N01GVZEIG SPI NAND 配置。
//
// 这个结构体只保存当前仿真器会用到的“架构参数 + 时序参数 + 策略开关”。
// SPI NAND 和 SPI NOR 的一个关键差异是：NAND 以 page/block 为核心组织，
// 并带有 main + spare 区、ECC 状态、坏块管理等行为。
struct FlashConfig {
    // 芯片名称与后端阵列镜像文件。storage_file 用来保存完整 NAND 阵列内容。
    std::string chip_name = "W25N01GVZEIG";
    std::string storage_file = "w25n_new_storage.bin";

    // 页结构：W25N01GV 默认每页 2048B main + 64B spare = 2112B physical page。
    int page_size = 2112;          // 2048-byte main area + 64-byte spare area
    int main_size = 2048;
    int spare_size = 64;
    int pages_per_block = 64;
    int blocks = 1024;
    int total_pages = 65536;
    int max_partial_programs = 4;
    int max_bbm_entries = 20;

    // 接口频率和主要操作时序，单位 us。这里不模拟逐 SCLK 波形，
    // 但会用这些值推进命令级 busy 时间。
    double f_clock_mhz = 104.0;
    double t_vsl_us = 1000.0;          // VCC stable time
    double t_puw_us = 5000.0;          // power-up write inhibit
    double t_power_init_us = 500.0;    // internal initialization + default page 0 load
    double t_read_ecc_on_us = 60.0;
    double t_read_ecc_off_us = 25.0;
    double t_prog_us = 250.0;
    double t_prog_max_us = 700.0;
    double t_erase_us = 2000.0;
    double t_erase_max_us = 10000.0;
    double t_reset_read_us = 5.0;
    double t_reset_prog_us = 10.0;
    double t_reset_erase_us = 500.0;
    double t_cont_read_busy_us = 5.0;

    bool ecc_enable = true;           // SR2 ECC-E default for IG devices
    bool buffer_read_mode = true;     // SR2 BUF default for IG devices
    bool use_max_time = false;
    bool reset_storage_on_start = true;
    bool wp_pin_low = false;

    // 上电默认状态寄存器。W25N01GVxxIG 默认 ECC-E=1、BUF=1，
    // SR1 默认全阵列保护，测试中会先解保护再写擦。
    std::uint8_t sr1_default = 0x7C;  // BP[3:0]=1111, TB=1, WP-E=0
    std::uint8_t sr2_default = 0x18;  // ECC-E=1, BUF=1 for W25N01GVxxIG
};

// 从配置文件读取参数；文件缺失时使用上面的默认值。
FlashConfig load_config(const std::string& filename);

// 打印当前生效配置，便于确认时序和阵列大小。
void print_config(const FlashConfig& cfg, const std::string& filename);

#endif
