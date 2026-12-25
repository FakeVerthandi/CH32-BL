/* BL618 (Ai-M61-32S / N8IR4) SPI Flash 分区布局与魔数定义（XIP 基址 0xA0000000）。
 * 分区占用前 840 KiB，兼容 4 MiB / 8 MiB 片上或外置 QSPI NOR Flash。
 *
 *   0xA0000000 - 0xA000FFFF  ( 64 KiB)  CH32-BL（前 4 KiB 为 BootROM bootheader，端口写保护）
 *   0xA0010000 - 0xA004FFFF  (256 KiB)  APP 槽（.app_meta @ +0x200，魔数 B6AP）
 *   0xA0050000 - 0xA008FFFF  (256 KiB)  STAGING 槽（4 KiB SMART + CRC_MAP）
 *   0xA0090000 - 0xA00CFFFF  (256 KiB)  BACKUP 槽
 *   0xA00D0000 - 0xA00D0FFF  (  4 KiB)  META0（Ping-Pong 页 0，魔数 B6AM）
 *   0xA00D1000 - 0xA00D1FFF  (  4 KiB)  META1（Ping-Pong 页 1，魔数 B6AM）
 */
#ifndef BL618_OTA_META_H_
#define BL618_OTA_META_H_

#include <stdint.h>

#define BL618_FLASH_XIP_BASE    0xA0000000UL
#define BL618_FLASH_TOTAL_SIZE  0x00400000UL /* 保守边界 4 MiB（覆盖全部 840 KiB 分区，兼容 4/8 MiB） */

#define OTA_BL_SIZE             0x00010000UL /* 64 KiB (4 KiB bootheader + 60 KiB BL) */

#define OTA_APP_BASE            0xA0010000UL
#define OTA_STAGING_BASE        0xA0050000UL
#define OTA_BACKUP_BASE         0xA0090000UL
#define OTA_SLOT_SIZE           0x00040000UL /* 256 KiB per slot */

#define OTA_META0_BASE          0xA00D0000UL
#define OTA_META1_BASE          0xA00D1000UL
#define OTA_META_ERASE_BYTES    0x00001000UL /* 4 KiB sector */

#define OTA_SECTOR_BYTES        0x00001000UL /* 4 KiB uniform sector */
#define OTA_PAGE_BYTES          0x00000100UL /* 256 B program page */

#define OTA_IMG_MAGIC           0x50413642UL /* "B6AP" */
#define OTA_META_MAGIC          0x4D413642UL /* "B6AM" */
#define OTA_TRIAL_MAX_TRIES     3U

/* 保留 HBN SRAM 顶部 256 B 作为跨复位交接槽（避开 BootROM 占用的 HBN_RSV0..3） */
#define BL618_KEEP_ADDR         0x20010F00UL
#define BL618_KEEP_MAGIC        0x504B3642UL /* "B6KP" */

#define BL618_UART_BAUD         1000000UL    /* 40 MHz XTAL / 40 = 1,000,000 bps (0% err) */

#endif /* BL618_OTA_META_H_ */
