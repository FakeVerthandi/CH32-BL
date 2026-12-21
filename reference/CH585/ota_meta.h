#ifndef OTA_META_H
#define OTA_META_H

#include <stdint.h>

/* CH585M/CH584 project map: 448 KiB CodeFlash, 128 KiB SRAM.
 * BL 32K + APP/STAGING/BACKUP 3x128K + META0/1 2x4K; 24K gap before META.
 * The 448K CodeFlash occupies 0x00000000..0x0006FFFF on CH585. */
#define OTA_FLASH_ALIAS      0x00000000UL
#define OTA_BL_BASE          0x00000000UL
#define OTA_BL_SIZE          0x00008000UL /*  32 KiB */
#define OTA_APP_BASE         0x00008000UL
#define OTA_SLOT_SIZE        0x00020000UL /* 128 KiB */
#define OTA_STAGING_BASE     0x00028000UL /* 128 KiB */
#define OTA_BACKUP_BASE      0x00048000UL /* 128 KiB */
#define OTA_META0_BASE       0x0006E000UL /*   4 KiB */
#define OTA_META1_BASE       0x0006F000UL /*   4 KiB */
#define OTA_META_PAGE_SIZE   0x00001000UL /*   4 KiB */
#define OTA_FLASH_PAGE_BYTES 256U

#define OTA_FLASH_PROG(off) (OTA_FLASH_ALIAS + (uint32_t)(off))
#define OTA_FLASH_PTR(off)  ((const uint8_t *)(uintptr_t)OTA_FLASH_PROG(off))

/* Embedded image descriptor placed at fixed offset APP_BASE + 0x200. */
#define OTA_IMG_MAGIC    0x50413835UL /* "58AP" */
#define OTA_IMG_META_OFF 0x00000200UL
#define OTA_IMG_FMT_VER  1U

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint32_t fmt_ver;
    uint32_t app_base;
    uint32_t image_size;  /* Exact sealed binary length, <= OTA_SLOT_SIZE */
    uint32_t image_crc32; /* IEEE CRC32 over [0..image_size) with this field zeroed */
    uint32_t fw_version;  /* e.g. 0x26121501 */
    uint32_t flags;       /* Reserved for CH585 target-specific options */
    uint32_t reserved;
    char target[32]; /* NUL-terminated ASCII target name */
} OtaImageHeader_t;
_Static_assert(sizeof(OtaImageHeader_t) == 64U, "OtaImageHeader_t must be 64 bytes");

/* Ping-pong persistent bootloader metadata in META0 / META1. */
#define OTA_META_MAGIC      0x4D413835UL /* "58AM" */
#define OTA_TRIAL_MAX_TRIES 3U

typedef enum {
    OTA_STATE_CONFIRMED = 0U,
    OTA_STATE_PENDING_INSTALL = 1U,
    OTA_STATE_INSTALLING = 2U,
    OTA_STATE_TRIAL = 3U,
    OTA_STATE_ROLLING_BACK = 4U
} OtaState_t;

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint32_t seq;
    uint32_t state;
    uint32_t tries_left;
    uint32_t app_size;
    uint32_t app_crc32;
    uint32_t staging_size;
    uint32_t staging_crc32;
    uint32_t backup_size;
    uint32_t backup_crc32;
    uint32_t last_error;
    uint32_t reserved[4];
    uint32_t meta_crc32; /* IEEE CRC32 over first 60 bytes */
} OtaMeta_t;
_Static_assert(sizeof(OtaMeta_t) == 64U, "OtaMeta_t must be 64 bytes");

/* CH585 has one 8-bit reset-retained register (R8_GLOB_RESET_KEEP) in place
 * of CH32's BKP_DR1..DR4. Packed handoff bits (preserved across PFIC_SystemReset
 * and, with the global-reset IWDG mode used by the BL, across trial timeouts):
 *   bit7 boot request, bit6 trial mark, bit5 crash-count valid, bits1:0 count. */
#define OTA_KEEP_BOOT_REQ  0x80U
#define OTA_KEEP_TRIAL_MARK 0x40U
#define OTA_KEEP_CRASH_TAG 0x20U
#define OTA_KEEP_CRASH_MASK 0x03U

/* CH585 USBHS WinUSB Bootloader protocol (VID=0xFFFE, BL PID=0x0586, APP 0x0585). */
#define OTA_USB_MAGIC     0x3141544FUL /* "OTA1" */
#define OTA_USB_REQ_BYTES 512U
#define OTA_USB_RSP_BYTES 64U
#define OTA_USB_EP_OUT    0x02U
#define OTA_USB_EP_IN     0x83U

typedef enum {
    OTA_CMD_INFO = 0x01U,
    OTA_CMD_BEGIN = 0x02U,    /* arg0 = size, arg1 = expected image_crc32 */
    OTA_CMD_WRITE = 0x03U,    /* arg0 = offset (256B aligned), arg1 = len (<=256) */
    OTA_CMD_COMMIT = 0x04U,   /* verify staging & mark PENDING_INSTALL */
    OTA_CMD_REBOOT = 0x05U,   /* reboot (installs if PENDING_INSTALL, else boots APP) */
    OTA_CMD_ROLLBACK = 0x06U, /* force restore BACKUP -> APP on next boot */
    OTA_CMD_ABORT = 0x07U,
    OTA_CMD_BLK_BEGIN =
        0x08U, /* arg0 = offset (256B aligned), arg1 = len (<=4096), data[0..3]=blk_crc32; followed by raw burst OUT */
    OTA_CMD_READ =
        0x09U, /* arg0 = slot(0=APP,1=STG,2=BAK)<<24 | offset, arg1 = len (<=4096); returns 64B rsp + len B */
    OTA_CMD_ECHO =
        0x0AU, /* arg0 = len (<=4096), arg1 = expected_crc32; dry-run burst test without touching Flash */
    OTA_CMD_PIPE_BEGIN =
        0x0BU  /* arg0 = block_count; enters dual-buffered 1-phase pipelined 4 KiB write mode (BL v1.2+) */
} OtaCmd_t;

#define OTA_BLK_MAX_BYTES    4096U
#define OTA_BEGIN_FLAG_SMART 0x01U /* req.data[0] bit0 in OTA_CMD_BEGIN: skip unchanged 4 KiB sectors */
#define OTA_CAP_BLK_4K       (1U << 4)
#define OTA_CAP_READBACK     (1U << 5)
#define OTA_CAP_ECHO         (1U << 6)
#define OTA_CAP_PIPE_4K      (1U << 7)
#define OTA_CAP_SMART_WR     (1U << 8)

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint16_t cmd;
    uint16_t seq;
    uint32_t offset;
    uint32_t len;
    uint32_t crc32;
} OtaPipeHdr_t;
_Static_assert(sizeof(OtaPipeHdr_t) == 20U, "OtaPipeHdr_t size");
#define OTA_PIPE_MAX_PKT (sizeof(OtaPipeHdr_t) + OTA_BLK_MAX_BYTES + 4U)

typedef enum {
    OTA_OK = 0U,
    OTA_ERR_BAD_MAGIC = 1U,
    OTA_ERR_BAD_CMD = 2U,
    OTA_ERR_BAD_RANGE = 3U,
    OTA_ERR_BAD_ALIGN = 4U,
    OTA_ERR_BAD_STATE = 5U,
    OTA_ERR_FLASH = 6U,
    OTA_ERR_CRC = 7U,
    OTA_ERR_HEADER = 8U,
    OTA_ERR_NO_BACKUP = 9U
} OtaStatus_t;

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint16_t cmd;
    uint16_t seq;
    uint32_t arg0;
    uint32_t arg1;
    uint8_t data[OTA_FLASH_PAGE_BYTES];
    uint8_t pad[OTA_USB_REQ_BYTES - 16U - OTA_FLASH_PAGE_BYTES];
} OtaUsbReq_t;
_Static_assert(sizeof(OtaUsbReq_t) == OTA_USB_REQ_BYTES, "OtaUsbReq_t size");

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint16_t cmd;
    uint16_t seq;
    uint32_t status;
    uint32_t state;
    uint32_t app_crc32;
    uint32_t app_size;
    uint32_t backup_crc32;
    uint32_t slot_size;
    uint32_t bl_version;
    uint32_t flags; /* bit0:hs, bit1:app_valid, bit2:backup_valid, bit3:staging_valid */
    uint32_t last_error;
    uint32_t written;
    uint32_t reserved[4];
} OtaUsbRsp_t;
_Static_assert(sizeof(OtaUsbRsp_t) == OTA_USB_RSP_BYTES, "OtaUsbRsp_t size");

/* Shared helpers (implemented in ota_meta.c). */
uint32_t Ota_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len);
uint32_t Ota_Crc32Final(uint32_t crc);
uint32_t Ota_Crc32(const void *buf, uint32_t len);

uint8_t Ota_ValidateSlot(uint32_t slot_off, OtaImageHeader_t *hdr_out);
uint8_t Ota_MetaLoad(OtaMeta_t *out);
uint8_t Ota_MetaSave(const OtaMeta_t *meta);

void Ota_BkpEnable(void);
uint8_t Ota_BkpCheckBootReq(uint8_t clear);
void Ota_BkpSetBootReq(void);
uint8_t Ota_BkpGetCrashCount(void);
void Ota_BkpSetCrashCount(uint8_t count);
uint8_t Ota_BkpIsTrialMark(void);
void Ota_BkpSetTrialMark(uint8_t on);

/* APP-side runtime helpers. */
void Ota_ConfirmBootIfTrial(void);
void Ota_RebootToBootloader(void);

#endif /* OTA_META_H */
