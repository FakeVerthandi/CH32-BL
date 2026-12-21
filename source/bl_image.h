#ifndef CH32_BL_IMAGE_H
#define CH32_BL_IMAGE_H

#include <stdint.h>

#define BL_IMAGE_META_OFF    0x200U
#define BL_IMAGE_HEADER_SIZE 64U
#define BL_META_SIZE         64U

/* Stored at slot base + BL_IMAGE_META_OFF. Field order is part of the image format. */
typedef struct __attribute__((packed, aligned(4))) {
    uint32_t magic;
    uint32_t fmt_ver;
    uint32_t app_base;      /* Execution address, including for staged and backup images. */
    uint32_t image_size;
    uint32_t image_crc32;   /* CRC over image_size bytes with this field zeroed. */
    uint32_t fw_version;
    uint32_t flags;
    uint32_t reserved;
    char target[32];
} bl_image_header_t;

typedef enum {
    BL_STATE_CONFIRMED       = 0,
    BL_STATE_PENDING_INSTALL = 1,
    BL_STATE_INSTALLING      = 2,
    BL_STATE_TRIAL           = 3,
    BL_STATE_ROLLING_BACK    = 4
} bl_state_t;

/* Persist state as a 32-bit word regardless of the compiler's enum size. */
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
    uint32_t meta_crc32;    /* CRC of all preceding bytes in this record. */
} bl_meta_t;

#endif
