#ifndef CH32_USB_BL_OTA_PROTOCOL_H
#define CH32_USB_BL_OTA_PROTOCOL_H

/* CH32-BL / USB OTA1 v1.2 wire contract (reference header).
 * The three verified port snapshots keep their target-specific ota_meta.h.
 * ch32bl_* names avoid colliding with the port-local OTA_* definitions. */

#include <stdint.h>

#define CH32BL_USB_MAGIC         0x3141544FU /* "OTA1" */
#define CH32BL_USB_REQ_BYTES     512U
#define CH32BL_USB_RSP_BYTES     64U
#define CH32BL_USB_EP_OUT        0x02U
#define CH32BL_USB_EP_IN         0x83U
#define CH32BL_BLK_MAX_BYTES     4096U
#define CH32BL_FLASH_PAGE_BYTES  256U

enum ch32bl_cmd {
    CH32BL_CMD_INFO = 0x01, CH32BL_CMD_BEGIN = 0x02, CH32BL_CMD_WRITE = 0x03,
    CH32BL_CMD_COMMIT = 0x04, CH32BL_CMD_REBOOT = 0x05, CH32BL_CMD_ROLLBACK = 0x06,
    CH32BL_CMD_ABORT = 0x07, CH32BL_CMD_BLK_BEGIN = 0x08, CH32BL_CMD_READ = 0x09,
    CH32BL_CMD_ECHO = 0x0A, CH32BL_CMD_PIPE_BEGIN = 0x0B, CH32BL_CMD_CRC_MAP = 0x0C
};

enum ch32bl_status {
    CH32BL_OK = 0, CH32BL_ERR_BAD_MAGIC = 1, CH32BL_ERR_BAD_CMD = 2,
    CH32BL_ERR_BAD_RANGE = 3, CH32BL_ERR_BAD_ALIGN = 4, CH32BL_ERR_BAD_STATE = 5,
    CH32BL_ERR_FLASH = 6, CH32BL_ERR_CRC = 7, CH32BL_ERR_HEADER = 8, CH32BL_ERR_NO_BACKUP = 9
};

enum ch32bl_state {
    CH32BL_STATE_CONFIRMED = 0, CH32BL_STATE_PENDING_INSTALL = 1, CH32BL_STATE_INSTALLING = 2,
    CH32BL_STATE_TRIAL = 3, CH32BL_STATE_ROLLING_BACK = 4
};

#define CH32BL_BEGIN_FLAG_SMART 0x01U
#define CH32BL_CAP_BLK_4K      (1U << 4)
#define CH32BL_CAP_READBACK    (1U << 5)
#define CH32BL_CAP_ECHO        (1U << 6)
#define CH32BL_CAP_PIPE_4K     (1U << 7)
#define CH32BL_CAP_SMART_WR    (1U << 8)
#define CH32BL_CAP_CRC_MAP     (1U << 9)
#define CH32BL_CAP_SWAP_AB     (1U << 10)

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic; uint16_t cmd; uint16_t seq; uint32_t arg0; uint32_t arg1;
    uint8_t data[256]; uint8_t pad[CH32BL_USB_REQ_BYTES - 16U - 256U];
} ch32bl_req_t;

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic; uint16_t cmd; uint16_t seq; uint32_t status, state;
    uint32_t app_crc32, app_size, backup_crc32, slot_size, bl_version;
    uint32_t flags, last_error, written, reserved[4];
} ch32bl_rsp_t;

typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic; uint16_t cmd; uint16_t seq; uint32_t offset; uint32_t len; uint32_t crc32;
} ch32bl_pipe_hdr_t;

/* Image descriptor at APP_BASE + 0x200 (64 B, target-specific magic).
 * magic, fmt_ver, app_base, image_size, image_crc32, fw_version, flags,
 * reserved, char target[32]. image_crc32 is computed with itself zero. */
#define CH32BL_IMG_META_OFF 0x200U
#define CH32BL_IMG_HDR_SIZE 64U

#endif /* CH32_USB_BL_OTA_PROTOCOL_H */
