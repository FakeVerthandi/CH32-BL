# CH32-BL Lite 小资源架构与 STM32F103 移植指南

**CH32-BL Lite** 面向 Flash 64–128 KiB、SRAM 16–20 KiB、均匀 1–4 KiB 物理页的小资源 MCU（如 STM32F103C8T6 / CBT6、CH32V203 等）。框架直接复用公共 [`source/`](../source/) 与 [`transports/`](../transports/)，通过 [`lite/bl_lite_config.h`](../lite/bl_lite_config.h) 启用 **A/B + Scratch Smart Swap** 存储架构与低内存裁剪配置，兼容现有 USB OTA1 与 UART 帧协议。

[![CH32-BL Lite A/B + Scratch 掉电续换架构](assets/ch32-bl-lite-swap-architecture.png)](assets/ch32-bl-lite-swap-architecture.png)

---

## 1. 存储模型与掉电续换

### 1.1 A/B + Scratch 分区布局

完整版使用三槽（`APP / STAGING / BACKUP`）；Lite 模式合并暂存槽与备份槽，节省约 33% 数据槽 Flash：

- **Slot A（`app_base`）**：固定链接地址的执行槽。应用固件只需按单一固定地址编译，无需位置无关代码。
- **Slot B（`staging_base == backup_base`）**：下载期作为 `STAGING` 接收新镜像，升级交换完成后存放旧镜像作为 `BACKUP`。
- **Scratch（`scratch_base`，容量 `scratch_size`）**：占 1–2 个物理擦除页，作为按块互换时的中转区；`scratch_size` 须为物理页的整数倍，且 `slot_size` 须能被 `scratch_size` 整除。
- **META0 / META1**：两份独立的物理页，交替保存 64 B [`bl_meta_t`](../source/bl_image.h) 启动状态，并在同一页剩余空间（`+0x40` 至页尾）追加 Swap 进度日志。

### 1.2 Smart Swap 与 Append-only 进度日志

交换引擎（[`lite/source/bl_swap.c`](../lite/source/bl_swap.c)）按步长 `scratch_size` 遍历覆盖新旧镜像最大长度的每个块 `k`：

1. **Smart 跳过**：逐段比对 `A[k]` 与 `B[k]`，内容一致则直接跳过，零擦写且不消耗日志。
2. **三步原子交换**：
   - `A[k] → Scratch` → 校验一致 → 追加 `(k, A_SAVED)`；
   - `B[k] → A[k]` → 校验一致 → 追加 `(k, B_TO_A)`；
   - `Scratch → B[k]` → 校验一致 → 追加 `(k, DONE)`。
3. **只写一次（Write-Once）的 4 B 互补日志**：每条记录低 16 位为 `(blk_idx << 2) | phase`（`phase ∈ {1, 2, 3}`），高 16 位为其按位反码 `~payload16`。按递增地址编程时高 16 位作为提交字最后写入；若写入中途断电导致半写，高 16 位不满足互补关系，重启扫描时自动忽略并跳过该槽位，永不对非擦除地址二次编程。
4. **极低 META 磨损**：1 KiB 页可容纳 240 条进度记录（足够覆盖 80 个差异块），整次升级过程 META 仅需擦除 1 次；若单页日志空间不足 3 条，引擎自动将起始块号滚动写入另一页 META 后继续追加。

### 1.3 状态机与单向回滚

Lite 模式沿用 [`bl_image.h`](../source/bl_image.h) 定义的 5 种启动状态，与完整版保持语义一致：

| 状态 | Lite 处理逻辑 |
|---|---|
| `CONFIRMED` | 首次启动且 `META` 为空时，尝试将 `Slot A` 复制到 `Slot B` 建立首份备份；正常检查崩溃计数与进 BL 请求后跳转 `Slot A` |
| `PENDING_INSTALL` | 校验 `Slot B` 镜像有效。若 `Slot A` 为空则执行 `B → A` 单向复制；若 `A == B` 则跳过交换；否则保存 `INSTALLING` 并启动 Swap |
| `INSTALLING` | 扫描当前有效 META 页的 Append-only 日志，从断点继续完成剩余阶段与块交换；全槽校验通过后保存 `TRIAL` |
| `TRIAL` | 递减试跑次数并启动独立看门狗后跳转 `Slot A`；应用通过固定地址纯栈式 API 确认后转为 `CONFIRMED`，次数耗尽转 `ROLLING_BACK` |
| `ROLLING_BACK` | 校验 `Slot B` 有效且匹配持久化备份摘要后，执行 **`B → A` 单向 Smart 复制**（无需 Scratch、掉电幂等、恢复后 `Slot B` 仍保留有效备份）并回到 `CONFIRMED` |

在 `staging_base == backup_base` 布局下，[`bl_stage.c`](../source/bl_stage.c) 在接收会话与手动 `ROLLBACK` 路径中同时核对 `Slot B` 镜像与 `meta.backup_size / backup_crc32`，防止将未提交的新下载包误当作旧备份回滚。

---

## 2. 编译裁剪配置

将 [`lite/bl_lite_config.h`](../lite/bl_lite_config.h) 加入编译器预包含选项（如 `-include bl_lite_config.h`）即可切换为 Lite 模式，无需修改公共源码；所有开关均可在工程命令行按需覆盖：

| 宏开关 | 完整版默认 | Lite 默认 | 作用与资源收益 |
|---|---:|---:|---|
| `BL_STORAGE_MODE` | `0`（三槽） | `1`（A/B Swap） | 启用 `bl_swap.c`，节省约 33% 数据槽 Flash |
| `BL_IO_CHUNK_BYTES` | `4096` | `256` | 核心读写比对双缓冲由 8 KiB 降至 512 B（省 7.5 KiB RAM） |
| `BL_CRC32_MODE` | `0`（256 项 RAM 表） | `1`（16 项 ROM 表） | 64 B 常量 Nibble 表，CRC32 静态 RAM 降至 0 B（`2` 为纯位运算） |
| `USB_OTA_ENABLE_PIPE` | `1` | `0` | 关闭双缓冲 `PIPE_4K` 流水线（省 ~8.2 KiB RAM 与代码），保留同步 `BLK_BEGIN` |
| `USB_OTA_SHARED_BUF` | `0` | `1` | 非 PIPE 下 USB 块收发共用单缓冲（省 4 KiB RAM） |
| `USB_OTA_BLK_MAX` | `4096` | `4096` | USB 同步块 / 回读上限（极小 RAM 芯片可缩至 `1024` / `2048`） |
| `UART_OTA_SHARED_BUF` | `0` | `1` | 半双工串口帧收发共用单缓冲（省 50%+ 帧缓冲 RAM） |
| `UART_OTA_MAX_PAYLOAD` | `4096` | `1024` | 串口单帧最大载荷（`INFO` 响应 `reserved[2]` 自动上报块长上限） |

`INFO` 响应在 `flags` 中置位 `CH32BL_CAP_SWAP_AB`（`1 << 10`）标识 A/B Swap 模式，并在 `reserved[2]` 上报当前传输通道的最大块长。

---

## 3. 移植接入步骤

1. **定义分区与布局**：参考 [`reference/lite/STM32F103/ota_meta.h`](../reference/lite/STM32F103/ota_meta.h) 与 [`f103_bl_port.c`](../reference/lite/STM32F103/f103_bl_port.c)，在 `bl_layout_t` 中令 `backup_base = staging_base`，并填写 `scratch_base` 与 `scratch_size`。
2. **链接公共文件与 Lite 引擎**：加入 `source/bl_core.c`、`source/bl_crc32.c`、`source/bl_stage.c` 与 `lite/source/bl_swap.c`，预包含 `lite/bl_lite_config.h`。
3. **选择传输通道**：
   - **USB Lite**：加入 `transports/usb-ota/usb_ota_server.c` 与精简 CherryUSB 端口（如 [`bl_main.c`](../reference/lite/STM32F103/bl_main.c)）；
   - **UART Lite**：加入 `transports/uart-ota/uart_ota_server.c` 与中断 SPSC 环形队列（如 [`bl_main_uart.c`](../reference/lite/STM32F103/bl_main_uart.c)）；
   - **无线 / 远程 OTA**：可直接通过 Wi-Fi / 4G-DTU 模组将 TCP 字节流透明桥接至 UART Lite（复用 `0x55 0xAA` 帧校验与 `CRC_MAP` 空口差分断点续传，MCU 端无需协议栈），或在 APP 运行期调用 `bl_stage_write()` 静默写入 `Slot B` 后调用 `bl_stage_commit()` 并软复位，由 BL 接管交换与回滚。
4. **提供纯栈式确认入口**：在固定地址（如 `0x08000200`）导出 `confirm_boot_if_trial()` 与 `reboot_to_bootloader()`（参见 [`f103_ota_meta.c`](../reference/lite/STM32F103/f103_ota_meta.c)），使应用层无需依赖 BL 的 `.bss` 段即可确认试跑与切回 BL。

---

## 4. STM32F103C8T6 参考端口

[`reference/lite/STM32F103/`](../reference/lite/STM32F103/) 提供面向 STM32F103C8T6（Cortex-M3，64 KiB Flash / 20 KiB SRAM，1 KiB 均匀页）的裸寄存器参考端口，支持 USB Lite 与 UART Lite 两种构建，并可通过宏 `F103_FLASH_128K=1` 适配 128 KiB 型号（CBT6，单槽 55 KiB）。

### 4.1 64 KiB Flash 分区配置

| 区域 | 起始地址 | 容量（USB Lite） | 物理页（1 KiB） | 说明 |
|---|---|---:|---|---|
| **CH32-BL Lite** | `0x08000000` | 14 KiB | 页 0–13 | 端口写保护 `< 0x08003800`；`0x08000200` 为固定 BL API 表（UART Lite 可缩至 8 KiB） |
| **Slot A（APP）** | `0x08003800` | 23 KiB | 页 14–36 | 固定链接地址，`+0x200` 存放 `F1AP` 镜像头 |
| **Slot B（STG/BAK）** | `0x08009400` | 23 KiB | 页 37–59 | 下载暂存与交换后备份共用槽 |
| **Scratch** | `0x0800F000` | 1 KiB | 页 60 | 单页交换中转区（页 61 预留） |
| **META0 / META1** | `0x0800F800` / `0x0800FC00` | 各 1 KiB | 页 62 / 63 | 魔数 `F1AM`，每页前 64 B 为 META、后 960 B 存 240 条进度日志 |

### 4.2 STM32F103 硬件约束

- **IWDG 启动与同步顺序（RM0008）**：STM32F103 必须先写入 `IWDG->KR = 0xCCCC` 启动看门狗时钟域，再写 `0x5555` 解锁并配置 `PR` / `RLR`，随后等待 `IWDG->SR` 的 `PVU | RVU` 清零并写 `0xAAAA` 重载。若在 `0xCCCC` 之前等待 `PVU` 清零，寄存器状态位不会更新。
- **USB 48 MHz 时钟与 D+ 上拉**：STM32F103 无片内 48 MHz 振荡器，USB 需由外部 8 MHz HSE 经 PLL×9 生成 72 MHz 系统时钟，并在使能 `RCC_APB1ENR_USBEN` 前保持 `RCC_CFGR_USBPRE = 0`（`/1.5` 分频得精确 48 MHz）；板载固定 1.5 kΩ D+ 上拉电阻需在初始化与反初始化前将 PA12 推挽拉低约 30 ms 再恢复浮空输入，以触发主机重枚举。
- **USB `fsdev` 控制器适配**：STM32F103 不存在 `USB->BCDR` 寄存器，且 `USB_ISTR_SUSP` 中执行 `FRES` 不会自动置位 `ISTR_RESET`，直接复用 [`cherryusb_port_gd32f30x_fsdev/usb_dc_fsdev.c`](../transports/usb-ota/cherryusb_port_gd32f30x_fsdev/usb_dc_fsdev.c) 即可。
- **Flash 16 位半字编程**：片内 Flash 仅支持按 16 位半字编程且禁止对非 `0xFFFF` 地址重复编程。[`f103_bl_port.c`](../reference/lite/STM32F103/f103_bl_port.c) 按地址递增顺序逐半字写入，与 4 B 互补进度日志（低半字载荷先写、高半字反码后写提交）自然对齐。
- **跨复位状态与调试器复位捕获**：跨复位启动请求、试跑标记与崩溃计数保存在 `BKP->DR1`（魔数 `0xF103`）与 `BKP->DR2`；时钟初始化入口清除 `CoreDebug->DEMCR.VC_CORERESET`，防止调试器烧录后首次软复位停在复位向量。

### 4.3 资源占用与实机参考数据

工具链为 Keil ARMClang 6.22（`-Oz -flto` + MicroLIB）；USB Lite 实机条件为 STM32F103C8T6（72 MHz，WinUSB `FFFE:0103`，GUID `{6D6889B8-293B-4663-BB47-C5DD42360103}`），使用 16 KiB（`16,384 B`）`F1AP` 封签测试镜像并开启严格逐字节回读，全程 0 错包 / 0 重传：

#### 体积与静态内存

| 变体 | 净 ROM（Code + RO + RW） | 二进制 / 预留槽 | 静态 RAM（RW + ZI） | 64 KiB 单槽容量 |
|---|---:|---:|---:|---:|
| **USB Lite** | **13,440 B（13.12 KiB）** | 13,736 B / 14 KiB | **6,568 B（6.41 KiB）** | 23 KiB（A/B 各 23 KiB） |
| **UART Lite** | **7,720 B（7.54 KiB）** | 8,016 B / 8 KiB | **3,312 B（3.23 KiB）** | 26 KiB（A/B 各 26 KiB） |

#### USB Lite 实机性能与功能参考（16 KiB 镜像 + 严格读回）

| 场景 | 跳过块 | 线上载荷 | 至 REBOOT 应答 | 重启后安装 / 确认 / 回滚 | 说明 |
|---|---:|---:|---:|---:|---|
| `ECHO` 32 KiB（3 次中位数） | — | 32,768 B | **79.4 ms** | — | **403.0 KiB/s**，0 错包 |
| 空片 4K 同步块冷擦写（`v1`） | 0 / 4 | 16,384 B | **0.917 s** | 确认 **2.385 s** | 写 32.4 KiB/s，读回 513.7 KiB/s（0 差异） |
| 跨版 `CRC_MAP` + A/B Smart Swap（`v1 → v2`） | 2 / 4 | 8,192 B | **0.264 s** | 交换 + 确认 **2.234 s** | 交换后 `APP = v2, BACKUP = v1` |
| 同版 `CRC_MAP` 零载荷跳过（`v2 → v2`） | 4 / 4 | **0 B** | **0.086 s** | 免交换确认 **1.735 s** | 0 B 载荷，Slot A 与 Slot B 一致跳过交换 |
| 50% `ABORT` + `CRC_MAP` 断点续传（`v3`） | 3 / 4 | 4,096 B | **0.202 s** | 交换 + 确认 **2.245 s** | 中断后补传剩余块，上线 `APP = v3, BACKUP = v2` |
| 256 B 兼容页写（`v1`） | 0 / 4 | 16,384 B | **0.973 s** | 交换 + 确认 **2.234 s** | 写 29.2 KiB/s，上线 `APP = v1, BACKUP = v3` |
| 坏包 3×IWDG 自动回滚（`bad → v1`） | 0 / 4 | 16,384 B | 0.389 s | 自动回滚 **36.284 s** | 3 次 IWDG 超时后单向 `B → A` 恢复 `v1`（实际超时随片内 LSI 偏差变化） |
| 手动 `CMD_ROLLBACK`（`v2 → v1`） | — | — | — | 手动回滚 **1.432 s** | 单向 `B → A` Smart 复制恢复 `v1` 并确认 |

---

## 5. 源码索引

| 模块 | 路径 | 职责 |
|---|---|---|
| Lite 默认裁剪配置 | [`lite/bl_lite_config.h`](../lite/bl_lite_config.h) | A/B Swap、小缓冲、0 B RAM Nibble CRC32 及传输单缓冲开关 |
| Smart Swap 引擎 | [`lite/source/bl_swap.h`](../lite/source/bl_swap.h)、[`bl_swap.c`](../lite/source/bl_swap.c) | Append-only 4 B 互补进度日志、3 步原子交换、满页滚动与单向回滚 |
| 公共核心与会话层 | [`source/bl_core.c`](../source/bl_core.c)、[`bl_stage.c`](../source/bl_stage.c)、[`bl_crc32.c`](../source/bl_crc32.c) | 启动状态机、逐页 SMART、A/B 回滚守卫与可配 CRC32 |
| STM32F103 参考端口 | [`reference/lite/STM32F103/`](../reference/lite/STM32F103/) | 裸寄存器时钟/Flash/BKP/IWDG、固定地址纯栈式 BL API、USB/UART 胶水与 14 KiB 分散加载脚本 |
