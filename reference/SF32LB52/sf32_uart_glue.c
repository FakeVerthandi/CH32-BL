#include "sf32_bl.h"
#include "ota_meta.h"
#include "uart_ota_server.h"
#include "register.h"
#include "bf0_hal.h"
#include "bf0_hal_pinmux.h"
#include "bf0_hal_rcc.h"
#include <stddef.h>

/* 8 KiB SRAM SPSC IRQ ring buffer: holds an entire 4 KiB + 20 B OTA frame at 1 Mbps */
#define SF32_UART_RX_BUF_SIZE  8192U
#define SF32_UART_RX_BUF_MASK  (SF32_UART_RX_BUF_SIZE - 1U)

static volatile uint8_t  s_rx_buf[SF32_UART_RX_BUF_SIZE];
static volatile uint32_t s_rx_head = 0U;
static volatile uint32_t s_rx_tail = 0U;

void USART1_IRQHandler(void)
{
    uint32_t isr = hwp_usart1->ISR;

    if (isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NF | USART_ISR_PE)) {
        hwp_usart1->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF | USART_ICR_PECF;
    }

    while (hwp_usart1->ISR & USART_ISR_RXNE) {
        uint8_t b = (uint8_t)(hwp_usart1->RDR & 0xFFU);
        uint32_t next = (s_rx_head + 1U) & SF32_UART_RX_BUF_MASK;
        if (next != s_rx_tail) {
            s_rx_buf[s_rx_head] = b;
            s_rx_head = next;
        }
    }
}

static void sf32_uart_init(uint32_t baud)
{
    s_rx_head = 0U;
    s_rx_tail = 0U;

    /* Reset USART1 cleanly (HP_PERI = HXT48 = 48 MHz) & pinmux PA19=TXD, PA18=RXD */
    hwp_hpsys_rcc->RSTR1 |= HPSYS_RCC_RSTR1_USART1;
    __DSB();
    hwp_hpsys_rcc->RSTR1 &= ~HPSYS_RCC_RSTR1_USART1;
    __DSB();
    HAL_PIN_Set(PAD_PA19, USART1_TXD, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA18, USART1_RXD, PIN_PULLUP, 1);

    NVIC_DisableIRQ(USART1_IRQn);
    hwp_usart1->CR1 = 0U;
    hwp_usart1->CR2 = 0U;
    hwp_usart1->CR3 = 0U;

    /* BRR = 48 MHz / baud (OVER8 = 0, exact integer 48 at 1 Mbps) */
    hwp_usart1->BRR = (SystemFixClock + (baud / 2U)) / baud;
    hwp_usart1->ICR = 0xFFFFFFFFUL;
    /* SF32LB52x USART CR1.M: 0=6-bit, 1=7-bit, 2=8-bit (UART_WORDLENGTH_8B), 3=9-bit */
    hwp_usart1->CR1 = UART_WORDLENGTH_8B | USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;

    NVIC_SetPriority(USART1_IRQn, 1U);
    NVIC_ClearPendingIRQ(USART1_IRQn);
    NVIC_EnableIRQ(USART1_IRQn);
}

void sf32_uart_deinit(void)
{
    NVIC_DisableIRQ(USART1_IRQn);
    hwp_usart1->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_RE | USART_CR1_TE | USART_CR1_UE);
    NVIC_ClearPendingIRQ(USART1_IRQn);
}

static bool sf32_uart_rx_pop(uint8_t *byte_out)
{
    /* Strict SPSC lock-free ring buffer: IRQ produces s_rx_head, main loop consumes s_rx_tail */
    uint32_t tail = s_rx_tail;
    if (tail == s_rx_head) {
        return false;
    }
    __DMB();
    *byte_out = s_rx_buf[tail];
    __DMB();
    s_rx_tail = (tail + 1U) & SF32_UART_RX_BUF_MASK;
    return true;
}

static void sf32_uart_tx_write(const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0U; i < len; i++) {
        while ((hwp_usart1->ISR & USART_ISR_TXE) == 0U) {
            /* wait */
        }
        hwp_usart1->TDR = data[i];
    }
}

void sf32_uart_flush_tx(void)
{
    if ((hwp_usart1->CR1 & (USART_CR1_UE | USART_CR1_TE)) != (USART_CR1_UE | USART_CR1_TE)) {
        return;
    }
    for (volatile uint32_t t = 0U; t < 200000U; t++) {
        if (hwp_usart1->ISR & USART_ISR_TC) {
            break;
        }
    }
}

void sf32_uart_ota_init(bl_stage_t *stage)
{
    sf32_uart_init(SF32_UART_BAUD);

    uart_ota_cfg_t cfg = {
        .stage         = stage,
        .bl_version    = 0x00010200UL,
        .rx_pop        = sf32_uart_rx_pop,
        .tx_write      = sf32_uart_tx_write,
        .before_reboot = NULL,
        .delay_ms      = sf32_bl_delay_ms,
        .system_reset  = sf32_bl_reboot,
    };
    uart_ota_server_init(&cfg);
}

void sf32_uart_ota_poll(void)
{
    uart_ota_server_poll();
}
