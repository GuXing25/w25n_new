#include "config_parser.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace {

// 去除首尾空白，配置文件只使用简单 key/value 语法。
std::string trim(const std::string& value)
{
    std::size_t first = 0;
    while (first < value.size() &&
           std::isspace(static_cast<unsigned char>(value[first]))) {
        ++first;
    }

    std::size_t last = value.size();
    while (last > first &&
           std::isspace(static_cast<unsigned char>(value[last - 1]))) {
        --last;
    }

    return value.substr(first, last - first);
}

// 配置中的布尔值支持 1/true/yes/on，方便手写配置。
bool to_bool(const std::string& value)
{
    std::string lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return lower == "1" || lower == "true" || lower == "yes" || lower == "on";
}

// 去掉 # 后面的注释部分。
std::string strip_comment(const std::string& line)
{
    const std::size_t pos = line.find('#');
    return pos == std::string::npos ? line : line.substr(0, pos);
}

// 根据用户显式配置推导派生字段。
// page_size 和 total_pages 不要求配置文件重复填写，避免配置不一致。
void set_derived_fields(FlashConfig& cfg)
{
    cfg.total_pages = cfg.blocks * cfg.pages_per_block;
    cfg.page_size = cfg.main_size + cfg.spare_size;
    cfg.sr2_default = 0;
    // SR2 默认值由 ECC_ENABLE 和 BUFFER_READ_MODE 生成。
    if (cfg.ecc_enable) {
        cfg.sr2_default |= 0x10;
    }
    if (cfg.buffer_read_mode) {
        cfg.sr2_default |= 0x08;
    }
}

} // namespace

FlashConfig load_config(const std::string& filename)
{
    FlashConfig cfg;
    std::ifstream file(filename.c_str());

    if (!file.is_open()) {
        // 配置缺失时不直接终止，使用内置默认值方便快速试跑。
        std::cerr << "[警告] 配置文件打开失败，使用 W25N01GVZEIG 默认参数: "
                  << filename << std::endl;
        set_derived_fields(cfg);
        print_config(cfg, filename);
        return cfg;
    }

    std::string line;
    while (std::getline(file, line)) {
        line = trim(strip_comment(line));
        if (line.empty()) {
            continue;
        }

        std::stringstream ss(line);
        std::string key;
        std::string value;
        ss >> key >> value;
        if (key.empty() || value.empty()) {
            continue;
        }

        // 逐项解析已知配置键；未知键当前静默忽略，适合保留实验配置。
        if (key == "CHIP_NAME") {
            cfg.chip_name = value;
        } else if (key == "STORAGE_FILE") {
            cfg.storage_file = value;
        } else if (key == "MAIN_SIZE") {
            cfg.main_size = std::stoi(value);
        } else if (key == "SPARE_SIZE") {
            cfg.spare_size = std::stoi(value);
        } else if (key == "PAGES_PER_BLOCK") {
            cfg.pages_per_block = std::stoi(value);
        } else if (key == "BLOCKS") {
            cfg.blocks = std::stoi(value);
        } else if (key == "MAX_PARTIAL_PROGRAMS") {
            cfg.max_partial_programs = std::stoi(value);
        } else if (key == "MAX_BBM_ENTRIES") {
            cfg.max_bbm_entries = std::stoi(value);
        } else if (key == "F_CLOCK_MHZ") {
            cfg.f_clock_mhz = std::stod(value);
        } else if (key == "T_VSL_US") {
            cfg.t_vsl_us = std::stod(value);
        } else if (key == "T_PUW_US") {
            cfg.t_puw_us = std::stod(value);
        } else if (key == "T_POWER_INIT_US") {
            cfg.t_power_init_us = std::stod(value);
        } else if (key == "T_READ_ECC_ON_US") {
            cfg.t_read_ecc_on_us = std::stod(value);
        } else if (key == "T_READ_ECC_OFF_US") {
            cfg.t_read_ecc_off_us = std::stod(value);
        } else if (key == "T_PROG_US") {
            cfg.t_prog_us = std::stod(value);
        } else if (key == "T_PROG_MAX_US") {
            cfg.t_prog_max_us = std::stod(value);
        } else if (key == "T_ERASE_US") {
            cfg.t_erase_us = std::stod(value);
        } else if (key == "T_ERASE_MAX_US") {
            cfg.t_erase_max_us = std::stod(value);
        } else if (key == "T_RESET_READ_US") {
            cfg.t_reset_read_us = std::stod(value);
        } else if (key == "T_RESET_PROG_US") {
            cfg.t_reset_prog_us = std::stod(value);
        } else if (key == "T_RESET_ERASE_US") {
            cfg.t_reset_erase_us = std::stod(value);
        } else if (key == "T_CONT_READ_BUSY_US") {
            cfg.t_cont_read_busy_us = std::stod(value);
        } else if (key == "ECC_ENABLE") {
            cfg.ecc_enable = to_bool(value);
        } else if (key == "BUFFER_READ_MODE") {
            cfg.buffer_read_mode = to_bool(value);
        } else if (key == "USE_MAX_TIME") {
            cfg.use_max_time = to_bool(value);
        } else if (key == "RESET_STORAGE_ON_START") {
            cfg.reset_storage_on_start = to_bool(value);
        } else if (key == "WP_PIN_LOW") {
            cfg.wp_pin_low = to_bool(value);
        } else if (key == "SR1_DEFAULT") {
            cfg.sr1_default = static_cast<std::uint8_t>(std::stoul(value, nullptr, 0));
        }
    }

    set_derived_fields(cfg);
    print_config(cfg, filename);
    return cfg;
}

void print_config(const FlashConfig& cfg, const std::string& filename)
{
    // 打印生效配置，尤其是默认保护和 ECC/BUF 状态，便于调试测试流程。
    std::cout << "\n========== Flash 芯片配置信息 ==========\n";
    std::cout << "[信息] 成功加载配置文件: " << filename << "\n";
    std::cout << "========== Flash Config ==========\n";
    std::cout << std::left << std::setw(24) << "chip_name:" << cfg.chip_name << "\n";
    std::cout << std::left << std::setw(24) << "jedec_id:" << "EF AA 21\n";
    std::cout << std::left << std::setw(24) << "main_size:" << cfg.main_size << "\n";
    std::cout << std::left << std::setw(24) << "spare_size:" << cfg.spare_size << "\n";
    std::cout << std::left << std::setw(24) << "page_size:" << cfg.page_size << "\n";
    std::cout << std::left << std::setw(24) << "pages_per_block:" << cfg.pages_per_block << "\n";
    std::cout << std::left << std::setw(24) << "total_blocks:" << cfg.blocks << "\n";
    std::cout << std::left << std::setw(24) << "total_pages:" << cfg.total_pages << "\n";
    std::cout << std::left << std::setw(24) << "t_read_ecc_on:" << cfg.t_read_ecc_on_us << " us\n";
    std::cout << std::left << std::setw(24) << "t_read_ecc_off:" << cfg.t_read_ecc_off_us << " us\n";
    std::cout << std::left << std::setw(24) << "t_prog:" << cfg.t_prog_us << " us\n";
    std::cout << std::left << std::setw(24) << "t_erase_block:" << cfg.t_erase_us << " us\n";
    std::cout << std::left << std::setw(24) << "sr1_default:" << "0x"
              << std::hex << std::uppercase << static_cast<int>(cfg.sr1_default)
              << std::dec << " (array protected after power-up)\n";
    std::cout << std::left << std::setw(24) << "sr2_default:" << "0x"
              << std::hex << std::uppercase << static_cast<int>(cfg.sr2_default)
              << std::dec << " (ECC/BUF default)\n";
    std::cout << std::right;
    std::cout << "==================================\n" << std::endl;
}
