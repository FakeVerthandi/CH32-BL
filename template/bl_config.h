/* TEMPLATE / EXAMPLE ONLY - this is user-filled, not a framework default.
 * Values below are the CH585 reference layout; replace them for another chip. */
#ifndef CH32_BL_CONFIG_H
#define CH32_BL_CONFIG_H
#define BL_APP_BASE        0x00008000U
#define BL_STAGING_BASE    0x00028000U
#define BL_BACKUP_BASE     0x00048000U
#define BL_META0_BASE      0x0006E000U
#define BL_META1_BASE      0x0006F000U
#define BL_SLOT_SIZE       0x00020000U
#define BL_IMAGE_MAGIC     0x50413835U  /* 58AP */
#define BL_META_MAGIC      0x4D413835U  /* 58AM */
#define BL_FLASH_PAGE      256U
#define BL_META_ERASE_BYTES 0x1000U
#define BL_ERASED_WORD     0xE339E339U
#define BL_ERASE_SECTOR    4096U
#define BL_TRIAL_MAX_TRIES 3U
#endif
