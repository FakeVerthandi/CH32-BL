# CH32-BL

**CH32-BL v1.3** 是面向 MCU 的轻量级、可移植 OTA Bootloader 框架，支持掉电续装、试跑确认和自动回滚。

## 设计理念

**开发期充当 LINK，量产期承担 OTA。**

CH32-BL 源于 CH592-LINK 硬件烧录器的开发实践。我们把烧录器的分块写入、按需擦除和逐字节回读机制搬到目标 MCU 上，让设备自己完成固件烧录与校验。

在 USB 参考实现中，首次部署 Bootloader 后，开发者只需一根 USB 线就能下载 APP、回读 Flash、执行链路自检。进入量产和现场维护阶段，同一个 Bootloader 继续负责镜像校验、安装、试跑和回滚。

## 系统架构

新固件先写入 `STAGING`。重启后，Bootloader 按需将旧版 `APP` 备份到 `BACKUP`，再安装新镜像。两份 `META` 交替记录安装状态和剩余试跑次数。若安装中途断电，下次启动时会从暂存镜像续装。若新固件在规定次数内未能确认，Bootloader 会从有效备份恢复旧版。

[![CH32-BL 公共核心架构。接收端写入 STAGING，启动核心通过平台端口管理 APP 的安装、备份和回滚，双 META 保存启动状态。](docs/assets/ch32-bl-architecture.png)](docs/assets/ch32-bl-architecture.png)

[实测参数](#实测参数) · [快速上手](#快速上手) · [框架组成](#框架组成) · [平台约束与移植设计](docs/平台约束与移植设计.md) · [GD32F303 双通道与实机验证](docs/GD32F303双通道与实机验证.md) · [CH32H417 双核 OTA 与外置 Flash](docs/CH32H417双核OTA与外置Flash.md)

## 实测参数

八套参考工程覆盖 RISC-V（含单核、双核异构与 T-Head E907）与 ARM Cortex-M4/M33，支持片内 Flash、片内 SIP / 外置 QSPI NOR，均已实机验证写入、逐字节读回与片内安装（单核平台完整验证试跑确认与失败回滚）。下按**平台与分区配置**、**实机传输与升级性能**分为两表列出：

### 平台与分区配置

| 平台 | 架构 / BL 时钟 | BL 占用 / 预留 | 单槽容量（APP/STG/BAK） | META / STAGING 擦除 | 标识（镜像/META） | 传输与救援引脚 |
|---|---|---:|---:|---|---|---|
| **CH32V307VCT6** | RISC-V · 144 MHz | 15,464 B / 32 KiB | 48 KiB | 2×4 KiB / 4 KiB | `37AP` / `37AM` | USB HS `FFFE:0308` · PA0 |
| **CH32V467WEU6** | RISC-V · 200 MHz | 16,040 B / 32 KiB | 128 KiB | 2×4 KiB / 4 KiB | `47AP` / `47AM` | USB HS `FFFE:0468` · PA0 |
| **CH585M** | RISC-V · 62.4 MHz | 15,736 B / 32 KiB | 128 KiB | 2×4 KiB / 4 KiB | `58AP` / `58AM` | USB HS `FFFE:0586` · PB22 |
| **CH32H417（双核）** | V3F+V5F · 100 MHz | 27,672 B / 32 KiB（XIP） | V3F 128K + V5F 256K（外置 STG/BAK） | 2×8 KiB / 4 KiB（SPI1 NOR） | `H417` / `OTAM`（76 B） | USB FS `FFFE:0417` · PD2 |
| **STM32F407VGT6** | Cortex-M4F · 168 MHz | 24,376 B / 32 KiB | 64 KiB | 2×16 KiB / 64 KiB | `F4AP` / `F4AM` | USB FS `FFFE:0408` · 软件 |
| **GD32F303VET6** | Cortex-M4F · 120 MHz | 18,420 B / 32 KiB | 128 KiB | 2×2 KiB / 4 KiB（2×2 KiB） | `G3AP` / `G3AM` | USB FS `FFFE:0303` + UART · 软件 |
| **SF32LB52** | Cortex-M33 · 144 MHz | 20,152 B / 64 KiB | 256 KiB | 2×4 KiB / 4 KiB（SIP NOR） | `S5AP` / `S5AM` | UART 1 Mbps（CH340）· 软件 |
| **BL618（Ai-M61-32S）** | E907 RISC-V · 320 MHz | 18,236 B（含头 22,336 B）/ 64 KiB | 256 KiB | 2×4 KiB / 4 KiB（QSPI NOR） | `B6AP` / `B6AM` | UART 1 Mbps（CH340）· 软件 |

### 实机传输与升级性能

| 平台 | 主链路 / 载荷 | 测试镜像（B） | ECHO 32 KiB | 全量写入（KiB/s） | 严格读回（KiB/s） | 全量升级 / 同版·跨版差分 |
|---|---|---:|---:|---:|---:|---|
| **CH32V307VCT6** | USB HS / 512 B | 37,116 | 6.5 ms（4,940.7 KiB/s） | 163.7 | 13,415.5 | 全量 1.22 s · SMART 0.85 / 0.92 s |
| **CH32V467WEU6** | USB HS / 512 B | 60,672 | 5.89 ms（5,437.4 KiB/s） | 266.5 | 15,462.4–16,281.6 | 全量 1.28 s · SMART 0.79 / 1.16 s |
| **CH585M** | USB HS / 512 B | 13,956 | 11.02 ms（2,903.4 KiB/s） | 146.0 | 1,644.1 | 全量 0.843 s · SMART 0.727 / 0.801 s |
| **CH32H417（双核）** | USB FS / 64 B | 69,032 + 81,480 | 210 ms（154.4 KiB/s） | 19.0–19.1（外置+回读） | 逐字节 PASS | V3F 3.54 s / V5F 4.18 s（含回读） |
| **STM32F407VGT6** | USB FS / 64 B | 65,536 | 51.0 ms（627.6 KiB/s） | 210.3 | 725.4 | PIPE 至 REBOOT 1.393 s（无 SMART） |
| **GD32F303VET6** | USB FS + UART | 65,536 | 58.72 ms（544.9 KiB/s） | 115.7 | 465.9–527.7 | `CRC_MAP` 同/跨版 0.177 / 0.270 s |
| **SF32LB52** | UART 1 Mbps | 65,536 | 456.3 ms（70.1 KiB/s） | 55.9（CherryFlash） | 75.7 | `CRC_MAP` 同/跨版 0.066 / 0.247 s |
| **BL618（Ai-M61-32S）** | UART 1 Mbps | 65,536 | 458.7 ms（69.8 KiB/s） | 75.0（ROM SF_CTRL） | 75.7 | `CRC_MAP` 同/跨版 0.064 / 0.215 s |

八个平台均使用 64 B 镜像头（位于 `APP_BASE + 0x200`）与两份 Ping-Pong META 记录（单核平台 64 B，CH32H417 双核版 76 B），最多试跑 3 次。全量写速仅统计写入阶段（CH32H417 含外存逐字节回读）；GD32F303、SF32LB52 与 BL618 的差分耗时统计至 `REBOOT` 应答，其测试 APP 自确认后返回 BL。各平台测试镜像大小不同，升级总耗时不宜直接横向排名。CH32V467 从已连接 BL 到 APP 上线为 1.01 s，包含切入 BL 为 1.28 s。

### STM32F407VGT6（立创·梁山派·天空星）

[STM32F407 参考实现](reference/STM32F407/) 使用 1 MiB Flash、192 KiB SRAM 和 PA11/PA12 上的 OTG_FS（12 Mb/s）。Keil ARMClang 6.22 构建的 BL 占用 24,376 B（Code + RO + RW）。

[Flash 布局](reference/STM32F407/ota_meta.h) 将两份 META 分别放在 16 KiB 的扇区 2、3，STAGING 独占 64 KiB 的扇区 4。APP（`0x08020000`）和 BACKUP（`0x08040000`）各使用一个 128 KiB 扇区的前 64 KiB。擦除会覆盖整个扇区，后半区也需保留。

下表使用 64 KiB 镜像，全量擦写并逐字节读回。每种模式测一次，重试次数均为 0。

| 写入方式 | 擦除 | 写入 | 写速 | 读回 | COMMIT | 至 REBOOT 应答 |
|---|---:|---:|---:|---:|---:|---:|
| 4 KiB 流水线（PIPE） | 0.731 s | 0.304 s | 210.3 KiB/s | 0.0882 s | 0.266 s | 1.393 s |
| 4 KiB 同步块 | 0.683 s | 0.337 s | 190.2 KiB/s | 0.0861 s | 0.280 s | 1.401 s |
| 256 B 兼容页写 | 0.728 s | 0.437 s | 146.3 KiB/s | 0.0851 s | 0.266 s | 1.531 s |

PIPE 的 **1.393 s** 截止到 BL 回复 `REBOOT`，不含重启后的安装和试跑。确认与回滚另用两份测试 APP 验证，通过 BL 的 `INFO` 核对状态和镜像 CRC。从 `REBOOT` 应答起算，正常 APP 确认并返回 BL 用时 4.327 s，异常 APP 经 3 次看门狗复位后回滚至已确认版本用时 28.350 s。

### GD32F303VET6（Cortex-M4F，2 KiB 均匀页，USB + UART 双通道）

[GD32F303 参考实现](reference/GD32F303/) 使用 512 KiB Bank 0 Flash（均匀 2 KiB 物理页）、64 KiB SRAM，同时集成 PA11/PA12 片内 USBD（12 Mb/s）与 PA9/PA10 `USART0`（115200 8N1），[主入口 `bl_main.c`](reference/GD32F303/bl_main.c) 共 98 行。时钟采用 `IRC8M/2 × 30 = 120 MHz` 系统主频与 `IRC48M + CTC`（USB SOF 自动校准）提供 48 MHz USB 时钟，不依赖板载外部晶振频率。Keil ARMClang 6.22 构建的双通道 BL 占用 **18,420 B**（18.0 KiB，静态 RAM 约 32.4 KiB）。

[Flash 布局](reference/GD32F303/ota_meta.h) 为 BL 预留 32 KiB（`0x08000000`），APP（`0x08008000`）、STAGING（`0x08028000`）和 BACKUP（`0x08048000`）各 128 KiB，两份 META 分别位于 `0x0807E000` 和 `0x0807F000` 的独立 2 KiB 页。在 `0x08000200` 提供固定地址、纯栈式（零 `.bss` 依赖）的 BL API 表供 APP 确认试跑与切回 BL。

下表使用 64 KiB 封签镜像，开启严格逐字节读回，全程 0 错包 / 0 重传：

| 链路与场景（64 KiB） | 跳过块 | 实际线上载荷 | 至 REBOOT 应答 / 耗时 | 说明 |
|---|---:|---:|---:|---|
| USB PIPE 空片冷擦写 | 0 / 16 | 65,536 B | **1.120 s** | 写速 115.7 KiB/s，确认 1.581 s |
| USB `CRC_MAP` 跨版空口差分（`v1 → v2`） | 15 / 16 | 4,096 B | **0.270 s** | 省 93.75% 流量，确认 1.744 s |
| USB `CRC_MAP` 同版空口跳过（`v3 → v3`） | 16 / 16 | 0 B | **0.177 s** | 含 64 KiB 读回，确认 2.196 s |
| USB 50% 中断断点续传（`v3`） | 8 / 16 | 32,768 B | **0.904 s** | 写 8 块 `ABORT` 后补传后 8 块 |
| UART 115200 全量冷擦写 + 64 KiB 读回 | 0 / 16 | 65,536 B | 13.567 s | 写速 10.22 KiB/s，确认 2.524 s |
| UART 115200 跨版空口差分（`v1 → v2`） | 15 / 16 | 4,096 B | **0.539 s** | 较冷写提速 **13.4×**，确认 2.512 s |
| UART 115200 同版空口跳过（`v2 → v2`） | 16 / 16 | 0 B | **0.089 s** | 0 B 载荷，确认 2.502 s |
| **USB → UART 跨通道接力续传（`v5`）** | 8 / 16 | USB 32 KiB + UART 32 KiB | USB 0.722 s + UART 10.014 s | USB 写前 8 块中断，UART 补后 8 块提交并双通道确认 |

实机同样支持 4 KiB 同步块、256 B 兼容页写、设备端 SMART 跳过、异常 APP 经 3 次 FWDGT（约 6.55 s/次）自动回滚（REBOOT 后 **21.965 s**）以及 USB / UART 手动 `ROLLBACK` 恢复（0.691 s / 2.516 s）。完整架构说明与性能数据见 [GD32F303 双通道与实机验证](docs/GD32F303双通道与实机验证.md)。

### SF32LB52（Cortex-M33，MPI1 SIP QSPI NOR + CherryFlash，1 Mbps 串口 OTA）

[SF32LB52 参考实现](reference/SF32LB52/) 直接复用公共 `bl_core.c`、`bl_crc32.c`、`bl_stage.c` 与 `uart_ota_server.c`，[主入口 `bl_main.c`](reference/SF32LB52/bl_main.c) 仅 32 行，面向**无原生 USB 引出、仅板载 CH340** 的开发板通过 `USART1`（`PA19=TXD / PA18=RXD`）以 **1,000,000 bps**（`48 MHz / 48` 精确整数分频）完成全链路 OTA。Flash 底层通过原生寄存器级 [MPI1 主机端口 `chry_spi_port_sf32lb52.c`](reference/SF32LB52/chry_spi_port_sf32lb52.c) 对接 **CherryFlash**（SFDP 动态探测 + 64 B FIFO 流式 256 B 页编程 + SFDP 自动配置 AHB XIP 读引擎），无需原厂静态 Flash 表与 DMA 驱动。Keil ARMClang 6.22 构建的 BL 占用 **20,152 B**（19.7 KiB，全量搬运至 SRAM 执行，静态 RAM 约 35.5 KiB）。

[Flash 布局](reference/SF32LB52/ota_meta.h) 完整保留并写保护出厂 `ftab` 与二级引导（`0x10000000–0x1001FFFF`），将 CH32-BL 放在 `0x10020000`（64 KiB），APP（`0x10030000`）、STAGING（`0x10070000`）和 BACKUP（`0x100B0000`）各 256 KiB，两份 META 分别位于 `0x100F0000` 和 `0x100F1000`（各 4 KiB 扇区）。[分散加载脚本 `sf32_bl.sct`](reference/SF32LB52/sf32_bl.sct) 将全部 BL 代码、数据及 `VTOR` 搬运至 `0x20000000` SRAM 执行，彻底消除擦写片内 SIP QSPI NOR 时的 XIP 冲突。

下表使用 64 KiB 封签镜像在 `1,000,000 bps` 实机测得，全程 0 错包 / 0 重传：

| 场景（64 KiB，UART 1 Mbps + CherryFlash） | 跳过块 | 实际线上载荷 | 耗时 / 速率 | 说明 |
|---|---:|---:|---:|---|
| `ECHO` 32 KiB 链路自检 | — | 32,768 B | **456.3 ms**（**70.1 KiB/s**） | 8 KiB SRAM 无锁 SPSC 中断环形队列 |
| 全量冷擦写 + 64 KiB 严格读回（`v1`） | 0 / 16 | 65,536 B | **2.052 s**（写 **55.9 KiB/s**，读回 **75.7 KiB/s**） | 64 KiB 整块擦 20.2 ms，0 差异；安装+自确认 2.137 s |
| 跨版 `CRC_MAP` 空口差分（`v1 → v2`） | 14 / 16 | 8,192 B | **0.247 s**（等效 **259.3 KiB/s**） | 仅补传 2 块，自确认并备份 `v1` |
| 同版 `CRC_MAP` 空口跳过（`v2 → v2`） | 16 / 16 | 0 B | **0.066 s**（等效 **972.2 KiB/s**） | 0 字节载荷直接提交 |
| 传输中 `ABORT` + `CRC_MAP` 断点续传（`v3`） | 14 / 16 | 8,192 B | **0.213 s**（等效 **300.5 KiB/s**） | 第 2 块中断后仅补传剩余有效块并确认 |
| 坏固件 3 次 `IWDT` 自动回滚（`bad → v3`） | — | — | **21.20 s**（REBOOT 后） | 3 次独立看门狗超时后自动恢复 `v3` 并自确认 |
| 手动 `CMD_ROLLBACK` | — | — | 自动重启还原 | 从 `BACKUP` 恢复旧版并自确认 |

### BL618（Ai-M61-32S / N8IR4，T-Head E907 320 MHz，1 Mbps 串口 OTA）

[BL618 参考实现](reference/BL618/) 直接复用公共 `bl_core.c`、`bl_crc32.c`、`bl_stage.c` 与 `uart_ota_server.c`，[主入口 `bl_main.c`](reference/BL618/bl_main.c) 仅 29 行，以单级引导方式直挂 Bouffalo BootROM（无需 `boot2` 二级引导）。启动代码 [bl618_startup.S](reference/BL618/bl618_startup.S) 在完成 T-Head 扩展与 PMP 初始化后将全部 BL 代码与数据搬运至 OCRAM（`0x62FC0400`）执行，避免擦写片上 QSPI NOR 时的 XIP 冲突，通过板载 CH340（`UART0 GPIO21/22`，`40 MHz / 40 = 1,000,000 bps` 精确零误差分频）完成全链路 OTA。跨复位交接槽使用 Hibernate 保持 SRAM `HBN_RAM`（`0x20010F00`，魔数 `B6KP` + CRC32），避开 BootROM 占用的 `HBN_RSV0..3`；跳转 APP 前通过 `bflb_sf_ctrl_set_flash_image_offset(0, 0, ...)` 将 XIP 偏移归零，使 `0xA0010000` 与物理 Flash `0x010000` 精确对齐。RISC-V GCC（`rv32imac / ilp32`）构建的纯 BL 占用 **18,236 B**（含 4 KiB BootROM header 共 **22,336 B**）。

[Flash 布局](reference/BL618/ota_meta.h) 占用前 840 KiB（兼容 4 MiB / 8 MiB 模组，实测 Ai-M61-32S N8IR4 为 8 MiB GD25Q64 + 4 MiB PSRAM）：CH32-BL 位于 `0xA0000000`（64 KiB，写保护 `< 0xA0010000`），APP（`0xA0010000`）、STAGING（`0xA0050000`）和 BACKUP（`0xA0090000`）各 256 KiB，两份 META 分别位于 `0xA00D0000` 和 `0xA00D1000`（各 4 KiB 扇区）。下表使用 64 KiB `B6AP` 封签镜像在 `1,000,000 bps` 实机测得，全程 0 错包 / 0 重传：

| 场景（64 KiB，UART 1 Mbps） | 跳过块 | 实际线上载荷 | 耗时 / 速率 | 说明 |
|---|---:|---:|---:|---|
| `ECHO` 32 KiB 链路自检 | — | 32,768 B | **458.7 ms**（**69.8 KiB/s**） | 8 KiB OCRAM 无锁 SPSC 中断环形队列 |
| 全量冷擦写 + 64 KiB 严格读回（`v1`） | 0 / 16 | 65,536 B | **1.771 s**（写 **75.0 KiB/s**，读回 **75.7 KiB/s**） | 逐字节回读 0 差异，试跑自确认上线 |
| 跨版 `CRC_MAP` 空口差分（`v1 → v2`） | 14 / 16 | 8,192 B | **0.215 s**（等效 **298.4 KiB/s**） | 仅补传 2 块，自确认并备份 `v1` |
| 同版 `CRC_MAP` 空口跳过（`v2 → v2`） | 16 / 16 | 0 B | **0.064 s**（等效 **998.4 KiB/s**） | 0 字节载荷直接提交 |
| 传输中 `ABORT` + `CRC_MAP` 断点续传（`v3`） | 14 / 16 | 8,192 B | **0.174 s**（等效 **367.2 KiB/s**） | 中断后仅补传剩余有效块并自确认 |
| 手动 `CMD_ROLLBACK`（`v3 → v2`） | — | — | 自动重启还原 | 从 `BACKUP` 恢复 `v2` 并确认 `CONFIRMED` |
| 坏固件 3 次 WDT 自动回滚（`bad → v2`） | 12 / 16 | 16,384 B | **21.38 s**（REBOOT 后） | 3 次 6.0 s 硬件看门狗复位后自动还原 `v2` |

### CH32H417（双核 V3F+V5F，片上 XIP + 外置 8 MiB CherryFlash，USBFS WinUSB）

[CH32H417 参考实现](reference/CH32H417/) 面向双核 RISC-V 架构，片上 Code Flash 仅存放运行态（32 KiB XIP BL + 128 KiB V3F APP + 256 KiB V5F APP + 2 × 8 KiB `META0/1`，兼容 480 KiB/960 KiB 模式），将双核 `STAGING` 与 `BACKUP` 下沉至 SPI1 外部 NOR Flash（基于 CherryFlash SFDP 自动识别，实测 `GD25Q64ESIG` 8 MiB）。冷复位后仅 V3F 单核运行 BL（绝不唤醒 V5F），通过 `0x0B CMD_COMMIT_PAIR` 支持双核原子提交，应用运行期经保留 SRAM `0x2017EE00`（`ATOH` 交接槽）向单核 BL 发起试跑确认，规避 V5F 运行期擦写片上 Flash 的总线风险。

Bootloader 固件大小为 **27,672 B**（32 KiB 预留槽），在 WinUSB（`FFFE:0417`，EP `0x01/0x82`）下实测 `ECHO` 32 KiB **0.21 s（154.4 KiB/s）**、外置 `GD25Q64E`（8 MiB）SFDP 自动识别、V3F（69,032 B，**3.54 s / 19.1 KiB/s**）与 V5F（81,480 B，**4.18 s / 19.0 KiB/s**）写入逐字节回读及 `CMD_COMMIT_PAIR` 双槽原子安装。完整分区规划、6 状态机与芯片移植注意事项见 [CH32H417 双核 OTA 与外置 Flash](docs/CH32H417双核OTA与外置Flash.md)。

## 快速上手

八套参考工程共享同一套三槽 + 双 META 状态语义与协议命令，按场景可直接对照起步：
- **通用单核起步**：优先参考 [GD32F303](reference/GD32F303/)（均匀页 + 公共 `bl_core` / `bl_stage` + USB/UART 双通道 + 固定地址纯栈式 API）；若目标芯片为非均匀大扇区，参考 [STM32F407](reference/STM32F407/)。
- **QSPI NOR XIP + 纯串口**：[SF32LB52](reference/SF32LB52/)（Cortex-M33 + CherryFlash）与 [BL618](reference/BL618/)（RISC-V + Mask ROM Flash 驱动）沿用与 GD32F303 相同的公共核心极简入口，示范全量 RAM/OCRAM 重定位执行与 1 Mbps 串口 OTA。
- **高速 USB HS / 双核外置 Flash**：[CH32V307](reference/CH32V307/)、[CH32V467](reference/CH32V467/)、[CH585](reference/CH585/) 示范片内 4 KiB + USB HS 吞吐；[CH32H417](reference/CH32H417/) 在此基础上扩展双核 6 状态机、外置 CherryFlash 与 SRAM 交接确认。

接入新芯片只需定义一份 Flash 布局和一组硬件回调，无需复制协议状态机：

1. **规划分区。** 参考 [`bl_config.h`](template/bl_config.h) 填写 `bl_layout_t`，指定三槽和两份 META 的地址、容量、擦除粒度、镜像标识与试跑次数。按物理扇区核对每次擦除的实际范围。
2. **实现端口。** 从 [`bl_port.c`](template/bl_port.c) 开始，实现 `bl_port_ops_t` 的 9 个回调，覆盖 Flash 读写与擦除、启动请求、救援引脚、崩溃计数、试跑看门狗和 APP 跳转。
3. **接入公共核心与会话层。** 将 `source/bl_core.c`、`source/bl_crc32.c`、`source/bl_stage.c` 加入工程，在硬件初始化后调用 `bl_core_boot(&layout, &ops)`；返回 `false` 时调用 `bl_stage_init()` 进入固件接收。
4. **挂载一种或多种传输。**
   - 直接挂载公共 [`usb_ota_server.c`](transports/usb-ota/usb_ota_server.c)（USB OTA1 v1.2 + `CRC_MAP`）和/或 [`uart_ota_server.c`](transports/uart-ota/uart_ota_server.c)（`0x55 0xAA` 串口帧协议），主循环轮询即可（双通道示例见 98 行 [GD32F303 `bl_main.c`](reference/GD32F303/bl_main.c)，纯 1 Mbps 串口示例见 32 行 [SF32LB52 `bl_main.c`](reference/SF32LB52/bl_main.c) 与 29 行 [BL618 `bl_main.c`](reference/BL618/bl_main.c)）；
   - 对于 4G-DTU / BLE / 以太网等重型链路，可在 APP 后台调用 `bl_stage_write()` 写入 `STAGING`，收完调用 `bl_stage_commit()` 并软复位，由 `bl_core_boot()` 接管安装与回滚。
5. **在 APP 中确认试跑。** 关键自检通过后，调用 [`Ota_ConfirmBootIfTrial()`](reference/GD32F303/gd32_ota_meta.c)（或通过 GD32F303 的 `0x08000200` 固定地址纯栈式 BL API 表）确认新镜像。

## 框架组成

| 模块 | 源码 | 职责 |
|---|---|---|
| 启动决策 | [`bl_core.c`](source/bl_core.c) | `bl_core_boot()` 根据 META 和三个槽的校验结果选择安装、试跑、回滚或正常启动 |
| 接收会话层 | [`bl_stage.c`](source/bl_stage.c) | 链路无关的 `STAGING` 写入会话：写前/写后 CRC 守卫、4 KiB SMART 跳过、`CRC_MAP` 块指纹与提交/回滚（全路径走 `flash_read`，兼容外置 Flash） |
| 镜像与启动记录 | [`bl_image.h`](source/bl_image.h) | 定义镜像头、META 记录的字段布局和五种启动状态 |
| 核心接口 | [`bl_core.h`](source/bl_core.h) | `bl_image_valid()` 校验镜像，`bl_meta_load()` / `bl_meta_save()` 读写启动记录，`bl_copy_slot()` 在槽间复制镜像 |
| CRC32 | [`bl_crc32.c`](source/bl_crc32.c) | 提供整段和分块校验，供镜像、接收会话和 META 共用 |
| 平台适配 | [`bl_port.h`](source/bl_port.h) | `bl_layout_t` 描述分区与擦写参数，`bl_port_ops_t` 定义硬件操作 |
| USB 传输服务 | [`transports/usb-ota/`](transports/usb-ota/) | OTA1 v1.2 协议头、可复用 [`usb_ota_server.c`](transports/usb-ota/usb_ota_server.c) 及 CH585 / CH32H417 / GD32F30x 的 CherryUSB 控制器适配 |
| UART 传输服务 | [`transports/uart-ota/`](transports/uart-ota/) | 变长带 CRC32 校验的串口/RS485 帧协议与可复用 [`uart_ota_server.c`](transports/uart-ota/uart_ota_server.c)，与 USB 共享同一 `bl_stage_t` |

### 启动状态机

上电后，`bl_core_boot()` 加载 META，校验 APP、STAGING 和 BACKUP，再读取启动请求并检查救援引脚。下表按状态列出了 [公共核心](source/bl_core.c) 中的处理逻辑。

| 状态 | 处理逻辑 |
|---|---|
| `CONFIRMED` | `boot_confirmed()` 检查连续崩溃计数。有效 APP 在计数未达上限且没有强制停留请求时启动 |
| `PENDING_INSTALL` | `install_staging()` 核对待安装镜像的长度与 CRC，按需调用 `backup_app()` 备份旧 APP，再保存 `INSTALLING` |
| `INSTALLING` | 从 STAGING 重新复制并校验 APP。续装时跳过备份步骤，保留安装前的 BACKUP |
| `TRIAL` | 跳转前递减并保存剩余次数，启动独立看门狗。APP 确认后进入 `CONFIRMED`，次数耗尽后进入 `ROLLING_BACK` |
| `ROLLING_BACK` | `restore_backup()` 从有效 BACKUP 恢复 APP 并校验，成功后回到 `CONFIRMED`。备份无效或恢复失败时留在 BL |

安装和回滚都通过 `copy_and_validate()` 完成复制与镜像校验，随后调用 `save_app_state()` 保存 APP 信息和新的启动状态。首次启动时若 META 为空且 APP 有效，核心会尝试建立第一份备份并初始化 META。

### 三槽与双 META

APP、STAGING 和 BACKUP 各容纳一份完整镜像。两份 META 分别占用独立的擦除区，记录启动状态、剩余试跑次数和三份镜像的大小及 CRC32。每次更新时轮换写入目标页并回读比对。启动时校验两份记录，按序号选择较新的有效记录。

## USB OTA1 v1.2（可选传输参考）

设备端使用 CherryUSB，Windows 主机使用 WinUSB。

### 4 KiB 双缓冲流水线

USB 下载先写入独立的 STAGING。`PIPE_BEGIN` 启用双缓冲，允许设备在处理当前块时提前接收下一块。三款 WCH 与 GD32F303 支持按 4 KiB 比较 STAGING 内容，同版升级时 CH32V307、CH32V467、CH585、GD32F303 分别跳过 10/10、15/15、4/4、16/16 个数据块。STM32F407 的 STAGING 位于单个 64 KiB 扇区，下载阶段关闭 4 KiB SMART。安装时公共核心仍可在整段有效数据相同的情况下跳过复制。

### 命令与设备识别

单核 USB BL 均使用 Bulk `0x02 OUT` / `0x83 IN`（CH32H417 双核版使用 `0x01 OUT` / `0x82 IN`），普通请求长 512 B，基础响应长 64 B。主机通过 `INFO` 查询设备支持的写入模式。

三款 WCH 的测试 APP 使用 512 B → 1024 B 的 JSON 通道。`USB_STATS` 返回版本、CRC 和时钟频率，`USB_BOOT` 回复 `{"ok":1,"boot":1}` 后复位进入 BL。STM32F407 和 GD32F303 的 USB 通信由 BL 提供，正常确认示例中的 APP 调用 `Ota_RebootToBootloader()` 返回 BL（GD32F303 通过 `0x08000200` 固定地址 API 表调用）。

| cmd | 值 | 作用 |
|---|---:|---|
| INFO | 0x01 | 状态、APP/BACKUP CRC、slot size、cap |
| BEGIN | 0x02 | `arg0=size, arg1=crc`；`data[0]&1`=smart |
| WRITE | 0x03 | 256B 页写兼容 |
| COMMIT / REBOOT | 0x04 / 0x05 | 校验 STAGING→PENDING_INSTALL；重启并安装 |
| ROLLBACK / ABORT | 0x06 / 0x07 | 回滚；中止 |
| BLK_BEGIN | 0x08 | 先命令，再裸 4KiB 块，再 64B 回执 |
| READ | 0x09 | `arg0=(slot<<24)+offset, arg1=len≤4096`，响应 64B+数据 |
| ECHO | 0x0A | 裸数据 CRC 回环，不写 Flash |
| PIPE_BEGIN | 0x0B | `arg0=block_count`，两槽双缓冲流水线 |
| CRC_MAP | 0x0C | `arg0=(block_size<<16)+start_blk, arg1=total_size`，返回 `STAGING` 块 CRC32 表用于空口差分与断点续传 |

`PIPE_BEGIN` 后每包是 20B `OtaPipeHdr_t {magic,cmd,seq,offset,len,crc32}` + payload；`offset` 4KiB 对齐；`20+len` 为 64 的倍数时补 4 个 `0xFF` 作为 Short Packet。BL 每块回 64B，`reserved[1]` 报告是否 smart skip。

USB OTA 的设备端 USB 栈使用 **CherryUSB**：

| 平台 | CherryUSB | 设备 port |
|---|---|---|
| CH32V307 | v1.7.0 | `port/ch32/ch32hs` |
| CH32V467 | v1.7.99 | `port/wch/usbhs` |
| CH585 | v1.7.99 | v1.5.3 `port/ch32/ch58x` |
| CH32H417 | v1.7.0 | `port/wch/usbfs`（已含 CH32H417 `SETUP` 适配） |
| STM32F407 | v1.5.2 | `port/dwc2`（OTG_FS） |
| GD32F303 | v1.5.2 | `port/fsdev`（USBD，已含 GD32F30x 适配） |

## UART / 串口帧传输（可选传输参考）

[`transports/uart-ota/`](transports/uart-ota/) 提供与 USB OTA1 共享同一套命令码、64 B `ch32bl_rsp_t` 和 `bl_stage_t` 会话层的变长帧协议（`0x55 0xAA` 16 B 帧头 + 0..4096 B 载荷 + 4 B IEEE CRC32），适用于 UART、RS485、4G-DTU 透传和无原生 USB 的 MCU（如板载 CH340 的 [SF32LB52](reference/SF32LB52/)，实测 1 Mbps 稳定跑通全链路），且可与 USB 通道共存于同一 Bootloader 并通过 `CRC_MAP` 跨通道接力续传。详细帧格式与双通道实测数据见 [GD32F303 双通道与实机验证](docs/GD32F303双通道与实机验证.md)。

## 已知边界

- CRC32 用于检测数据损坏。当前框架未实现固件签名验证或版本防降级。
- 实机验证覆盖 CH32V307VCT6、CH32V467WEU6、CH585M、CH32H417、STM32F407VGT6、GD32F303VET6、SF32LB52 和 BL618 的上述分区与测试镜像。其他型号和存储配置需单独验证。

## 开源协议

- 本项目源码采用 [MIT License](LICENSE)。
- `transports/usb-ota/cherryusb_port_*` 下的 CherryUSB 控制器适配文件遵循原项目 [Apache-2.0 License](third_party/LICENSE-CherryUSB.txt)。
- [SF32LB52 参考实现](reference/SF32LB52/) 与 [CH32H417 参考实现](reference/CH32H417/) 所对接的 CherryFlash NOR 驱动及主机端口遵循原项目 [Apache-2.0 License](third_party/LICENSE-CherryFlash.txt)。
