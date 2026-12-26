/* STM32F103C8T6 USART1 (PA9 TX / PA10 RX) bare-register SPSC UART glue for CH32-BL Lite.
 * APB2 = 72 MHz, 115200 bps => BRR = 72,000,000 / 115,200 = 625 (0x0271, exact 0% error).
 */
#include "f103_bl.h"

#ifndef F103_UART_BAUD
#define F103_UART_BAUD 115200UL
#endif

#ifndef F103_UART_RX_RING_SIZE
#define F103_UART_RX_RING_SIZE 1536U
#endif

static uint8_t s_rx_ring[F103_UART_RX_RING_SIZE];
static volatile uint16_t s_rx_head;
static volatile uint16_t s_rx_tail;

void f103_uart_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_USART1EN;
    (void)RCC->APB2ENR;

    /* PA9: AF push-pull 50 MHz (0xB at CRH[7:4]); PA10: floating input (0x4 at CRH[11:8]). */
    GPIOA->CRH = (GPIOA->CRH & ~(0xFFUL << 4)) | (0x4BUL << 4);

    USART1->CR1 = 0U;
    USART1->BRR = (uint16_t)((72000000UL + (F103_UART_BAUD / 2U)) / F103_UART_BAUD);
    s_rx_head = 0U;
    s_rx_tail = 0U;

    USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;

    NVIC_ClearPendingIRQ(USART1_IRQn);
    NVIC_SetPriority(USART1_IRQn, 4U);
    NVIC_EnableIRQ(USART1_IRQn);
}

void f103_uart_deinit(void)
{
    NVIC_DisableIRQ(USART1_IRQn);
    USART1->CR1 = 0U;
    RCC->APB2ENR &= ~RCC_APB2ENR_USART1EN;
}

void USART1_IRQHandler(void)
{
    uint32_t sr = USART1->SR;
    if ((sr & (USART_SR_RXNE | USART_SR_ORE)) != 0U) {
        uint8_t b = (uint8_t)(USART1->DR & 0xFFU);
        uint16_t h = s_rx_head;
        uint16_t next = (uint16_t)((h + 1U >= F103_UART_RX_RING_SIZE) ? 0U : (h + 1U));
        if (next != s_rx_tail) {
            s_rx_ring[h] = b;
            __DMB();
            s_rx_head = next;
        }
    }
}

bool f103_uart_rx_pop(uint8_t *byte_out)
{
    uint16_t t = s_rx_tail;
    if (t == s_rx_head) {
        return false;
    }
    __DMB();
    *byte_out = s_rx_ring[t];
    s_rx_tail = (uint16_t)((t + 1U >= F103_UART_RX_RING_SIZE) ? 0U : (t + 1U));
    return true;
}

void f103_uart_tx_write(const uint8_t *buf, uint32_t len)
{
    for (uint32_t i = 0U; i < len; ++i) {
        while ((USART1->SR & USART_SR_TXE) == 0U) {
            __NOP();
        }
        USART1->DR = buf[i];
    }
    while ((USART1->SR & USART_SR_TC) == 0U) {
        __NOP();
    }
}
