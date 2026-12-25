/* CH32H417 双核 Bootloader 与应用共享的分区布局、协议与持久化数据结构。
 *
 * 片上 Code Flash（8 KiB 整页对齐，兼容 480 KiB / 960 KiB 两种容量）：
 *   0x0000_0000 - 0x0000_7FFF  ( 32 KiB) BootLoader（纯 Flash XIP，写保护）
 *   0x0000_8000 - 0x0002_7FFF  (128 KiB) V3F APP 槽（.app_meta @ +0x200）
 *   0x0002_8000 - 0x0006_7FFF  (256 KiB) V5F APP 槽（.app_meta @ +0x200）
 *   0x0006_8000 - 0x0007_3FFF  ( 48 KiB) 预留
 *   0x0007_4000 - 0x0007_5FFF  (  8 KiB) META0（Ping-Pong 页 0）
 *   0x0007_6000 - 0x0007_7FFF  (  8 KiB) META1（Ping-Pong 页 1）
 *
 * 外部 SPI1 NOR Flash（CherryFlash SFDP，>= 1 MiB / 4 KiB 扇区）：
 *   0x000000 - 0x01FFFF        (128 KiB) STAGING_V3F
 *   0x020000 - 0x05FFFF        (256 KiB) STAGING_V5F
 *   0x080000 - 0x09FFFF        (128 KiB) BACKUP_V3F
 *   0x0A0000 - 0x0DFFFF        (256 KiB) BACKUP_V5F
 *   0x100000 - 0x11FFFF        (128 KiB) FACTORY_V3F（预留）
 *   0x120000 - 0x15FFFF        (256 KiB) FACTORY_V5F（预留）
 *
 * 软复位 SRAM 交接槽（位于 BL 与 V3F 清零段之外）：
 *   0x2017_EE00 - 0x2017_EEFF  (256 B)   H417OtaHandoff_t
 */
#ifndef H417_OTA_META_H_
#define H417_OTA_META_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== On-Chip Flash Partition Map ==================== */
#define OTA_FLASH_EXEC_BASE         0x00000000UL
#define OTA_FLASH_PROG_BASE         0x08000000UL

#define OTA_BL_BASE                 0x00000000UL
#define OTA_BL_SIZE                 0x00008000UL /* 32 KiB */

#define OTA_V3F_BASE                0x00008000UL
#define OTA_V3F_SLOT_SIZE           0x00020000UL /* 128 KiB */

#define OTA_V5F_BASE                0x00028000UL
#define OTA_V5F_SLOT_SIZE           0x00040000UL /* 256 KiB */

#define OTA_META0_BASE              0x00074000UL /* 8 KiB aligned */
#define OTA_META1_BASE              0x00076000UL /* 8 KiB aligned */
#define OTA_META_PAGE_SIZE          0x00002000UL /* 8 KiB logical slot */

#define OTA_FLASH_MIN_WRITABLE_OFF  OTA_V3F_BASE /* Never allow BL self-erase/write */
#define OTA_FLASH_PAGE_BYTES        256U         /* CH32H417 fast program page */

#define OTA_FLASH_PTR(off)          ((const uint8_t *)(uintptr_t)(OTA_FLASH_EXEC_BASE + (off)))
#define OTA_FLASH_PROG(off)         (OTA_FLASH_PROG_BASE + (off))

/* ==================== External CherryFlash Partition Map ==================== */
#define OTA_EXT_STAGING_V3F         0x000000UL   /* 128 KiB */
#define OTA_EXT_STAGING_V5F         0x020000UL   /* 256 KiB */
#define OTA_EXT_BACKUP_V3F          0x080000UL   /* 128 KiB */
#define OTA_EXT_BACKUP_V5F          0x0A0000UL   /* 256 KiB */
#define OTA_EXT_FACTORY_V3F         0x100000UL   /* 128 KiB */
#define OTA_EXT_FACTORY_V5F         0x120000UL   /* 256 KiB */
#define OTA_EXT_SECTOR_SIZE         4096U

/* ==================== Target Core Identifiers ==================== */
#define OTA_CORE_V3F                1U
#define OTA_CORE_V5F                2U
#define OTA_CORE_MASK_V3F           (1U << 0)
#define OTA_CORE_MASK_V5F           (1U << 1)
#define OTA_CORE_MASK_BOTH          (OTA_CORE_MASK_V3F | OTA_CORE_MASK_V5F)

/* ==================== Embedded App Image Header (.app_meta @ +0x200) ==================== */
#define OTA_IMG_MAGIC               0x37313448UL /* "H417" little-endian */
#define OTA_IMG_FMT_VER             1U
#define OTA_IMG_META_OFF            0x00000200UL

#define OTA_IMG_FLAG_CHERRYFLASH    (1UL << 0)
#define OTA_IMG_FLAG_TFLM           (1UL << 1)
#define OTA_IMG_FLAG_SM4            (1UL << 2)

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;        /* OTA_IMG_MAGIC ("H417") */
    uint32_t fmt_ver;      /* OTA_IMG_FMT_VER (1) */
    uint32_t target_core;  /* OTA_CORE_V3F (1) or OTA_CORE_V5F (2) */
    uint32_t app_base;     /* OTA_V3F_BASE or OTA_V5F_BASE */
    uint32_t image_size;   /* Exact sealed binary length in bytes */
    uint32_t image_crc32;  /* IEEE CRC32 with this field zeroed */
    uint32_t fw_version;   /* Firmware version tag */
    uint32_t flags;        /* OTA_IMG_FLAG_* */
    char     target[32];   /* NUL-terminated target name */
} H417OtaImageHeader_t;

_Static_assert(sizeof(H417OtaImageHeader_t) == 64U, "H417OtaImageHeader_t must be 64 B");
_Static_assert(offsetof(H417OtaImageHeader_t, image_crc32) == 20U, "image_crc32 offset must be 20");

/* ==================== Ping-Pong Persistent Metadata (META0 / META1) ==================== */
#define OTA_META_MAGIC              0x4D41544FUL /* "OTAM" */
#define OTA_TRIAL_MAX_TRIES         3U

typedef enum {
    OTA_STATE_CONFIRMED       = 0,
    OTA_STATE_PENDING_INSTALL = 1,
    OTA_STATE_INSTALLING      = 2,
    OTA_STATE_TRIAL           = 3,
    OTA_STATE_ROLLING_BACK    = 4,
    OTA_STATE_RECOVERY        = 5 /* Explicit rescue, only accept a complete pair */
} OtaState_t;

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint32_t seq;
    uint32_t state;
    uint32_t pending_mask;   /* bit0=V3F, bit1=V5F */
    uint32_t tries_left;
    uint32_t last_error;
    uint32_t v3f_app_size;
    uint32_t v3f_app_crc32;
    uint32_t v5f_app_size;
    uint32_t v5f_app_crc32;
    uint32_t v3f_stg_size;
    uint32_t v3f_stg_crc32;
    uint32_t v5f_stg_size;
    uint32_t v5f_stg_crc32;
    uint32_t v3f_bak_size;
    uint32_t v3f_bak_crc32;
    uint32_t v5f_bak_size;
    uint32_t v5f_bak_crc32;
    uint32_t meta_crc32;     /* IEEE CRC32 over all preceding bytes */
} H417OtaMeta_t;

_Static_assert(sizeof(H417OtaMeta_t) == 76U, "H417OtaMeta_t size check");
_Static_assert(sizeof(H417OtaMeta_t) <= OTA_FLASH_PAGE_BYTES, "H417OtaMeta_t fits in one 256B page");

/* ==================== Soft-Reset Handoff Slot (Reserved SRAM) ==================== */
#define OTA_HANDOFF_ADDR            0x2017EE00UL
#define OTA_HANDOFF_MAGIC           0x484F5441UL /* "ATOH" */
#define OTA_HANDOFF_BOOT_REQ_MAGIC  0xB0070417UL
#define OTA_HANDOFF_TRIAL_MAGIC     0x5452494CUL /* "TRIL" */
#define OTA_HANDOFF_CONFIRM_MAGIC   0x434F4E46UL /* "CONF" */

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint32_t boot_req;
    uint32_t trial_mark;
    uint32_t crash_count;
    uint32_t confirm_req;
    uint32_t trial_seq;
    uint32_t reserved;
    uint32_t crc32;
} H417OtaHandoff_t;

_Static_assert(sizeof(H417OtaHandoff_t) == 32U, "H417OtaHandoff_t must be 32 B");

/* ==================== USBFS WinUSB OTA Protocol ==================== */
#define OTA_USB_VID                 0xFFFEU
#define OTA_USB_PID                 0x0417U
#define OTA_USB_EP_OUT              0x01U
#define OTA_USB_EP_IN               0x82U
#define OTA_USB_MPS_FS              64U

#define OTA_USB_MAGIC               0x3141544FUL /* "OTA1" */
#define OTA_USB_REQ_BYTES           512U         /* 8 x 64 B FS bulk packets */
#define OTA_USB_RSP_BYTES           64U          /* 1 x 64 B FS bulk packet */
#define OTA_BLK_MAX_BYTES           4096U        /* 64 x 64 B FS burst block */

/* OTA_CMD_READ slot selectors (packed in arg0[31:24]) */
#define OTA_READ_SLOT_ONCHIP_V3F    0U
#define OTA_READ_SLOT_ONCHIP_V5F    1U
#define OTA_READ_SLOT_EXT_STG_V3F   2U
#define OTA_READ_SLOT_EXT_STG_V5F   3U
#define OTA_READ_SLOT_EXT_BAK_V3F   4U
#define OTA_READ_SLOT_EXT_BAK_V5F   5U

typedef enum {
    OTA_CMD_INFO        = 0x01,
    OTA_CMD_BEGIN       = 0x02, /* arg0 = (core<<24)|size, arg1 = expected_crc32 */
    OTA_CMD_WRITE       = 0x03, /* arg0 = offset, arg1 = len (<=256), data[0..len-1] */
    OTA_CMD_COMMIT      = 0x04, /* arg0 = core (0=current, 1=V3F, 2=V5F) */
    OTA_CMD_REBOOT      = 0x05,
    OTA_CMD_ROLLBACK    = 0x06, /* arg0 = core_mask (0=available, 1=V3F, 2=V5F, 3=both) */
    OTA_CMD_ABORT       = 0x07,
    OTA_CMD_BLK_BEGIN   = 0x08, /* arg0 = offset, arg1 = len (<=4096), data[0..3]=blk_crc32 */
    OTA_CMD_READ        = 0x09, /* arg0 = (slot<<24)|offset, arg1 = len (<=4096) */
    OTA_CMD_ECHO        = 0x0A, /* arg0 = len (<=4096), arg1 = expected_crc32 */
    OTA_CMD_COMMIT_PAIR = 0x0B  /* Active session is V5F; arg0/arg1 carry V3F staging size & CRC */
} OtaUsbCmd_t;

typedef enum {
    OTA_OK            = 0,
    OTA_ERR_BAD_MAGIC = 1,
    OTA_ERR_BAD_CMD   = 2,
    OTA_ERR_BAD_RANGE = 3,
    OTA_ERR_BAD_ALIGN = 4,
    OTA_ERR_BAD_STATE = 5,
    OTA_ERR_FLASH     = 6,
    OTA_ERR_CRC       = 7,
    OTA_ERR_HEADER    = 8,
    OTA_ERR_NO_BACKUP = 9,
    OTA_ERR_EXT_FLASH = 10,
    OTA_ERR_BAD_CORE  = 11
} OtaStatus_t;

/* OtaUsbRsp_t.flags bit definitions */
#define OTA_FLAG_EXT_FLASH_OK       (1UL << 0)
#define OTA_FLAG_V3F_APP_OK         (1UL << 1)
#define OTA_FLAG_V5F_APP_OK         (1UL << 2)
#define OTA_FLAG_V3F_BAK_OK         (1UL << 3)
#define OTA_FLAG_V5F_BAK_OK         (1UL << 4)
#define OTA_FLAG_V3F_STG_OK         (1UL << 5)
#define OTA_FLAG_V5F_STG_OK         (1UL << 6)
#define OTA_FLAG_FLASH_960K         (1UL << 7)
#define OTA_CAP_BLK_4K              (1UL << 8)
#define OTA_CAP_READBACK            (1UL << 9)
#define OTA_CAP_ECHO                (1UL << 10)
#define OTA_CAP_DUAL_CORE           (1UL << 11)
#define OTA_CAP_ATOMIC_PAIR         (1UL << 12)

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint16_t cmd;
    uint16_t seq;
    uint32_t arg0;
    uint32_t arg1;
    uint8_t  data[OTA_FLASH_PAGE_BYTES];
    uint8_t  pad[OTA_USB_REQ_BYTES - 16U - OTA_FLASH_PAGE_BYTES];
} OtaUsbReq_t;

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint16_t cmd;
    uint16_t seq;
    uint32_t status;
    uint32_t state;
    uint32_t v3f_crc32;
    uint32_t v3f_size;
    uint32_t v5f_crc32;
    uint32_t v5f_size;
    uint32_t bl_version;
    uint32_t flags;
    uint32_t last_error;
    uint32_t written;
    uint8_t  pending_mask;
    uint8_t  tries_left;
    uint8_t  flash_page_kb;
    uint8_t  active_core;
    uint32_t echo_crc32;
    uint32_t v3f_fw_ver;
    uint32_t v5f_fw_ver;
} OtaUsbRsp_t;

_Static_assert(sizeof(OtaUsbReq_t) == OTA_USB_REQ_BYTES, "OtaUsbReq_t must be 512 B");
_Static_assert(sizeof(OtaUsbRsp_t) == OTA_USB_RSP_BYTES, "OtaUsbRsp_t must be 64 B");

/* ==================== Shared API ==================== */
uint32_t Ota_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len);
uint32_t Ota_Crc32Final(uint32_t crc);
uint32_t Ota_Crc32(const void *buf, uint32_t len);

/* 片上擦写仅供单核 BL 调用，按槽校验偏移与长度。 */
uint32_t OtaFlash_GetPageSize(void);
uint32_t OtaFlash_GetCapacityBytes(void);
uint8_t  OtaFlash_EraseRange(uint32_t offset, uint32_t length);
uint8_t  OtaFlash_WriteRange(uint32_t offset, const uint8_t *data, uint32_t length);

/* 应用镜像头与片上整槽校验 */
uint8_t  Ota_CheckHeaderFields(const H417OtaImageHeader_t *hdr, uint8_t expected_core, uint32_t first_word);
uint8_t  Ota_ValidateOnChipSlot(uint8_t core, H417OtaImageHeader_t *hdr_out);

/* 双页元数据读写 */
uint8_t  Ota_MetaBlank(void);
uint8_t  Ota_MetaLoad(H417OtaMeta_t *out);
uint8_t  Ota_MetaSave(const H417OtaMeta_t *meta);

/* SRAM 软复位交接 */
uint8_t  Ota_HandoffCheckBootReq(uint8_t clear);
void     Ota_HandoffSetBootReq(void);
uint8_t  Ota_HandoffGetCrashCount(void);
void     Ota_HandoffSetCrashCount(uint8_t count);
uint8_t  Ota_HandoffIsTrialMark(void);
void     Ota_HandoffSetTrialMark(uint8_t on);
uint8_t  Ota_HandoffCheckConfirmReq(uint8_t clear);
void     Ota_HandoffSetConfirmReq(void);

/* V3F 应用运行期接口（仅更新 SRAM 交接槽并触发复位，由 BL 落盘） */
void     Ota_RebootToBootloader(void);
uint8_t  Ota_ConfirmBootIfTrial(void);

#ifdef __cplusplus
}
#endif

#endif /* H417_OTA_META_H_ */
