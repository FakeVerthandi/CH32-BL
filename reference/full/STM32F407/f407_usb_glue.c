/* CherryUSB 1.5.2 dwc2 port on STM32F407 OTG_FS (PA11/PA12, 12 Mbps). */
#include "usbd_core.h"
#include "usb_dwc2_param.h"
#include "stm32f4xx.h"
#include "f407_bl.h"

static const struct dwc2_user_params f407_fs_params = {
    .phy_type = DWC2_PHY_TYPE_PARAM_FS,
    .device_dma_enable = false,
    .device_dma_desc_enable = false,
    .device_rx_fifo_size = (320 - 16 - 16 - 16 - 16),
    .device_tx_fifo_size = { [0] = 16, [1] = 16, [2] = 16, [3] = 16 },
    .device_gccfg = ((1UL << 16) | (1UL << 21)),
    .total_fifo_size = 320
};

void dwc2_get_user_params(uint32_t reg_base, struct dwc2_user_params *params)
{ (void)reg_base; *params = f407_fs_params; }

void usb_dc_low_level_init(uint8_t busid)
{
    (void)busid;
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
    (void)RCC->AHB1ENR;
    GPIOA->MODER = (GPIOA->MODER & ~((3UL << 22) | (3UL << 24))) | (2UL << 22) | (2UL << 24);
    GPIOA->OTYPER &= ~((1UL << 11) | (1UL << 12));
    GPIOA->OSPEEDR |= (3UL << 22) | (3UL << 24);
    GPIOA->PUPDR = (GPIOA->PUPDR & ~((3UL << 22) | (3UL << 24))) | (0UL << 22) | (0UL << 24);
    GPIOA->AFR[1] = (GPIOA->AFR[1] & ~((0xFUL << 12) | (0xFUL << 16))) | (10UL << 12) | (10UL << 16);
    RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    NVIC_ClearPendingIRQ(OTG_FS_IRQn);
    NVIC_SetPriority(OTG_FS_IRQn, 5U);
    NVIC_EnableIRQ(OTG_FS_IRQn);
}

void usb_dc_low_level_deinit(uint8_t busid)
{
    (void)busid;
    NVIC_DisableIRQ(OTG_FS_IRQn);
    NVIC_ClearPendingIRQ(OTG_FS_IRQn);
}

void OTG_FS_IRQHandler(void) { USBD_IRQHandler(0U); }

uintptr_t board_usb_base(void) { return USB_OTG_FS_PERIPH_BASE; }
void usbd_dwc2_delay_ms(uint8_t ms) { f407_bl_delay_ms(ms); }
