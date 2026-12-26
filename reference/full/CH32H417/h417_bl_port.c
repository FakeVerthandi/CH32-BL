/* CH32H417 硬件端口层：
 * - 系统时钟配置（HSE 25 MHz -> PLL 400 MHz / HCLK 100 MHz）与切回 HSI
 * - 状态指示灯（PB12/13/14）与救援键（PD2）
 * - 片上 Flash 安全擦写（.data.ramcode 全内联 SRAM 执行，规避 XIP 总线死锁）
 * - 保留 SRAM（0x2017EE00）软复位交接槽与 V3F 应用试跑确认入口
 * - 试跑 IWDG 与 V3F 应用 M 模式跳转交接
 */
#include "h417_bl.h"

#include "ch32h417.h"
#include "ch32h417_flash.h"
#include "ch32h417_gpio.h"
#include "ch32h417_iwdg.h"
#include "ch32h417_pwr.h"
#include "ch32h417_rcc.h"
#include "debug.h"
#include "system_ch32h417.h"
#include <string.h>

#define BL_RESCUE_KEY_PORT  GPIOD
#define BL_RESCUE_KEY_PIN   GPIO_Pin_2   /* SW4，低电平有效 */

#define BL_LED_PORT         GPIOB
#define BL_LED_G_PIN        GPIO_Pin_12
#define BL_LED_Y_PIN        GPIO_Pin_13
#define BL_LED_R_PIN        GPIO_Pin_14

#define OTA_FLASH_ERASED_WCH 0xE339E339UL
#define OTA_FLASH_KEY1       0x45670123UL
#define OTA_FLASH_KEY2       0xCDEF89ABUL

/* ==================== 1. System Clock ==================== */
uint32_t SystemClock = HSI_VALUE;
uint32_t SystemCoreClock = HSI_VALUE;
uint32_t HCLKClock = HSI_VALUE;

static void clock_wait(volatile uint32_t *reg, uint32_t mask, uint32_t value)
{
    uint32_t budget = 2000000U;
    while ((*reg & mask) != value) {
        if (!--budget) {
            NVIC_SystemReset();
            for (;;) {}
        }
    }
}

void BlClock_ResetToHsi(void)
{
    /* 先确认 HSI 稳定，再切回 HSI 后停止 PLL。 */
    RCC->CTLR |= RCC_HSION;
    clock_wait(&RCC->CTLR, RCC_HSIRDY, RCC_HSIRDY);

    RCC->CFGR0 &= ~(uint32_t)RCC_SW;
    clock_wait(&RCC->CFGR0, RCC_SWS, 0U);

    /* 关闭系统 PLL 输出与其余高速时钟。 */
    RCC->PLLCFGR &= ~(uint32_t)RCC_SYSPLL_GATE;
    RCC->CTLR &= ~(uint32_t)(RCC_PLLON | RCC_USBHS_PLLON | RCC_ETH_PLLON | RCC_SERDES_PLLON | RCC_HSEON);

    clock_wait(&RCC->CTLR, RCC_PLLRDY | RCC_USBHS_PLLRDY | RCC_HSERDY, 0U);
    /* 恢复分频、PLL 配置和低频 Flash 访问延时。 */
    RCC->CFGR0 &= (uint32_t)0x305C0000UL;
    RCC->PLLCFGR &= (uint32_t)0x0FFFC000UL;
    RCC->PLLCFGR |= (uint32_t)0x00000004UL;
    RCC->CFGR2 &= (uint32_t)0x0C600000UL;
    RCC->PLLCFGR2 &= (uint32_t)0xFFF0E080UL;
    RCC->PLLCFGR2 |= (uint32_t)0x00080020UL;
    RCC->INTR = 0x00FF0000UL;

    FLASH->ACTLR &= ~(uint32_t)0x3UL;

    SystemClock = HSI_VALUE;
    SystemCoreClock = HSI_VALUE;
    HCLKClock = HSI_VALUE;
}

void BlClock_Init(void)
{
    __IO uint32_t cnt = 0U;
    uint32_t hse_ok = 0U;
    uint32_t tmp;

    BlClock_ResetToHsi();

    /* 等待 25 MHz 外部晶振，起振失败时回退内部 HSI。 */
    RCC->CTLR |= RCC_HSEON;
    do {
        if (RCC->CTLR & RCC_HSERDY) {
            hse_ok = 1U;
            break;
        }
        ++cnt;
    } while (cnt < HSE_STARTUP_TIMEOUT);

    /* 25 MHz x 16 = 400 MHz，V3F HCLK 四分频为 100 MHz。 */
    RCC->PLLCFGR &= ~(uint32_t)(RCC_PLLMUL | RCC_PLL_SRC_DIV | RCC_PLLSRC);
    RCC->PLLCFGR |= (uint32_t)(RCC_PLLMUL16 | RCC_PLL_SRC_DIV1 | (hse_ok ? RCC_PLLSRC_HSE : RCC_PLLSRC_HSI));
    clock_wait(&RCC->PLLCFGR, RCC_PLLSRC, (hse_ok ? RCC_PLLSRC_HSE : RCC_PLLSRC_HSI));

    RCC->CTLR |= RCC_PLLON;
    clock_wait(&RCC->CTLR, RCC_PLLRDY, RCC_PLLRDY);

    RCC->PLLCFGR &= ~(uint32_t)(RCC_SYSPLL_GATE | RCC_SYSPLL_SEL);
    clock_wait(&RCC->PLLCFGR, RCC_SYSPLL_SEL, 0U);

    RCC->CFGR0 &= ~(uint32_t)(RCC_HPRE | RCC_FPRE);
    RCC->CFGR0 |= (uint32_t)(RCC_HPRE_DIV1 | RCC_FPRE_DIV4);

    tmp = FLASH->ACTLR;
    tmp &= ~(uint32_t)0x3UL;
    tmp |= FLASH_ACTLR_LATENCY_HCLK_DIV2;
    FLASH->ACTLR = tmp;

    RCC->PLLCFGR |= RCC_SYSPLL_GATE;
    RCC->CFGR0 &= ~(uint32_t)RCC_SW;
    RCC->CFGR0 |= RCC_SW_PLL;
    clock_wait(&RCC->CFGR0, RCC_SWS, 0x08U);

    SystemClock = 400000000UL;
    SystemCoreClock = 100000000UL;
    HCLKClock = 100000000UL;
}

/* ==================== 2. Board LED & Rescue Key ==================== */
void BlLed_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    RCC_HB1PeriphClockCmd(RCC_HB1Periph_PWR, ENABLE);
    PWR_VIO18ModeCfg(PWR_VIO18CFGMODE_SW);
    PWR_VIO18LevelCfg(PWR_VIO18Level_MODE5);
    RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOB, ENABLE);

    GPIO_ResetBits(BL_LED_PORT, BL_LED_G_PIN | BL_LED_Y_PIN | BL_LED_R_PIN);
    gpio.GPIO_Pin = BL_LED_G_PIN | BL_LED_Y_PIN | BL_LED_R_PIN;
    gpio.GPIO_Speed = GPIO_Speed_Low;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(BL_LED_PORT, &gpio);
}

void BlLed_Set(uint8_t g, uint8_t y, uint8_t r)
{
    GPIO_WriteBit(BL_LED_PORT, BL_LED_G_PIN, g ? Bit_SET : Bit_RESET);
    GPIO_WriteBit(BL_LED_PORT, BL_LED_Y_PIN, y ? Bit_SET : Bit_RESET);
    GPIO_WriteBit(BL_LED_PORT, BL_LED_R_PIN, r ? Bit_SET : Bit_RESET);
}

uint8_t BlPort_RescueKeyHeld(void)
{
    GPIO_InitTypeDef gpio = {0};
    uint32_t low_ticks = 0U;
    uint32_t i;

    RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOD, ENABLE);
    gpio.GPIO_Pin = BL_RESCUE_KEY_PIN;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    gpio.GPIO_Speed = GPIO_Speed_Low;
    GPIO_Init(BL_RESCUE_KEY_PORT, &gpio);
    Delay_Ms(10U);

    if (GPIO_ReadInputDataBit(BL_RESCUE_KEY_PORT, BL_RESCUE_KEY_PIN) != Bit_RESET) {
        return 0U;
    }
    /* 初次为低后再采样 30 次，每次间隔 10 ms，至少 25 次为低才生效。 */
    for (i = 0U; i < 30U; ++i) {
        Delay_Ms(10U);
        if (GPIO_ReadInputDataBit(BL_RESCUE_KEY_PORT, BL_RESCUE_KEY_PIN) == Bit_RESET) {
            ++low_ticks;
        }
    }
    return (low_ticks >= 25U) ? 1U : 0U;
}

/* ==================== 3. On-Chip Flash Safe XIP Erase/Program ==================== */
static inline uint8_t flash_word_is_blank(uint32_t w)
{
    return (w == OTA_FLASH_ERASED_WCH) ? 1U : 0U;
}

uint8_t OtaFlash_RangeIsBlank(uint32_t offset, uint32_t length)
{
    const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)(OTA_FLASH_EXEC_BASE + offset);
    uint32_t words = length >> 2;
    uint32_t i;

    __asm__ volatile("fence iorw, iorw\nfence.i" ::: "memory");
    for (i = 0U; i < words; ++i) {
        if (!flash_word_is_blank(p[i])) {
            return 0U;
        }
    }
    return 1U;
}

static inline uint32_t ota_flash_irq_enter(void)
{
    uint32_t usb_en = NVIC_GetStatusIRQ(USBFS_IRQn);
    if (usb_en) {
        NVIC_DisableIRQ(USBFS_IRQn);
    }
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    return usb_en;
}

static inline void ota_flash_irq_exit(uint32_t usb_en)
{
    __asm__ volatile("fence iorw, iorw\nfence.i" ::: "memory");
    if (usb_en) {
        NVIC_EnableIRQ(USBFS_IRQn);
    }
}

uint32_t OtaFlash_GetPageSize(void)
{
    return (FLASH_GetCapacity() == FLASHCapacity_960K) ? 8192U : 4096U;
}

uint32_t OtaFlash_GetCapacityBytes(void)
{
    return (FLASH_GetCapacity() == FLASHCapacity_960K) ? (960UL * 1024UL) : (480UL * 1024UL);
}

/* RM 46.3 / 46.5：即使在 960 KiB 模式也只允许操作单个已分配槽。 */
static uint8_t writable(uint32_t off, uint32_t n)
{
    uint32_t end;
    if (off < OTA_V3F_BASE) return 0;
    if (off < OTA_V5F_BASE) end = OTA_V3F_BASE + OTA_V3F_SLOT_SIZE;
    else if (off < OTA_V5F_BASE + OTA_V5F_SLOT_SIZE) end = OTA_V5F_BASE + OTA_V5F_SLOT_SIZE;
    else if (off < OTA_META0_BASE) return 0;
    else if (off < OTA_META1_BASE) end = OTA_META0_BASE + OTA_META_PAGE_SIZE;
    else end = OTA_META1_BASE + OTA_META_PAGE_SIZE;
    return off < end && n <= end - off && end <= OtaFlash_GetCapacityBytes() &&
           !(FLASH->ACTLR & (FLASH_ACTLR_EHMOD | FLASH_ACTLR_ENHANCE_STATUS)) &&
           !(FLASH->STATR & (FLASH_FLAG_BSY | FLASH_STATR_WRBSY)) &&
           (FLASH->CTLR & FLASH_CTLR_LOCK);
}

static inline __attribute__((always_inline)) uint8_t wait_program(uint32_t mask)
{
    uint32_t budget = 2000000U;
    while (FLASH->STATR & mask) {
        if (--budget == 0U) return 0U;
    }
    return 1U;
}

/* BL 为纯 Flash XIP，擦除与快速页编程全流程必须驻留 SRAM（.data.ramcode）执行，
 * 避免 Flash 进入忙态锁死总线引发取指死锁。函数体内严禁调用任何 Flash 驻留子函数。 */
static __attribute__((section(".data.ramcode"), noinline, optimize("O2")))
uint8_t erase_page_ram(uint32_t prog_addr)
{
    uint8_t ok = 0U;

    FLASH->KEYR = OTA_FLASH_KEY1;
    FLASH->KEYR = OTA_FLASH_KEY2;
    if (FLASH->CTLR & FLASH_CTLR_LOCK) {
        goto finish;
    }
    FLASH->STATR = FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR;
    if (!wait_program(FLASH_FLAG_BSY)) {
        return 0U;
    }
    FLASH->CTLR |= FLASH_CTLR_PER;
    FLASH->ADDR = prog_addr;
    FLASH->CTLR |= FLASH_CTLR_STRT;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if (!wait_program(FLASH_FLAG_BSY)) {
        return 0U;
    }
    FLASH->CTLR &= ~FLASH_CTLR_PER;
    ok = (FLASH->STATR & FLASH_FLAG_WRPRTERR) ? 0U : 1U;
    FLASH->STATR = FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR;
finish:
    FLASH->CTLR |= FLASH_CTLR_LOCK;
    __asm__ volatile("fence iorw, iorw\nfence.i" ::: "memory");
    return ok;
}

static __attribute__((section(".data.ramcode"), noinline, optimize("O2")))
uint8_t program_page(uint32_t address, const uint32_t *src)
{
    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)address;
    uint8_t ok = 0U;

    FLASH->KEYR = OTA_FLASH_KEY1;
    FLASH->KEYR = OTA_FLASH_KEY2;
    FLASH->MODEKEYR = OTA_FLASH_KEY1;
    FLASH->MODEKEYR = OTA_FLASH_KEY2;
    if (FLASH->CTLR & (FLASH_CTLR_LOCK | FLASH_CTLR_FAST_LOCK)) {
        goto done;
    }
    FLASH->STATR = FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR;
    FLASH->CTLR |= FLASH_CTLR_PAGE_PG;
    if (!wait_program(FLASH_FLAG_BSY | FLASH_STATR_WRBSY)) {
        return 0U;
    }
    for (unsigned i = 0; i < OTA_FLASH_PAGE_BYTES / 4U; ++i) {
        dst[i] = src[i];
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        if (!wait_program(FLASH_STATR_WRBSY)) {
            return 0U;
        }
        if (FLASH->STATR & FLASH_FLAG_WRPRTERR) {
            goto done;
        }
    }
    FLASH->CTLR |= FLASH_CTLR_PG_STRT;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if (!wait_program(FLASH_FLAG_BSY | FLASH_STATR_WRBSY)) {
        return 0U;
    }
    ok = (FLASH->STATR & FLASH_FLAG_WRPRTERR) ? 0U : 1U;
done:
    FLASH->CTLR &= ~FLASH_CTLR_PAGE_PG;
    FLASH->STATR = FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR;
    FLASH->CTLR |= FLASH_CTLR_FAST_LOCK | FLASH_CTLR_LOCK;
    __asm__ volatile("fence iorw, iorw\nfence.i" ::: "memory");
    return ok;
}

/* 仅逐页擦除，禁用 EVT 的 FLASH_ROM_ERASE。退出临界区后再查空整段。 */
uint8_t OtaFlash_EraseRange(uint32_t offset, uint32_t length)
{
    uint32_t page_sz = OtaFlash_GetPageSize();
    uint32_t addr;
    uint32_t irq_state;
    uint8_t ok = 1U;

    if (length == 0U || offset < OTA_FLASH_MIN_WRITABLE_OFF) {
        return 0U;
    }
    if (!writable(offset, length)) {
        return 0U;
    }
    if ((offset & (page_sz - 1U)) != 0U || (length & (page_sz - 1U)) != 0U) {
        return 0U;
    }

    irq_state = ota_flash_irq_enter();
    for (addr = offset; addr < offset + length; addr += page_sz) {
        if (!erase_page_ram(OTA_FLASH_PROG(addr))) {
            ok = 0U;
            break;
        }
    }
    ota_flash_irq_exit(irq_state);

    if (ok && !OtaFlash_RangeIsBlank(offset, length)) {
        ok = 0U;
    }
    return ok;
}

uint8_t OtaFlash_WriteRange(uint32_t offset, const uint8_t *data, uint32_t length)
{
    uint32_t off;
    uint32_t page[OTA_FLASH_PAGE_BYTES / 4U];
    uint32_t irq_state;
    uint8_t ok = 1U;

    if (data == NULL || length == 0U || offset < OTA_FLASH_MIN_WRITABLE_OFF) {
        return 0U;
    }
    if (!writable(offset, length)) {
        return 0U;
    }
    if ((offset & (OTA_FLASH_PAGE_BYTES - 1U)) != 0U) {
        return 0U;
    }

    for (off = 0U; off < length; off += OTA_FLASH_PAGE_BYTES) {
        uint32_t chunk = length - off;
        if (chunk > OTA_FLASH_PAGE_BYTES) {
            chunk = OTA_FLASH_PAGE_BYTES;
        }
        /* 先确认整页为芯片擦除态，禁止直接重写断电残页。 */
        if (!OtaFlash_RangeIsBlank(offset + off, OTA_FLASH_PAGE_BYTES)) {
            return 0U;
        }
        memset(page, 0xFF, sizeof(page));
        memcpy(page, data + off, chunk);

        irq_state = ota_flash_irq_enter();
        FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);
        ok = program_page(OTA_FLASH_PROG(offset + off), page);
        ota_flash_irq_exit(irq_state);

        if (!ok || memcmp(OTA_FLASH_PTR(offset + off), page, sizeof(page)) != 0) {
            return 0U;
        }
    }
    return 1U;
}

/* ==================== 4. SRAM Soft-Reset Handoff & APP Hooks ==================== */
static void handoff_read(H417OtaHandoff_t *out)
{
    const volatile H417OtaHandoff_t *slot = (const volatile H417OtaHandoff_t *)OTA_HANDOFF_ADDR;
    H417OtaHandoff_t tmp;

    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    memcpy(&tmp, (const void *)slot, sizeof(tmp));
    if (tmp.magic == OTA_HANDOFF_MAGIC &&
        tmp.crc32 == Ota_Crc32(&tmp, sizeof(tmp) - 4U)) {
        *out = tmp;
        return;
    }
    memset(out, 0, sizeof(*out));
    out->magic = OTA_HANDOFF_MAGIC;
}

static void handoff_write(const H417OtaHandoff_t *in)
{
    volatile H417OtaHandoff_t *slot = (volatile H417OtaHandoff_t *)OTA_HANDOFF_ADDR;
    H417OtaHandoff_t tmp = *in;

    tmp.magic = OTA_HANDOFF_MAGIC;
    tmp.crc32 = Ota_Crc32(&tmp, sizeof(tmp) - 4U);
    memcpy((void *)slot, &tmp, sizeof(tmp));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

uint8_t Ota_HandoffCheckBootReq(uint8_t clear)
{
    H417OtaHandoff_t h;
    uint8_t hit;

    handoff_read(&h);
    hit = (h.boot_req == OTA_HANDOFF_BOOT_REQ_MAGIC) ? 1U : 0U;
    if (hit && clear) {
        h.boot_req = 0U;
        handoff_write(&h);
    }
    return hit;
}

void Ota_HandoffSetBootReq(void)
{
    H417OtaHandoff_t h;
    handoff_read(&h);
    h.boot_req = OTA_HANDOFF_BOOT_REQ_MAGIC;
    handoff_write(&h);
}

uint8_t Ota_HandoffGetCrashCount(void)
{
    H417OtaHandoff_t h;
    handoff_read(&h);
    return (uint8_t)(h.crash_count & 0xFFU);
}

void Ota_HandoffSetCrashCount(uint8_t count)
{
    H417OtaHandoff_t h;
    handoff_read(&h);
    h.crash_count = count;
    handoff_write(&h);
}

uint8_t Ota_HandoffIsTrialMark(void)
{
    H417OtaHandoff_t h;
    handoff_read(&h);
    return (h.trial_mark == OTA_HANDOFF_TRIAL_MAGIC) ? 1U : 0U;
}

void Ota_HandoffSetTrialMark(uint8_t on)
{
    H417OtaHandoff_t h;
    handoff_read(&h);
    h.trial_mark = on ? OTA_HANDOFF_TRIAL_MAGIC : 0U;
    handoff_write(&h);
}

uint8_t Ota_HandoffCheckConfirmReq(uint8_t clear)
{
    H417OtaHandoff_t h;
    H417OtaMeta_t m;
    uint8_t hit;

    handoff_read(&h);
    hit = h.confirm_req == OTA_HANDOFF_CONFIRM_MAGIC && Ota_MetaLoad(&m) &&
          m.state == OTA_STATE_TRIAL && h.trial_seq == m.seq;
    if (h.confirm_req && clear) {
        h.confirm_req = 0U;
        handoff_write(&h);
    }
    return hit;
}

void Ota_HandoffSetConfirmReq(void)
{
    H417OtaHandoff_t h;
    H417OtaMeta_t m;

    handoff_read(&h);
    if (!Ota_MetaLoad(&m) || m.state != OTA_STATE_TRIAL) {
        return;
    }
    h.trial_seq = m.seq;
    h.confirm_req = OTA_HANDOFF_CONFIRM_MAGIC;
    handoff_write(&h);
}

/* 应用层只写 SRAM 交接槽并复位，复位后由单核 BL 落盘。 */
void Ota_RebootToBootloader(void)
{
    Ota_HandoffSetBootReq();
    Ota_HandoffSetCrashCount(0U);
    Ota_HandoffSetTrialMark(0U);
    NVIC_SystemReset();
    for (;;) {
        __NOP();
    }
}

/* V5F 仍在运行时只允许更新 SRAM，严禁在此处擦写片上 META。 */
uint8_t Ota_ConfirmBootIfTrial(void)
{
    H417OtaMeta_t meta;

    Ota_HandoffSetCrashCount(0U);
    if (!Ota_MetaLoad(&meta)) {
        Ota_HandoffSetTrialMark(0U);
        return 0U;
    }
    if (meta.state == OTA_STATE_TRIAL) {
        IWDG_ReloadCounter();
        Ota_HandoffSetConfirmReq();
        Ota_HandoffSetTrialMark(0U);
        NVIC_SystemReset();
        for (;;) {
            __NOP();
        }
    }
    if (Ota_HandoffIsTrialMark()) {
        Ota_HandoffSetTrialMark(0U);
    }
    return 0U;
}

/* ==================== 5. Trial IWDG & V3F App Handoff ==================== */
static void start_trial_iwdg(void)
{
    /* LSI 标称 40 kHz，128 分频，重载 2500 标称约 8 s，按 60 kHz 校核最短窗口。 */
    uint32_t budget = 2000000U;
    RCC_LSICmd(ENABLE);
    while (!(RCC->RSTSCKR & RCC_LSIRDY)) {
        if (!--budget) {
            NVIC_SystemReset();
            for (;;) {}
        }
    }
    IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
    IWDG_SetPrescaler(IWDG_Prescaler_128);
    IWDG_SetReload(2500U);
    IWDG_Enable();
    while (IWDG->STATR & (IWDG_FLAG_PVU | IWDG_FLAG_RVU)) {
        if (!--budget) {
            NVIC_SystemReset();
            for (;;) {}
        }
    }
    IWDG_ReloadCounter();
}

void BlPort_JumpToV3fApp(uint8_t with_trial_wdg)
{
    uint32_t i;

    BlLed_Set(1U, 0U, 0U);
    BlUsb_DeInit();
    ExtFlash_DeInit();

    /* 清空 PFIC 的使能、挂起位以及 BL 使用的 SysTick0。 */
    for (i = 0U; i < 8U; ++i) {
        NVIC->IRER[i] = 0xFFFFFFFFUL;
        NVIC->IPRR[i] = 0xFFFFFFFFUL;
    }
    SysTick0->CTLR = 0U;
    SysTick0->ISR = 0U;
    SysTick0->CNT = 0U;
    SysTick0->CMP = 0U;

    /* 先复位 GPIO，再关闭外设时钟。 */
    GPIO_DeInit(GPIOA);
    GPIO_DeInit(GPIOB);
    GPIO_DeInit(GPIOD);
    RCC_HB2PeriphClockCmd(RCC_HB2Periph_SPI1 | RCC_HB2Periph_AFIO |
                          RCC_HB2Periph_GPIOA | RCC_HB2Periph_GPIOB | RCC_HB2Periph_GPIOD,
                          DISABLE);

    /* 应用的 _load_base 会重新配置 PLL，交接前切回 HSI。 */
    BlClock_ResetToHsi();

    Ota_HandoffSetTrialMark(with_trial_wdg ? 1U : 0U);
    if (with_trial_wdg) {
        start_trial_iwdg();
    }

    /* 由软件中断进入 M 模式，SW_Handler 完成最后的屏障与跳转。 */
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    NVIC_EnableIRQ(Software_IRQn);
    NVIC_SetPendingIRQ(Software_IRQn);
    for (;;) {
        __NOP();
    }
}
