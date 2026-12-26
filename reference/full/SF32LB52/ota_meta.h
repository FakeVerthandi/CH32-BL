#ifndef SF32LB52_OTA_META_H
#define SF32LB52_OTA_META_H

#include <stdint.h>

/*
 * SF32LB52x MPI1 SIP NOR Flash Layout (4 MiB @ 0x10000000, uniform 4 KiB sectors):
 *   0x10000000 - 0x10007FFF : Factory ftab (32 KiB)          -- UNTOUCHED / WRITE-PROTECTED
 *   0x10008000 - 0x1001FFFF : Factory Stage-2 BL (ftab[3])   -- UNTOUCHED / WRITE-PROTECTED
 *   0x10020000 - 0x1002FFFF : CH32-BL      (64 KiB)          -- Booted via factory ftab[4]
 *   0x10030000 - 0x1006FFFF : APP slot     (256 KiB)         -- XIP execution slot
 *   0x10070000 - 0x100AFFFF : STAGING slot (256 KiB)         -- 4 KiB SMART + CRC_MAP
 *   0x100B0000 - 0x100EFFFF : BACKUP slot  (256 KiB)         -- Auto-rollback backup
 *   0x100F0000 - 0x100F0FFF : META0        (4 KiB)           -- Ping-pong metadata page 0
 *   0x100F1000 - 0x100F1FFF : META1        (4 KiB)           -- Ping-pong metadata page 1
 */

#define SF32_FLASH_BASE          0x10000000UL
#define SF32_FLASH_SIZE          0x00400000UL  /* 4 MiB SIP NOR */
#define SF32_FLASH_SECTOR_BYTES  0x00001000UL  /* 4 KiB uniform NOR sector */
#define SF32_FLASH_PAGE_BYTES    0x00000100UL  /* 256 B NOR program page */

#define SF32_SLOT_SIZE           0x00040000UL  /* 256 KiB per slot */
#define SF32_APP_BASE            0x10030000UL
#define SF32_STAGING_BASE        0x10070000UL
#define SF32_BACKUP_BASE         0x100B0000UL
#define SF32_META0_BASE          0x100F0000UL
#define SF32_META1_BASE          0x100F1000UL

#define SF32_IMAGE_MAGIC         0x50413553UL  /* "S5AP" */
#define SF32_META_MAGIC          0x4D413553UL  /* "S5AM" */
#define SF32_MAX_TRIAL_BOOTS     3U

/* Onboard CH340 connected to USART1 (PA19=TXD, PA18=RXD) */
#define SF32_UART_BAUD           1000000UL     /* Exact 48 MHz / 48 = 1 Mbps */

/* RTC backup register tags (hwp_rtc->BKP8R / BKP9R; never touch HPSYS_AON->RESERVE0!) */
#define SF32_BKP_REQ_MAGIC       0x525F0000UL
#define SF32_BKP_REQ_MASK        0xFFFF0000UL
#define SF32_BKP_CRASH_MAGIC     0x52C00000UL
#define SF32_BKP_CRASH_MASK      0xFFFF0000UL

#endif /* SF32LB52_OTA_META_H */
