#ifndef OTA_META_H
#define OTA_META_H

#include <stdint.h>
#include "bl_image.h"

/* STM32F103C8T6 (Medium-Density): 64 KiB Flash (1 KiB uniform pages), 20 KiB SRAM.
 *
 * USB Lite 64 KiB A/B + Scratch Partition Map (default):
 *   0x08000000 - 0x080037FF : CH32-BL Lite (14 KiB, pages  0..13; BL API at 0x08000200)
 *   0x08003800 - 0x080093FF : Slot A / APP (23 KiB, pages 14..36, fixed link address)
 *   0x08009400 - 0x0800EFFF : Slot B       (23 KiB, pages 37..59, shared STAGING/BACKUP)
 *   0x0800F000 - 0x0800F3FF : Scratch      ( 1 KiB, page  60, 1-page swap buffer)
 *   0x0800F400 - 0x0800F7FF : Reserved     ( 1 KiB, page  61)
 *   0x0800F800 - 0x0800FBFF : META0        ( 1 KiB, page  62: 64 B META + 240x4 B log)
 *   0x0800FC00 - 0x0800FFFF : META1        ( 1 KiB, page  63: 64 B META + 240x4 B log)
 *
 * Define F103_UART_LITE=1 for the 8 KiB UART Lite layout (26 KiB Slot A/B on 64 KiB).
 * Define F103_FLASH_128K=1 for 128 KiB STM32F103CBT6 devices.
 */
#define OTA_FLASH_BASE        0x08000000UL
#define OTA_BL_BASE           0x08000000UL
#define OTA_PAGE_SIZE         0x00000400UL /* 1 KiB physical erase page */
#define OTA_SCRATCH_SIZE      0x00000400UL /* 1 KiB swap unit (1 physical page) */

#if defined(F103_UART_LITE) && F103_UART_LITE
#define OTA_BL_SIZE           0x00002000UL /*  8 KiB */
#else
#define OTA_BL_SIZE           0x00003800UL /* 14 KiB */
#endif

#if defined(F103_FLASH_128K) && F103_FLASH_128K
#define OTA_FLASH_TOTAL_SIZE  0x00020000UL /* 128 KiB */
#define OTA_SCRATCH_BASE      0x0801F000UL /*   1 KiB */
#define OTA_META0_BASE        0x0801F800UL /*   1 KiB */
#define OTA_META1_BASE        0x0801FC00UL /*   1 KiB */
#else
#define OTA_FLASH_TOTAL_SIZE  0x00010000UL /*  64 KiB */
#define OTA_SCRATCH_BASE      0x0800F000UL /*   1 KiB */
#define OTA_META0_BASE        0x0800F800UL /*   1 KiB */
#define OTA_META1_BASE        0x0800FC00UL /*   1 KiB */
#endif

#define OTA_APP_BASE          (OTA_BL_BASE + OTA_BL_SIZE)
#define OTA_SLOT_SIZE         (((OTA_SCRATCH_BASE - OTA_APP_BASE) / (2U * OTA_SCRATCH_SIZE)) * OTA_SCRATCH_SIZE)
#define OTA_STAGING_BASE      (OTA_APP_BASE + OTA_SLOT_SIZE)
#define OTA_BACKUP_BASE       OTA_STAGING_BASE /* Shared Slot B */
#define OTA_META_PAGE_SIZE    OTA_PAGE_SIZE
#define OTA_ERASE_SECTOR_SIZE OTA_PAGE_SIZE
#define OTA_FLASH_PAGE_BYTES  256U

#define OTA_IMG_MAGIC         0x50413146UL /* "F1AP" */
#define OTA_META_MAGIC        0x4D413146UL /* "F1AM" */
#define OTA_TRIAL_MAX_TRIES   3U

/* USB OTA1 wire contract: VID 0xFFFE, BL PID 0x0103. */
#define OTA_USB_VID           0xFFFEU
#define OTA_USB_BL_PID        0x0103U
#define OTA_USB_EP_OUT        0x02U
#define OTA_USB_EP_IN         0x83U

#endif /* OTA_META_H */
