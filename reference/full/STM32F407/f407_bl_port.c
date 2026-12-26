/* F407 port: the only hardware-specific layer used by CH32-BL/source/bl_core.c. */
#include "f407_bl.h"
#include <string.h>

#define KEEP_MAGIC        0x46340000UL
#define KEEP_BOOT_REQ     0x00000001UL
#define KEEP_TRIAL_MARK   0x00000002UL
#define KEEP_CRASH_VALID  0x00000004UL
#define KEEP_CRASH_MASK   0x00000018UL
#define KEEP_CRASH_SHIFT  3U

uint32_t SystemCoreClock = 16000000UL;
static volatile uint8_t g_trial_started;

void f407_bl_delay_ms(uint32_t ms)
{
    while (ms--) {
        for (volatile uint32_t i = 0; i < 140000UL; ++i) { __NOP(); }
    }
}

void f407_bl_delay_us(uint32_t us)
{
    while (us--) {
        for (volatile uint32_t i = 0; i < 140UL; ++i) { __NOP(); }
    }
}

uint32_t f407_bl_get_sysclock(void) { return SystemCoreClock; }

void f407_bl_clock_init(void)
{
    RCC->CR |= RCC_CR_HSION;
    while ((RCC->CR & RCC_CR_HSIRDY) == 0U) { }
    RCC->CFGR = 0U;
    RCC->CR &= ~RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) != 0U) { }
    FLASH->ACR = FLASH_ACR_LATENCY_5WS | FLASH_ACR_ICEN | FLASH_ACR_DCEN | FLASH_ACR_PRFTEN;
    (void)FLASH->ACR;
    /* HSI 16 MHz / 8 = 2 MHz, x168 = 336 MHz, /2 = 168 MHz, /7 = 48 MHz USB. */
    RCC->PLLCFGR = 8UL | (168UL << 6) | (7UL << 24);
    RCC->CR |= RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) == 0U) { }
    RCC->CFGR = RCC_CFGR_PPRE1_DIV4 | RCC_CFGR_PPRE2_DIV2 | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) { }
    SystemCoreClock = 168000000UL;
    __DSB();
    f407_bl_keep_init();
}

void f407_bl_keep_init(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;
    PWR->CR |= PWR_CR_DBP;
    __DSB();
}

uint32_t f407_bl_keep_get(void)
{
    uint32_t v = RTC->BKP0R;
    return ((v & 0xFFFF0000UL) == KEEP_MAGIC) ? v : 0U;
}

void f407_bl_keep_set(uint32_t v)
{
    f407_bl_keep_init();
    RTC->BKP0R = (v & 0x0000FFFFUL) | KEEP_MAGIC;
    __DSB();
}

bool f407_bl_boot_request_take(void)
{
    uint32_t v = f407_bl_keep_get();
    if ((v & KEEP_BOOT_REQ) == 0U) return false;
    f407_bl_keep_set(v & ~KEEP_BOOT_REQ);
    return true;
}

void f407_bl_boot_request_set(void)
{
    f407_bl_keep_set(f407_bl_keep_get() | KEEP_BOOT_REQ);
}

bool f407_bl_rescue_pin_low(void) { return false; }

static uint8_t f407_bl_crash_count_get(void)
{
    uint32_t v = f407_bl_keep_get();
    if ((v & KEEP_CRASH_VALID) == 0U) return 0U;
    return (uint8_t)((v & KEEP_CRASH_MASK) >> KEEP_CRASH_SHIFT);
}

static void f407_bl_crash_count_set(uint8_t n)
{
    uint32_t v = f407_bl_keep_get();
    if (n > 3U) n = 3U;
    v = (v & ~(KEEP_CRASH_VALID | KEEP_CRASH_MASK)) | KEEP_CRASH_VALID | ((uint32_t)n << KEEP_CRASH_SHIFT);
    f407_bl_keep_set(v);
}

void f407_bl_trial_watchdog_start(void)
{
    uint32_t v = f407_bl_keep_get();
    f407_bl_keep_set(v | KEEP_TRIAL_MARK);
    g_trial_started = 1U;
    IWDG->KR = 0xCCCCUL;
    IWDG->KR = 0x5555UL;
    IWDG->PR = 4UL;              /* LSI 32 kHz / 64 -> 500 Hz */
    IWDG->RLR = 4095UL;          /* ~8.19 s */
    while (IWDG->SR != 0U) { }
    IWDG->KR = 0xAAAAUL;
}

void f407_bl_trial_mark_clear(void)
{
    g_trial_started = 0U;
    f407_bl_keep_set(f407_bl_keep_get() & ~KEEP_TRIAL_MARK);
}

void f407_bl_jump_to_app(void)
{
    uint32_t sp = *(volatile uint32_t *)(OTA_APP_BASE);
    uint32_t pc = *(volatile uint32_t *)(OTA_APP_BASE + 4U);
    {
        uint32_t kv = f407_bl_keep_get();
        if (g_trial_started) kv |= KEEP_TRIAL_MARK; else kv &= ~KEEP_TRIAL_MARK;
        f407_bl_keep_set(kv);
    }
    __disable_irq();
    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL = 0U;
    SCB->VTOR = OTA_APP_BASE;
    __DSB();
    __ISB();
    __set_MSP(sp);
    ((void (*)(void))pc)();
    for (;;) { __NOP(); }
}

/* --- F407 flash: sectors 0..3 = 16K, sector 4 = 64K, sectors 5..11 = 128K --- */
static int f407_sector_info(uint32_t addr, uint32_t *idx, uint32_t *sector_addr, uint32_t *sector_len)
{
    if (addr < 0x08000000UL || addr >= 0x08100000UL) return -1;
    if (addr < 0x08010000UL) {
        *idx = (addr - 0x08000000UL) >> 14;
        *sector_addr = 0x08000000UL + (*idx << 14);
        *sector_len = 0x4000UL;
        return 0;
    }
    if (addr < 0x08020000UL) {
        *idx = 4U; *sector_addr = 0x08010000UL; *sector_len = 0x10000UL; return 0;
    }
    *idx = 5U + ((addr - 0x08020000UL) >> 17);
    *sector_addr = 0x08020000UL + ((*idx - 5U) << 17);
    *sector_len = 0x20000UL;
    return 0;
}

static uint32_t f407_flash_unlock(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    FLASH->KEYR = 0x45670123UL;
    FLASH->KEYR = 0xCDEF89ABUL;
    while (FLASH->SR & FLASH_SR_BSY) { }
    FLASH->SR = 0x1FFUL;
    return primask;
}

static void f407_flash_lock(uint32_t primask)
{
    FLASH->CR &= ~(FLASH_CR_PG | FLASH_CR_SER);
    FLASH->CR |= FLASH_CR_LOCK;
    __DSB();
    __set_PRIMASK(primask);
}

int f407_flash_erase_raw(uint32_t addr, uint32_t len)
{
    if (len == 0U || addr + len < addr) return -1;
    uint32_t end = addr + len;
    uint32_t pm = f407_flash_unlock();
    int rc = 0;
    while (addr < end) {
        uint32_t idx, sa, sl;
        if (f407_sector_info(addr, &idx, &sa, &sl) != 0) { rc = -1; break; }
        FLASH->CR = (FLASH->CR & ~(FLASH_CR_SNB | FLASH_CR_PSIZE)) | FLASH_CR_SER | FLASH_CR_PSIZE_0 | (idx << FLASH_CR_SNB_Pos); /* PSIZE x16, clear old PSIZE first */
        FLASH->CR |= FLASH_CR_STRT;
        __DSB();
        uint32_t spin = 0U;
        uint32_t spin_limit = 20000000UL * (SystemCoreClock / 16000000UL); /* CH592-LINK loader's poll limit scaled from its clock to our 168MHz */
        while (FLASH->SR & FLASH_SR_BSY) {
            if (++spin > spin_limit) { rc = -3; break; }
        }
        if (rc != 0) break;
        FLASH->CR &= ~FLASH_CR_SER;
        uint32_t sr = FLASH->SR;
        FLASH->SR = 0x1FFUL;
        if (sr & 0x1F0UL) { rc = -2; break; }
        addr = sa + sl;
    }
    uint32_t acr = FLASH->ACR | FLASH_ACR_ICRST | FLASH_ACR_DCRST;
    FLASH->ACR = (acr & ~(FLASH_ACR_ICEN | FLASH_ACR_DCEN)) | FLASH_ACR_ICRST | FLASH_ACR_DCRST;
    FLASH->ACR = acr & ~(FLASH_ACR_ICRST | FLASH_ACR_DCRST);
    __DSB(); __ISB();
    f407_flash_lock(pm);
    return rc;
}

int f407_flash_write_raw(uint32_t addr, const void *src, uint32_t len)
{
    if (len == 0U) return 0;
    if (addr < 0x08000000UL || addr + len > 0x08100000UL || addr + len < addr) return -1;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t pm = f407_flash_unlock();
    int rc = 0;
    while (len > 0U) {
        if ((addr & 3U) == 0U && len >= 4U) {
            uint32_t w;
            memcpy(&w, s, 4U);
            FLASH->CR = (FLASH->CR & ~FLASH_CR_PSIZE) | FLASH_CR_PSIZE_1; /* x32 */
            FLASH->CR |= FLASH_CR_PG;
            *((volatile uint32_t *)(uintptr_t)addr) = w;
            while (FLASH->SR & FLASH_SR_BSY) { }
            FLASH->CR &= ~FLASH_CR_PG;
            addr += 4U; s += 4U; len -= 4U;
        } else {
            FLASH->CR &= ~FLASH_CR_PSIZE; /* x8 for unaligned/tail bytes */
            FLASH->CR |= FLASH_CR_PG;
            *((volatile uint8_t *)(uintptr_t)addr) = *s;
            while (FLASH->SR & FLASH_SR_BSY) { }
            FLASH->CR &= ~FLASH_CR_PG;
            addr++; s++; len--;
        }
        if (FLASH->SR & 0x1F0UL) { rc = -2; break; }
    }
    __DSB();
    FLASH->ACR |= FLASH_ACR_DCRST;
    FLASH->ACR &= ~FLASH_ACR_DCRST;
    f407_flash_lock(pm);
    return rc;
}

static bool f407_op_flash_read(uint32_t off, void *dst, uint32_t len) { memcpy(dst, (const void *)(uintptr_t)off, len); return true; }
static bool f407_op_flash_erase(uint32_t off, uint32_t len) { return f407_flash_erase_raw(off, len) == 0; }
static bool f407_op_flash_write(uint32_t off, const void *src, uint32_t len) { return f407_flash_write_raw(off, src, len) == 0; }

const bl_layout_t f407_bl_layout = {
    .app_base = OTA_APP_BASE, .staging_base = OTA_STAGING_BASE, .backup_base = OTA_BACKUP_BASE,
    .meta_base = { OTA_META0_BASE, OTA_META1_BASE }, .slot_size = OTA_SLOT_SIZE,
    .image_magic = OTA_IMG_MAGIC, .meta_magic = OTA_META_MAGIC,
    .flash_page_bytes = OTA_FLASH_PAGE_BYTES, .erase_sector_bytes = OTA_SLOT_SIZE, .meta_erase_bytes = OTA_META_PAGE_SIZE,
    .erased_word = 0xFFFFFFFFUL, .trial_max_tries = OTA_TRIAL_MAX_TRIES
};

const bl_port_ops_t f407_bl_port = {
    .flash_read = f407_op_flash_read,
    .flash_erase = f407_op_flash_erase,
    .flash_write = f407_op_flash_write,
    .boot_request_take = f407_bl_boot_request_take,
    .rescue_pin_low = f407_bl_rescue_pin_low,
    .crash_count_get = f407_bl_crash_count_get,
    .crash_count_set = f407_bl_crash_count_set,
    .trial_watchdog_start = f407_bl_trial_watchdog_start,
    .jump_to_app = f407_bl_jump_to_app
};
