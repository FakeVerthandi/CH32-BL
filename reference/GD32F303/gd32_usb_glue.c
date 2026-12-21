/* CherryUSB 1.5.2 fsdev glue for GD32F303VET6 USBD (PA11/PA12, 12 Mbps).
 * Uses IRC48M + CTC (USB SOF auto-trim) so USB works regardless of board HXTAL frequency.
 */
#include "gd32_bl.h"
#undef BIT
#include "usbd_core.h"

static void pa12_pull_low_disconnect(uint32_t ms)
{
    RCU_APB2EN |= RCU_APB2EN_PAEN;
    (void)RCU_APB2EN;

    /* PA12 push-pull output 50 MHz (MD12=3, CTL12=0), drive LOW to force host re-enumeration. */
    GPIO_BC(GPIOA) = GPIO_PIN_12;
    GPIO_CTL1(GPIOA) = (GPIO_CTL1(GPIOA) & ~(GPIO_CTL1_MD12 | GPIO_CTL1_CTL12)) | (0x3UL << 16);
    gd32_bl_delay_ms(ms);

    /* Release PA12 back to floating input (MD12=0, CTL12=1) before USBD takes over. */
    GPIO_CTL1(GPIOA) = (GPIO_CTL1(GPIOA) & ~(GPIO_CTL1_MD12 | GPIO_CTL1_CTL12)) | (0x4UL << 16);
}

static void usb_clock_irc48m_ctc_init(void)
{
    /* Enable internal 48 MHz oscillator (IRC48M) and wait until stable. */
    RCU_ADDCTL |= RCU_ADDCTL_IRC48MEN;
    while ((RCU_ADDCTL & RCU_ADDCTL_IRC48MSTB) == 0U) {
    }

    /* Select IRC48M as CK48M clock source for USBD. */
    RCU_ADDCTL |= RCU_ADDCTL_CK48MSEL;

    /* Enable CTC peripheral and lock IRC48M to USB 1 kHz SOF automatically. */
    RCU_ADDAPB1EN |= RCU_ADDAPB1EN_CTCEN;
    (void)RCU_ADDAPB1EN;

    CTC_CTL0 &= ~CTC_CTL0_CNTEN;
    /* RLVALUE = 48MHz / 1kHz - 1 = 47999 (0xBB7F), CKLIM = 28 (0x1C), REFSEL = USB_SOF (2). */
    CTC_CTL1 = (47999UL & CTC_CTL1_RLVALUE) |
               ((28UL << 16) & CTC_CTL1_CKLIM) |
               CTC_REFSOURCE_PSC_OFF |
               CTC_REFSOURCE_USB_SOF |
               CTC_REFSOURCE_POLARITY_RISING;
    CTC_CTL0 |= CTC_CTL0_AUTOTRIM | CTC_CTL0_CNTEN;
}

void usb_dc_low_level_init(void)
{
    /* Ensure clean disconnect pulse if USBD was previously active or fixed 1.5k pull-up is on PA12. */
    RCU_APB1EN &= ~RCU_APB1EN_USBDEN;
    pa12_pull_low_disconnect(15U);

    usb_clock_irc48m_ctc_init();

    /* Enable USBD peripheral clock and reset it cleanly. */
    RCU_APB1EN |= RCU_APB1EN_USBDEN;
    (void)RCU_APB1EN;
    RCU_APB1RST |= RCU_APB1RST_USBDRST;
    gd32_bl_delay_us(20U);
    RCU_APB1RST &= ~RCU_APB1RST_USBDRST;

    NVIC_ClearPendingIRQ(USBD_LP_CAN0_RX0_IRQn);
    NVIC_SetPriority(USBD_LP_CAN0_RX0_IRQn, 5U);
    NVIC_EnableIRQ(USBD_LP_CAN0_RX0_IRQn);
}

void usb_dc_low_level_deinit(void)
{
    NVIC_DisableIRQ(USBD_LP_CAN0_RX0_IRQn);
    NVIC_ClearPendingIRQ(USBD_LP_CAN0_RX0_IRQn);
    RCU_APB1EN &= ~RCU_APB1EN_USBDEN;
    pa12_pull_low_disconnect(15U);
}

void USBD_LP_CAN0_RX0_IRQHandler(void)
{
    USBD_IRQHandler(0U);
}

uintptr_t board_usb_base(void)
{
    return (uintptr_t)USBD_BASE;
}
