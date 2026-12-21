#include "usbd_core.h"
#undef USB_PID_OUT
#undef USB_PID_IN
#undef USB_PID_SOF
#undef USB_PID_SETUP
#undef USB_PID_DATA0
#undef USB_PID_DATA1
#undef USB_PID_DATA2
#undef USB_PID_MDATA
#undef USB_PID_ACK
#undef USB_PID_NAK
#undef USB_PID_STALL
#undef USB_PID_NYET
#undef USB_PID_PRE
#undef USB_PID_ERR
#undef USB_PID_SPLIT
#undef USB_PID_PING
#include "ch32v4x7.h"

/* Petros Bet, 25 MHz HSE. Do not touch USBHS2 / PB6, PB7 (SCCB). */
uintptr_t scope_clock_init(void)
{
    if (!(RCC->CTLR & RCC_HSERDY)) {
        return 0;
    }
    if (!(RCC->CTLR & RCC_USBHSPLLRDY)) {
        RCC_HBPeriphClockCmd(RCC_HBPeriph_USBHS1, DISABLE);
        RCC->CTLR &= ~RCC_USBHSPLLON;
        RCC_USBHSPLLCLKConfig(RCC_USBHSPLLCLKSource_HSE);
        RCC_USBHSPLLReferConfig(RCC_USBHSPLLCKREFCLK_25M);
        RCC->CTLR |= RCC_USBHSPLLON;
        for (uint32_t left = 2000000; !(RCC->CTLR & RCC_USBHSPLLRDY); --left) {
            if (!left) {
                return 0;
            }
        }
    }
    return USBHS1_BASE;
}

void usb_dc_low_level_init(uint8_t busid)
{
    (void)busid;
    RCC_UTMI1cmd(ENABLE);
    RCC_HBPeriphClockCmd(RCC_HBPeriph_USBHS1, ENABLE);
    NVIC_SetPriority(USBHS1_IRQn, 1);
}

void usb_dc_low_level_deinit(uint8_t busid)
{
    (void)busid;
    NVIC_DisableIRQ(USBHS1_IRQn);
    RCC_HBPeriphClockCmd(RCC_HBPeriph_USBHS1, DISABLE);
    RCC_UTMI1cmd(DISABLE);
}

void USBHS1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void USBHS1_IRQHandler(void)
{
    USBD_IRQHandler(0);
}
