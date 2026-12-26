/* STM32F103C8T6 (Medium-Density) bare-register hardware port for CH32-BL Lite.
 *
 * Verified against ST RM0008 / stm32f10x.h V3.5.0:
 *   - System clock: 8 MHz HSE * 9 = 72 MHz (2 Flash wait states, APB1 = 36 MHz,
 *     APB2 = 72 MHz, USBPRE = 0 -> 72 / 1.5 = 48 MHz exact USB clock).
 *   - Retained state: BKP->DR1 (magic 0xF103) + BKP->DR2 (boot_req / trial / crash_count).
 *   - Trial watchdog: IWDG on LSI (~40 kHz) / 64 = 625 Hz, RLR = 4095 (~6.55 s).
 *   - Flash: 1 KiB physical page erase + strict 16-bit halfword programming.
 */
#include "f103_bl.h"
#include <string.h>

#define KEEP_MAGIC        0xF103U
#define KEEP_BOOT_REQ     0x0001U
#define KEEP_TRIAL_MARK   F103_KEEP_TRIAL_MARK
#define KEEP_CRASH_VALID  0x0004U
#define KEEP_CRASH_MASK   0x0018U
#define KEEP_CRASH_SHIFT  3U

#define FLASH_KEY1_VAL    0x45670123UL
#define FLASH_KEY2_VAL    0xCDEF89ABUL

uint32_t SystemCoreClock = 72000000UL;
static volatile uint8_t g_trial_started;

void f103_bl_delay_us(uint32_t us)
{
    /* ~72 MHz core; ~4 cycles/iter => ~18 iters/us */
    while (us--) {
        for (volatile uint32_t i = 0U; i < 18UL; ++i) {
            __NOP();
        }
    }
}

void f103_bl_delay_ms(uint32_t ms)
{
    while (ms--) {
        f103_bl_delay_us(1000U);
    }
}

void f103_bl_clock_init(void)
{
    /* Clear VC_CORERESET so software NVIC_SystemReset() never halts after debugger flash. */
    CoreDebug->DEMCR &= ~CoreDebug_DEMCR_VC_CORERESET_Msk;

    /* Switch SYSCLK back to HSI before reconfiguring PLL. */
    RCC->CR |= RCC_CR_HSION;
    while ((RCC->CR & RCC_CR_HSIRDY) == 0U) {
    }
    RCC->CFGR &= ~RCC_CFGR_SW;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) {
    }

    RCC->CR &= ~RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) != 0U) {
    }

    /* Enable Flash Prefetch + 2 wait states for 48 < SYSCLK <= 72 MHz (RM0008). */
    FLASH->ACR = FLASH_ACR_PRFTBE | FLASH_ACR_LATENCY_2;

    /* Enable 8 MHz HSE crystal. */
    RCC->CR |= RCC_CR_HSEON;
    uint32_t hse_wait = 0x100000UL;
    while ((RCC->CR & RCC_CR_HSERDY) == 0U && --hse_wait > 0U) {
    }

    if ((RCC->CR & RCC_CR_HSERDY) != 0U) {
        /* AHB = 72 MHz, APB2 = 72 MHz, APB1 = 36 MHz (max), USBPRE = 0 (PLL / 1.5 = 48 MHz). */
        RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2 |
                                   RCC_CFGR_PLLSRC | RCC_CFGR_PLLXTPRE | RCC_CFGR_PLLMULL |
                                   RCC_CFGR_USBPRE)) |
                    RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE2_DIV1 | RCC_CFGR_PPRE1_DIV2 |
                    RCC_CFGR_PLLSRC_HSE | RCC_CFGR_PLLMULL9;

        RCC->CR |= RCC_CR_PLLON;
        while ((RCC->CR & RCC_CR_PLLRDY) == 0U) {
        }
        RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
        while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {
        }
        SystemCoreClock = 72000000UL;
    } else {
        /* Fallback to 8 MHz HSI if crystal fails (keeps SWD/recovery reachable). */
        SystemCoreClock = 8000000UL;
    }

    __DSB();
    f103_bl_keep_init();
}

void f103_bl_keep_init(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_PWREN | RCC_APB1ENR_BKPEN;
    (void)RCC->APB1ENR;
    PWR->CR |= PWR_CR_DBP;
    __DSB();
}

uint16_t f103_bl_keep_get(void)
{
    f103_bl_keep_init();
    if (BKP->DR1 != KEEP_MAGIC) {
        return 0U;
    }
    return BKP->DR2;
}

void f103_bl_keep_set(uint16_t v)
{
    f103_bl_keep_init();
    BKP->DR1 = KEEP_MAGIC;
    BKP->DR2 = v;
    __DSB();
}

bool f103_bl_boot_request_take(void)
{
    uint16_t v = f103_bl_keep_get();
    if ((v & KEEP_BOOT_REQ) == 0U) {
        return false;
    }
    f103_bl_keep_set((uint16_t)(v & ~KEEP_BOOT_REQ));
    return true;
}

void f103_bl_boot_request_set(void)
{
    f103_bl_keep_set((uint16_t)(f103_bl_keep_get() | KEEP_BOOT_REQ));
}

bool f103_bl_rescue_pin_low(void)
{
    return false;
}

static uint8_t f103_bl_crash_count_get(void)
{
    uint16_t v = f103_bl_keep_get();
    if ((v & KEEP_CRASH_VALID) == 0U) {
        return 0U;
    }
    return (uint8_t)((v & KEEP_CRASH_MASK) >> KEEP_CRASH_SHIFT);
}

static void f103_bl_crash_count_set(uint8_t n)
{
    uint16_t v = f103_bl_keep_get();
    if (n > 3U) {
        n = 3U;
    }
    v = (uint16_t)((v & ~(KEEP_CRASH_VALID | KEEP_CRASH_MASK)) |
                   KEEP_CRASH_VALID | ((uint16_t)n << KEEP_CRASH_SHIFT));
    f103_bl_keep_set(v);
}

void f103_bl_trial_watchdog_start(void)
{
    uint16_t v = f103_bl_keep_get();
    f103_bl_keep_set((uint16_t)(v | KEEP_TRIAL_MARK));
    g_trial_started = 1U;

    /* Enable LSI (~40 kHz) and configure IWDG: /64 = 625 Hz, RLR = 4095 => ~6.55 s.
     * STM32F103 RM0008 hardware rule: IWDG must be enabled (0xCCCC) BEFORE waiting on
     * SR.PVU/RVU to clear, otherwise the IWDG clock domain never updates PVU/RVU. */
    RCC->CSR |= RCC_CSR_LSION;
    while ((RCC->CSR & RCC_CSR_LSIRDY) == 0U) {
    }
    IWDG->KR = 0xCCCCU;
    IWDG->KR = 0x5555U;
    IWDG->PR = 4U; /* /64 */
    IWDG->RLR = 4095U;
    while ((IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) != 0U) {
    }
    IWDG->KR = 0xAAAAU;
}

void f103_bl_jump_to_app(void)
{
    uint32_t sp = *(volatile uint32_t *)(OTA_APP_BASE);
    uint32_t pc = *(volatile uint32_t *)(OTA_APP_BASE + 4U);

    uint16_t kv = f103_bl_keep_get();
    if (g_trial_started) {
        kv |= KEEP_TRIAL_MARK;
    } else {
        kv &= (uint16_t)~KEEP_TRIAL_MARK;
    }
    f103_bl_keep_set(kv);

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

/* ==================== STM32F103 Flash Erase / 16-bit Program ==================== */

static int flash_wait_ready(uint32_t spin_limit)
{
    uint32_t spin = 0U;
    while ((FLASH->SR & FLASH_SR_BSY) != 0U) {
        if (++spin > spin_limit) {
            return -3;
        }
    }
    uint32_t st = FLASH->SR;
    FLASH->SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
    if ((st & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)) != 0U) {
        return -2;
    }
    return 0;
}

static uint32_t flash_begin(void)
{
    uint32_t pm = __get_PRIMASK();
    __disable_irq();
    if ((FLASH->CR & FLASH_CR_LOCK) != 0U) {
        FLASH->KEYR = FLASH_KEY1_VAL;
        FLASH->KEYR = FLASH_KEY2_VAL;
    }
    FLASH->SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
    return pm;
}

static void flash_end(uint32_t pm)
{
    FLASH->CR &= ~(FLASH_CR_PG | FLASH_CR_PER);
    FLASH->CR |= FLASH_CR_LOCK;
    __DSB();
    __ISB();
    __set_PRIMASK(pm);
}

static bool f103_addr_valid(uint32_t addr, uint32_t len)
{
    if (len == 0U || addr + len < addr) {
        return false;
    }
    /* Write-protect the bootloader area [0 .. OTA_BL_SIZE). */
    if (addr < (OTA_FLASH_BASE + OTA_BL_SIZE)) {
        return false;
    }
    if (addr + len > (OTA_FLASH_BASE + OTA_FLASH_TOTAL_SIZE)) {
        return false;
    }
    return true;
}

int f103_flash_erase_raw(uint32_t addr, uint32_t len)
{
    if (!f103_addr_valid(addr, len)) {
        return -1;
    }
    uint32_t page = addr & ~(OTA_PAGE_SIZE - 1U);
    uint32_t end = addr + len;
    uint32_t pm = flash_begin();
    int rc = flash_wait_ready(10000000UL);

    while (rc == 0 && page < end) {
        FLASH->CR |= FLASH_CR_PER;
        FLASH->AR = page;
        FLASH->CR |= FLASH_CR_STRT;
        __DSB();
        rc = flash_wait_ready(10000000UL);
        FLASH->CR &= ~FLASH_CR_PER;
        page += OTA_PAGE_SIZE;
    }

    flash_end(pm);
    return rc;
}

int f103_flash_write_raw(uint32_t addr, const void *src, uint32_t len)
{
    if (len == 0U) {
        return 0;
    }
    if (!f103_addr_valid(addr, len) || (addr & 1U) != 0U) {
        return -1;
    }

    const uint8_t *s = (const uint8_t *)src;
    uint32_t pm = flash_begin();
    int rc = flash_wait_ready(10000000UL);

    if (rc == 0) {
        FLASH->CR |= FLASH_CR_PG;
        while (len > 0U) {
            /* STM32F103 strictly programs 16-bit halfwords in ascending address order.
             * For 4 B Swap log entries, this commits low halfword first and high
             * complement halfword last. */
            uint16_t hw = (len >= 2U)
                              ? (uint16_t)((uint16_t)s[0] | ((uint16_t)s[1] << 8))
                              : (uint16_t)((uint16_t)s[0] | 0xFF00U);
            *(volatile uint16_t *)(uintptr_t)addr = hw;
            __DSB();
            rc = flash_wait_ready(2000000UL);
            if (rc != 0) {
                break;
            }
            addr += 2U;
            s += (len >= 2U) ? 2U : 1U;
            len = (len >= 2U) ? (len - 2U) : 0U;
        }
        FLASH->CR &= ~FLASH_CR_PG;
    }

    flash_end(pm);
    return rc;
}

static bool f103_op_flash_read(uint32_t off, void *dst, uint32_t len)
{
    memcpy(dst, (const void *)(uintptr_t)off, len);
    return true;
}

static bool f103_op_flash_erase(uint32_t off, uint32_t len)
{
    return f103_flash_erase_raw(off, len) == 0;
}

static bool f103_op_flash_write(uint32_t off, const void *src, uint32_t len)
{
    return f103_flash_write_raw(off, src, len) == 0;
}

const bl_layout_t f103_bl_layout = {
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
    .trial_max_tries    = OTA_TRIAL_MAX_TRIES,
    .scratch_base       = OTA_SCRATCH_BASE,
    .scratch_size       = OTA_SCRATCH_SIZE
};

const bl_port_ops_t f103_bl_port = {
    .flash_read           = f103_op_flash_read,
    .flash_erase          = f103_op_flash_erase,
    .flash_write          = f103_op_flash_write,
    .boot_request_take    = f103_bl_boot_request_take,
    .rescue_pin_low       = f103_bl_rescue_pin_low,
    .crash_count_get      = f103_bl_crash_count_get,
    .crash_count_set      = f103_bl_crash_count_set,
    .trial_watchdog_start = f103_bl_trial_watchdog_start,
    .jump_to_app          = f103_bl_jump_to_app
};
