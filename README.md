# CH32-BL

**CH32-BL** 是面向 MCU 的轻量级、可移植 OTA Bootloader 框架，支持掉电续装/续换、试跑确认与自动回滚，提供**完整版（三槽 / 双核）**与面向 64–128 KiB Flash / 16–20 KiB SRAM 小资源芯片的 **Lite 版（A/B + Scratch Swap）**两种存储架构。

## 设计理念

**开发期充当 LINK，量产期承担 OTA。**

CH32-BL 源于 CH592-LINK 硬件烧录器的开发实践。框架把烧录器的分块写入、按需擦除和逐字节回读机制搬到目标 MCU 上，让设备自己完成固件烧录与校验。

首次部署 Bootloader 后，开发者只需一根 USB 线或串口线即可下载 APP、回读 Flash、执行链路自检。进入量产和现场维护阶段，同一个 Bootloader 继续负责镜像校验、安装、试跑和回滚。

## 系统架构

- **完整版（三槽 / 双核）**：新固件写入 `STAGING`，重启后按需将旧 `APP` 备份到 `BACKUP` 再安装新镜像；两份 `META` 交替记录安装状态与剩余试跑次数，断电可续装、试跑失败自动从 `BACKUP` 恢复。
- **Lite 版（A/B + Scratch Swap）**：复用同一套公共核心与传输层，合并 `STAGING` 与 `BACKUP` 至 `Slot B`（节省约 33% 数据槽 Flash），通过 1–2 页 `Scratch` 与 `META` 页尾 Append-only 进度日志实现掉电续换与单向回滚。

[![CH32-BL 公共核心架构。接收端写入 STAGING，启动核心通过平台端口管理 APP 的安装、备份和回滚，双 META 保存启动状态。](docs/assets/ch32-bl-architecture.png)](docs/assets/ch32-bl-architecture.png)

[实测参数](#实测参数) · [快速上手](#快速上手) · [框架组成](#框架组成) · [CH32-BL Lite 小资源架构](docs/CH32-BL-Lite小资源架构与STM32F103移植.md) · [平台约束与移植设计](docs/平台约束与移植设计.md) · [GD32F303 双通道与实机验证](docs/GD32F303双通道与实机验证.md) · [CH32H417 双核 OTA 与外置 Flash](docs/CH32H417双核OTA与外置Flash.md)

## 实测参数

九套参考端口分为**完整版**（[`reference/full/`](reference/full/)，8 款平台）与 **Lite 版**（[`reference/lite/`](reference/lite/)，面向小资源 MCU），覆盖 RISC-V（单核、双核异构与 T-Head E907）与 ARM Cortex-M3/M4/M33，支持片内 Flash、片内 SIP / 外置 QSPI NOR，均已实机完成写入、逐字节读回与片内安装（单核平台均实机覆盖试跑确认与失败回滚）。各平台分区细节、硬件约束与分项数据见 `docs/` 对应专题文档。

### 平台与分区配置

| 平台 | 形态 / 架构 / 时钟 | BL 占用 / 预留 | 单槽容量 | META / 擦除粒度 | 标识（镜像/META） | 传输与救援引脚 |
|---|---|---:|---:|---|---|---|
| [**CH32V307VCT6**](reference/full/CH32V307/) | 完整版 · RISC-V · 144 MHz | 15,464 B / 32 KiB | 48 KiB（三槽） | 2×4 KiB / 4 KiB | `37AP` / `37AM` | USB HS `FFFE:0308` · PA0 |
| [**CH32V467WEU6**](reference/full/CH32V467/) | 完整版 · RISC-V · 200 MHz | 16,040 B / 32 KiB | 128 KiB（三槽） | 2×4 KiB / 4 KiB | `47AP` / `47AM` | USB HS `FFFE:0468` · PA0 |
| [**CH585M**](reference/full/CH585/) | 完整版 · RISC-V · 62.4 MHz | 15,736 B / 32 KiB | 128 KiB（三槽） | 2×4 KiB / 4 KiB | `58AP` / `58AM` | USB HS `FFFE:0586` · PB22 |
| [**CH32H417（双核）**](reference/full/CH32H417/) | 完整版 · V3F+V5F · 100 MHz | 27,672 B / 32 KiB（XIP） | V3F 128K + V5F 256K（外置 STG/BAK） | 2×8 KiB / 4 KiB（SPI1 NOR） | `H417` / `OTAM`（76 B） | USB FS `FFFE:0417` · PD2 |
| [**STM32F407VGT6**](reference/full/STM32F407/) | 完整版 · Cortex-M4F · 168 MHz | 24,376 B / 32 KiB | 64 KiB（三槽） | 2×16 KiB / 64 KiB | `F4AP` / `F4AM` | USB FS `FFFE:0408` · 软件 |
| [**GD32F303VET6**](reference/full/GD32F303/) | 完整版 · Cortex-M4F · 120 MHz | 18,420 B / 32 KiB | 128 KiB（三槽） | 2×2 KiB / 4 KiB（2×2 KiB） | `G3AP` / `G3AM` | USB FS `FFFE:0303` + UART · 软件 |
| [**SF32LB52**](reference/full/SF32LB52/) | 完整版 · Cortex-M33 · 144 MHz | 20,152 B / 64 KiB | 256 KiB（三槽） | 2×4 KiB / 4 KiB（SIP NOR） | `S5AP` / `S5AM` | UART 1 Mbps（CH340）· 软件 |
| [**BL618（Ai-M61-32S）**](reference/full/BL618/) | 完整版 · E907 RISC-V · 320 MHz | 18,236 B（含头 22,336 B）/ 64 KiB | 256 KiB（三槽） | 2×4 KiB / 4 KiB（QSPI NOR） | `B6AP` / `B6AM` | UART 1 Mbps（CH340）· 软件 |
| [**STM32F103C8T6**](reference/lite/STM32F103/) | **Lite** · Cortex-M3 · 72 MHz | USB 13,440 B / 14 KiB（UART 7,720 B / 8 KiB） | 23 KiB（A/B + 1 KiB Scratch） | 2×1 KiB（含日志） / 1 KiB | `F1AP` / `F1AM` | USB FS `FFFE:0103`（可选 UART）· 软件 |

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
| **STM32F103C8T6（Lite）** | USB FS 单缓冲 / 64 B | 16,384 | 79.4 ms（403.0 KiB/s） | 32.4（16 位半字） | 513.7 | `CRC_MAP` 同/跨版 0.086 / 0.264 s（A/B Swap） |

九个平台均使用 64 B 镜像头（位于 `APP_BASE + 0x200`）与两份 Ping-Pong META 记录（单核 64 B，双核 76 B；Lite 模式在 META 页尾追加 4 B Swap 日志），最多试跑 3 次。全量写速仅统计写入阶段（CH32H417 含外存逐字节回读）；GD32F303、SF32LB52、BL618 与 STM32F103 的差分耗时统计至 `REBOOT` 应答。各平台测试镜像尺寸不同，总耗时不宜直接横向排名。详细分区、硬件约束与分项测试数据见 [平台约束与移植设计](docs/平台约束与移植设计.md)、[CH32-BL Lite 小资源架构与 STM32F103 移植](docs/CH32-BL-Lite小资源架构与STM32F103移植.md)、[GD32F303 双通道与实机验证](docs/GD32F303双通道与实机验证.md) 与 [CH32H417 双核 OTA 与外置 Flash](docs/CH32H417双核OTA与外置Flash.md)。

## 快速上手

参考端口按存储形态分为 [`reference/full/`](reference/full/)（完整三槽 / 双核）与 [`reference/lite/`](reference/lite/)（A/B + Scratch 小资源裁剪版），共享同一套状态语义与协议命令，按芯片资源直接对照起步：

- **小资源 MCU（64–128 KiB Flash / 16–20 KiB SRAM）**：参考 [STM32F103 Lite](reference/lite/STM32F103/) 与 [CH32-BL Lite 移植指南](docs/CH32-BL-Lite小资源架构与STM32F103移植.md)，通过 `lite/bl_lite_config.h` + `lite/source/bl_swap.c` 启用 A/B Smart Swap 与单缓冲裁剪。
- **通用单核起步（≥ 256 KiB Flash）**：均匀页优先参考 [GD32F303](reference/full/GD32F303/)（公共 `bl_core` / `bl_stage` + USB/UART 双通道 + 固定地址纯栈式 API）；非均匀大扇区参考 [STM32F407](reference/full/STM32F407/)。
- **QSPI NOR XIP + 纯串口**：参考 [SF32LB52](reference/full/SF32LB52/)（Cortex-M33 + CherryFlash）与 [BL618](reference/full/BL618/)（RISC-V + Mask ROM Flash 驱动），示范全量 RAM/OCRAM 重定位执行与 1 Mbps 串口 OTA。
- **高速 USB HS / 双核外置 Flash**：参考 [CH32V307](reference/full/CH32V307/)、[CH32V467](reference/full/CH32V467/)、[CH585](reference/full/CH585/)（USB HS 吞吐）与 [CH32H417](reference/full/CH32H417/)（双核 6 状态机与外置 CherryFlash）。

接入新芯片只需 5 步，无需复制协议状态机：

1. **规划分区**：参考 [`template/bl_config.h`](template/bl_config.h) 填写 `bl_layout_t`（完整版配置三槽与双 META；Lite 版令 `backup_base = staging_base` 并填写 `scratch_base / scratch_size`）。
2. **实现端口**：参考 [`template/bl_port.c`](template/bl_port.c) 实现 `bl_port_ops_t` 的 9 个回调（Flash 读/擦/写、启动请求、救援引脚、崩溃计数、试跑看门狗与 APP 跳转）。
3. **接入公共核心**：链接 `source/bl_core.c`、`source/bl_crc32.c`、`source/bl_stage.c`（Lite 模式再链接 `lite/source/bl_swap.c` 并预包含 `lite/bl_lite_config.h`），硬件初始化后调用 `bl_core_boot()`，返回 `false` 时进入接收循环。
4. **挂载传输通道**：按需挂载 [`usb_ota_server.c`](transports/usb-ota/usb_ota_server.c) 与/或 [`uart_ota_server.c`](transports/uart-ota/uart_ota_server.c)；对于 Wi-Fi / 4G-DTU / BLE / 以太网，可透传至 UART 服务或在 APP 后台调用 `bl_stage_write()` + `bl_stage_commit()` 后软复位。
5. **在 APP 中确认试跑**：业务自检通过后调用固定地址纯栈式 BL API（如 `0x08000200` 处的 `confirm_boot_if_trial()`）确认新镜像，需要升级时调用 `reboot_to_bootloader()`。

## 框架组成

| 模块 | 源码 | 职责 |
|---|---|---|
| 启动决策 | [`source/bl_core.c`](source/bl_core.c) | `bl_core_boot()` 根据 META 与各槽校验结果执行安装、试跑、回滚或正常启动 |
| 接收会话层 | [`source/bl_stage.c`](source/bl_stage.c) | 链路无关接收会话：写前/写后 CRC 守卫、逐页 SMART 跳过、`CRC_MAP` 空口差分与提交/回滚 |
| 镜像与元数据 | [`source/bl_image.h`](source/bl_image.h) | 64 B 镜像头（`+0x200`）、64 B META 记录与五种启动状态定义 |
| 核心接口与 CRC32 | [`source/bl_core.h`](source/bl_core.h)、[`bl_crc32.c`](source/bl_crc32.c) | 镜像校验、Ping-Pong META 读写、槽复制与可配模式 CRC32（256 项 / 16 项 ROM Nibble / 位运算） |
| 平台适配 | [`source/bl_port.h`](source/bl_port.h) | `bl_layout_t` 分区与 Scratch 参数、`bl_port_ops_t` 硬件回调接口 |
| Lite 裁剪与交换引擎 | [`lite/`](lite/) | [`bl_lite_config.h`](lite/bl_lite_config.h) 裁剪配置与 [`bl_swap.c`](lite/source/bl_swap.c) A/B + Scratch 掉电续换引擎 |
| USB 传输服务 | [`transports/usb-ota/`](transports/usb-ota/) | OTA1 v1.2 协议头、可裁剪 [`usb_ota_server.c`](transports/usb-ota/usb_ota_server.c) 及 CH585 / CH32H417 / GD32F30x / STM32F10x CherryUSB 端口 |
| UART 传输服务 | [`transports/uart-ota/`](transports/uart-ota/) | `0x55 0xAA` 变长带 CRC32 串口/RS485 帧协议与可裁剪 [`uart_ota_server.c`](transports/uart-ota/uart_ota_server.c) |
| 参考端口 | [`reference/full/`](reference/full/) · [`reference/lite/`](reference/lite/) | 完整版（8 平台）与 Lite 版（STM32F103）精简板级移植参考 |

### 启动状态机

| 状态 | 处理逻辑 |
|---|---|
| `CONFIRMED` | 检查连续崩溃计数；有效 APP 在计数未达上限且无强制进 BL 请求时启动（首次空 META 时自动尝试建立备份） |
| `PENDING_INSTALL` | 校验待安装镜像长度与 CRC；完整版先按需备份旧 APP 后切 `INSTALLING`，Lite 版直接切 `INSTALLING` 进入 Smart Swap |
| `INSTALLING` | 完整版从 `STAGING` 续装且保留既有 `BACKUP`；Lite 版按 META 页尾 Append-only 日志从断点无损续换，完成后转 `TRIAL` |
| `TRIAL` | 递减并保存剩余试跑次数，启动看门狗后跳转 APP；确认后进 `CONFIRMED`，次数耗尽转 `ROLLING_BACK` |
| `ROLLING_BACK` | 从有效 `BACKUP`（Lite 版为 Slot B 单向 Smart 复制）还原 APP 并校验，成功后回到 `CONFIRMED`；失败时停留 BL |

## 传输协议速览

USB OTA1 v1.2（CherryUSB + WinUSB，单核 Bulk `0x02 OUT / 0x83 IN`，CH32H417 双核 `0x01 OUT / 0x82 IN`）与串口帧协议（`0x55 0xAA` 16 B 帧头 + 0..4096 B 载荷 + 4 B IEEE CRC32）共享同一套命令码、64 B `ch32bl_rsp_t` 与 `bl_stage_t` 会话层：

| cmd | 值 | 作用 |
|---|---:|---|
| `INFO` | `0x01` | 查询状态、APP/BACKUP CRC、槽容量、能力位（含 `SMART` / `CRC_MAP` / `SWAP_AB`）与最大块长 |
| `BEGIN` | `0x02` | `arg0=size, arg1=crc`；`smart` 标志控制预擦或按需差分擦写 |
| `WRITE` | `0x03` | 256 B 兼容页写（串口帧可直接承载 1..MAX_PAYLOAD 写入） |
| `COMMIT` / `REBOOT` | `0x04` / `0x05` | 校验暂存镜像写 `PENDING_INSTALL`；触发软复位进入安装 |
| `ROLLBACK` / `ABORT` | `0x06` / `0x07` | 校验有效备份写 `ROLLING_BACK` 并复位；中止当前会话 |
| `BLK_BEGIN` / `PIPE_BEGIN` | `0x08` / `0x0B` | 同步块写入（≤ 4 KiB）；USB 双缓冲流水线写入（完整版可选） |
| `READ` / `ECHO` | `0x09` / `0x0A` | 按槽回读校验；裸数据 CRC32 回环自检（不写 Flash） |
| `CRC_MAP` | `0x0C` | 返回暂存槽各块 CRC32 表，用于空口差分、断点续传与 USB↔UART 跨通道接力 |

USB 参考端口使用的 **CherryUSB** 版本与控制器适配：

| 平台 | CherryUSB | 设备端口 |
|---|---|---|
| CH32V307 | v1.7.0 | `port/ch32/ch32hs` |
| CH32V467 | v1.7.0 | `port/wch/usbhs` |
| CH585 | v1.7.0 | `port/ch32/ch58x` |
| CH32H417 | v1.7.0 | `port/wch/usbfs`（含 CH32H417 `SETUP` 适配） |
| STM32F407 | v1.5.2 | `port/dwc2`（OTG_FS） |
| GD32F303 / STM32F103 | v1.5.2 | `port/fsdev`（USBD，含 GD32F30x / STM32F10x 适配） |

## 已知边界

- CRC32 用于检测数据损坏，当前框架未实现固件签名验证或版本防降级。
- 实测数据对应上述九套参考端口的分区与测试镜像，其他型号与存储配置需单独核验。

## 开源协议

- 本项目源码采用 [MIT License](LICENSE)。
- `transports/usb-ota/cherryusb_port_*` 下的 CherryUSB 控制器适配文件遵循原项目 [Apache-2.0 License](third_party/LICENSE-CherryUSB.txt)。
- [SF32LB52](reference/full/SF32LB52/) 与 [CH32H417](reference/full/CH32H417/) 所对接的 CherryFlash NOR 驱动及主机端口遵循原项目 [Apache-2.0 License](third_party/LICENSE-CherryFlash.txt)。
