#include "debug.h"
#include "ch32v30x_usb.h"

uintptr_t board_usb_base(void) { return USBHS_BASE; }

/* Follow the V307 EVT clock sequence. SystemInit starts HSE before PLL. */
void usb_dc_low_level_init(uint8_t busid)
{
    (void)busid;
    RCC_USBCLK48MConfig(RCC_USBCLK48MCLKSource_USBPHY);
    RCC_USBHSPLLCLKConfig((RCC->CTLR & RCC_HSERDY) ?
        RCC_HSBHSPLLCLKSource_HSE : RCC_HSBHSPLLCLKSource_HSI);
    RCC_USBHSConfig(RCC_USBPLL_Div2);
    RCC_USBHSPLLCKREFCLKConfig(RCC_USBHSPLLCKREFCLK_4M);
    RCC_USBHSPHYPLLALIVEcmd(ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBHS, ENABLE);
    USBHSD->CONTROL = USBHS_UC_CLR_ALL | USBHS_UC_RESET_SIE;
    Delay_Us(10);
    USBHSD->CONTROL = 0;
}

void usb_dc_low_level_deinit(uint8_t busid)
{
    (void)busid;
    NVIC_DisableIRQ(USBHS_IRQn);
    USBHSD->INT_EN = 0;
    USBHSD->CONTROL = USBHS_UC_CLR_ALL | USBHS_UC_RESET_SIE;
    Delay_Us(10);
    USBHSD->CONTROL = 0;
    NVIC_ClearPendingIRQ(USBHS_IRQn);
}
