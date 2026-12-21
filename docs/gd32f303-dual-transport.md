# GD32F303 双通道传输与实机验证

> 硬件平台：GD32F303VET6（ARM Cortex-M4F，512 KiB Flash / 64 KiB SRAM）  
> 传输链路：USB FS WinUSB（PA11/PA12，12 Mb/s）+ USART0 串口帧协议（PA9/PA10，115200 8N1）

本文说明 [GD32F303 参考实现](../reference/GD32F303/) 的模块结构、传输协议以及实机验证的功能与数据。

---

## 1. 模块结构

Bootloader 由**启动核心、接收会话层、传输服务层、平台端口层**四部分组成，核心与会话层完全芯片无关、链路无关、零堆内存、零 RTOS 依赖：

```text
                ┌─────────────────── 传输服务层（零芯片头文件）───────────────────┐
                │  usb_ota_server.c  │  uart_ota_server.c  │  其他链路 / APP 后台 │
                │  (CherryUSB OTA1)  │  (0x55 0xAA 串口帧)  │  (CAN / 4G / BLE)    │
                └─────────┬──────────┴──────────┬──────────┴──────────┬───────────┘
                          └─────────────────────┼─────────────────────┘
                                                ▼  统一会话 API
┌─────────────────────────────────────────────────────────────────────────────────┐
│  CH32-BL/source/                                                                │
│    ├── bl_stage.c  下载会话：begin / write / read / crc_map / commit / rollback │
│    ├── bl_core.c   启动状态机：安装 / 备份 / 掉电续装 / 3 次试跑 / 自动回滚       │
│    └── bl_crc32.c  公共 IEEE CRC32                                              │
└───────────────────────────────────────┬─────────────────────────────────────────┘
                                        ▼  bl_layout_t + 9 个 bl_port_ops_t 回调
                      片内 Flash / 外置 SPI NOR / BKP / IWDG / 跳转
```

[GD32F303 的 `bl_main.c`](../reference/GD32F303/bl_main.c) 共 98 行：上电后调用 `bl_core_boot()` 执行启动决策；停留 BL 时初始化一个共享 `bl_stage_t`，主循环同时轮询 USB 与 UART 两个传输服务。

---

## 2. 功能与协议实现

### 2.1 接收会话层（`bl_stage.c`）

[`source/bl_stage.h`](../source/bl_stage.h) / [`source/bl_stage.c`](../source/bl_stage.c) 提供 9 个链路无关接口，供 USB、UART 或 APP 后台（4G-DTU / BLE / 以太网）直接调用：

| 接口 | 职责 |
| :--- | :--- |
| `bl_stage_init()` / `bl_stage_refresh()` | 初始化会话并扫描 `APP / STAGING / BACKUP` 与 `META` |
| `bl_stage_get_info()` | 返回各槽有效状态、CRC32、容量及 `smart_capable` 能力 |
| `bl_stage_begin(size, crc, smart)` | 检查镜像范围；`smart=false` 预擦 `STAGING`，`smart=true` 保留现有内容供按需擦写与续传 |
| `bl_stage_write(off, data, len, verify_crc, crc, &skipped)` | 写前 RAM CRC32 守卫 → 可选 4 KiB SMART 跳过与按需擦除 → `flash_write` → 写后 `flash_read` CRC32 复核 |
| `bl_stage_read(slot, off, dst, len)` | 按槽读取指定范围（≤ 4 KiB），用于严格逐字节回读 |
| `bl_stage_crc_map(blk_sz, start, total_sz, ...)` | 计算 `STAGING` 当前各块的 IEEE CRC32 表，尾块按 `total_sz` 精确截断 |
| `bl_stage_commit()` | 全量校验 `STAGING` 镜像头与整体 CRC32，写入 `PENDING_INSTALL` META |
| `bl_stage_rollback()` / `bl_stage_abort()` | 校验有效 `BACKUP` 并写 `ROLLING_BACK`；中止当前会话 |

设计要点：

- **兼容片内与外置 Flash**：块比对、判空、写后 CRC32 复核与 `CRC_MAP` 全部经由 `port->flash_read()`（256 B 栈缓冲）完成，不依赖线性内存映射，端口按地址段分流即可对接外置 SPI NOR。
- **全量提交守卫**：`smart=false` 要求本次写入覆盖完整镜像长度；`smart=true` 允许仅补发差异或缺失块，但 `bl_stage_commit()` 无条件执行全量 `bl_image_valid()` 与 `size / crc32` 校验，任意 1 字节缺失或损坏均拒绝提交。

### 2.2 `CRC_MAP`（`0x0C`）空口差分与断点续传

下载前主机查询设备 `STAGING` 各块的 CRC32，与本地待烧镜像逐块比对，仅发送不一致或未完成的块：

- **能力位**：`INFO` 响应 `flags` 置位 `CH32BL_CAP_CRC_MAP = (1U << 9)`（定义于 [`ota_protocol.h`](../transports/usb-ota/ota_protocol.h)）。
- **请求参数**：
  - `arg0 = (block_size << 16) | start_block`（`block_size == 0` 默认 4096 B，须为 256 的 2 的幂倍数）；
  - `arg1 = total_size`（`0` 默认 `slot_size`；传入目标镜像精确字节数时，末块按实际尾长计算，支持任意非 4 KiB 对齐镜像）。
- **响应格式**：64 B `ch32bl_rsp_t`（`reserved[0] = count`，`reserved[1] = block_size`）+ `count × 4 B` 小端 `uint32_t` CRC32 数组（单次最多 256 块，覆盖 1 MiB）。
- **USB FS 读取边界**：主机按精确长度 `64 + expect_cnt × 4` 读取（与 `CMD_READ` 一致），避免回包恰为 64 B MPS 整数倍时等待 ZLP 超时。

### 2.3 USB 与 UART 双传输服务

- **USB 传输服务（[`usb_ota_server.c`](../transports/usb-ota/usb_ota_server.c)）**：仅依赖 CherryUSB `usbd_core.h` 与 `bl_stage.h`，零芯片头文件。板级传入 [`usb_ota_cfg_t`](../transports/usb-ota/usb_ota_server.h) 回调即可提供完整 OTA1 v1.2（含 4 KiB 双缓冲流水线 `PIPE_BEGIN` 与 `CRC_MAP`）。
- **UART / RS485 传输服务（[`uart_ota_server.c`](../transports/uart-ota/uart_ota_server.c)）**：与 USB 共用同一套命令码和 64 B `ch32bl_rsp_t` 语义，外层采用变长带校验帧（[`uart_ota_protocol.h`](../transports/uart-ota/uart_ota_protocol.h)），适用于串口、RS485、4G-DTU 透传与无 USB 的 MCU：

```text
+------+------+-----+-------+------+--------+--------+-------------+------------------+-----------+
| 0x55 | 0xAA | cmd | flags | seq  |  arg0  |  arg1  | payload_len |     payload      | frame_crc |
|  1B  |  1B  |  1B |   1B  |  2B  |   4B   |   4B   |     2B      |  0..4096 bytes   |    4B     |
+------+------+-----+-------+------+--------+--------+-------------+------------------+-----------+
|<------------------------- 16B Header --------------------------->|<- IEEE CRC32 over Header+Payload ->|
```

  - 控制帧无 512 B 填充（`INFO / COMMIT / REBOOT` 仅 **20 B**）；
  - 写入帧（`CMD_BLK_BEGIN` / `CMD_WRITE`）将偏移放 `arg0`、块 CRC32 放 `arg1`（`flags & 1` 开启写前校验），单帧完成最大 4 KiB 写入与回执；
  - 内置空闲超时重同步，残帧或噪声字节自动丢弃恢复。
- **双通道共存与跨通道接力**：USB 与 UART 共享同一 `bl_stage_t`，两条链路均可独立升级；任一通道中途断开后，另一通道可通过 `CRC_MAP` 识别已写入 `STAGING` 的有效块并续传剩余块完成提交。

### 2.4 GD32F303 平台配置

- **分区布局（[`reference/GD32F303/ota_meta.h`](../reference/GD32F303/ota_meta.h)）**：BL 32 KiB（`0x08000000`）、APP / STAGING / BACKUP 各 128 KiB（`0x08008000` / `0x08028000` / `0x08048000`）、META0 / META1 各占独立 2 KiB 页（`0x0807E000` / `0x0807F000`），魔数 `G3AP / G3AM`，支持 4 KiB 粒度 SMART 擦写。
- **免外部晶振时钟（[`gd32_bl_port.c`](../reference/GD32F303/gd32_bl_port.c) / [`gd32_usb_glue.c`](../reference/GD32F303/gd32_usb_glue.c)）**：系统时钟采用 `IRC8M/2 × 30 = 120 MHz`（PMU High-Drive），USB 48 MHz 采用 `IRC48M + CTC` 锁相 USB 1 kHz SOF 自动微调，不依赖板载晶振频率。
- **固定地址纯栈式 BL API 表（[`gd32_ota_meta.c`](../reference/GD32F303/gd32_ota_meta.c)）**：在 `0x08000200` 固定放置 `gd32_bl_api_t`（魔数 `G3BL`），`Ota_ConfirmBootIfTrial()` 与 `Ota_RebootToBootloader()` 全程仅用栈内存，不触碰 BL `.bss`。
- **底层硬件适配**：
  - [`cherryusb_port_gd32f30x_fsdev/usb_dc_fsdev.c`](../transports/usb-ota/cherryusb_port_gd32f30x_fsdev/usb_dc_fsdev.c) 适配 GD32F30x 无 `USB->BCDR` 寄存器及 `USB_ISTR_SUSP` 行为；
  - [`gd32_usb_glue.c`](../reference/GD32F303/gd32_usb_glue.c) 软拉低 PA12 15 ms，保证固定 1.5 kΩ D+ 上拉电阻复位后稳定重枚举；
  - `gd32_bl_clock_init()` 入口清除 `CoreDebug->DEMCR.VC_CORERESET`，避免调试器烧录后首次 `NVIC_SystemReset()` 被复位向量捕获暂停。

---

## 3. 实机验证功能与结果（GD32F303VET6）

测试镜像大小统一为 **64 KiB（`65,536 B`）**，全程 **0 错包 / 0 重传**。

### 3.1 资源占用（Keil ARMClang 6.22，MicroLIB，0 Error / 0 Warning）

| 项目 | Code | RO-data | RW-data | Flash 合计（Code+RO+RW） | 导出 `.bin` | ZI-data（RAM） |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| USB + UART 双通道 BL | 17,634 B | 766 B | 20 B | **18,420 B**（占 32 KiB 预留的 56.2%） | 18,720 B | 33,172 B |

### 3.2 已验证功能清单

| 类别 | 已实机验证的功能项 | 验证结论 |
| :--- | :--- | :--- |
| **USB 传输模式** | 32 KiB `ECHO` 链路自检、4 KiB 双缓冲流水线（`PIPE`）、4 KiB 同步块（`BLK_BEGIN`）、256 B 兼容页写（`WRITE`）、严格逐字节读回（`READ`） | 全部通过，0 错包 / 0 重传 |
| **USB 差分与续传** | 设备端 4 KiB SMART 跳过（同版 16/16、跨版 15/16）、`CRC_MAP` 空口差分（跨版仅传 4 KiB、同版 0 B）、写 50%（8/16 块）`ABORT` 中断后断点续传 | 全部通过，读回逐字节一致 |
| **UART 传输与续传** | `USART0 115200 8N1` 下 4 KiB `ECHO`、全量冷擦写 + 64 KiB 严格读回、`CRC_MAP` 跨版空口差分（4 KiB）、同版零载荷跳过（0 B）、写 50% 中断后断点续传 | 全部通过，跨版差分较冷写提速 **13.4×** |
| **跨通道接力** | USB 写入目标镜像前 8 块后 `ABORT` 中断 → UART 查询 `CRC_MAP` 自动跳过前 8 块并补传后 8 块 → 64 KiB 读回校验并 `COMMIT` → 重启上线 | 通过，USB 与 UART 同时读取到 `CONFIRMED` |
| **启动与容错状态机** | 首次安装与建立备份、APP 通过 `0x08000200` API 确认试跑、坏包 3 次 FWDGT（约 6.55 s/次）超时自动回滚、USB 与 UART 手动 `CMD_ROLLBACK` 回滚 | 全部通过，APP 与 BACKUP 校验一致 |

### 3.3 USB FS 实测数据（`VID=0xFFFE, PID=0x0303`，开启严格逐字节读回）

| 测试场景（64 KiB + 严格读回） | 跳过块 | 实际线上载荷 | `CRC_MAP` | 至 REBOOT 应答 | 说明 / 端到端确认与回滚 |
| :--- | :---: | ---: | ---: | ---: | :--- |
| ECHO 32 KiB | — | 32,768 B | — | 58.72 ms | **544.9 KiB/s** |
| PIPE 空片冷擦写（`v1`） | 0 / 16 | 65,536 B | — | **1.120 s** | 写速 115.7 KiB/s，确认 `v1` 用时 1.581 s |
| PIPE 脏片冷擦写 | 0 / 16 | 65,536 B | — | 1.596 s | 写速 116.1 KiB/s |
| 4 KiB 同步块（脏片） | 0 / 16 | 65,536 B | — | 1.620 s | 写速 111.5 KiB/s |
| 256 B 兼容页写（脏片） | 0 / 16 | 65,536 B | — | 1.752 s | 写速 88.2 KiB/s |
| 设备端 4 KiB SMART（跨版 `v1 → v2`） | 15 / 16 | 65,536 B | — | 0.353 s | 跳过 15 块擦写，确认 `v2` 用时 0.845 s |
| **`CRC_MAP` 跨版空口差分（`v1 → v2`）** | **15 / 16** | **4,096 B** | 9.6 ms | **0.270 s** | 省 93.75% 传输流量，确认 `v2` 用时 1.744 s |
| **`CRC_MAP` 50% 中断断点续传（`v3`）** | **8 / 16** | **32,768 B** | 9.5 ms | **0.904 s** | 写 8 块 `ABORT` 后补传后 8 块，确认 `v3` 用时 2.197 s |
| **`CRC_MAP` 同版空口跳过（`v3 → v3`）** | **16 / 16** | **0 B** | 9.6 ms | **0.177 s** | 0 B 载荷（含 64 KiB 读回），确认 `v3` 用时 2.196 s |
| 坏包 3 次 FWDGT 自动回滚 | — | 65,536 B | — | — | REBOOT 后 **21.965 s** 自动恢复 `v3` (`CONFIRMED`) |
| 手动 `CMD_ROLLBACK` | — | — | — | — | REBOOT 后 **0.691 s** 从 BACKUP 恢复并确认 |

### 3.4 UART 与 USB → UART 跨通道接力实测（`USART0 PA9/PA10 @ 115200 8N1`）

| 测试场景（64 KiB 镜像） | 跳过块 | 实际线上载荷 | `CRC_MAP` | 耗时 | 说明 |
| :--- | :---: | ---: | ---: | ---: | :--- |
| UART ECHO 4 KiB（三次中位数） | — | 4,096 B | — | 392.9 ms | **10.2 KiB/s**（~90.7% 物理线利用率） |
| UART 全量冷擦写 + 64 KiB 严格读回（`v1`） | 0 / 16 | 65,536 B | — | 13.567 s | 写 6.262 s（10.22 KiB/s）+ 读回 6.355 s + COMMIT 47 ms，确认 2.524 s |
| **UART 跨版空口差分（`v1 → v2`）** | **15 / 16** | **4,096 B** | 23.7 ms | **0.539 s** | 较冷写提速 **13.4×**，确认 2.512 s |
| **UART 同版空口跳过（`v2 → v2`）** | **16 / 16** | **0 B** | 23.8 ms | **0.089 s** | 0 B 载荷，确认 2.502 s |
| **UART 50% 中断断点续传（`v4`）** | **8 / 16** | **32,768 B** | 23.7 ms | 10.035 s | 写 8 块中断后补后 8 块（3.580 s）+ 64 KiB 读回（6.365 s），确认 2.509 s |
| UART 手动 `CMD_ROLLBACK` | — | — | — | 2.516 s | REBOOT 后从 BACKUP 恢复 `v2` 并确认 |
| **USB → UART 跨通道接力续传（`v5`）** | **8 / 16** | USB 32 KiB + UART 32 KiB | 23.7 ms | USB 0.722 s + UART 10.014 s | USB 写前 8 块 `ABORT`，UART 自动跳过前 8 块补后 8 块并 64 KiB 读回提交，重启后 USB/UART 同时确认 `CONFIRMED` |

---

## 4. 源码索引与接入步骤

| 路径 | 职责 |
| :--- | :--- |
| [`source/bl_stage.h`](../source/bl_stage.h) / [`source/bl_stage.c`](../source/bl_stage.c) | 链路无关接收会话层与 `CRC_MAP` 块指纹计算 |
| [`transports/usb-ota/ota_protocol.h`](../transports/usb-ota/ota_protocol.h) | USB OTA1 v1.2 + `0x0C CRC_MAP` 线协议定义 |
| [`transports/usb-ota/usb_ota_server.h`](../transports/usb-ota/usb_ota_server.h) / [`.c`](../transports/usb-ota/usb_ota_server.c) | 跨平台可复用 CherryUSB OTA1 服务 |
| [`transports/usb-ota/cherryusb_port_gd32f30x_fsdev/usb_dc_fsdev.c`](../transports/usb-ota/cherryusb_port_gd32f30x_fsdev/usb_dc_fsdev.c) | GD32F30x 适配版 CherryUSB `fsdev` 驱动 |
| [`transports/uart-ota/uart_ota_protocol.h`](../transports/uart-ota/uart_ota_protocol.h) / [`uart_ota_server.h`](../transports/uart-ota/uart_ota_server.h) / [`.c`](../transports/uart-ota/uart_ota_server.c) | 变长带 CRC32 串口帧协议与可复用串口 OTA 服务 |
| [`reference/GD32F303/`](../reference/GD32F303/) | GD32F303VET6 双通道参考实现（98 行 `bl_main.c`、FMC/BKP/FWDGT/时钟、USB/UART 胶水与 `0x08000200` API） |

**接入步骤**：

1. 加入 [`source/bl_core.c`](../source/bl_core.c)、[`source/bl_crc32.c`](../source/bl_crc32.c)、[`source/bl_stage.c`](../source/bl_stage.c)。
2. 按需加入 [`usb_ota_server.c`](../transports/usb-ota/usb_ota_server.c)（配合 CherryUSB）和/或 [`uart_ota_server.c`](../transports/uart-ota/uart_ota_server.c)（实现 `rx_pop / tx_write / system_reset`）。
3. 参考 [`reference/GD32F303/`](../reference/GD32F303/) 实现 `bl_layout_t` 与 `bl_port_ops_t`，在 `main()` 中先执行 `bl_core_boot()`，返回 `false` 时初始化 `bl_stage_t` 并轮询已挂载的传输服务。
