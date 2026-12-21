/* CH585 USBHS (USB2) platform glue for the CherryUSB v1.5 CH58x port.
 * The port itself sets USBHS PLL, PB12/PB13 pin mux, UDC registers and
 * provides USB2_DEVICE_IRQHandler.  This file only supplies the tiny
 * low-level hook and the reg_base argument required by usbd_initialize(). */
#include "ch585_usb_compat.h"

uintptr_t board_usb_base(void)
{
    return 0x40009000UL; /* CH585 USBHS device register base. */
}

void usb_dc_low_level_init(void)
{
    PFIC_SetPriority(USB2_DEVICE_IRQn, 0);
}

void usb_dc_low_level_deinit(void)
{
    PFIC_DisableIRQ(USB2_DEVICE_IRQn);
}
