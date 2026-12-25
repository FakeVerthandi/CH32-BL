/* BL618 (Ai-M61-32S) 硬件端口层：
 * - 早期初始化（TZC / PMP / T-Head MXSTATUS / I&D-Cache / CLIC）
 * - 系统时钟（40 MHz XTAL -> 320 MHz WiFiPLL）与 1 MHz MTimer
 * - Flash 读写擦（通过 Bouffalo Mask ROM / LHAL，写保护 < 0xA0010000）
 * - 跨复位保持槽（HBN_RAM @ 0x20010F00，避开 BootROM 占用的 HBN_RSV0..3）
 * - 硬件看门狗（TIMER WDT 1 kHz，6 s 硬件复位）与 APP 跳转
 */
#include "bl618_bl.h"
#include "ota_meta.h"
#include "bl_core.h"

#include "bflb_clock.h"
#include "bflb_core.h"
#include "bflb_flash.h"
#include "bflb_mtimer.h"
#include "bflb_sf_ctrl.h"
#include "bflb_sflash.h"
#include "bflb_wdg.h"
#include "bl616_clock.h"
#include "bl616_glb.h"
#include "bl616_hbn.h"
#include "rv_pmp.h"
#include "tzc_sec_reg.h"
#include <csi_core.h>
#include <string.h>

#define SF_CTRL_2_OFFSET        (0x70U)
#define SF_CTRL_SF_IF_BK2_MODE  (1U << 29)
#define SF_CTRL_SF_IF_BK2_EN    (1U << 30)

/* 跨复位保持槽标志位 */
#define KEEP_FLAG_BOOT_REQ      (1U << 0)

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint32_t flags;
    uint32_t crash_count;
    uint32_t crc32;
} bl618_keep_t;

#ifndef BL618_APP_BUILD
extern void bl618_uart0_isr(void);
#endif

/* ==================== 1. Early Startup Init (Runs in Flash .init_code) ==================== */
static const pmp_config_entry_t s_pmp_tab[8] __attribute__((section(".init_code.rodata"))) = {
    [0] = { .entry_flag = ENTRY_FLAG_ADDR_OFF },
    [1] = {
        .entry_flag = ENTRY_FLAG_ADDR_NAPOT | ENTRY_FLAG_M_MODE_L | ENTRY_FLAG_PERM_R | ENTRY_FLAG_PERM_W | ENTRY_FLAG_PERM_X,
        .entry_pa_base = 0x20000000UL, .entry_pa_length = PMP_REG_SZ_256M,
    },
    [2] = {
        .entry_flag = ENTRY_FLAG_ADDR_NAPOT | ENTRY_FLAG_M_MODE_L | ENTRY_FLAG_PERM_R | ENTRY_FLAG_PERM_W | ENTRY_FLAG_PERM_X,
        .entry_pa_base = 0x62000000UL, .entry_pa_length = PMP_REG_SZ_32M,
    },
    [3] = {
        .entry_flag = ENTRY_FLAG_ADDR_NAPOT | ENTRY_FLAG_M_MODE_L | ENTRY_FLAG_PERM_R | ENTRY_FLAG_PERM_X,
        .entry_pa_base = 0x90000000UL, .entry_pa_length = PMP_REG_SZ_128K,
    },
    [4] = {
        .entry_flag = ENTRY_FLAG_ADDR_NAPOT | ENTRY_FLAG_M_MODE_L | ENTRY_FLAG_PERM_R | ENTRY_FLAG_PERM_X,
        .entry_pa_base = 0xA0000000UL, .entry_pa_length = PMP_REG_SZ_64M,
    },
    [5] = { .entry_flag = ENTRY_FLAG_ADDR_OFF },
    [6] = {
        .entry_flag = ENTRY_FLAG_ADDR_NAPOT | ENTRY_FLAG_M_MODE_L | ENTRY_FLAG_PERM_R | ENTRY_FLAG_PERM_W,
        .entry_pa_base = 0xE0000000UL, .entry_pa_length = PMP_REG_SZ_256M,
    },
    [7] = {
        .entry_flag = ENTRY_FLAG_ADDR_NAPOT | ENTRY_FLAG_M_MODE_L,
        .entry_pa_base = 0x00000000UL, .entry_pa_length = PMP_REG_SZ_4G,
    },
};

__attribute__((section(".init_code.early")))
void bl618_early_init(void)
{
    uint32_t tmp;

    /* 必须先使能 T-Head 扩展指令集 (THEADISAEE) 与非对齐访问，再执行任意 Cache 维护指令 */
    uint32_t mx = __get_MXSTATUS();
    mx |= (1UL << 22) | (1UL << 15);
    __set_MXSTATUS(mx);

    uint32_t mex = __get_MEXSTATUS();
    mex &= ~(0x3UL << 16);
    __set_MEXSTATUS(mex);

    /* 仅在 Cache 已开启时（如 BL 跳转至 APP）先刷回并关闭，确保启动搬运直接落入 OCRAM */
    if ((__get_MHCR() & (CACHE_MHCR_DE_Msk | CACHE_MHCR_IE_Msk)) != 0U) {
        __DSB();
        __ISB();
        __DCACHE_CIALL();
        __DSB();
        __set_MHCR(__get_MHCR() & ~(uint32_t)(CACHE_MHCR_DE_Msk | CACHE_MHCR_IE_Msk));
        __DCACHE_IALL();
        __ICACHE_IALL();
        __DSB();
        __ISB();
    }

    /* 释放 ROM 访问权限与 Flash Bank2 兼容位 */
    *(volatile uint32_t *)(0x2000e500UL) = (1UL << 5);
    *(volatile uint32_t *)(0x2000e504UL) = 0UL;

    tmp = BL_RD_REG(TZC_SEC_BASE, TZC_SEC_TZC_ROM_TZSRG_CTRL);
    tmp &= ~(0xFUL << 4);
    BL_WR_REG(TZC_SEC_BASE, TZC_SEC_TZC_ROM_TZSRG_CTRL, tmp);
    uint32_t rom_end = (0x90020000UL + ((256UL * 1024UL * 1024UL) - (128UL * 1024UL)) + 1023UL) & ~0x3FFUL;
    BL_WR_WORD(TZC_SEC_BASE + TZC_SEC_TZC_ROM_TZSRG_R0_OFFSET + 4U,
               (((rom_end >> 10) & 0xFFFFU) - 1U) | (((0x90020000UL >> 10) & 0xFFFFU) << 16));
    tmp = BL_RD_REG(TZC_SEC_BASE, TZC_SEC_TZC_ROM_TZSRG_CTRL) | (1UL << 17);
    BL_WR_REG(TZC_SEC_BASE, TZC_SEC_TZC_ROM_TZSRG_CTRL, tmp);

    uint32_t sf2 = getreg32(BFLB_SF_CTRL_BASE + SF_CTRL_2_OFFSET);
    putreg32(sf2 | SF_CTRL_SF_IF_BK2_EN | SF_CTRL_SF_IF_BK2_MODE, BFLB_SF_CTRL_BASE + SF_CTRL_2_OFFSET);

    rvpmp_init(s_pmp_tab, 8U);

    CLIC->CLICCFG = (((CLIC->CLICINFO & CLIC_INFO_CLICINTCTLBITS_Msk) >> CLIC_INFO_CLICINTCTLBITS_Pos)
                     << CLIC_CLICCFG_NLBIT_Pos);
    for (uint32_t i = 0U; i < IRQn_LAST; ++i) {
        CLIC->CLICINT[i].IE = 0;
        CLIC->CLICINT[i].IP = 0;
        CLIC->CLICINT[i].ATTR = 0;
    }

    BL_WR_REG(GLB_BASE, GLB_UART_CFG1, 0xFFFFFFFFUL);
    BL_WR_REG(GLB_BASE, GLB_UART_CFG2, 0x0000FFFFUL);

    /* 全量 160 KiB WRAM 归 MCU（EM=0） */
    tmp = BL_RD_REG(GLB_BASE, GLB_SRAM_CFG3);
    tmp = BL_SET_REG_BITS_VAL(tmp, GLB_EM_SEL, 0x00U);
    BL_WR_REG(GLB_BASE, GLB_SRAM_CFG3, tmp);
}

__attribute__((section(".init_code.cache")))
void bl618_cache_enable(void)
{
    uint32_t mhcr;
    __DSB();
    __ISB();
    __DCACHE_IALL();
    __ICACHE_IALL();
    mhcr = __get_MHCR();
    mhcr |= (CACHE_MHCR_IE_Msk | CACHE_MHCR_DE_Msk | CACHE_MHCR_WB_Msk |
             CACHE_MHCR_WA_Msk | CACHE_MHCR_RS_Msk | CACHE_MHCR_BPE_Msk |
             CACHE_MHCR_L0BTB_Msk);
    __set_MHCR(mhcr);
    __DSB();
    __ISB();
}

void bl618_trap_dispatch(uint32_t mcause)
{
#ifndef BL618_APP_BUILD
    if ((mcause & 0x80000000UL) != 0U) {
        uint32_t irq = mcause & 0x3FFUL;
        if (irq == (uint32_t)UART0_IRQn) {
            bl618_uart0_isr();
            return;
        }
        CLIC->CLICINT[irq].IP = 0;
        return;
    }
#else
    (void)mcause;
#endif
    /* 未处理异常直接系统复位（保留 HBN_RAM 计数） */
    GLB_SW_System_Reset();
    for (;;) {
        __NOP();
    }
}

/* ==================== 2. Board Clock & Flash Init (Runs in OCRAM) ==================== */
void bl618_board_init(void)
{
    *(volatile uint32_t *)(uintptr_t)0x20000544UL |= (1UL << 8);
    *(volatile uint32_t *)(uintptr_t)0x20000580UL &= ~(1UL << 4);

    /* 刷新起始搬运后的缓存 */
    csi_dcache_clean();
    csi_icache_invalid();

    /* 先初始化片上 QSPI Flash 驱动（与官方 board.c 顺序一致：先 Flash，再切系统时钟） */
    (void)bflb_flash_init();

    /* 40 MHz XTAL + 320 MHz WiFiPLL，1 MHz MTimer */
    GLB_Power_On_XTAL_And_PLL_CLK(GLB_XTAL_40M, GLB_PLL_WIFIPLL | GLB_PLL_AUPLL);
    GLB_Set_MCU_System_CLK(GLB_MCU_SYS_CLK_TOP_WIFIPLL_320M);
    HBN_Set_MCU_XCLK_Sel(HBN_MCU_XCLK_XTAL);
    HBN_Set_Xtal_Type(GLB_XTAL_40M);
    CPU_Set_MTimer_CLK(ENABLE, BL_MTIMER_SOURCE_CLOCK_MCU_XCLK,
                       Clock_System_Clock_Get(BL_SYSTEM_CLOCK_XCLK) / 1000000UL - 1UL);

    /* 使能外设时钟：UART0 / TIMER_WDG / RTC 32K */
    PERIPHERAL_CLOCK_UART0_ENABLE();
    PERIPHERAL_CLOCK_TIMER0_1_WDG_ENABLE();
    GLB_Set_DIG_CLK_Sel(GLB_DIG_CLK_XCLK);
    HBN_Enable_RTC_Counter();

#ifndef BL618_APP_BUILD
    bl618_wdt_stop();
#endif
}

void bl618_delay_ms(uint32_t ms)
{
    bflb_mtimer_delay_ms(ms);
}

/* ==================== 3. HBN_RAM Cross-Reset Retention Slot ==================== */
static void keep_load(bl618_keep_t *out)
{
    const volatile bl618_keep_t *slot = (const volatile bl618_keep_t *)BL618_KEEP_ADDR;
    bl618_keep_t tmp;
    memcpy(&tmp, (const void *)slot, sizeof(tmp));
    if (tmp.magic == BL618_KEEP_MAGIC &&
        tmp.crc32 == bl_crc32(&tmp, sizeof(tmp) - 4U)) {
        *out = tmp;
        return;
    }
    memset(out, 0, sizeof(*out));
    out->magic = BL618_KEEP_MAGIC;
}

static void keep_save(const bl618_keep_t *in)
{
    volatile bl618_keep_t *slot = (volatile bl618_keep_t *)BL618_KEEP_ADDR;
    bl618_keep_t tmp = *in;
    tmp.magic = BL618_KEEP_MAGIC;
    tmp.crc32 = bl_crc32(&tmp, sizeof(tmp) - 4U);
    memcpy((void *)slot, &tmp, sizeof(tmp));
    csi_dcache_clean_range((void *)BL618_KEEP_ADDR, 64);
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

/* ==================== 4. Flash Read / Erase / Write (Protected) ==================== */
static bool xip_to_flash_off(uint32_t addr, uint32_t len, uint32_t *off_out, bool allow_bl)
{
    if (addr < BL618_FLASH_XIP_BASE) {
        return false;
    }
    uint32_t off = addr - BL618_FLASH_XIP_BASE;
    if (off >= BL618_FLASH_TOTAL_SIZE || len > (BL618_FLASH_TOTAL_SIZE - off)) {
        return false;
    }
    if (!allow_bl && off < OTA_BL_SIZE) {
        return false; /* 严格保护 0x000000..0x00FFFF（bootheader + CH32-BL） */
    }
    *off_out = off;
    return true;
}

static bool bl618_flash_read(uint32_t addr, void *dst, uint32_t len)
{
    uint32_t off;
    if (len == 0U) {
        return true;
    }
    if (!dst || !xip_to_flash_off(addr, len, &off, true)) {
        return false;
    }
    return (bflb_flash_read(off, (uint8_t *)dst, len) == 0);
}

static bool bl618_flash_erase(uint32_t addr, uint32_t len)
{
    uint32_t off;
    if (len == 0U) {
        return true;
    }
    if (!xip_to_flash_off(addr, len, &off, false)) {
        return false;
    }
    if ((off & (OTA_SECTOR_BYTES - 1U)) != 0U || (len & (OTA_SECTOR_BYTES - 1U)) != 0U) {
        return false;
    }
    int ret = bflb_flash_erase(off, len);
    csi_dcache_invalid_range((void *)(uintptr_t)addr, (int32_t)len);
    csi_icache_invalid();
    return (ret == 0);
}

static bool bl618_flash_write(uint32_t addr, const void *src, uint32_t len)
{
    uint32_t off;
    if (len == 0U) {
        return true;
    }
    if (!src || !xip_to_flash_off(addr, len, &off, false)) {
        return false;
    }
    /* 若源指针位于 Flash XIP，先拷至栈缓冲避免 XIP 与命令态冲突 */
    const uint8_t *p = (const uint8_t *)src;
    uint8_t tmp[256];
    uint32_t rem = len;
    uint32_t cur = off;

    while (rem > 0U) {
        uint32_t chunk = (rem > sizeof(tmp)) ? (uint32_t)sizeof(tmp) : rem;
        memcpy(tmp, p, chunk);
        if (bflb_flash_write(cur, tmp, chunk) != 0) {
            return false;
        }
        cur += chunk;
        p += chunk;
        rem -= chunk;
    }
    csi_dcache_invalid_range((void *)(uintptr_t)addr, (int32_t)len);
    csi_icache_invalid();
    return true;
}

/* ==================== 5. Watchdog & System Reset ==================== */
void bl618_wdt_stop(void)
{
    struct bflb_device_s *wdg = bflb_device_get_by_name(BFLB_NAME_WDT);
    if (wdg) {
        bflb_wdg_stop(wdg);
    }
}

static void bl618_trial_watchdog_start(void)
{
    struct bflb_device_s *wdg = bflb_device_get_by_name(BFLB_NAME_WDT);
    if (!wdg) {
        return;
    }
    struct bflb_wdg_config_s cfg;
    cfg.clock_source = WDG_CLKSRC_1K;
    cfg.clock_div    = 0;
    cfg.comp_val     = 6000; /* 1 kHz / 1 -> 6.0 s 硬件复位 */
    cfg.mode         = WDG_MODE_RESET;
    bflb_wdg_init(wdg, &cfg);
    bflb_wdg_reset_countervalue(wdg);
    bflb_wdg_start(wdg);
}

void bl618_reboot(void)
{
#ifndef BL618_APP_BUILD
    bl618_uart_flush_tx();
    bl618_uart_deinit();
#endif
    __disable_irq();
    /* 确保 SF_CTRL 回到默认映射状态后再系统复位（保留 HBN_RAM） */
    bflb_sf_ctrl_set_flash_image_offset(0, 0, SF_CTRL_FLASH_BANK0);
    csi_dcache_clean();
    __asm__ volatile("fence iorw, iorw\nfence.i" ::: "memory");
    GLB_SW_System_Reset();
    for (;;) {
        __NOP();
    }
}

/* ==================== 6. CH32-BL Layout & Port Callbacks ==================== */
static const bl_layout_t g_bl618_layout = {
    .app_base           = OTA_APP_BASE,
    .staging_base       = OTA_STAGING_BASE,
    .backup_base        = OTA_BACKUP_BASE,
    .meta_base          = { OTA_META0_BASE, OTA_META1_BASE },
    .slot_size          = OTA_SLOT_SIZE,
    .image_magic        = OTA_IMG_MAGIC,
    .meta_magic         = OTA_META_MAGIC,
    .flash_page_bytes   = OTA_PAGE_BYTES,
    .erase_sector_bytes = OTA_SECTOR_BYTES,
    .meta_erase_bytes   = OTA_META_ERASE_BYTES,
    .erased_word        = 0xFFFFFFFFUL,
    .trial_max_tries    = OTA_TRIAL_MAX_TRIES,
};

static bool bl618_boot_request_take(void)
{
    bl618_keep_t k;
    keep_load(&k);
    if ((k.flags & KEEP_FLAG_BOOT_REQ) != 0U) {
        k.flags &= ~KEEP_FLAG_BOOT_REQ;
        keep_save(&k);
        return true;
    }
    return false;
}

static bool bl618_rescue_pin_low(void)
{
    return false;
}

static uint8_t bl618_crash_count_get(void)
{
    bl618_keep_t k;
    keep_load(&k);
    return (uint8_t)(k.crash_count & 0xFFU);
}

static void bl618_crash_count_set(uint8_t count)
{
    bl618_keep_t k;
    keep_load(&k);
    k.crash_count = count;
    keep_save(&k);
}

#ifndef BL618_APP_BUILD
static void bl618_jump_to_app(void)
{
    bl618_uart_deinit();
    __disable_irq();
    for (uint32_t i = 0U; i < IRQn_LAST; ++i) {
        CLIC->CLICINT[i].IE = 0;
        CLIC->CLICINT[i].IP = 0;
    }

    /* 将 SF_CTRL XIP 偏移设为 0，使 XIP 0xA0010000 精确对应 Flash 0x010000 */
    bflb_sf_ctrl_set_flash_image_offset(0, 0, SF_CTRL_FLASH_BANK0);
    csi_dcache_clean_invalid();
    csi_icache_invalid();
    __asm__ volatile(
        "fence iorw, iorw\n"
        "fence.i\n"
        "li t0, %0\n"
        "jr t0\n"
        :
        : "i"(OTA_APP_BASE)
        : "t0");
    for (;;) {
        __NOP();
    }
}

static const bl_port_ops_t g_bl618_ops = {
    .flash_read           = bl618_flash_read,
    .flash_erase          = bl618_flash_erase,
    .flash_write          = bl618_flash_write,
    .boot_request_take    = bl618_boot_request_take,
    .rescue_pin_low       = bl618_rescue_pin_low,
    .crash_count_get      = bl618_crash_count_get,
    .crash_count_set      = bl618_crash_count_set,
    .trial_watchdog_start = bl618_trial_watchdog_start,
    .jump_to_app          = bl618_jump_to_app,
};

const bl_layout_t *bl618_bl_get_layout(void)
{
    return &g_bl618_layout;
}

const bl_port_ops_t *bl618_bl_get_ops(void)
{
    return &g_bl618_ops;
}
#else
/* ==================== 7. APP-Side Trial Confirm & Reboot Helpers ==================== */
static const bl_port_ops_t g_bl618_app_ops = {
    .flash_read           = bl618_flash_read,
    .flash_erase          = bl618_flash_erase,
    .flash_write          = bl618_flash_write,
    .boot_request_take    = bl618_boot_request_take,
    .rescue_pin_low       = bl618_rescue_pin_low,
    .crash_count_get      = bl618_crash_count_get,
    .crash_count_set      = bl618_crash_count_set,
    .trial_watchdog_start = bl618_trial_watchdog_start,
    .jump_to_app          = NULL,
};

bool Ota_ConfirmBootIfTrial(void)
{
    bl_meta_t meta;
    bl618_keep_t k;

    bl618_wdt_stop();
    keep_load(&k);
    k.crash_count = 0U;
    keep_save(&k);

    if (!bl_meta_load(&g_bl618_layout, &g_bl618_app_ops, &meta)) {
        return false;
    }
    if (meta.state != BL_STATE_TRIAL) {
        return true;
    }
    meta.state      = BL_STATE_CONFIRMED;
    meta.tries_left = 0U;
    meta.last_error = 0U;
    return bl_meta_save(&g_bl618_layout, &g_bl618_app_ops, &meta);
}

void Ota_RebootToBootloader(void)
{
    bl618_keep_t k;
    bl618_wdt_stop();
    keep_load(&k);
    k.flags |= KEEP_FLAG_BOOT_REQ;
    k.crash_count = 0U;
    keep_save(&k);
    bl618_reboot();
}
#endif
