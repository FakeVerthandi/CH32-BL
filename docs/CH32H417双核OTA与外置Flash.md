# CH32H417 双核 Bootloader 与外置 CherryFlash USB OTA

本文说明 [CH32H417 参考实现](../reference/full/CH32H417/) 的双核存储分离架构、内存分区、6 状态机与双核原子提交协议，以及芯片级硬件注意事项与参考性能数据。

## 1. 架构概览与设计边界

[![CH32H417 双核片内外分离存储与 SRAM 交接架构](assets/ch32h417-dual-core-architecture.png)](assets/ch32h417-dual-core-architecture.png)

CH32H417 包含 **QingKe V3F** 与 **QingKe V5F** 两个 RISC-V 内核。双核 Bootloader 遵循以下四条硬件与架构边界：

1. **单核 XIP 启动**：冷复位后仅 V3F 在片上 Flash `0x0000_0000`（32 KiB 槽）直接 XIP 运行 Bootloader，BL 生命周期内**不唤醒 V5F**；所有片上 Flash 擦写均在单核 BL 上下文中执行，避免 V5F 运行期访问片上总线引发冲突。
2. **片上仅放运行态，外置 CherryFlash 承担 `STAGING` 与 `BACKUP`**：双核业务固件合计占用 384 KiB（V3F 128 KiB + V5F 256 KiB）。将 `STAGING` 与 `BACKUP` 下沉至 SPI1 外部 NOR Flash（基于 CherryFlash SFDP 自动识别，参考颗粒为 8 MiB `GD25Q64ESIG`）后，片上总分区完整落在 **480 KiB** 安全边界内，向上兼容 960 KiB 模式，并支持单核独立升级与双核原子升级/回滚。
3. **8 KiB 物理页对齐**：CH32H417 在 480 KiB 模式下片上页大小为 4 KiB，在 960 KiB 模式下为 **8 KiB**。所有片上分区（包括两份 Ping-Pong `META0`/`META1`）均按 **≥ 8 KiB** 对齐，确保两种容量模式下擦除任一区都不影响相邻区。
4. **双核联锁确认经由保留 SRAM 交接**：V3F 与 V5F 同时运行完成业务自检后，**不得在应用态擦写片上 `META`**。V3F 通过 [`Ota_ConfirmBootIfTrial()`](../reference/full/CH32H417/h417_bl_port.c) 向保留 SRAM 交接槽（`0x2017_EE00`）写入带 `META.seq` 绑定与 CRC32 的 `CONFIRM_REQ` 并软复位，重启后由单核 BL 将 `CONFIRMED` 持久化。

### 硬件外设映射

| 外设 / 资源 | 引脚与规格 | 在 BL 中的用途 |
|---|---|---|
| **USBFS (`PA11/PA12`)** | 全速 12 Mb/s，64 B 端点（`0x01 OUT / 0x82 IN`），`USBHSPLL 480 MHz / 10 = 48.000 MHz` | WinUSB 免驱 OTA 通道（`VID=0xFFFE, PID=0x0417`，GUID `{6D6889B8-293B-4663-BB47-C5DD42360417}`） |
| **SPI1 外置 Flash** | `PA4(CS) / PA5(SCK) / PA6(MISO) / PA7(MOSI)`，SFDP 探测 ≤ 10 MHz，运行 12.5 MHz | CherryFlash 驱动，承载 `STAGING_V3F/V5F` 与 `BACKUP_V3F/V5F`（支持 ≥ 1 MiB、4 KiB 扇区的通用 SFDP NOR） |
| **硬件救援键 (`SW4`)** | `PD2`（上拉输入，低电平有效） | 上电/复位时持续拉低 ≥ 300 ms 强制停留 USB BL |
| **状态指示灯** | `PB12(绿) / PB13(黄) / PB14(红)` | 黄慢闪=待机，绿常亮+黄闪=USB 已配置，绿黄交替=擦写搬运，绿常亮=跳转/提交完成，红黄交替=片上槽异常 |
| **跨复位交接槽** | 保留 SRAM `0x2017_EE00..0x2017_EEFF`（32 B `H417OtaHandoff_t`，魔数 `ATOH` + CRC32） | 替代独立备份寄存器，传递 `BOOT_REQ` / `TRIAL_MARK` / `CRASH_COUNT` / `CONFIRM_REQ` + `trial_seq` |

## 2. 内存与存储分区规划

### 2.1 片上 Code Flash（480 KiB 边界内，兼容 960 KiB）

| 分区 | 执行地址 (`0x00xx`) | 编程地址 (`0x08xx`) | 容量 | 说明 |
|---|---|---|---:|---|
| **BootLoader** | `0x0000_0000` | `0x0800_0000` | **32 KiB** | 纯 Flash XIP，端口写保护禁止擦写 `< 0x0000_8000` |
| **V3F APP 槽** | `0x0000_8000` | `0x0800_8000` | **128 KiB** | 含 `.app_meta`（`+0x200`） |
| **V5F APP 槽** | `0x0002_8000` | `0x0802_8000` | **256 KiB** | 含 `.app_meta`（`+0x200`），对应 V5F 唤醒入口 |
| **扩展保留区** | `0x0006_8000` | `0x0806_8000` | 48 KiB | 480 KiB 边界内预留 |
| **META0** | `0x0007_4000` | `0x0807_4000` | **8 KiB** | Ping-Pong 元数据页 0（8 KiB 对齐） |
| **META1** | `0x0007_6000` | `0x0807_6000` | **8 KiB** | Ping-Pong 元数据页 1（8 KiB 对齐） |

### 2.2 片上 896 KiB SRAM 隔离布局

[链接脚本 `Link_bl.ld`](../reference/full/CH32H417/Link_bl.ld) 将 BL 的 `.data`（含 `.data.ramcode`）、`.bss` 与 8 KiB 栈限定在 **`0x2014_0000 – 0x2017_DFFF`（248 KiB）**，与 V3F 启动搬运区及顶部交接/共享区互不重叠：

| SRAM 域 | 地址范围 | 容量 | 用途 |
|---|---|---:|---|
| **V5F ITCM / DTCM** | `0x200A_0000 – 0x200F_FFFF` | 384 KiB | V5F 运行期代码与数据（BL 不触碰） |
| **V3F RAM_CODE / RAM_LOAD** | `0x2010_0000 – 0x2012_01FF` | ~128.5 KiB | V3F 零等待代码与搬运区（BL 不占用） |
| **BL 运行期 RAM** | `0x2014_0000 – 0x2017_DFFF` | 248 KiB | BL `.data.ramcode` / `.data` / `.bss` / 8 KiB 栈（与 V3F 应用互斥） |
| **OTA 交接槽** | `0x2017_EE00 – 0x2017_EEFF` | 256 B | `H417OtaHandoff_t`（位于 BL 与应用 `.bss` 清零范围之外） |
| **顶部双核共享区** | `0x2017_EF00 – 0x2017_FFFF` | 4,352 B | 应用层双核共享缓冲（BL 不触碰） |

### 2.3 外部 SPI1 NOR Flash 分区（CherryFlash）

| 分区 | 外部 Flash 偏移 | 容量 | 说明 |
|---|---|---:|---|
| **STAGING_V3F** | `0x000000 – 0x01FFFF` | 128 KiB | V3F 升级包暂存槽 |
| **STAGING_V5F** | `0x020000 – 0x05FFFF` | 256 KiB | V5F 升级包暂存槽 |
| **BACKUP_V3F** | `0x080000 – 0x09FFFF` | 128 KiB | V3F 回滚备份槽 |
| **BACKUP_V5F** | `0x0A0000 – 0x0DFFFF` | 256 KiB | V5F 回滚备份槽 |
| **FACTORY_V3F / V5F** | `0x100000 – 0x15FFFF` | 128 + 256 KiB | 出厂兜底镜像预留（自动回滚读取 `BACKUP`） |

## 3. 镜像格式、6 状态机与双核交接

### 3.1 64 B 嵌入式镜像头（`+0x200`）

V3F（`0x0000_8200`）与 V5F（`0x0002_8200`）均在槽起点 `+0x200` 放置 64 B [`H417OtaImageHeader_t`](../reference/full/CH32H417/ota_meta.h)：
- `magic = 0x37313448`（`"H417"`）、`fmt_ver = 1`、`target_core`（`1=V3F / 2=V5F`）、`app_base`（`0x00008000` / `0x00028000`）、`image_size`、`image_crc32`（偏移 20，计算整段 IEEE CRC32 时将该 4 B 字段清零）、`fw_version`、`flags`、`target[32]`。
- [`Ota_CheckHeaderFields()`](../reference/full/CH32H417/h417_ota_meta.c) 除校验头字段外，还会解码槽首字指令，确认其为向镜像内部跳转的 RISC-V `jal x0, handle_reset`（`(first_word & 0xFFF) == 0x06F` 且前向目标位于 `[0x240, image_size)`）。

### 3.2 Ping-Pong 元数据与 6 状态机

[`H417OtaMeta_t`](../reference/full/CH32H417/ota_meta.h) 共 76 B（魔数 `OTAM`，包含 `seq`、双核三槽尺寸与 CRC32、`pending_mask` bit0=V3F / bit1=V5F、`tries_left` 和 `meta_crc32`），轮换写入 `META0`/`META1` 并在单页 256 B 编程后回读核对。

```text
CONFIRMED ──(COMMIT / COMMIT_PAIR)──▶ PENDING_INSTALL ──(双核备份 + 校验)──▶ INSTALLING
    ▲                                                                             │
    │ (SRAM CONFIRM_REQ + trial_seq 软复位由 BL 落盘)                (按 mask 安装 + 校验)
    │                                                                             ▼
    └─────────────────────────── TRIAL (tries_left=3, IWDG ~8s) ◀─────────────────┘
                                              │
                                    (3 次试跑超时 / 校验失败)
                                              ▼
                                        ROLLING_BACK ──(外部 BACKUP 还原)──▶ CONFIRMED

注：META 双页损坏或显式 ABORT(arg0=1) 中断安装/试跑/回滚时进入 RECOVERY，仅接受双核完整恢复或回滚。
```

关键原子性与掉电保护规则（实现于 [`bl_main.c`](../reference/full/CH32H417/bl_main.c)）：
- **备份先于擦写**：`PENDING_INSTALL` 阶段先预检外存源镜像（`preflight`），并对 **V3F 和 V5F 两个旧核**都完成备份绑定（即使只升级单个核，也保留同一代双核备份供手动双核回滚），完成后才持久化 `INSTALLING`。
- **掉电续装不覆盖备份**：进入 `INSTALLING` 后若中途断电，重启时跳过备份直接对尚未与源镜像一致的核执行擦除重装，不以残缺的片上镜像覆盖外存 `BACKUP`。
- **试跑看门狗与跳转交接**：每次 `TRIAL` 跳转前先递减 `tries_left` 并落盘 `META`，随后由 [`BlPort_JumpToV3fApp()`](../reference/full/CH32H417/h417_bl_port.c) 关闭 USBFS 与 SPI1、清空 PFIC 全部使能/挂起位和 `SysTick0`、复位 GPIO、**切回 HSI 并关闭 PLL/USBHSPLL**、开启 IWDG（`/128`、重载 `2500`，40 kHz LSI 标称约 8 s），最后触发 `Software_IRQn`，在 M 模式的 [`SW_Handler()`](../reference/full/CH32H417/bl_it.c) 中执行 `fence iorw, iorw; fence.i; jr 0x00008000`。

## 4. USBFS WinUSB 协议与进 BL 入口

[前台 OTA 服务 `h417_ota_server.c`](../reference/full/CH32H417/h417_ota_server.c) 与单核 USB OTA1 共用 `OTA1` 魔数、512 B 请求帧和 64 B 响应帧，扩展支持双核寻址与原子提交：

| 命令字 | 含义 | 双核适配说明 |
|---|---|---|
| `0x01 OTA_CMD_INFO` | 查询 BL 版本、片上容量（480K/960K）、页大小、外置 Flash 状态及双核 CRC/版本 | 返回 64 B `OtaUsbRsp_t`（含能力位 `DUAL_CORE`、`ATOMIC_PAIR`） |
| `0x02 OTA_CMD_BEGIN` | `arg0 = (core<<24) \| size`，`arg1 = expected_crc32` | `core=1(V3F) / 2(V5F)`，按 4 KiB 擦除对应外部 `STAGING` |
| `0x03 OTA_CMD_WRITE` | 单页 256 B 写入 | 写入当前会话外部 `STAGING` 并逐字节回读核对 |
| `0x08 OTA_CMD_BLK_BEGIN` | 4 KiB Burst 块写入（预检 RAM CRC32 + 外存写后回读） | 64 × 64 B FS 满包收齐后由 CherryFlash 编程 |
| `0x04 OTA_CMD_COMMIT` | 单核提交 | 要求另一片上核有效；已有未决事务时拒绝 |
| `0x0B OTA_CMD_COMMIT_PAIR` | 双核原子提交（先传 V3F 暂存，再传 V5F 暂存后调用） | `arg0/arg1` 传 V3F 长度与 CRC；一次性校验双槽并原子落盘 `META` |
| `0x05 OTA_CMD_REBOOT` | 断开 USBFS 并软复位 | 触发安装或启动流程 |
| `0x06 OTA_CMD_ROLLBACK` | 从外部 `BACKUP` 回滚（`arg0 = core_mask`） | 核对备份与持久化身份一致后落盘 `ROLLING_BACK` 并复位 |
| `0x07 OTA_CMD_ABORT` | `arg0=0` 中止 RAM 会话；`arg0=1` 显式取消未决状态 | `PENDING` 退回 `CONFIRMED`；中断 `INSTALLING/TRIAL/ROLLING_BACK` 进入 `RECOVERY` |
| `0x09 OTA_CMD_READ` | 回读任意片上/外置槽（`slot 0..5`，单次 ≤ 4 KiB） | 支持片上 V3F/V5F 与外置 STAGING/BACKUP 全 6 槽 |
| `0x0A OTA_CMD_ECHO` | 4 KiB 链路干跑自检（不写 Flash） | 检验 USBFS 吞吐与链路稳定性 |

**进入 Bootloader 的三种入口**：
1. 硬件救援键：上电/复位按住 `SW4 (PD2)` ≥ 300 ms；
2. 软件请求：应用层调用 `Ota_RebootToBootloader()` 写 SRAM `ATOH` 的 `BOOT_REQ` 并软复位；
3. 自动兜底：任一片上槽校验失败、连续 3 次启动崩溃未清零、或处于 `RECOVERY` 状态时自动停留 USB BL。

## 5. 硬件约束与移植注意事项

基于 CH32H417 硬件特性与芯片外设库行为，集成或二次移植时须严格遵守以下五项约束（均已在仓库参考实现中落位）：

| 模块 | 硬件特性 / 约束 | 端口处理方式与源码位置 |
|---|---|---|
| **USBFS `SETUP` 事务** | CH32H417 USBFS 收到 `TOKEN_SETUP` 时，`INT_ST.ENDP` 保持 `0x0F` 且硬件不会将 `RX_LEN` 更新为 `8`（与出厂 System ROM 行为一致） | 仅对 `OUT`/`IN` 事务执行端点索引与使能过滤；`TOKEN_SETUP` 分支不校验 `ENDP` 与 `RX_LEN`，直接从 `ep0_dma` 读取 8 B 提交协议栈（[`usb_dc_usbfs.c`](../transports/usb-ota/cherryusb_port_ch32h417_usbfs/usb_dc_usbfs.c)） |
| **双核 PFIC 中断分配** | 热复位后 `USBFS_IRQn (67)` 可能归属 V5F；芯片库 `core_riscv.h` 的 `NVIC_SetAllocateIRQ()` 会直接跳过 `IRQn > 31` 的外设中断 | 使能 `USBFS_IRQn` 前直接写寄存器 `NVIC->IALLOCR[(uint32_t)USBFS_IRQn] = Core_ID_V3F;`（[`h417_usb_glue.c`](../reference/full/CH32H417/h417_usb_glue.c)） |
| **V3F 计时与外置 Flash** | `MCYCLE`/`UCYCLE` 仅在 V5F 核实现，V3F 核上恒读 `0`，不可用于微秒超时计时 | `chry_spi_get_time_us()` 使用 V3F 专属 32 位 `SysTick0->CNT` 自由向上计数（HCLK 不分频，停表时自动续计）；外置 Flash 就绪判定基于 SFDP 容量（`≥ 1 MiB`）与 4 KiB 扇区几何参数，不绑定单一 JEDEC ID（[`chry_spi_port_ch32h417.c`](../reference/full/CH32H417/chry_spi_port_ch32h417.c)、[`h417_ext_flash.c`](../reference/full/CH32H417/h417_ext_flash.c)） |
| **纯 Flash XIP 片上擦写** | BL 在 Flash 中 XIP 运行，快速页编程（`PAGE_PG`）或页擦除期间 Flash 总线忙会阻断取指 | `erase_page_ram()` 与 `program_page()` 标记为 `.data.ramcode` 随 `.data` 搬入 `0x2014_0000+` SRAM 运行；函数体内全部寄存器操作内联展开、零 Flash 子函数调用（注意避免 `-msave-restore` 生成指向 Flash 的 `__riscv_save_*`），加锁后执行 `fence iorw, iorw; fence.i` 再返回（[`h417_bl_port.c`](../reference/full/CH32H417/h417_bl_port.c)） |
| **480K/960K 片上页擦除** | EVT 提供的 `FLASH_ROM_ERASE()` 在 480 KiB 模式下存在擦除长度计算缺陷，不可用于分区擦除 | 禁用 `FLASH_ROM_ERASE()`，由 `OtaFlash_EraseRange()` 根据 `FLASH_GetCapacity()` 动态取页长（4 KiB / 8 KiB）逐页擦除，并拒绝落入 `< 0x0000_8000` BL 保护区的请求（[`h417_bl_port.c`](../reference/full/CH32H417/h417_bl_port.c)） |

> **调试器烧录提示**：使用 OpenOCD 烧录时，默认 `-work-area-phys 0x20000000` 在 CH32H417 上不可写，需指向可用共享 SRAM（如 `0x20164000`）；另外全片擦除命令会同时清除后续 APP 槽，单刷 BL 时需按页/扇区操作。

## 6. 参考资源占用与性能数据

硬件环境：CH32H417 双核主控板 + 板载 `GD25Q64ESIG`（8 MiB SPI1 NOR，12.5 MHz）+ Windows 11 原生 WinUSB；工具链：`riscv-wch-elf-gcc`（`-march=rv32imac_zba_zbb_zbc_zbs_xw -Os`）。

| 项目 | 参考数据 |
|---|---|
| Bootloader 固件大小 | **27,672 B**（32 KiB 预留槽，占比 84.45%），运行期静态 RAM 约 24.3 KiB |
| USB 免驱枚举 | `CH32H417 OTA Bootloader`（`VID=0xFFFE, PID=0x0417`，`H417-OTA-BL01`），MS OS 2.0 自动绑定 WinUSB |
| WinUSB 4 KiB 链路自检（`ECHO` 32 KiB） | **0.21 s（154.4 KiB/s）**，0 错包 |
| 外置 Flash SFDP 识别 | `GD25Q64E`（8 MiB，4 KiB 扇区，256 B 页，SFDP 自动识别） |
| V3F 镜像写入 + 逐字节回读（69,032 B） | **3.54 s（19.1 KiB/s）**，回读 0 差异 |
| V5F 镜像写入 + 逐字节回读（81,480 B） | **4.18 s（19.0 KiB/s）**，回读 0 差异 |
| 双核原子提交（`CMD_COMMIT_PAIR`） | 软复位后自动将 V3F/V5F 安装至 `0x00008000` / `0x00028000`，`INFO` 复核双槽均有效且 CRC 一致 |

## 7. 端口源码索引

| 文件 | 路径 | 职责 |
|---|---|---|
| 布局与协议 | [ota_meta.h](../reference/full/CH32H417/ota_meta.h) | 片上/外置分区表、64 B `H417` 镜像头、76 B `OTAM` 元数据、32 B `ATOH` 交接槽与 USB 协议定义 |
| 内部总头 | [h417_bl.h](../reference/full/CH32H417/h417_bl.h) | 统一声明板级端口、外置 Flash、双核槽操作与 USBFS 胶水接口 |
| 启动状态机 | [bl_main.c](../reference/full/CH32H417/bl_main.c) | 6 状态双核启动决策（备份、续装、试跑、回滚、恢复）与 `main()` 入口 |
| 硬件端口层 | [h417_bl_port.c](../reference/full/CH32H417/h417_bl_port.c) | 400/100 MHz 时钟与 HSI 回退、LED/救援键、`.data.ramcode` 安全擦写、SRAM 交接槽、试跑 IWDG 与 V3F 跳转 |
| 元数据与槽操作 | [h417_ota_meta.c](../reference/full/CH32H417/h417_ota_meta.c) | 64 B 查表 CRC32、双核镜像头校验、Ping-Pong `META0/1` 及外置 Flash 备份/安装 |
| 外置 Flash 封装 | [h417_ext_flash.c](../reference/full/CH32H417/h417_ext_flash.c) | CherryFlash 探测、通用 SFDP 就绪判定与同步读写擦封装 |
| CherryFlash 端口 | [chry_spi_port_ch32h417.c](../reference/full/CH32H417/chry_spi_port_ch32h417.c) | CH32H417 SPI1 单线主机驱动与 `SysTick0` 微秒计时器 |
| USBFS 胶水与描述符 | [h417_usb_glue.c](../reference/full/CH32H417/h417_usb_glue.c)、[bl_desc.c](../reference/full/CH32H417/bl_desc.c)、[usb_config.h](../reference/full/CH32H417/usb_config.h) | `USBHSPLL/10` 时钟、PFIC V3F 中断路由、WinUSB 描述符与 CherryUSB 配置 |
| USBFS 控制器端口 | [usb_dc_usbfs.c](../transports/usb-ota/cherryusb_port_ch32h417_usbfs/usb_dc_usbfs.c) | CherryUSB `wch/usbfs` 适配（含 CH32H417 `TOKEN_SETUP` 处理与 `H417_UsbPartialOut`） |
| USB OTA 服务 | [h417_ota_server.c](../reference/full/CH32H417/h417_ota_server.c) | 双核 USBFS WinUSB OTA1 前台命令解析、4 KiB 块写回读与 `CMD_COMMIT_PAIR` |
| 启动与链接脚本 | [startup_bl.S](../reference/full/CH32H417/startup_bl.S)、[Link_bl.ld](../reference/full/CH32H417/Link_bl.ld)、[bl_it.c](../reference/full/CH32H417/bl_it.c)、[ch32h417_conf.h](../reference/full/CH32H417/ch32h417_conf.h) | V3F XIP 启动、`0x20140000` SRAM 隔离链接与 M 模式 `SW_Handler` 跳转 |
