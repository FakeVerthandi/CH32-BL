#ifndef F407_USB_COMPAT_H
#define F407_USB_COMPAT_H
#include <stdint.h>
#include "stm32f4xx.h"
#include "usbd_core.h"
#include "f407_bl.h"
#define __HIGH_CODE
#define USB2_DEVICE_IRQn OTG_FS_IRQn
#define PFIC_GetStatusIRQ(irq) NVIC_GetEnableIRQ((IRQn_Type)(irq))
#define PFIC_DisableIRQ(irq) NVIC_DisableIRQ((IRQn_Type)(irq))
#define PFIC_EnableIRQ(irq) NVIC_EnableIRQ((IRQn_Type)(irq))
#define PFIC_ClearPendingIRQ(irq) NVIC_ClearPendingIRQ((IRQn_Type)(irq))
#define PFIC_SetPendingIRQ(irq) NVIC_SetPendingIRQ((IRQn_Type)(irq))
#define PFIC_SystemReset() NVIC_SystemReset()
#define __nop() __NOP()
#define DelayMs f407_bl_delay_ms
#define DelayUs f407_bl_delay_us
#define GetSysClock f407_bl_get_sysclock
#define FLASH_ROM_ERASE(addr, len) f407_flash_erase_raw((uint32_t)(addr), (uint32_t)(len))
#define FLASH_ROM_WRITE(addr, src, len) f407_flash_write_raw((uint32_t)(addr), (const void *)(src), (uint32_t)(len))
#endif
