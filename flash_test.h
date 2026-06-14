#ifndef FLASH_TEST_H
#define FLASH_TEST_H

#include "ftl.h"

// 内置端到端自检。
// 覆盖 JEDEC ID、默认保护、解保护、Block Erase、Page Read/Program、
// partial program、顺序编程失败、Quad I/O、BBM LUT 和 reset 默认状态。
bool run_flash_test(FTL& ftl, const FlashConfig& cfg);

#endif
