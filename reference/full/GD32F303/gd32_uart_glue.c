/* GD32F303VET6 USART0 (PA9=TX, PA10=RX) glue for CH32-BL uart_ota_server.
 * APB2 = 120 MHz, default 115200 8N1 (PA10 pulled up so floating pin stays idle).
 */
#include "gd32_bl.h"

#ifndef GD32_UART_BAUD
#define GD32_UART_BAUD 115200UL
#endif

#define UART_RX_RING_SIZE 1024U
#define UART_RX_RING_MASK (UART_RX_RING_SIZE - 1U)

static volatile uint8_t g_uart_ring[UART_RX_RING_SIZE];
static volatile uint16_t g_uart_head;
static volatile uint16_t g_uart_tail;

void gd32_uart_init(void)
{
    g_uart_head = 0U;
    g_uart_tail = 0U;

    RCU_APB2EN |= RCU_APB2EN_PAEN | RCU_APB2EN_USART0EN;
    (void)RCU_APB2EN;

    /* PA9: AF push-pull 50 MHz (MD9=3, CTL9=2 -> 0xB << 4).
     * PA10: Input pull-up (MD10=0, CTL10=2 -> 0x8 << 8, BOP10=1). */
    GPIO_BOP(GPIOA) = GPIO_PIN_10;
    GPIO_CTL1(GPIOA) = (GPIO_CTL1(GPIOA) & ~(GPIO_CTL1_MD9 | GPIO_CTL1_CTL9 |
                                             GPIO_CTL1_MD10 | GPIO_CTL1_CTL10)) |
                       (0xBUL << 4) | (0x8UL << 8);

    USART_CTL0(USART0) = 0U;
    USART_CTL1(USART0) = 0U;
    USART_CTL2(USART0) = 0U;

    /* APB2 = 120 MHz; USART_BAUD = round(120000000 / baud). */
    USART_BAUD(USART0) = (120000000UL + (GD32_UART_BAUD / 2UL)) / GD32_UART_BAUD;
    USART_CTL0(USART0) = USART_CTL0_UEN | USART_CTL0_REN | USART_CTL0_TEN | USART_CTL0_RBNEIE;

    NVIC_ClearPendingIRQ(USART0_IRQn);
    NVIC_SetPriority(USART0_IRQn, 6U);
    NVIC_EnableIRQ(USART0_IRQn);
}

void gd32_uart_deinit(void)
{
    NVIC_DisableIRQ(USART0_IRQn);
    NVIC_ClearPendingIRQ(USART0_IRQn);
    USART_CTL0(USART0) = 0U;
    RCU_APB2EN &= ~RCU_APB2EN_USART0EN;
}

void USART0_IRQHandler(void)
{
    uint32_t st = USART_STAT0(USART0);
    if ((st & (USART_STAT0_RBNE | USART_STAT0_ORERR)) != 0U) {
        uint8_t b = (uint8_t)(USART_DATA(USART0) & 0xFFU);
        uint16_t next = (uint16_t)((g_uart_head + 1U) & UART_RX_RING_MASK);
        if (next != g_uart_tail) {
            g_uart_ring[g_uart_head] = b;
            g_uart_head = next;
        }
    }
}

bool gd32_uart_rx_pop(uint8_t *byte_out)
{
    uint16_t tail = g_uart_tail;
    if (tail == g_uart_head) {
        return false;
    }
    *byte_out = g_uart_ring[tail];
    g_uart_tail = (uint16_t)((tail + 1U) & UART_RX_RING_MASK);
    return true;
}

void gd32_uart_tx_write(const uint8_t *buf, uint32_t len)
{
    for (uint32_t i = 0U; i < len; ++i) {
        while ((USART_STAT0(USART0) & USART_STAT0_TBE) == 0U) {
        }
        USART_DATA(USART0) = buf[i];
    }
    while ((USART_STAT0(USART0) & USART_STAT0_TC) == 0U) {
    }
}
