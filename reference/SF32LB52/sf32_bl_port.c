#include "sf32_bl.h"
#include "ota_meta.h"
#include "bl_core.h"
#include "chry_norflash.h"
#include "register.h"
#include "bf0_hal.h"
#include "bf0_hal_pinmux.h"
#include "bf0_hal_pmu.h"
#include "bf0_hal_rcc.h"
#include "bf0_hal_aon.h"
#include "bf0_hal_wdt.h"
#include <string.h>

/* Required by SiFli HAL */
uint32_t SystemCoreClock = 48000000UL;

static struct chry_spi_host s_spi_host;
static chry_norflash_t s_nor;
static bool s_flash_ready = false;

/* Override SiFli HAL_Delay (used by __HAL_WDT_STOP) without requiring SysTick IRQ */
void HAL_Delay(uint32_t Delay)
{
    sf32_bl_delay_ms(Delay);
}

/* Minimal weak stubs required by armlink symbol resolution for unused SiFli HAL paths
 * (all 5 are subsequently stripped by armlink --remove, adding 0 bytes to the binary). */
__attribute__((weak)) uint32_t SystemPowerOnModeGet(void) { return 0U; }
__attribute__((weak)) int BSP_CONFIG_get(int type, uint8_t *buf, int length)
{
    (void)type; (void)buf; (void)length;
    return 0;
}
__attribute__((weak)) void HAL_ADC_HwInit(bool cold_boot) { (void)cold_boot; }
__attribute__((weak)) HAL_StatusTypeDef HAL_EFUSE_Init(void) { return HAL_OK; }
__attribute__((weak)) HAL_StatusTypeDef HAL_PBR_ConfigMode(uint8_t pin, bool output_en)
{
    (void)pin; (void)output_en;
    return HAL_OK;
}

static void pinmux_mpi1_puya_base(void)
{
    HAL_PIN_Set(PAD_SA01, MPI1_CS,   PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_SA09, MPI1_CLK,  PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_SA07, MPI1_DIO0, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_SA02, MPI1_DIO1, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_SA10, MPI1_DIO3, PIN_NOPULL, 1);
}

static void pinmux_mpi1_puya_ext(int is64Mb)
{
    HAL_PIN_Set_Analog(PAD_SA04, 1);
    HAL_PIN_Set_Analog(PAD_SA05, 1);
    HAL_PIN_Set_Analog(PAD_SA06, 1);
    HAL_PIN_Set_Analog(PAD_SA08, 1);
    HAL_PIN_Set_Analog(PAD_SA11, 1);
    HAL_PIN_Set_Analog(PAD_SA12, 1);

    if (is64Mb) {
        HAL_PIN_Set_Analog(PAD_SA00, 1);
        HAL_PIN_Set(PAD_SA03, MPI1_DIO2, PIN_PULLUP, 1);
    } else {
        HAL_PIN_Set_Analog(PAD_SA03, 1);
        HAL_PIN_Set(PAD_SA00, MPI1_DIO2, PIN_PULLUP, 1);
    }
}

static void pinmux_mpi1_gd(void)
{
    HAL_PIN_Set(PAD_SA04, MPI1_CS,   PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_SA09, MPI1_CLK,  PIN_NOPULL, 1);
    HAL_PIN_Set(PAD_SA11, MPI1_DIO0, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_SA02, MPI1_DIO1, PIN_PULLDOWN, 1);
    HAL_PIN_Set(PAD_SA00, MPI1_DIO2, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_SA08, MPI1_DIO3, PIN_PULLUP, 1);

    HAL_PIN_Set_Analog(PAD_SA01, 1);
    HAL_PIN_Set_Analog(PAD_SA03, 1);
    HAL_PIN_Set_Analog(PAD_SA05, 1);
    HAL_PIN_Set_Analog(PAD_SA06, 1);
    HAL_PIN_Set_Analog(PAD_SA07, 1);
    HAL_PIN_Set_Analog(PAD_SA10, 1);
    HAL_PIN_Set_Analog(PAD_SA12, 1);
}

void sf32_bl_wdt_stop(void)
{
    WDT_HandleTypeDef hwdt;
    memset(&hwdt, 0, sizeof(hwdt));
    hwdt.Instance = hwp_iwdt;
    __HAL_WDT_PROTECT(&hwdt, 0);
    if (hwdt.Instance->WDT_SR & WDT_WDT_SR_WDT_ACTIVE) {
        __HAL_WDT_STOP(&hwdt);
    }
    hwdt.Instance = hwp_wdt1;
    __HAL_WDT_PROTECT(&hwdt, 0);
    if (hwdt.Instance->WDT_SR & WDT_WDT_SR_WDT_ACTIVE) {
        __HAL_WDT_STOP(&hwdt);
    }
}

void sf32_bl_delay_ms(uint32_t ms)
{
    while (ms-- > 0U) {
        HAL_Delay_us(1000U);
    }
}

static void sf32_cache_invalidate_all(void)
{
    __DSB();
    __ISB();
    if (SCB->CCR & SCB_CCR_IC_Msk) {
        SCB_InvalidateICache();
    }
    if (SCB->CCR & SCB_CCR_DC_Msk) {
        SCB_InvalidateDCache();
    }
    __DSB();
    __ISB();
}

void sf32_bl_board_init(void)
{
    /* Stop any active watchdog first */
    HAL_Delay_us(0);
    sf32_bl_wdt_stop();

    /* Configure clocks: HXT48 -> HCLK 144 MHz, HP_PERI = HXT48 (48 MHz for USART1) */
    HAL_HPAON_EnableXT48();
    HAL_RCC_HCPU_ClockSelect(RCC_CLK_MOD_SYS, RCC_SYSCLK_HXT48);
    HAL_RCC_HCPU_ClockSelect(RCC_CLK_MOD_HP_PERI, RCC_CLK_PERI_HXT48);

    HAL_PMU_EnableDLL(1);
    HAL_RCC_HCPU_ConfigHCLK(144);
    SystemCoreClock = 144000000UL;
    HAL_Delay_us(0);

    /* Configure MPI1 SIP NOR pinmux by package ID and probe dynamically via CherryFlash SFDP */
    uint32_t pid = ((hwp_hpsys_cfg->IDR & HPSYS_CFG_IDR_PID_Msk) >> HPSYS_CFG_IDR_PID_Pos) & 7U;
    if (pid == 0U) {
        pinmux_mpi1_puya_base();
    } else {
        pinmux_mpi1_gd();
    }

    memset(&s_spi_host, 0, sizeof(s_spi_host));
    s_spi_host.spi_idx = 1U;
    s_spi_host.iomode  = (pid == 0U) ? CHRY_SPI_IOMODE_SINGLE : CHRY_SPI_IOMODE_QUAD;
    s_spi_host.format  = CHRY_SPI_FORMAT_MODE0;
    s_spi_host.dma_enable = false;

    if (chry_spi_init(&s_spi_host) == 0 &&
        chry_norflash_init(&s_nor, &s_spi_host, 1U, 48000000UL) == 0) {
        /* For PUYA SIP packages, DIO2 pad depends on SFDP-detected density (32Mb vs 64Mb) */
        if (pid == 0U) {
            pinmux_mpi1_puya_ext(s_nor.size >= 0x00800000UL);
            s_spi_host.iomode = CHRY_SPI_IOMODE_QUAD;
            (void)chry_norflash_init(&s_nor, &s_spi_host, 1U, 48000000UL);
        }
        /* JESD216 1.0 (9-DWORD BFPT, e.g. PUYA P25Q32H) omits DWORD11 page_size_exponent,
         * so CherryFlash conservatively falls back to 1 B. Promote to standard 256 B NOR page. */
        if (s_nor.page_size < SF32_FLASH_PAGE_BYTES) {
            s_nor.page_size = SF32_FLASH_PAGE_BYTES;
        }
        /* Prefer SFDP 4 KiB sector erase (0x20) over 256 B page erase (0x81) so 4 KiB SMART
         * and META sector erases run in 1 command (~35 ms) instead of 16 page erases (~280 ms). */
        for (uint8_t et = 0U; et < 4U; et++) {
            if (s_nor.erase_types[et].size == SF32_FLASH_SECTOR_BYTES &&
                s_nor.erase_types[et].opcode != 0U) {
                s_nor.sector_size  = s_nor.erase_types[et].size;
                s_nor.erase_opcode = s_nor.erase_types[et].opcode;
                s_nor.erase_type   = et;
                break;
            }
        }
        /* Program MPI1 AHB XIP read engine from SFDP-discovered read opcode/lines/dummy */
        sf32_mpi1_configure_xip(&s_nor);
        s_flash_ready = (s_nor.size >= SF32_FLASH_SIZE &&
                         s_nor.sector_size > 0U &&
                         (SF32_FLASH_SECTOR_BYTES % s_nor.sector_size) == 0U);
    } else {
        s_flash_ready = false;
    }

    sf32_cache_invalidate_all();
}

static bool flash_addr_writable(uint32_t addr, uint32_t len)
{
    if (!s_flash_ready || len == 0U) return false;
    if (addr < SF32_APP_BASE) return false; /* Protect ftab, stage-2 BL, and CH32-BL */
    if (addr > (SF32_FLASH_BASE + s_nor.size)) return false;
    if (len > ((SF32_FLASH_BASE + s_nor.size) - addr)) return false;
    return true;
}

static bool sf32_flash_read(uint32_t addr, void *buf, uint32_t len)
{
    if (!s_flash_ready || buf == NULL) return false;
    if (addr < SF32_FLASH_BASE || addr > (SF32_FLASH_BASE + s_nor.size)) return false;
    if (len > ((SF32_FLASH_BASE + s_nor.size) - addr)) return false;
    if (len == 0U) return true;

    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    int ret = chry_norflash_read(&s_nor, addr - SF32_FLASH_BASE, (uint8_t *)buf, len);
    __set_PRIMASK(primask);
    return (ret == 0);
}

static bool sf32_flash_erase(uint32_t addr, uint32_t len)
{
    if (!flash_addr_writable(addr, len)) return false;
    if ((addr & (SF32_FLASH_SECTOR_BYTES - 1U)) != 0U) return false;
    if ((len & (SF32_FLASH_SECTOR_BYTES - 1U)) != 0U) return false;

    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    int ret = chry_norflash_erase(&s_nor, addr - SF32_FLASH_BASE, len);
    sf32_cache_invalidate_all();
    __set_PRIMASK(primask);
    return (ret == 0);
}

static bool sf32_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
    if (!flash_addr_writable(addr, len) || buf == NULL) return false;

    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    int ret = chry_norflash_write(&s_nor, addr - SF32_FLASH_BASE, (const uint8_t *)buf, len);
    sf32_cache_invalidate_all();
    __set_PRIMASK(primask);
    return (ret == 0);
}

static void sf32_crash_count_set(uint8_t cnt)
{
    hwp_rtc->BKP9R = SF32_BKP_CRASH_MAGIC | (uint32_t)cnt;
}

void sf32_bl_reboot(void)
{
#ifndef SF32_APP_BUILD
    sf32_uart_flush_tx();
#endif
    sf32_bl_delay_ms(10U);
    HAL_PMU_Reboot();
    for (;;) {
        __NOP();
    }
}

static const bl_layout_t s_sf32_layout = {
    .app_base           = SF32_APP_BASE,
    .staging_base       = SF32_STAGING_BASE,
    .backup_base        = SF32_BACKUP_BASE,
    .meta_base          = { SF32_META0_BASE, SF32_META1_BASE },
    .slot_size          = SF32_SLOT_SIZE,
    .image_magic        = SF32_IMAGE_MAGIC,
    .meta_magic         = SF32_META_MAGIC,
    .flash_page_bytes   = SF32_FLASH_PAGE_BYTES,
    .erase_sector_bytes = SF32_FLASH_SECTOR_BYTES,
    .meta_erase_bytes   = SF32_FLASH_SECTOR_BYTES,
    .erased_word        = 0xFFFFFFFFUL,
    .trial_max_tries    = SF32_MAX_TRIAL_BOOTS,
};

#ifndef SF32_APP_BUILD
static bool sf32_boot_request_take(void)
{
    uint32_t v = hwp_rtc->BKP8R;
    if ((v & SF32_BKP_REQ_MASK) != SF32_BKP_REQ_MAGIC) return false;
    bool requested = ((v & 0xFFFFUL) != 0U);
    hwp_rtc->BKP8R = SF32_BKP_REQ_MAGIC;
    return requested;
}

static bool sf32_rescue_pin_low(void)
{
    return false;
}

static uint8_t sf32_crash_count_get(void)
{
    uint32_t v = hwp_rtc->BKP9R;
    if ((v & SF32_BKP_CRASH_MASK) != SF32_BKP_CRASH_MAGIC) return 0U;
    return (uint8_t)(v & 0xFFUL);
}

static void sf32_wdt_start_trial(void)
{
    /* Enable IWDT full-chip reset in PMUC WER (~5-7 s timeout on RC10K) */
    WDT_HandleTypeDef hwdt;
    memset(&hwdt, 0, sizeof(hwdt));
    hwdt.Instance = hwp_iwdt;
    hwdt.Init.Reload  = 50000U;
    hwdt.Init.Reload2 = 1000U;

    HAL_PMU_SetWdt(IWDT_BASE);
    __HAL_WDT_PROTECT(&hwdt, 0);
    __HAL_WDT_INT(&hwdt, 0); /* Reset only */
    HAL_WDT_Init(&hwdt);
}

static void sf32_jump_to_app(void)
{
    uint32_t app_base = SF32_APP_BASE;
    uint32_t sp = *(volatile const uint32_t *)(uintptr_t)app_base;
    uint32_t pc = *(volatile const uint32_t *)(uintptr_t)(app_base + 4U);

    sf32_uart_flush_tx();
    sf32_uart_deinit();

    __disable_irq();
    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL  = 0U;

    for (uint32_t i = 0U; i < 4U; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFUL;
        NVIC->ICPR[i] = 0xFFFFFFFFUL;
    }

    sf32_cache_invalidate_all();

    SCB->VTOR = app_base;
    __set_MSPLIM(0U);
    __set_MSP(sp);
    __DSB();
    __ISB();
    __enable_irq();

    void (*entry)(void) = (void (*)(void))(uintptr_t)pc;
    entry();
    for (;;) {
        __NOP();
    }
}

static const bl_port_ops_t s_sf32_ops = {
    .flash_read           = sf32_flash_read,
    .flash_erase          = sf32_flash_erase,
    .flash_write          = sf32_flash_write,
    .boot_request_take    = sf32_boot_request_take,
    .rescue_pin_low       = sf32_rescue_pin_low,
    .crash_count_get      = sf32_crash_count_get,
    .crash_count_set      = sf32_crash_count_set,
    .trial_watchdog_start = sf32_wdt_start_trial,
    .jump_to_app          = sf32_jump_to_app,
};

const bl_layout_t *sf32_bl_get_layout(void) { return &s_sf32_layout; }
const bl_port_ops_t *sf32_bl_get_ops(void)  { return &s_sf32_ops; }
#else
static const bl_port_ops_t s_sf32_app_ops = {
    .flash_read  = sf32_flash_read,
    .flash_erase = sf32_flash_erase,
    .flash_write = sf32_flash_write,
};

bool Ota_ConfirmBootIfTrial(void)
{
    bl_meta_t meta;

    sf32_bl_wdt_stop();
    sf32_crash_count_set(0U);

    if (!bl_meta_load(&s_sf32_layout, &s_sf32_app_ops, &meta)) {
        return false;
    }
    if (meta.state != BL_STATE_TRIAL) {
        return true;
    }

    meta.state = BL_STATE_CONFIRMED;
    meta.tries_left = 0U;
    meta.last_error = BL_OK;
    return bl_meta_save(&s_sf32_layout, &s_sf32_app_ops, &meta);
}

void Ota_RebootToBootloader(void)
{
    sf32_bl_wdt_stop();
    hwp_rtc->BKP8R = SF32_BKP_REQ_MAGIC | 1UL;
    sf32_bl_reboot();
}
#endif
