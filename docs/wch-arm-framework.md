# CH32-BL v1.2 平台约束与移植设计

适用平台为 CH32V307VCT6、CH32V467WEU6、CH585M、STM32F407VGT6 和 GD32F303VET6。本文描述 2026-12-21 的参考实现。

本文的固件下载与升级测试采用 USB OTA1 v1.2，并在 GD32F303 上同时验证了共享会话层 `bl_stage.c`、UART 帧传输与 `CRC_MAP` 跨通道断点续传（详见 [GD32F303 双通道与实机验证](gd32f303-dual-transport.md)）。三套 WCH 工程使用 USB HS，STM32F407 和 GD32F303 使用 USB FS。

移植时分别确定 Flash 的独立擦除范围、固件传输方式和复位后的状态保存机制，据此设计分区、下载流程和启动策略。

| 硬件约束 | 对应设计 | 移植时的检查点 |
|---|---|---|
| Flash 擦除会影响整个物理扇区 | APP、STAGING、BACKUP 和两份 META 分开占用擦除区 | 擦除任一区域都不能破坏另一区域 |
| 链路载荷、RAM 容量和 Flash 擦写粒度各不相同 | 按链路和缓冲区容量选择传输块大小，本文的 USB 流水线每块最多 4 KiB | 分别校验传输尾包、写入尾页和擦除边界 |
| 复位会中断安装，试跑 APP 也可能无法启动 | 双 META 记录进度，BACKUP 保存旧镜像，IWDG 限制单次试跑时间 | 区分首次安装、断电续装、试跑确认和回滚 |
| 启动入口、中断控制器和复位保持寄存器随芯片变化 | 公共核心通过布局参数和端口回调访问硬件 | 在目标平台验证中断交接、复位标志和 APP 跳转 |

## 1. 框架边界

[公共核心](../source/bl_core.c) 实现启动决策、镜像校验、META 管理和槽间复制逻辑。**STM32F407 和 GD32F303 直接链接公共核心**；三套 WCH 参考实现各自编译本地的 `run_boot_fsm()`、`copy_slot()` 和 `ota_meta.c`。五套实现共享协议和状态定义，修改其中一份状态机时，其他实现需同步核对。

| 平台 | 启动入口 | 构建与设备端 USB |
|---|---|---|
| CH32V307 | [bl_main.c](../reference/CH32V307/bl_main.c) → `run_boot_fsm()` | RISC-V GCC，CherryUSB `port/ch32/ch32hs` |
| CH32V467 | [bl_main.c](../reference/CH32V467/bl_main.c) → `run_boot_fsm()` | RISC-V GCC，CherryUSB `port/wch/usbhs` |
| CH585 | [bl_main.c](../reference/CH585/bl_main.c) → `run_boot_fsm()` | RISC-V GCC，CherryUSB `port/ch32/ch58x` |
| STM32F407 | [bl_main.c](../reference/STM32F407/bl_main.c) → `bl_core_boot()` | Keil ARMClang 6.22、MicroLIB，CherryUSB `port/dwc2` |
| GD32F303 | [bl_main.c](../reference/GD32F303/bl_main.c) → `bl_core_boot()` | Keil ARMClang 6.22、MicroLIB，CherryUSB `port/fsdev` |

[bl_port.h](../source/bl_port.h) 定义两组接口。`bl_layout_t` 描述各槽地址、容量、镜像与 META 标识、擦写参数和试跑次数。`bl_port_ops_t` 提供 9 个回调，覆盖 Flash 读、擦、写，启动请求和救援引脚，崩溃计数读写，试跑看门狗和 APP 跳转。新平台可从 [布局模板](../template/bl_config.h) 和 [端口模板](../template/bl_port.c) 开始，完整接线示例见 [F407 端口](../reference/STM32F407/f407_bl_port.c) 与 [GD32F303 端口](../reference/GD32F303/gd32_bl_port.c)。

下载阶段由链路无关的 [接收会话层](../source/bl_stage.c) 统一封装（`bl_stage_begin / write / read / crc_map / commit / rollback`），全路径通过 `port->flash_read()` 访问存储以同时兼容片内与外置 Flash。上层传输仅需做极薄的收发封装：
- **USB 传输**：[usb_ota_server.c](../transports/usb-ota/usb_ota_server.c) 封装全部 OTA1 v1.2 命令（含 `0x0C CRC_MAP` 空口差分/断点续传）与 CherryUSB 双缓冲流水线，无任何芯片头文件依赖；
- **UART / RS485 传输**：[uart_ota_server.c](../transports/uart-ota/uart_ota_server.c) 以 `0x55 0xAA` 变长带 CRC32 帧复用同一命令语义与 `bl_stage_t` 实例，可与 USB 在同一 Bootloader 中共存；
- **重型无线/网络链路（4G-DTU / BLE / ETH）**：无需放入 BL，可在 APP 后台调用 `bl_stage_write()` 写入 `STAGING`，收完调用 `bl_stage_commit()` 并软复位，由 `bl_core_boot()` 接管安装、试跑与回滚。

[GD32F303 的 `bl_main.c`](../reference/GD32F303/bl_main.c) 采用 98 行双通道入口（USB FS + USART0 共享同一 `bl_stage_t`）；其余四套参考实现使用各自的 `bl_main.c`。

## 2. Flash 布局与擦写策略

### 2.1 WCH 的 4 KiB 擦除区

三套 WCH 实现均预留 32 KiB BL，按 256 B 组织写入，按 4 KiB 比较和擦除。每个数据槽独立容纳一份完整镜像。下表给出参考工程使用的地址偏移，容量按单槽计算。

| 平台 | 单槽 | APP | STAGING | BACKUP | META0 / META1 | 镜像 / META 标识 |
|---|---:|---|---|---|---|---|
| [CH32V307](../reference/CH32V307/ota_meta.h) | 48 KiB | `0x08000` | `0x14000` | `0x20000` | `0x2E000` / `0x2F000` | `37AP` / `37AM` |
| [CH32V467](../reference/CH32V467/ota_meta.h) | 128 KiB | `0x08000` | `0x28000` | `0x48000` | `0x7E000` / `0x7F000` | `47AP` / `47AM` |
| [CH585](../reference/CH585/ota_meta.h) | 128 KiB | `0x08000` | `0x28000` | `0x48000` | `0x6E000` / `0x6F000` | `58AP` / `58AM` |

CH585 的 448 KiB CodeFlash 在 BACKUP 末尾与 META0 之间保留 24 KiB。两份 META 各占一个 4 KiB 擦除区，模板中的 `BL_META_ERASE_BYTES` 为 `0x1000`。V307 的参考布局按 192 KiB Flash、32 KiB RAM 的配置下限规划，移植时以实际链接脚本和芯片配置为准。

**USB 下载阶段**，主机通过 `INFO` 查询 `OTA_CAP_SMART_WR`，再在 `BEGIN` 中选择是否启用 SMART。设备收到数据后逐块比较 STAGING，跳过内容相同的块。主机仍发送完整镜像，跳过块数表示节省的 STAGING 擦写量。

**安装阶段**，WCH 的 `copy_slot()` 比较源槽和目标槽，合并连续变化的扇区，再调用 `FLASH_ROM_ERASE` 和 `FLASH_ROM_WRITE`。末页不足 256 B 时由实现补齐。三套 BL 均启用 `BL_FAST_CRC`，采用 4 KiB SRAM 查表的 Slice-by-4 CRC32。CH585 还通过 `__HIGH_CODE` 将 CRC 计算函数放入 SRAM。

### 2.2 STM32F407 的非均匀扇区

天空星板使用 STM32F407VGT6，片内 Flash 为 1 MiB，SRAM 为 192 KiB。扇区 0–3 各 16 KiB，扇区 4 为 64 KiB，扇区 5–11 各 128 KiB。META 每次更新都需要擦除目标扇区，STAGING 每次全量下载都要擦除，因此优先为这两类写入分配较小的独立扇区。

| 区域 | 起始地址 | 逻辑容量 | 物理擦除范围 |
|---|---|---:|---|
| BL | `0x08000000` | 32 KiB | 扇区 0–1，各 16 KiB |
| META0 | `0x08008000` | 64 B 记录 | 扇区 2，16 KiB |
| META1 | `0x0800C000` | 64 B 记录 | 扇区 3，16 KiB |
| STAGING | `0x08010000` | 64 KiB | 扇区 4，64 KiB |
| APP | `0x08020000` | 64 KiB | 扇区 5，128 KiB |
| BACKUP | `0x08040000` | 64 KiB | 扇区 6，128 KiB |

**APP 和 BACKUP 各自所在扇区的后 64 KiB 必须随该槽保留。** 擦除任一槽会清除所在扇区的全部 128 KiB。分区校验应比较物理擦除范围，不能只比较镜像的起止地址。

[F407 布局](../reference/STM32F407/ota_meta.h) 采用 `F4AP` / `F4AM` 标识。`slot_size` 和 `erase_sector_bytes` 都设为 `0x10000`，使公共核心按一个逻辑槽比较。`meta_erase_bytes=0x4000` 单独指定 META 擦除长度，`erased_word=0xFFFFFFFF` 用于判断首字是否为空。端口的 `f407_sector_info()` 根据实际地址确定物理扇区。

| 操作 | F407 设计 |
|---|---|
| 传输与搬运 | PIPE 每块最多 4 KiB。`bl_copy_slot()` 用 4 KiB 缓冲区逐段读写，复制缓冲区大小不随扇区增大 |
| 下载 SMART | STAGING 只有一个 64 KiB 扇区，无法独立擦除 4 KiB。设备不声明 `OTA_CAP_SMART_WR`，`BEGIN` 强制关闭下载差分 |
| 安装跳过 | 公共核心以 `smart=true` 调用槽复制。整段有效数据一致时可以跳过复制，任一段有差异时按物理扇区擦除 |
| Flash 编程 | `flash_page_bytes=256` 对应兼容页写。对齐数据按 32 位编程，未对齐部分及尾字节按 8 位编程。擦除前清除原 PSIZE 再选择 x16 |
| CRC32 | [bl_crc32.c](../source/bl_crc32.c) 使用 1 KiB 单表逐字节计算，与 WCH 的 Slice-by-4 实现兼容 |

### 2.3 GD32F303 的 2 KiB 均匀页

GD32F303VET6 的 512 KiB Flash 全部位于 Bank 0，物理擦除粒度为均匀 2 KiB（256 页），SRAM 为 64 KiB。与 STM32F407 的非均匀大扇区不同，小页结构允许三槽按 4 KiB（2 × 2 KiB 页）对齐并完整开启下载期与安装期 SMART 差分，同时两份 META 各仅需擦除一个 2 KiB 页，将 `COMMIT` 耗时压缩至 24–36 ms。

| 区域 | 起始地址 | 逻辑容量 | 物理擦除范围 |
|---|---|---:|---|
| BL | `0x08000000` | 32 KiB | 页 0–15（16 × 2 KiB） |
| APP | `0x08008000` | 128 KiB | 页 16–79（64 × 2 KiB） |
| STAGING | `0x08028000` | 128 KiB | 页 80–143（64 × 2 KiB） |
| BACKUP | `0x08048000` | 128 KiB | 页 144–207（64 × 2 KiB） |
| 未用 | `0x08068000` | 88 KiB | 页 208–251 |
| META0 | `0x0807E000` | 64 B 记录 | 页 252（2 KiB，页 253 预留） |
| META1 | `0x0807F000` | 64 B 记录 | 页 254（2 KiB，页 255 预留） |

[GD32F303 布局](../reference/GD32F303/ota_meta.h) 采用 `G3AP` / `G3AM` 标识，`slot_size=0x20000`、`erase_sector_bytes=0x1000`、`meta_erase_bytes=0x0800`、`erased_word=0xFFFFFFFF`。端口 [gd32_bl_port.c](../reference/GD32F303/gd32_bl_port.c) 拒绝擦写 `0x08000000–0x08007FFF` 保护 BL 区，编程按 32 位字（`REG32`）主循环写入，不足 4 B 的尾部回退为 16 位半字（`REG16`，奇数字节补 `0xFF`）。

### 2.4 新端口的擦写约定

`bl_meta_save()` 写入 64 B 记录，`bl_copy_slot()` 的末块可能短于擦除块或编程页。端口负责将请求映射到允许的擦除范围，并满足硬件的地址对齐和写入长度要求。`meta_erase_bytes` 为 0 时核心使用 `erase_sector_bytes`。布局中填写 `flash_page_bytes` 后，端口仍需自行处理写入尾页。

设计更大槽位时，每次擦除都要保护已写入的数据。例如同一个 128 KiB 扇区若被分成两个 64 KiB 复制块，第二次擦除会清掉第一块。当前 F407 每槽只有一个 64 KiB 复制块，扩大槽位前须重新核对复制步长与物理扇区边界。

## 3. 复位、启动与镜像确认

### 3.1 掉电后如何选择镜像

[镜像与 META 格式](../source/bl_image.h) 在五个平台上均采用 64 B 记录。镜像头位于各槽起点加 `0x200`，其中的 `app_base` 始终指向 APP 的运行地址。校验 STAGING 或 BACKUP 时也使用这个地址。计算镜像 CRC32 时将头内的 CRC 字段置零。

两份 META 分别占用独立擦除区。核心校验 magic 和 CRC32，用有符号序号差选择较新的有效记录，按 `next_seq & 1` 选页，写后回读比对。这样在写入新记录期间，上一份完整记录仍可用于恢复。

公共核心先加载 META 并校验三个槽，再读取启动请求和救援引脚。启动请求和救援引脚可以阻止跳入 APP；待安装或待回滚的处理仍可能执行。

| 持久状态 | 启动决策 |
|---|---|
| `CONFIRMED`（0） | APP 有效且没有强制停留请求时，更新崩溃计数并跳转。连续未清零的计数达到 3 时停留在 BL |
| `PENDING_INSTALL`（1） | 校验 STAGING 的长度和 CRC。若旧 APP 有效且 BACKUP 与其不一致，先备份并校验，再保存 `INSTALLING` |
| `INSTALLING`（2） | 从 STAGING 继续安装。跳过旧 APP 备份步骤，避免用中断安装后不完整的 APP 覆盖有效 BACKUP |
| `TRIAL`（3） | 最多试跑 3 次。每次跳转前递减并保存剩余次数，启动 IWDG。APP 自检通过后调用 `Ota_ConfirmBootIfTrial()` 确认 |
| `ROLLING_BACK`（4） | 恢复并校验 BACKUP，成功后回到 `CONFIRMED`。备份不可用或恢复失败时停留在 BL |

STAGING 与待安装记录不匹配时，公共核心记录 CRC 错误并回到 `CONFIRMED`，不会继续用该镜像覆盖 APP。最终能否跳转仍由 APP 校验结果决定。CRC32 检测数据损坏，当前格式不提供固件签名验证或版本防降级。

**实现差异。** 公共核心、V307 和 CH585 在需要备份但复制或校验失败时中止安装。[V467 的独立状态机](../reference/CH32V467/bl_main.c) 在这条路径上仍可能继续安装，且未检查多处关键 `Ota_MetaSave()` 的返回值。评估掉电恢复能力时应分别验证这些分支。

### 3.2 复位保持与试跑限制

| 平台 | BL 时钟配置 | 跨复位状态 | 救援入口 | 单次 IWDG 估计时间 |
|---|---:|---|---|---:|
| CH32V307 | 144 MHz HSE | BKP 寄存器 | PA0 拉低 | 6.55 s |
| CH32V467 | 200 MHz HCLK，APP 可用 240 MHz | BKP 寄存器 | PA0 拉低 | 6.55 s |
| CH585 | 62.4 MHz | `R8_GLOB_RESET_KEEP` 的 8 个保持位 | PB22 拉低 | 8.19 s |
| STM32F407 | 168 MHz | `RTC_BKP0R`，标识 `0x46340000` | 软件启动请求，按键回调恒为 false | 8.19 s |
| GD32F303 | 120 MHz（IRC8M）+ 48 MHz（IRC48M+CTC） | `BKP_DATA0`（`0x33F3`）+ `BKP_DATA1` | 软件启动请求，按键回调恒为 false | 6.55 s |

保持寄存器用于启动请求、试跑标记和崩溃计数。持久安装状态保存在 Flash META。F407 试跑使用 `PR=4`、`RLR=4095`，按 32 kHz LSI 和 64 分频估算。实际超时取决于低速时钟。APP 应在关键自检通过后确认，主动请求升级时调用 `Ota_RebootToBootloader()`。

### 3.3 F407 启动与 APP 接口

- **时钟与启动。** [启动文件](../reference/STM32F407/f407_startup.c) 使用 `__initial_sp=0x20020000`，由 `Reset_Handler` 调用 `f407_bl_clock_init()` 后进入 `__main()`。HSI 16 MHz 经 PLL M=8、N=168、P=2、Q=7 产生 168 MHz 系统时钟和 48 MHz USB 时钟，Flash 使用 5 个等待周期。Keil 工程 `F407_BL.uvprojx` 采用 MicroLIB，`f407_bl.sct` 限制 BL 为 32 KiB。
- **擦除等待。** 端口对 BSY 轮询设置次数上限，超限返回 `-3`。表达式 `20000000U * (SystemCoreClock / 16000000U)` 先做整数除法。变量为 168 MHz 时上限是 2 亿次，为 16 MHz 时是 2000 万次。次数不能直接换算成固定毫秒数。
- **运行时核对。** 时钟初始化早于 C 运行库的数据段初始化。现有 MAP 和 HEX 显示 `SystemCoreClock` 的加载初值为 16 MHz，可能覆盖启动阶段写入的 168 MHz。应在 `main()` 入口核对变量和硬件时钟，再判断实际轮询上限。
- **APP 调用约定。** 测试工程通过 `--keep=*Ota_ConfirmBootIfTrial*` 和 `--keep=*Ota_RebootToBootloader*` 保留 [确认与重启函数](../reference/STM32F407/f407_ota_meta.c)。当前测试 APP 直接调用 `0x0800024D` 和 `0x08000315`。这两个地址属于本次链接结果，重新链接 BL 后需对照 MAP 更新 APP 并重新封装。

### 3.4 GD32F303 启动与固定地址 APP 接口

- **无晶振依赖时钟。** [启动文件](../reference/GD32F303/gd32_startup.c) 使用 `__initial_sp=0x20010000`，由 `Reset_Handler` 调用 `gd32_bl_clock_init()` 后进入 `__main()`。系统时钟采用 `IRC8M/2 × 30 = 120 MHz`（开启 PMU `LDOVS` 高压档与 High-Drive 模式），`main()` 入口显式恢复 `SystemCoreClock = 120000000UL` 避免被 C 运行库 `.data` 初始化覆盖。
- **调试器复位拦截保护。** Keil `UV4 -f` 烧录后可能在 `CoreDebug->DEMCR` 中遗留 `VC_CORERESET`（bit0），导致首次 `NVIC_SystemReset()` 停在 `Reset_Handler`。`gd32_bl_clock_init()` 入口主动清除该位，确保下载后无需断电即可执行完整软件复位升级链。
- **固定地址、零 `.bss` 依赖的 BL API 表。** 与 F407 硬编码链接地址不同，[gd32_ota_meta.c](../reference/GD32F303/gd32_ota_meta.c) 通过分散加载脚本将 `gd32_bl_api_t`（魔数 `G3BL`）固定放在 `0x08000200`。其中 `Ota_ConfirmBootIfTrial()` 采用纯栈式 CRC32 与 META 读写，不触碰 BL 的静态 `.bss`（`block_buf` / `crc_table`），任何 APP 重编 BL 后均无需修改调用地址，且不会破坏 APP 自身 SRAM。

## 4. 可选传输示例：USB OTA1 与设备识别

五个平台使用 CherryUSB 设备栈和 Windows WinUSB，VID 均为 `0xFFFE`。普通命令请求长 512 B，基础响应长 64 B，Bulk OUT 为 `0x02`，Bulk IN 为 `0x83`。端点最大包长由实际枚举速度决定，FS 可以用多个包完成同一条命令。

| 平台 | USB 模式 / Bulk 最大包 | PID（BL / APP） | 确认结果的观测方式 |
|---|---|---|---|
| CH32V307 | HS 480 Mb/s / 512 B | `0308` / `0307` | APP 重新枚举后读取 `USB_STATS` |
| CH32V467 | HS 480 Mb/s / 512 B | `0468` / `0467` | 放大镜 APP 返回 `USB_STATS` |
| CH585 | HS 480 Mb/s / 512 B | `0586` / `0585` | `example_ota` 演示 APP 返回 `USB_STATS` |
| STM32F407 | FS 12 Mb/s / 64 B | `0408` / 测试 APP 无 USB | 测试 APP 回到 BL，读取 `INFO` 核对状态与 CRC |
| GD32F303 | FS 12 Mb/s / 64 B | `0303` / 测试 APP 无 USB | 测试 APP 通过 `0x08000200` API 确认并回到 BL，读取 `INFO` 核对状态与 CRC |

### 4.1 命令与缓冲区

- `WRITE` 保留 256 B 兼容写入。`BLK_BEGIN` 采用命令和数据分两步发送的 4 KiB 同步块写入方式。
- `PIPE_BEGIN` 启动双缓冲流水线。每块使用 20 B 头和最多 4096 B 数据，必要时追加 4 B 填充以短包结束传输。设备校验接收数据，写入 STAGING 后再核对 Flash CRC32。两个缓冲槽允许提前接收下一块，实际重叠程度取决于 USB 控制器和 Flash 操作期间的中断响应。
- `ECHO` 用于不写 Flash 的传输自检。`READ` 用于逐字节读回。`COMMIT` 校验完整镜像并保存待安装状态，`REBOOT` 触发重启。主机根据 `INFO` 返回的能力位选用写入模式。

### 4.2 F407 全速设备与 WinUSB

天空星板通过 PA11/PA12 连接片内 OTG_FS。[DWC2 配置](../reference/STM32F407/f407_usb_glue.c) 选用 FS PHY，关闭设备 DMA，通过 `OTG_FS_IRQHandler` 分发中断。[兼容头](../reference/STM32F407/f407_usb_compat.h) 将该实现使用的中断接口映射到 NVIC。

[设备描述符](../reference/STM32F407/bl_desc.c) 采用本板已验证的 `bcdUSB=0x0210`、BOS 和 MS OS 2.0 描述符组合。CherryUSB v1.5.2 配置中的 `CONFIG_USB_HS` 用于编入 Device Qualifier 和 Other-Speed 处理分支，实际枚举结果为 `HS=False`。三个 WCH 工作工程的 `common/usb_version.h` 均声明 v1.7.0，控制器移植文件的来源版本需单独记录。

F407 BL 复用 CH585 的接口 GUID `{6D6889B8-293B-4663-BB47-C5DD42360586}`，主机应同时核对 VID/PID。当前 F407 测试脚本的 BL 匹配值为 `0408`，APP 匹配值仍指向 CH585 的 `0585`。多板连接时应避免向 CH585 APP 发送 F407 的切换请求。

### 4.3 GD32F303 全速设备（fsdev）与免晶振时钟

GD32F303VET6 通过 PA11/PA12 连接片内 USBD（基址 `0x40005C00`，512 B PMA 位于 `0x40006000`，`CONFIG_USBDEV_FSDEV_PMA_ACCESS=2`）。[USB 胶水](../reference/GD32F303/gd32_usb_glue.c) 启用内部 48 MHz 振荡器 `IRC48M` 并开启 `CTC` 锁相至 USB 1 kHz SOF 自动微调，使 USB 免驱枚举不受板载外部晶振频率限制。针对固定 1.5 kΩ D+ 上拉电阻，初始化与反初始化前将 PA12 推挽拉低 15 ms 再切回浮空输入，确保复位后 Windows 稳定重枚举。

[设备描述符](../reference/GD32F303/bl_desc.c) 使用 `bcdUSB=0x0210`、BOS 与 MS OS 2.0 描述符，绑定独立接口 GUID `{6D6889B8-293B-4663-BB47-C5DD42360303}`（`VID=0xFFFE, PID=0x0303, Serial=G303-BL01`）。配套的 [GD32F30x fsdev 端口](../transports/usb-ota/cherryusb_port_gd32f30x_fsdev/usb_dc_fsdev.c) 在 CherryUSB v1.5.2 原版 `port/fsdev/usb_dc_fsdev.c` 基础上做了两处条件适配：屏蔽 GD32F30x 不存在的 `USB->BCDR` 写操作，以及移除 `USB_ISTR_SUSP` 中 `FRES` 后死等 `ISTR_RESET` 的 STM32L0/F0 规避代码。

## 5. USB 测试条件下的实测结果

写入速度按镜像字节数除以 1024 和写入阶段秒数计算。全量下载的 BEGIN 擦除、严格读回、COMMIT 和重启分别计时。各板镜像大小、起始状态和确认方式不同，表中总时间仅适用于各自场景。

### 5.1 WCH 参考工程

| 指标 | CH32V307 | CH32V467 | CH585 |
|---|---:|---:|---:|
| BL / 测试 APP（B） | 15,464 / 37,116 | 16,040 / 60,672 | 15,736 / 13,956 |
| ECHO 32 KiB（ms） | 6.5 | 5.89 | 11.02（三次中位数） |
| ECHO（KiB/s） | 4,940.7 | 约 5,437.4 | 2,903.4 |
| 全量 PIPE 写入（KiB/s） | 163.7 | 266.5 | 146.0 |
| 严格读回（KiB/s） | 13,415.5 | 约 15,462.4–16,281.6 | 1,644.1 |
| 全量升级，含切入 BL 和 APP 上线 | 1.22 s | 1.28 s，已连接 BL 时为 1.01 s | 0.843 s |
| 同版 SMART | 0.85 s，跳过 10/10 块 | 0.79 s，跳过 15/15 块 | 0.727 s，跳过 4/4 块 |
| 跨版 SMART | 0.92 s，跳过 9/10 块 | 1.16 s | 正向 0.801 s，反向 0.929 s，均跳过 3/4 块 |

### 5.2 F407 分区与编程宽度

F407 的 BL 链接占用为 24,376 B（Code 23,490 B、RO 866 B、RW 20 B）。下表使用 64 KiB 测速镜像和 PIPE 模式，按硬件配置列出测量值。计时到收到 REBOOT 应答为止，`wait_app=False`，不含后续安装、试跑和回滚。

| 编程宽度 | META / STAGING 所在扇区 | 擦除 | 写入 / 写速 | 读回 | COMMIT | 总计 |
|---|---|---:|---:|---:|---:|---:|
| 8 位 | 128 / 128 KiB | 1.941 s | 0.986 s / 64.9 KiB/s | 0.094 s | 2.043 s | 5.067 s |
| 32 位 | 16 / 128 KiB | 2.030 s | 0.302 s / 211.8 KiB/s | 0.0866 s | 0.221 s | 2.643 s |
| 32 位 | 16 / 64 KiB | 0.731 s | 0.304 s / 210.3 KiB/s | 0.0882 s | 0.266 s | 1.393 s |

在 16 KiB META、64 KiB STAGING 布局下，擦除与 COMMIT 合计约占 PIPE 总时间的 71.6%。同一布局下，4 KiB 同步块写耗时 1.401 s，256 B 页写耗时 1.531 s。PIPE 严格读回为 725.4 KiB/s，32 KiB ECHO 为 51.0 ms、627.6 KiB/s。各配置为单次记录，表中同时变化的参数不能据此单独归因。

### 5.3 F407 确认与回滚

测试 APP 镜像经封签补齐至 64 KiB，在偏移 `0x200` 写入 F4AP 头，运行基址为 `0x08020000`。通过 BL 的 `INFO` 读取状态、APP CRC 和 BACKUP CRC，区分试跑失败、回滚完成和新 APP 已确认。

| 镜像 | 版本 / CRC32 | 验证目的 |
|---|---|---|
| `f407_fw_v1.bin` | `0x04070100` / `0xB8DD3E9D` | 随机数据测速镜像，不执行确认 |
| `f407_fw_good.bin` | `0x04070200` / `0xED221384` | `F407_APP.uvprojx` 编译 `app_good.c`，启动后确认并请求回到 BL |
| `f407_fw_bad.bin` | `0x04070300` / `0x6D5643E9` | `F407_APP_BAD.uvprojx` 编译 `app_bad.c`，头和 CRC 有效，启动后保持死循环 |

| 起始条件与操作 | 观测结果 | 耗时 |
|---|---|---:|
| EMPTY，PIPE 下载 v1，无有效备份 | 3 次试跑超时，进入 `ROLLING_BACK` 并停留 BL | 27.2 s |
| 从 `ROLLING_BACK` 下载 good | 回到 BL，状态为 `CONFIRMED` | REBOOT 应答后 4.327 s，下载流程另计 1.208 s |
| 已有 good，4 KiB 同步块写入 v1 | 3 次试跑后恢复 good | 30.3 s |
| 已有 good，256 B 页写入 v1 | 3 次试跑后恢复 good | 28.9 s |
| 已有 good，下载 bad | 3 次试跑后恢复 good，状态为 `CONFIRMED` | REBOOT 应答后 28.350 s，含下载 29.586 s |

回滚测试结束时 APP 与 BACKUP 均有效，CRC32 均为 `0xED221384`。这些记录覆盖看门狗复位、确认和回滚。安装中途切断电源、META 写入中断等场景需要另行记录实机结果。

### 5.4 GD32F303 双通道测速、差分、续传与回滚

GD32F303 的 USB + UART 双通道 BL 链接占用为 **18,420 B**（Code 17,634 B、RO 766 B、RW 20 B，ZI 33,172 B；导出 `.bin` 含向量表对齐至 `0x200` 为 18,720 B）。实机测试使用 64 KiB（`65,536 B`）封签镜像并开启严格逐字节读回，全程 0 错包 / 0 重传。USB ECHO 32 KiB 为 **58.72 ms（544.9 KiB/s）**。

USB FS 写入模式与 `CRC_MAP` 空口差分 / 断点续传实测：

| 测试场景（64 KiB + 严格读回） | 跳过块 | 实际线上载荷 | `CRC_MAP` | 至 REBOOT 应答 | 备注 |
|---|---:|---:|---:|---:|---|
| PIPE 空片冷擦写（`v1`） | 0 / 16 | 65,536 B | — | **1.120 s** | 写速 115.7 KiB/s，确认 1.581 s |
| PIPE 脏片冷擦写 | 0 / 16 | 65,536 B | — | 1.596 s | 写速 116.1 KiB/s |
| 4 KiB 同步块（脏片） | 0 / 16 | 65,536 B | — | 1.620 s | 写速 111.5 KiB/s |
| 256 B 兼容页写（脏片） | 0 / 16 | 65,536 B | — | 1.752 s | 写速 88.2 KiB/s |
| 设备端 4 KiB SMART（跨版 `v1 → v2`） | 15 / 16 | 65,536 B | — | 0.353 s | 确认 `v2` 用时 0.845 s |
| `CRC_MAP` 跨版空口差分（`v1 → v2`） | 15 / 16 | **4,096 B** | 9.6 ms | **0.270 s** | 节省 93.75% 流量，确认 1.744 s |
| `CRC_MAP` 50% 中断断点续传（`v3`） | 8 / 16 | **32,768 B** | 9.5 ms | **0.904 s** | 写 8 块 `ABORT` 后补传后 8 块并确认上线 |
| `CRC_MAP` 同版空口跳过（`v3 → v3`） | 16 / 16 | **0 B** | 9.6 ms | **0.177 s** | 0 B 载荷，含 64 KiB 全量读回 |
| 坏包 3 次 FWDGT 自动回滚（`bad → v3`） | — | 65,536 B | — | 21.965 s（REBOOT 后） | 3 次约 6.55 s 超时后恢复 `v3` 并确认 `CONFIRMED` |
| 手动 `CMD_ROLLBACK` | — | — | — | 0.691 s（REBOOT 后） | 从 `BACKUP` 恢复并确认 `CONFIRMED` |

同板 **UART 实机验证（`USART0 PA9/PA10 @ 115200 bps`）**与 **USB → UART 跨通道接力续传**：

| 测试场景（UART 115200 bps，64 KiB） | 空口跳过 | 实际传输载荷 | `CRC_MAP` | 至 REBOOT 应答 | 备注 |
|---|---:|---:|---:|---:|---|
| UART ECHO 4 KiB（三次中位数） | — | 4,096 B | — | 392.9 ms | **10.2 KiB/s**（~90.7% 物理线利用率） |
| UART 全量冷擦写 + 64 KiB 严格读回（`v1`） | 0 / 16 | 65,536 B | — | 13.567 s | 写 6.262 s（10.22 KiB/s）+ 读回 6.355 s + COMMIT 0.047 s |
| UART 跨版空口差分（`v1 → v2`） | 15 / 16 | **4,096 B** | 23.7 ms | **0.539 s** | 较冷写提速 **13.4×**，确认 2.512 s |
| UART 同版空口跳过（`v2 → v2`） | 16 / 16 | **0 B** | 23.8 ms | **0.089 s** | 0 字节载荷，确认 2.502 s |
| UART 50% 中断后断点续传（`v4`） | 8 / 16 | **32,768 B** | 23.7 ms | 10.035 s（含 64 KiB 读回） | 写 8 块中断后补后 8 块并确认上线 |
| UART 手动 `CMD_ROLLBACK`（`v4 → v2`） | — | — | — | 2.516 s（REBOOT 后） | 从 BACKUP 恢复 `v2` 并确认 `CONFIRMED` |
| **USB → UART 跨通道接力续传（`v5`）** | **8 / 16** | USB 32 KiB + UART 32 KiB | 23.7 ms | USB 0.722 s + UART 10.014 s（含读回） | USB 写前 8 块中断，UART 自动跳过前 8 块补后 8 块并提交，重启后双通道同时核对 `CONFIRMED` |

## 6. 移植验收清单

- [ ] 对照物理扇区表检查 BL、三槽和双 META 的擦除范围。核对地址使用绝对地址还是 Flash 偏移，并确认保护区与保留区边界。
- [ ] 同步链接脚本、`ota_meta.h`、端口布局、主机工具和打包脚本中的 APP 基址、槽容量与 magic。布局变更后重新封装镜像。
- [ ] 验证不足一页的尾段、跨扇区复制、目标区读回、写入失败返回值，以及 C 运行库初始化后的时钟变量和擦除等待上限。
- [ ] 在选定的传输链路上验证完整接收、传输中断和校验失败。仅在镜像校验通过且待安装状态保存成功后触发安装。
- [ ] 使用 USB OTA1 / UART 传输时，核对端点或波特率、设备匹配和 `INFO` 能力位（含 `SMART` / `CRC_MAP`）。分别验证 ECHO、全量写、严格读回、空口差分与中断后 `CRC_MAP` 断点续传；USB FS 下读取 `CRC_MAP` 须按精确回包长度 `64 + count × 4` 读取避免满包等待 ZLP。
- [ ] 验证首次启动、主动进入 BL、试跑确认、试跑次数耗尽、有无有效备份两种回滚路径，以及安装中断后的续装。
- [ ] F407 重链接后核对测试 APP 的入口地址。烧录前确定允许擦除的扇区和需要保留的镜像、META 与用户数据。全片擦除会清除这些内容，不作为常规升级步骤。该板可通过 BOOT0 与复位进入 USB DFU（`0483:DF11`）。
- [ ] 记录镜像大小、起始状态、跳过块数、重试次数和计时终点，分别报告下载与启动确认耗时。

## 7. 仓库源码与文档索引

| 模块 | 路径 | 说明 |
|---|---|---|
| 项目总览 | [README.md](../README.md) | 设计理念、全平台实测总表与快速上手 |
| GD32F303 专题 | [gd32f303-dual-transport.md](gd32f303-dual-transport.md) | `bl_stage`、`CRC_MAP`、USB/UART 双传输与 GD32F303 实机测试清单 |
| 公共核心 | [source/](../source/) | `bl_core.c`、`bl_stage.c`、`bl_crc32.c`、`bl_image.h`、`bl_port.h` |
| 移植模板 | [template/](../template/) | 新平台分区配置 `bl_config.h` 与端口回调模板 `bl_port.c` |
| USB 传输层 | [transports/usb-ota/](../transports/usb-ota/) | OTA1 v1.2 协议头、`usb_ota_server.c` 及 CH585 / GD32F30x 控制器适配 |
| UART 传输层 | [transports/uart-ota/](../transports/uart-ota/) | `0x55 0xAA` 串口帧协议头与可复用 `uart_ota_server.c` |
| 平台参考实现 | [reference/](../reference/) | [CH32V307](../reference/CH32V307/)、[CH32V467](../reference/CH32V467/)、[CH585](../reference/CH585/)、[STM32F407](../reference/STM32F407/)、[GD32F303](../reference/GD32F303/) |
