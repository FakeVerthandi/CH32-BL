/* CherryUSB fsdev glue for STM32F103C8T6 (PA11/PA12, 12 Mbps FS).
 * Uses PA12 soft pull-low pulse (15 ms) so boards with fixed 1.5 kOhm D+ pull-up
 * re-enumerate reliably across software resets.
 */
#include "f103_bl.h"
#include "usbd_core.h"

static void pa12_pull_low_disconnect(uint32_t ms)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN;
    (void)RCC->APB2ENR;

    /* PA12 push-pull output 50 MHz (MODE12=3, CNF12=0 -> 0x3 at CRH[19:16]), drive LOW. */
    GPIOA->BRR = GPIO_BRR_BR12;
    GPIOA->CRH = (GPIOA->CRH & ~(0xFUL << 16)) | (0x3UL << 16);
    f103_bl_delay_ms(ms);

    /* Release PA12 back to floating input (MODE12=0, CNF12=1 -> 0x4) before USB takes over. */
    GPIOA->CRH = (GPIOA->CRH & ~(0xFUL << 16)) | (0x4UL << 16);
}

void usb_dc_low_level_init(void)
{
    RCC->APB1ENR &= ~RCC_APB1ENR_USBEN;
    pa12_pull_low_disconnect(30U);

    /* Enable USB peripheral clock (48 MHz from 72 MHz PLL / 1.5, USBPRE=0) and reset cleanly. */
    RCC->APB1ENR |= RCC_APB1ENR_USBEN;
    (void)RCC->APB1ENR;
    RCC->APB1RSTR |= RCC_APB1RSTR_USBRST;
    f103_bl_delay_us(20U);
    RCC->APB1RSTR &= ~RCC_APB1RSTR_USBRST;

    NVIC_ClearPendingIRQ(USB_LP_CAN1_RX0_IRQn);
    NVIC_SetPriority(USB_LP_CAN1_RX0_IRQn, 5U);
    NVIC_EnableIRQ(USB_LP_CAN1_RX0_IRQn);
}

void usb_dc_low_level_deinit(void)
{
    NVIC_DisableIRQ(USB_LP_CAN1_RX0_IRQn);
    NVIC_ClearPendingIRQ(USB_LP_CAN1_RX0_IRQn);
    RCC->APB1ENR &= ~RCC_APB1ENR_USBEN;
    pa12_pull_low_disconnect(15U);
}

void USB_LP_CAN1_RX0_IRQHandler(void)
{
    USBD_IRQHandler(0U);
}

uintptr_t board_usb_base(void)
{
    return (uintptr_t)F103_USB_BASE;
}
