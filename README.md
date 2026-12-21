# CH32-BL

**CH32-BL v1.2** 是面向 MCU 的轻量级、可移植 OTA Bootloader 框架，支持掉电续装、试跑确认和自动回滚。

## 设计理念

**开发期充当 LINK，量产期承担 OTA。**

CH32-BL 源于 CH592-LINK 硬件烧录器的开发实践。我们把烧录器的分块写入、按需擦除和逐字节回读机制搬到目标 MCU 上，让设备自己完成固件烧录与校验。

在 USB 参考实现中，首次部署 Bootloader 后，开发者只需一根 USB 线就能下载 APP、回读 Flash、执行链路自检。进入量产和现场维护阶段，同一个 Bootloader 继续负责镜像校验、安装、试跑和回滚。

## 系统架构

新固件先写入 `STAGING`。重启后，Bootloader 按需将旧版 `APP` 备份到 `BACKUP`，再安装新镜像。两份 `META` 交替记录安装状态和剩余试跑次数。若安装中途断电，下次启动时会从暂存镜像续装。若新固件在规定次数内未能确认，Bootloader 会从有效备份恢复旧版。

[![CH32-BL 公共核心架构。接收端写入 STAGING，启动核心通过平台端口管理 APP 的安装、备份和回滚，双 META 保存启动状态。](docs/assets/ch32-bl-architecture.png)](docs/assets/ch32-bl-architecture.png)

[实测参数](#实测参数) · [快速上手](#快速上手) · [框架组成](#框架组成) · [平台约束与移植设计](docs/wch-arm-framework.md) · [GD32F303 双通道与实机验证](docs/gd32f303-dual-transport.md)

## 实测参数

五套参考工程均通过 USB 下载固件，已验证流水线写入、逐字节读回、安装、试跑确认和失败回滚。三款 WCH 使用 USB HS，STM32F407 和 GD32F303 使用 USB FS。

| 项目 | CH32V307VCT6 | CH32V467WEU6 | CH585M | STM32F407VGT6 | GD32F303VET6 |
|---|---:|---:|---:|---:|---:|
| BL 占用 / 测试镜像（B） | 15,464 / 37,116 | 16,040 / 60,672 | 15,736 / 13,956 | 24,376 / 65,536 | 18,420 / 65,536 |
| BL 时钟配置 | 144 MHz | 200 MHz | 62.4 MHz | 168 MHz | 120 MHz（IRC8M+IRC48M） |
| 救援引脚 | PA0 | PA0 | PB22 | 未配置 | 未配置 |
| BL 预留空间 | 32 KiB | 32 KiB | 32 KiB | 32 KiB | 32 KiB |
| APP、STAGING、BACKUP 单槽容量 | 48 KiB | 128 KiB | 128 KiB | 64 KiB | 128 KiB |
| META 擦除区 | 2 × 4 KiB | 2 × 4 KiB | 2 × 4 KiB | 2 × 16 KiB | 2 × 2 KiB |
| STAGING 擦除粒度 | 4 KiB | 4 KiB | 4 KiB | 64 KiB | 4 KiB（2 × 2 KiB） |
| 镜像 / META 标识 | `37AP` / `37AM` | `47AP` / `47AM` | `58AP` / `58AM` | `F4AP` / `F4AM` | `G3AP` / `G3AM` |
| USB 速率 / Bulk 最大包 | HS / 512 B | HS / 512 B | HS / 512 B | FS / 64 B | FS / 64 B |
| BL VID:PID | `FFFE:0308` | `FFFE:0468` | `FFFE:0586` | `FFFE:0408` | `FFFE:0303` |
| ECHO 32 KiB（ms） | 6.5 | 5.89 | 11.02 | 51.0 | 58.72 |
| ECHO（KiB/s） | 4,940.7 | 5,437.4 | 2,903.4 | 627.6 | 544.9 |
| 全量 PIPE 写入（KiB/s） | 163.7 | 266.5 | 146.0 | 210.3 | 115.7 |
| 严格读回（KiB/s） | 13,415.5 | 15,462.4–16,281.6 | 1,644.1 | 725.4 | 465.9–527.7 |
| 全量升级，APP → BL → APP 上线 | 1.22 s | 1.28 s | 0.843 s | 测试 APP 无 USB | 测试 APP 无 USB |
| 同版 / 跨版 SMART（s） | 0.85 / 0.92 | 0.79 / 1.16 | 0.727 / 0.801 | 未启用 | 0.177 / 0.270（`CRC_MAP` 至 REBOOT） |

五个平台均使用 64 B 镜像头（位于 `APP_BASE + 0x200`）、两份 64 B META 记录，最多试跑 3 次。全量写速仅统计写入阶段。各平台测试镜像大小不同，升级总耗时不宜直接排名。CH32V467 从 BL 已连接到 APP 上线为 1.01 s，包含切入 BL 为 1.28 s。GD32F303 的 BL 占用 18,420 B 为 USB FS + USART0 双通道版的 Code + RO + RW（导出 `.bin` 含向量表对齐至 `0x200` 为 18,720 B）。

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

[GD32F303 参考实现](reference/GD32F303/) 使用 512 KiB Bank 0 Flash（均匀 2 KiB 物理页）、64 KiB SRAM，同时集成 PA11/PA12 片内 USBD（12 Mb/s）与 PA9/PA10 `USART0`（115200 8N1），[主入口 `bl_main.c`](reference/GD32F303/bl_main.c) 共 98 行。时钟采用 `IRC8M/2 × 30 = 120 MHz` 系统主频与 `IRC48M + CTC`（USB SOF 自动校准）提供 48 MHz USB 时钟，不依赖板载外部晶振频率。Keil ARMClang 6.22 构建的双通道 BL 占用 **18,420 B**（Code + RO + RW，导出 `.bin` 为 18,720 B，ZI 33,172 B）。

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

实机同样验证了 4 KiB 同步块、256 B 兼容页写、设备端 SMART 跳过、异常 APP 经 3 次 FWDGT（约 6.55 s/次）自动回滚（REBOOT 后 **21.965 s**）以及 USB / UART 手动 `ROLLBACK` 恢复（0.691 s / 2.516 s）。完整测试清单与数据见 [GD32F303 双通道与实机验证](docs/gd32f303-dual-transport.md)。

## 快速上手

以 [GD32F303 双通道端口](reference/GD32F303/)（或 [STM32F407 端口](reference/STM32F407/f407_bl_port.c)）为例，接入新芯片只需定义一份 Flash 布局和一组硬件回调，无需复制协议状态机：

1. **规划分区。** 参考 [`bl_config.h`](template/bl_config.h) 填写 `bl_layout_t`，指定三槽和两份 META 的地址、容量、擦除粒度、镜像标识与试跑次数。按物理扇区核对每次擦除的实际范围。
2. **实现端口。** 从 [`bl_port.c`](template/bl_port.c) 开始，实现 `bl_port_ops_t` 的 9 个回调，覆盖 Flash 读写与擦除、启动请求、救援引脚、崩溃计数、试跑看门狗和 APP 跳转。
3. **接入公共核心与会话层。** 将 `source/bl_core.c`、`source/bl_crc32.c`、`source/bl_stage.c` 加入工程，在硬件初始化后调用 `bl_core_boot(&layout, &ops)`；返回 `false` 时调用 `bl_stage_init()` 进入固件接收。
4. **挂载一种或多种传输。**
   - 直接挂载公共 [`usb_ota_server.c`](transports/usb-ota/usb_ota_server.c)（USB OTA1 v1.2 + `CRC_MAP`）和/或 [`uart_ota_server.c`](transports/uart-ota/uart_ota_server.c)（`0x55 0xAA` 串口帧协议），主循环轮询即可（示例见 98 行 [GD32F303 `bl_main.c`](reference/GD32F303/bl_main.c)）；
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
| USB 传输服务 | [`transports/usb-ota/`](transports/usb-ota/) | OTA1 v1.2 协议头、可复用 [`usb_ota_server.c`](transports/usb-ota/usb_ota_server.c) 及 CH585 / GD32F30x 的 CherryUSB 控制器适配 |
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

五套 BL 均使用 Bulk `0x02 OUT` / `0x83 IN`，普通请求长 512 B，基础响应长 64 B。主机通过 `INFO` 查询设备支持的写入模式。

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
| STM32F407 | v1.5.2 | `port/dwc2`（OTG_FS） |
| GD32F303 | v1.5.2 | `port/fsdev`（USBD，已含 GD32F30x 适配） |

## UART / 串口帧传输（可选传输参考）

[`transports/uart-ota/`](transports/uart-ota/) 提供与 USB OTA1 共享同一套命令码、64 B `ch32bl_rsp_t` 和 `bl_stage_t` 会话层的变长帧协议（`0x55 0xAA` 16 B 帧头 + 0..4096 B 载荷 + 4 B IEEE CRC32），适用于 UART、RS485、4G-DTU 透传和无 USB 的 MCU，且可与 USB 通道共存于同一 Bootloader 并通过 `CRC_MAP` 跨通道接力续传。详细帧格式与实测数据见 [GD32F303 双通道与实机验证](docs/gd32f303-dual-transport.md)。

## 已知边界

- CRC32 用于检测数据损坏。当前框架未实现固件签名验证或版本防降级。
- 实机验证覆盖 CH32V307VCT6、CH32V467WEU6、CH585M、STM32F407VGT6 和 GD32F303VET6 的上述分区与测试镜像。其他型号和存储配置需单独验证。

## 开源协议

- 本项目源码采用 [MIT License](LICENSE)。
- `transports/usb-ota/cherryusb_port_*` 下的 CherryUSB 控制器适配文件遵循原项目 [Apache-2.0 License](third_party/LICENSE-CherryUSB.txt)。
