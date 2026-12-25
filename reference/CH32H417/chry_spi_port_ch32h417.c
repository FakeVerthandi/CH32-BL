/*
 * CH32H417 V3F CherryFlash single-line SPI1 host port (PA4 CS, PA5-PA7 SPI1).
 * Uses V3F-private SysTick0 for chry_spi_get_time_us() because V3F does not
 * implement UCYCLE/MCYCLE (reads 0).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "chry_spi.h"

#include "ch32h417.h"
#include "core_riscv.h"
#include "system_ch32h417.h"

#define CH32H417_SPI_POLL_TIMEOUT 100000U
#define CH32H417_SPI_DEFAULT_IDX  1U

static uint32_t g_spi1_freq_hz = 0U;
static uint8_t  g_time_inited = 0U;
static uint32_t g_time_last_cycle = 0U;
static uint32_t g_time_accum_us = 0U;
static uint32_t g_time_rem_cycles = 0U;

/* 按 EVT 的 STATR/DATAR 访问宽度内联字节收发；每次传输清空 RX 并保留超时保护。 */
static inline int spi1_wait_flag(uint16_t flag, FlagStatus expected)
{
    uint32_t remaining = CH32H417_SPI_POLL_TIMEOUT;

    while (remaining-- > 0U) {
        if (((SPI1->STATR & flag) != 0U) == (expected == SET)) {
            return 0;
        }
    }
    return -CHRY_SPI_ERR_TIMEOUT;
}

static inline int spi1_transfer_byte(uint8_t tx, uint8_t *rx)
{
    uint8_t value;
    int ret;

    ret = spi1_wait_flag(SPI_I2S_FLAG_TXE, SET);
    if (ret != 0) {
        return ret;
    }

    SPI1->DATAR = tx;

    ret = spi1_wait_flag(SPI_I2S_FLAG_RXNE, SET);
    if (ret != 0) {
        return ret;
    }

    value = (uint8_t)SPI1->DATAR;
    if (rx != NULL) {
        *rx = value;
    }
    return 0;
}

static void spi1_drain_rx(void)
{
    if (SPI_I2S_GetFlagStatus(SPI1, SPI_I2S_FLAG_RXNE) != RESET ||
        SPI_I2S_GetFlagStatus(SPI1, SPI_I2S_FLAG_OVR) != RESET) {
        (void)SPI1->DATAR;
        (void)SPI1->STATR;
    }
}

/* HSRXEN=0 时依次尝试 HCLK/2 到 HCLK/256。 */
static int spi1_select_prescaler(uint32_t freq, uint16_t *prescaler_out)
{
    static const uint16_t k_modes[8] = {
        SPI_BaudRatePrescaler_Mode0,
        SPI_BaudRatePrescaler_Mode1,
        SPI_BaudRatePrescaler_Mode2,
        SPI_BaudRatePrescaler_Mode3,
        SPI_BaudRatePrescaler_Mode4,
        SPI_BaudRatePrescaler_Mode5,
        SPI_BaudRatePrescaler_Mode6,
        SPI_BaudRatePrescaler_Mode7,
    };
    uint32_t src_clk = (HCLKClock != 0U) ? HCLKClock : SystemCoreClock;
    uint32_t i;

    if (freq == 0U || src_clk == 0U) {
        return -CHRY_SPI_ERR_INVAL;
    }

    for (i = 0U; i < 8U; ++i) {
        uint32_t div = 2U << i;
        if (((src_clk + div - 1U) / div) <= freq) {
            *prescaler_out = k_modes[i];
            return 0;
        }
    }
    return -CHRY_SPI_ERR_RANGE;
}

int chry_spi_init(struct chry_spi_host *host)
{
    GPIO_InitTypeDef gpio = {0};
    SPI_InitTypeDef spi = {0};

    if (host == NULL || host->spi_idx != CH32H417_SPI_DEFAULT_IDX) {
        return -CHRY_SPI_ERR_INVAL;
    }
    if (host->iomode != CHRY_SPI_IOMODE_SINGLE) {
        return -CHRY_SPI_ERR_SUPPORT;
    }
    if (host->format > CHRY_SPI_FORMAT_MODE3) {
        return -CHRY_SPI_ERR_INVAL;
    }

    RCC_HB2PeriphClockCmd(RCC_HB2Periph_AFIO | RCC_HB2Periph_GPIOA | RCC_HB2Periph_SPI1, ENABLE);

    GPIO_PinAFConfig(GPIOA, GPIO_PinSource5, GPIO_AF5);
    GPIO_PinAFConfig(GPIOA, GPIO_PinSource6, GPIO_AF5);
    GPIO_PinAFConfig(GPIOA, GPIO_PinSource7, GPIO_AF5);

    gpio.GPIO_Pin = GPIO_Pin_5 | GPIO_Pin_7;
    gpio.GPIO_Speed = GPIO_Speed_Very_High;
    gpio.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOA, &gpio);

    gpio.GPIO_Pin = GPIO_Pin_6;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(GPIOA, &gpio);

    SPI_I2S_DeInit(SPI1);
    SPI_StructInit(&spi);
    spi.SPI_Direction = SPI_Direction_2Lines_FullDuplex;
    spi.SPI_Mode = SPI_Mode_Master;
    spi.SPI_DataSize = SPI_DataSize_8b;
    spi.SPI_CPOL = (host->format == CHRY_SPI_FORMAT_MODE2 || host->format == CHRY_SPI_FORMAT_MODE3)
                       ? SPI_CPOL_High
                       : SPI_CPOL_Low;
    spi.SPI_CPHA = (host->format == CHRY_SPI_FORMAT_MODE1 || host->format == CHRY_SPI_FORMAT_MODE3)
                       ? SPI_CPHA_2Edge
                       : SPI_CPHA_1Edge;
    spi.SPI_NSS = SPI_NSS_Soft;
    spi.SPI_BaudRatePrescaler = SPI_BaudRatePrescaler_Mode6;
    spi.SPI_FirstBit = SPI_FirstBit_MSB;
    spi.SPI_CRCPolynomial = 7U;
    SPI_Init(SPI1, &spi);
    SPI_NSSInternalSoftwareConfig(SPI1, SPI_NSSInternalSoft_Set);
    SPI_Cmd(SPI1, ENABLE);

    g_spi1_freq_hz = 0U;
    g_time_inited = 0U;
    (void)chry_spi_get_time_us();
    return 0;
}

int chry_spi_deinit(struct chry_spi_host *host)
{
    if (host == NULL || host->spi_idx != CH32H417_SPI_DEFAULT_IDX) {
        return -CHRY_SPI_ERR_INVAL;
    }

    int ret = spi1_wait_flag(SPI_I2S_FLAG_BSY, RESET);
    SPI_Cmd(SPI1, DISABLE);
    SPI_I2S_DeInit(SPI1);
    g_spi1_freq_hz = 0U;
    return ret;
}

void chry_spi_cs_init(struct chry_spi_host *host, uint16_t cs_pin)
{
    GPIO_InitTypeDef gpio = {0};

    if (host == NULL || host->spi_idx != CH32H417_SPI_DEFAULT_IDX || cs_pin == 0U) {
        return;
    }

    RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOA, ENABLE);

    GPIO_SetBits(GPIOA, cs_pin);
    gpio.GPIO_Pin = cs_pin;
    gpio.GPIO_Speed = GPIO_Speed_Very_High;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio);
}

int chry_spi_set_frequency(struct chry_spi_host *host, uint32_t freq)
{
    uint16_t prescaler = SPI_BaudRatePrescaler_Mode6;
    uint16_t ctlr1;
    int ret;

    if (host == NULL || host->spi_idx != CH32H417_SPI_DEFAULT_IDX || freq == 0U) {
        return -CHRY_SPI_ERR_INVAL;
    }

    ret = spi1_select_prescaler(freq, &prescaler);
    if (ret != 0) {
        return ret;
    }

    ret = spi1_wait_flag(SPI_I2S_FLAG_BSY, RESET);
    if (ret != 0) {
        return ret;
    }

    SPI_Cmd(SPI1, DISABLE);
    ctlr1 = SPI1->CTLR1;
    ctlr1 &= (uint16_t)~SPI_CTLR1_BR;
    ctlr1 |= prescaler;
    SPI1->CTLR1 = ctlr1;
    SPI_Cmd(SPI1, ENABLE);

    g_spi1_freq_hz = freq;
    return 0;
}

int chry_spi_transfer(struct chry_spi_host *host, struct chry_spi_request *req)
{
    uint32_t i;
    int ret = 0;

    if (host == NULL || req == NULL || host->spi_idx != CH32H417_SPI_DEFAULT_IDX || req->cs_pin == 0U) {
        return -CHRY_SPI_ERR_INVAL;
    }

    if (req->cmd_phase.cmd_mode > CHRY_SPI_CMDMODE_1LINES ||
        req->addr_phase.addr_mode > CHRY_SPI_ADDRMODE_1LINES ||
        req->data_phase.data_mode > CHRY_SPI_DATAMODE_1LINES) {
        return -CHRY_SPI_ERR_SUPPORT;
    }

    if (req->addr_phase.addr_mode == CHRY_SPI_ADDRMODE_1LINES &&
        (req->addr_phase.addr_size == CHRY_SPI_ADDRSIZE_NONE ||
         req->addr_phase.addr_size > CHRY_SPI_ADDRSIZE_32BITS)) {
        return -CHRY_SPI_ERR_INVAL;
    }

    if (req->data_phase.len > 0U &&
        (req->data_phase.data_mode != CHRY_SPI_DATAMODE_1LINES ||
         req->data_phase.direction > CHRY_SPI_DATA_READ || req->data_phase.buf == NULL)) {
        return -CHRY_SPI_ERR_INVAL;
    }

    if (req->freq != 0U && req->freq != g_spi1_freq_hz) {
        ret = chry_spi_set_frequency(host, req->freq);
        if (ret != 0) {
            return ret;
        }
    }

    spi1_drain_rx();
    GPIO_ResetBits(GPIOA, req->cs_pin);

    if (req->cmd_phase.cmd_mode == CHRY_SPI_CMDMODE_1LINES) {
        ret = spi1_transfer_byte(req->cmd_phase.cmd, NULL);
        if (ret != 0) {
            goto done;
        }
    }

    if (req->addr_phase.addr_mode == CHRY_SPI_ADDRMODE_1LINES) {
        for (i = 0U; i < req->addr_phase.addr_size; ++i) {
            uint8_t shift = (uint8_t)((req->addr_phase.addr_size - 1U - i) * 8U);
            uint8_t addr_byte = (uint8_t)((req->addr_phase.addr >> shift) & 0xFFU);
            ret = spi1_transfer_byte(addr_byte, NULL);
            if (ret != 0) {
                goto done;
            }
        }
    }

    for (i = 0U; i < req->dummy_phase.dummy_bytes; ++i) {
        ret = spi1_transfer_byte(0xFFU, NULL);
        if (ret != 0) {
            goto done;
        }
    }

    if (req->data_phase.data_mode == CHRY_SPI_DATAMODE_1LINES && req->data_phase.len > 0U) {
        if (req->data_phase.direction == CHRY_SPI_DATA_READ) {
            for (i = 0U; i < req->data_phase.len; ++i) {
                ret = spi1_transfer_byte(0xFFU, &req->data_phase.buf[i]);
                if (ret != 0) {
                    goto done;
                }
            }
        } else {
            for (i = 0U; i < req->data_phase.len; ++i) {
                ret = spi1_transfer_byte(req->data_phase.buf[i], NULL);
                if (ret != 0) {
                    goto done;
                }
            }
        }
    }

    ret = spi1_wait_flag(SPI_I2S_FLAG_BSY, RESET);

done:
    GPIO_SetBits(GPIOA, req->cs_pin);
    return ret;
}

uint32_t chry_spi_get_time_us(void)
{
    uint32_t src_clk = (HCLKClock != 0U) ? HCLKClock : SystemCoreClock;
    uint32_t cycles_per_us = (src_clk >= 1000000U) ? (src_clk / 1000000U) : 1U;
    uint32_t now;
    uint32_t delta;

    /* CH32H417 V3F 未实现 UCYCLE/MCYCLE（读数恒为 0），改用 V3F 专属 SysTick0 自由计数。
     * 若被 Delay_Us/Delay_Ms 停表，重新使能并从当前计数值继续单调累加。 */
    if ((SysTick0->CTLR & 1U) == 0U) {
        SysTick0->CMP = 0xFFFFFFFFUL;
        SysTick0->ISR &= ~1U;
        SysTick0->CTLR = (1U << 2) | (1U << 0);
        g_time_last_cycle = SysTick0->CNT;
        g_time_inited = 1U;
        return g_time_accum_us;
    }

    now = SysTick0->CNT;
    if (g_time_inited == 0U) {
        g_time_last_cycle = now;
        g_time_accum_us = 0U;
        g_time_rem_cycles = 0U;
        g_time_inited = 1U;
        return 0U;
    }

    delta = (uint32_t)(now - g_time_last_cycle);
    g_time_last_cycle = now;

    g_time_accum_us += delta / cycles_per_us;
    g_time_rem_cycles += delta % cycles_per_us;
    if (g_time_rem_cycles >= cycles_per_us) {
        g_time_accum_us += 1U;
        g_time_rem_cycles -= cycles_per_us;
    }
    return g_time_accum_us;
}
