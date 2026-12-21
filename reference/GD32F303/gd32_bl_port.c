/* GD32F303VET6 hardware port for CH32-BL/source/bl_core.c.
 *
 * - System clock: 120 MHz from IRC8M/2 * 30 (crystal-independent, PMU high-drive).
 * - USB 48 MHz clock: IRC48M + CTC hardware auto-trim from USB SOF (enabled in USB glue).
 * - Retained state: BKP_DATA0 (magic 0x33F3) + BKP_DATA1 (boot_req / trial / crash_count).
 * - Trial watchdog: FWDGT on IRC40K / 64, RLD = 4095 (~6.55 s).
 * - Flash (Bank 0, 512 KiB, 2 KiB pages): 2 KiB page erase + 32-bit word / 16-bit halfword program.
 */
#include "gd32_bl.h"
#include "gd32f30x_rcu.h"
#include "gd32f30x_pmu.h"
#include "gd32f30x_bkp.h"
#include "gd32f30x_fmc.h"
#include "gd32f30x_fwdgt.h"
#include <string.h>

#define KEEP_MAGIC        0x33F3U
#define KEEP_BOOT_REQ     0x0001U
#define KEEP_TRIAL_MARK   0x0002U
#define KEEP_CRASH_VALID  0x0004U
#define KEEP_CRASH_MASK   0x0018U
#define KEEP_CRASH_SHIFT  3U

#define GD32_PAGE_SIZE    0x00000800UL /* 2 KiB */

uint32_t SystemCoreClock = 120000000UL;
static volatile uint8_t g_trial_started;

void gd32_bl_delay_us(uint32_t us)
{
    /* ~120 MHz core; ~4 cycles/iter => ~30 iters/us */
    while (us--) {
        for (volatile uint32_t i = 0U; i < 30UL; ++i) {
            __NOP();
        }
    }
}

void gd32_bl_delay_ms(uint32_t ms)
{
    while (ms--) {
        gd32_bl_delay_us(1000U);
    }
}

uint32_t gd32_bl_get_sysclock(void)
{
    return SystemCoreClock;
}

void gd32_bl_clock_init(void)
{
    /* Clear VC_CORERESET if a debugger (e.g. Keil UV4 -f) left reset vector-catch armed,
     * so software NVIC_SystemReset() during OTA/trial never halts at Reset_Handler. */
    CoreDebug->DEMCR &= ~CoreDebug_DEMCR_VC_CORERESET_Msk;

    /* Ensure IRC8M is ON and switch SYSCLK to IRC8M safely before reconfiguring PLL. */
    RCU_CTL |= RCU_CTL_IRC8MEN;
    while ((RCU_CTL & RCU_CTL_IRC8MSTB) == 0U) {
    }
    RCU_CFG0 &= ~RCU_CFG0_SCS;
    while ((RCU_CFG0 & RCU_CFG0_SCSS) != RCU_SCSS_IRC8M) {
    }

    /* Turn off PLL before changing multiplier. */
    RCU_CTL &= ~RCU_CTL_PLLEN;
    while ((RCU_CTL & RCU_CTL_PLLSTB) != 0U) {
    }

    /* Enable PMU and select high LDO voltage for 120 MHz. */
    RCU_APB1EN |= RCU_APB1EN_PMUEN;
    (void)RCU_APB1EN;
    PMU_CTL |= PMU_CTL_LDOVS;

    /* AHB = SYSCLK (120 MHz), APB2 = AHB/1 (120 MHz), APB1 = AHB/2 (60 MHz). */
    RCU_CFG0 &= ~(RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC |
                  RCU_CFG0_PLLSEL | RCU_CFG0_PLLMF | RCU_CFG0_PLLMF_4 | RCU_CFG0_PLLMF_5);
    RCU_CFG0 |= RCU_AHB_CKSYS_DIV1 | RCU_APB2_CKAHB_DIV1 | RCU_APB1_CKAHB_DIV2 | RCU_PLL_MUL30;

    /* Enable PLL: (IRC8M / 2) * 30 = 120 MHz. */
    RCU_CTL |= RCU_CTL_PLLEN;
    while ((RCU_CTL & RCU_CTL_PLLSTB) == 0U) {
    }

    /* Enable and switch to High-Drive mode (required for >108 MHz on GD32F303). */
    PMU_CTL |= PMU_CTL_HDEN;
    while ((PMU_CS & PMU_CS_HDRF) == 0U) {
    }
    PMU_CTL |= PMU_CTL_HDS;
    while ((PMU_CS & PMU_CS_HDSRF) == 0U) {
    }

    /* Select PLL as system clock. */
    RCU_CFG0 = (RCU_CFG0 & ~RCU_CFG0_SCS) | RCU_CKSYSSRC_PLL;
    while ((RCU_CFG0 & RCU_CFG0_SCSS) != RCU_SCSS_PLL) {
    }

    SystemCoreClock = 120000000UL;
    __DSB();
    gd32_bl_keep_init();
}

void gd32_bl_keep_init(void)
{
    RCU_APB1EN |= RCU_APB1EN_PMUEN | RCU_APB1EN_BKPIEN;
    (void)RCU_APB1EN;
    PMU_CTL |= PMU_CTL_BKPWEN;
    __DSB();
}

uint16_t gd32_bl_keep_get(void)
{
    gd32_bl_keep_init();
    if (BKP_DATA0 != KEEP_MAGIC) {
        return 0U;
    }
    return BKP_DATA1;
}

void gd32_bl_keep_set(uint16_t v)
{
    gd32_bl_keep_init();
    BKP_DATA0 = KEEP_MAGIC;
    BKP_DATA1 = v;
    __DSB();
}

bool gd32_bl_boot_request_take(void)
{
    uint16_t v = gd32_bl_keep_get();
    if ((v & KEEP_BOOT_REQ) == 0U) {
        return false;
    }
    gd32_bl_keep_set((uint16_t)(v & ~KEEP_BOOT_REQ));
    return true;
}

void gd32_bl_boot_request_set(void)
{
    gd32_bl_keep_set((uint16_t)(gd32_bl_keep_get() | KEEP_BOOT_REQ));
}

bool gd32_bl_rescue_pin_low(void)
{
    return false;
}

static uint8_t gd32_bl_crash_count_get(void)
{
    uint16_t v = gd32_bl_keep_get();
    if ((v & KEEP_CRASH_VALID) == 0U) {
        return 0U;
    }
    return (uint8_t)((v & KEEP_CRASH_MASK) >> KEEP_CRASH_SHIFT);
}

static void gd32_bl_crash_count_set(uint8_t n)
{
    uint16_t v = gd32_bl_keep_get();
    if (n > 3U) {
        n = 3U;
    }
    v = (uint16_t)((v & ~(KEEP_CRASH_VALID | KEEP_CRASH_MASK)) |
                   KEEP_CRASH_VALID | ((uint16_t)n << KEEP_CRASH_SHIFT));
    gd32_bl_keep_set(v);
}

void gd32_bl_trial_watchdog_start(void)
{
    uint16_t v = gd32_bl_keep_get();
    gd32_bl_keep_set((uint16_t)(v | KEEP_TRIAL_MARK));
    g_trial_started = 1U;

    /* Start IRC40K and configure FWDGT: 40 kHz / 64 = 625 Hz, RLD = 4095 => ~6.55 s. */
    RCU_RSTSCK |= RCU_RSTSCK_IRC40KEN;
    while ((RCU_RSTSCK & RCU_RSTSCK_IRC40KSTB) == 0U) {
    }
    FWDGT_CTL = FWDGT_WRITEACCESS_ENABLE;
    FWDGT_PSC = FWDGT_PSC_DIV64;
    while ((FWDGT_STAT & FWDGT_STAT_PUD) != 0U) {
    }
    FWDGT_RLD = 4095UL;
    while ((FWDGT_STAT & FWDGT_STAT_RUD) != 0U) {
    }
    FWDGT_CTL = FWDGT_KEY_RELOAD;
    FWDGT_CTL = FWDGT_KEY_ENABLE;
}

void gd32_bl_trial_mark_clear(void)
{
    g_trial_started = 0U;
    gd32_bl_keep_set((uint16_t)(gd32_bl_keep_get() & ~KEEP_TRIAL_MARK));
}

void gd32_bl_jump_to_app(void)
{
    uint32_t sp = *(volatile uint32_t *)(OTA_APP_BASE);
    uint32_t pc = *(volatile uint32_t *)(OTA_APP_BASE + 4U);

    uint16_t kv = gd32_bl_keep_get();
    if (g_trial_started) {
        kv |= KEEP_TRIAL_MARK;
    } else {
        kv &= (uint16_t)~KEEP_TRIAL_MARK;
    }
    gd32_bl_keep_set(kv);

    __disable_irq();
    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL = 0U;
    SCB->VTOR = OTA_APP_BASE;
    __DSB();
    __ISB();
    __set_MSP(sp);
    ((void (*)(void))pc)();
    for (;;) {
        __NOP();
    }
}

/* ==================== GD32F303 Bank 0 FMC Erase / Program ==================== */

static int fmc_wait_ready(uint32_t spin_limit)
{
    uint32_t spin = 0U;
    while ((FMC_STAT0 & FMC_STAT0_BUSY) != 0U) {
        if (++spin > spin_limit) {
            return -3;
        }
    }
    uint32_t st = FMC_STAT0;
    FMC_STAT0 = FMC_STAT0_ENDF | FMC_STAT0_PGERR | FMC_STAT0_WPERR;
    if ((st & (FMC_STAT0_PGERR | FMC_STAT0_WPERR)) != 0U) {
        return -2;
    }
    return 0;
}

static uint32_t fmc_begin(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if ((FMC_CTL0 & FMC_CTL0_LK) != 0U) {
        FMC_KEY0 = UNLOCK_KEY0;
        FMC_KEY0 = UNLOCK_KEY1;
    }
    FMC_STAT0 = FMC_STAT0_ENDF | FMC_STAT0_PGERR | FMC_STAT0_WPERR;
    return primask;
}

static void fmc_end(uint32_t primask)
{
    FMC_CTL0 &= ~(FMC_CTL0_PG | FMC_CTL0_PER);
    FMC_CTL0 |= FMC_CTL0_LK;
    __DSB();
    __ISB();
    __set_PRIMASK(primask);
}

static bool gd32_addr_valid(uint32_t addr, uint32_t len)
{
    if (len == 0U || addr + len < addr) {
        return false;
    }
    /* Protect the 32 KiB bootloader itself from accidental erase/write. */
    if (addr < (OTA_FLASH_BASE + OTA_BL_SIZE)) {
        return false;
    }
    if (addr + len > (OTA_FLASH_BASE + OTA_FLASH_TOTAL_SIZE)) {
        return false;
    }
    return true;
}

int gd32_flash_erase_raw(uint32_t addr, uint32_t len)
{
    if (!gd32_addr_valid(addr, len)) {
        return -1;
    }
    uint32_t page = addr & ~(GD32_PAGE_SIZE - 1U);
    uint32_t end = addr + len;
    uint32_t pm = fmc_begin();
    int rc = fmc_wait_ready(50000000UL);

    while (rc == 0 && page < end) {
        FMC_CTL0 |= FMC_CTL0_PER;
        FMC_ADDR0 = page;
        FMC_CTL0 |= FMC_CTL0_START;
        __DSB();
        rc = fmc_wait_ready(50000000UL);
        FMC_CTL0 &= ~FMC_CTL0_PER;
        page += GD32_PAGE_SIZE;
    }

    fmc_end(pm);
    return rc;
}

int gd32_flash_write_raw(uint32_t addr, const void *src, uint32_t len)
{
    if (len == 0U) {
        return 0;
    }
    if (!gd32_addr_valid(addr, len) || (addr & 1U) != 0U) {
        return -1;
    }

    const uint8_t *s = (const uint8_t *)src;
    uint32_t pm = fmc_begin();
    int rc = fmc_wait_ready(50000000UL);

    if (rc == 0) {
        FMC_CTL0 |= FMC_CTL0_PG;
        while (len > 0U) {
            if ((addr & 3U) == 0U && len >= 4U) {
                uint32_t w;
                memcpy(&w, s, 4U);
                REG32(addr) = w;
                __DSB();
                rc = fmc_wait_ready(5000000UL);
                if (rc != 0) {
                    break;
                }
                addr += 4U;
                s += 4U;
                len -= 4U;
            } else if (len >= 2U) {
                uint16_t hw;
                memcpy(&hw, s, 2U);
                REG16(addr) = hw;
                __DSB();
                rc = fmc_wait_ready(5000000UL);
                if (rc != 0) {
                    break;
                }
                addr += 2U;
                s += 2U;
                len -= 2U;
            } else {
                uint16_t hw = (uint16_t)s[0] | 0xFF00U;
                REG16(addr) = hw;
                __DSB();
                rc = fmc_wait_ready(5000000UL);
                if (rc != 0) {
                    break;
                }
                addr += 2U;
                s += 1U;
                len = 0U;
            }
        }
        FMC_CTL0 &= ~FMC_CTL0_PG;
    }

    fmc_end(pm);
    return rc;
}

static bool gd32_op_flash_read(uint32_t off, void *dst, uint32_t len)
{
    memcpy(dst, (const void *)(uintptr_t)off, len);
    return true;
}

static bool gd32_op_flash_erase(uint32_t off, uint32_t len)
{
    return gd32_flash_erase_raw(off, len) == 0;
}

static bool gd32_op_flash_write(uint32_t off, const void *src, uint32_t len)
{
    return gd32_flash_write_raw(off, src, len) == 0;
}

const bl_layout_t gd32_bl_layout = {
    .app_base           = OTA_APP_BASE,
    .staging_base       = OTA_STAGING_BASE,
    .backup_base        = OTA_BACKUP_BASE,
    .meta_base          = { OTA_META0_BASE, OTA_META1_BASE },
    .slot_size          = OTA_SLOT_SIZE,
    .image_magic        = OTA_IMG_MAGIC,
    .meta_magic         = OTA_META_MAGIC,
    .flash_page_bytes   = OTA_FLASH_PAGE_BYTES,
    .erase_sector_bytes = OTA_ERASE_SECTOR_SIZE,
    .meta_erase_bytes   = OTA_META_PAGE_SIZE,
    .erased_word        = 0xFFFFFFFFUL,
    .trial_max_tries    = OTA_TRIAL_MAX_TRIES
};

const bl_port_ops_t gd32_bl_port = {
    .flash_read           = gd32_op_flash_read,
    .flash_erase          = gd32_op_flash_erase,
    .flash_write          = gd32_op_flash_write,
    .boot_request_take    = gd32_bl_boot_request_take,
    .rescue_pin_low       = gd32_bl_rescue_pin_low,
    .crash_count_get      = gd32_bl_crash_count_get,
    .crash_count_set      = gd32_bl_crash_count_set,
    .trial_watchdog_start = gd32_bl_trial_watchdog_start,
    .jump_to_app          = gd32_bl_jump_to_app
};
