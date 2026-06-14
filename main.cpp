#include "config_parser.h"
#include "flash_core.h"
#include "flash_hardware.h"
#include "flash_test.h"
#include "ftl.h"

#include <exception>
#include <iostream>

int main(int argc, char** argv)
{
    // 允许从命令行传入配置文件；默认使用 w25n_new.conf。
    const std::string config_path = argc > 1 ? argv[1] : "w25n_new.conf";

    try {
        // 构造顺序：配置 -> 芯片元数据 -> FlashCore 行为模型 -> FTL 封装 -> 自检。
        FlashConfig cfg = load_config(config_path);
        FlashChip chip(cfg);
        FlashCore core(chip, cfg);
        FTL ftl(core, cfg);

        const bool pass = run_flash_test(ftl, cfg);
        std::cout << "Done. Time: " << static_cast<long long>(ftl.time_us() + 0.5) << " us\n";
        std::cout << "Test Result: " << (pass ? "PASS" : "FAIL") << "\n";
        return pass ? 0 : 1;
    } catch (const std::exception& ex) {
        std::cerr << "[致命错误] " << ex.what() << "\n";
        return 2;
    }
}
