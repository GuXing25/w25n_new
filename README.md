# W25N01GVZEIG SPI NAND Flash Simulator

`w25n_new` 是基于原 `w25n` 初级工程框架扩展出的 W25N01GVZEIG 软件仿真模型。原 `../w25n` 工程未改动。

## 关注范围

本模型主要覆盖数据手册中和软件仿真相关的行为：

- 存储阵列：1024 blocks，每块 64 pages，每页 2048B main + 64B spare，共 65536 pages。
- SPI NAND 两阶段读：`Page Data Read(13h)` 先把阵列页加载到 2112B Data Buffer，再通过 `03h/0Bh/6Bh/EBh` 等读命令从 Buffer 输出。
- 两阶段写：`Write Enable(06h)`、`Program Data Load(02h/84h/32h/34h)`、`Program Execute(10h)`。
- NAND 写入行为：实际写入为 `old_data & buffer_data`，不能把 0 编程回 1。
- Block Erase：`Block Erase(D8h)` 按 128KiB 主区块粒度擦除，擦后页恢复 0xFF。
- 状态寄存器：SR1/SR2/SR3，包含默认保护、ECC-E、BUF、WEL、BUSY、P-FAIL、E-FAIL、LUT-F。
- 约束：上电写禁止 tPUW、默认全阵列保护、写/擦前需要 WEL、页内 partial program 最多 4 次、块内页必须低地址到高地址顺序编程。
- BBM 简化模型：支持 `A1h` 建立 LBA->PBA 映射，支持 `A5h` 读取 LUT。

暂未建模电压、电流、温度、封装尺寸、AC/DC 细节波形，也没有实现真实 ECC 纠错算法；ECC 位目前用于选择读延时和状态位框架。

## 文件结构

- `config_parser.*`：读取并展示 W25N 配置。
- `flash_hardware.*`：页、块、芯片状态元数据。
- `flash_event.*`：SPI NAND 指令事件定义。
- `flash_core.*`：核心状态机、Data Buffer、状态寄存器、时序和 storage 文件。
- `ftl.*`：对核心事件的调用封装。
- `flash_test.*`：自检流程。
- `main.cpp`：加载配置并运行仿真。
- `w25n_new.conf`：W25N01GVZEIG 默认参数。

## 构建运行

```bash
cd /home/wsl/project/w25n_new
make
./w25n_new_sim
```

清理编译产物和仿真阵列文件：

```bash
make clean
```

默认运行会生成 `w25n_new_storage.bin`，大小约 132MiB，用于模拟完整 1G-bit NAND 阵列。配置中的 `RESET_STORAGE_ON_START 1` 会让每次测试从全 0xFF 的空阵列开始。
未验证！！