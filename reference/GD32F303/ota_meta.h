#ifndef OTA_META_H
#define OTA_META_H

#include <stdint.h>
#include "bl_image.h"

/* GD32F303VET6 (HD): 512 KiB Bank0 Flash (uniform 2 KiB pages), 64 KiB SRAM.
 *
 * Partition map:
 *   0x08000000 - 0x08007FFF : BL      ( 32 KiB, pages   0..15)
 *   0x08008000 - 0x08027FFF : APP     (128 KiB, pages  16..79)
 *   0x08028000 - 0x08047FFF : STAGING (128 KiB, pages  80..143)
 *   0x08048000 - 0x08067FFF : BACKUP  (128 KiB, pages 144..207)
 *   0x08068000 - 0x0807DFFF : Unused  ( 88 KiB, pages 208..251)
 *   0x0807E000 - 0x0807EFFF : META0   (  2 KiB active page 252 + 2 KiB spare)
 *   0x0807F000 - 0x0807FFFF : META1   (  2 KiB active page 254 + 2 KiB spare)
 */
#define OTA_FLASH_BASE        0x08000000UL
#define OTA_FLASH_TOTAL_SIZE  0x00080000UL
#define OTA_BL_BASE           0x08000000UL
#define OTA_BL_SIZE           0x00008000UL
#define OTA_APP_BASE          0x08008000UL
#define OTA_STAGING_BASE      0x08028000UL
#define OTA_BACKUP_BASE       0x08048000UL
#define OTA_SLOT_SIZE         0x00020000UL
#define OTA_META0_BASE        0x0807E000UL
#define OTA_META1_BASE        0x0807F000UL
#define OTA_META_PAGE_SIZE    0x00000800UL /* 2 KiB physical page */
#define OTA_ERASE_SECTOR_SIZE 0x00001000UL /* 4 KiB logical sector (2 x 2 KiB pages) */
#define OTA_FLASH_PAGE_BYTES  256U

#define OTA_IMG_MAGIC         0x50413347UL /* "G3AP" */
#define OTA_IMG_META_OFF      0x00000200UL
#define OTA_IMG_FMT_VER       1U
#define OTA_META_MAGIC        0x4D413347UL /* "G3AM" */
#define OTA_TRIAL_MAX_TRIES   3U

#define OTA_FLASH_PROG(off)   ((uint32_t)(off))
#define OTA_FLASH_PTR(off)    ((const uint8_t *)(uintptr_t)(off))

typedef bl_image_header_t OtaImageHeader_t;
typedef bl_meta_t OtaMeta_t;

#define OTA_STATE_CONFIRMED       BL_STATE_CONFIRMED
#define OTA_STATE_PENDING_INSTALL BL_STATE_PENDING_INSTALL
#define OTA_STATE_INSTALLING      BL_STATE_INSTALLING
#define OTA_STATE_TRIAL           BL_STATE_TRIAL
#define OTA_STATE_ROLLING_BACK    BL_STATE_ROLLING_BACK

/* USB OTA1 v1.2 wire contract: VID 0xFFFE, BL PID 0x0303. */
#define OTA_USB_VID          0xFFFEU
#define OTA_USB_BL_PID       0x0303U
#define OTA_USB_MAGIC        0x3141544FUL /* "OTA1" */
#define OTA_USB_REQ_BYTES    512U
#define OTA_USB_RSP_BYTES    64U
#define OTA_USB_EP_OUT       0x02U
#define OTA_USB_EP_IN        0x83U
#define OTA_BLK_MAX_BYTES    4096U
#define OTA_BEGIN_FLAG_SMART 0x01U

#define OTA_CAP_BLK_4K       (1U << 4)
#define OTA_CAP_READBACK     (1U << 5)
#define OTA_CAP_ECHO         (1U << 6)
#define OTA_CAP_PIPE_4K      (1U << 7)
#define OTA_CAP_SMART_WR     (1U << 8)

typedef enum {
    OTA_CMD_INFO       = 0x01U,
    OTA_CMD_BEGIN      = 0x02U,
    OTA_CMD_WRITE      = 0x03U,
    OTA_CMD_COMMIT     = 0x04U,
    OTA_CMD_REBOOT     = 0x05U,
    OTA_CMD_ROLLBACK   = 0x06U,
    OTA_CMD_ABORT      = 0x07U,
    OTA_CMD_BLK_BEGIN  = 0x08U,
    OTA_CMD_READ       = 0x09U,
    OTA_CMD_ECHO       = 0x0AU,
    OTA_CMD_PIPE_BEGIN = 0x0BU
} OtaCmd_t;

typedef enum {
    OTA_OK            = 0U,
    OTA_ERR_BAD_MAGIC = 1U,
    OTA_ERR_BAD_CMD   = 2U,
    OTA_ERR_BAD_RANGE = 3U,
    OTA_ERR_BAD_ALIGN = 4U,
    OTA_ERR_BAD_STATE = 5U,
    OTA_ERR_FLASH     = 6U,
    OTA_ERR_CRC       = 7U,
    OTA_ERR_HEADER    = 8U,
    OTA_ERR_NO_BACKUP = 9U
} OtaStatus_t;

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
    uint32_t flags;
    uint32_t last_error;
    uint32_t written;
    uint32_t reserved[4];
} OtaUsbRsp_t;
_Static_assert(sizeof(OtaUsbRsp_t) == OTA_USB_RSP_BYTES, "OtaUsbRsp_t size");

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
void Ota_ConfirmBootIfTrial(void);
void Ota_RebootToBootloader(void);

#endif /* OTA_META_H */
