#ifndef CH32_BL_STAGE_H
#define CH32_BL_STAGE_H

#include <stdbool.h>
#include <stdint.h>

#include "bl_core.h"

/* Transport-agnostic download & staging session layer.
 * Any transport (USB, UART, CAN, BLE, 4G/HTTP in APP) can drive this API
 * to write STAGING safely, query block CRC maps for resume/wire-diff,
 * read back slots, and commit PENDING_INSTALL or ROLLING_BACK. */

enum {
    BL_STAGE_OK            = 0,
    BL_STAGE_ERR_BAD_MAGIC = 1,
    BL_STAGE_ERR_BAD_CMD   = 2,
    BL_STAGE_ERR_BAD_RANGE = 3,
    BL_STAGE_ERR_BAD_ALIGN = 4,
    BL_STAGE_ERR_BAD_STATE = 5,
    BL_STAGE_ERR_FLASH     = 6,
    BL_STAGE_ERR_CRC       = 7,
    BL_STAGE_ERR_HEADER    = 8,
    BL_STAGE_ERR_NO_BACKUP = 9
};

enum {
    BL_SLOT_APP     = 0,
    BL_SLOT_STAGING = 1,
    BL_SLOT_BACKUP  = 2
};

typedef struct bl_stage_info {
    uint32_t state;        /* bl_state_t, or 0xFFFFFFFF if META empty */
    uint32_t app_crc32;
    uint32_t app_size;
    uint32_t backup_crc32;
    uint32_t slot_size;
    uint32_t last_error;
    uint32_t written;
    bool app_valid;
    bool backup_valid;
    bool staging_valid;
    bool smart_capable;
    bool is_ab_swap;
} bl_stage_info_t;

typedef struct bl_stage {
    const bl_layout_t *layout;
    const bl_port_ops_t *port;

    bl_meta_t meta;
    bool meta_valid;

    bool app_valid;
    bool backup_valid;
    bool staging_valid;
    uint32_t app_crc32;
    uint32_t app_size;
    uint32_t backup_crc32;

    bool active;
    bool smart;
    uint32_t expect_size;
    uint32_t expect_crc32;
    uint32_t written;
} bl_stage_t;

/* Initialize session state and scan APP/STAGING/BACKUP + META once. */
void bl_stage_init(bl_stage_t *st, const bl_layout_t *layout, const bl_port_ops_t *port);

/* Refresh cached slot/META summary and fill out. */
void bl_stage_refresh(bl_stage_t *st);
void bl_stage_get_info(const bl_stage_t *st, bl_stage_info_t *out);

/* True when erase granularity supports <=4 KiB SMART diff writes. */
bool bl_stage_smart_capable(const bl_stage_t *st);

/* Start a staging session. When smart=false, STAGING is erased up front.
 * When smart=true (requires smart_capable), STAGING is preserved for on-demand erase & resume. */
uint32_t bl_stage_begin(bl_stage_t *st, uint32_t image_size, uint32_t expect_crc32, bool smart);

/* Write a chunk (1..4096 B) into STAGING.
 * - If verify_crc is true, checks bl_crc32(data, len) == chunk_crc32 BEFORE touching Flash.
 * - If smart session and offset is sector-aligned, skips identical sectors (sets *skipped_out=true)
 *   or erases only dirty sectors on demand.
 * - Always verifies Flash content via port->flash_read() after programming. */
uint32_t bl_stage_write(bl_stage_t *st, uint32_t offset, const uint8_t *data, uint32_t len,
                        bool verify_crc, uint32_t chunk_crc32, bool *skipped_out);

/* Read bytes from BL_SLOT_APP / BL_SLOT_STAGING / BL_SLOT_BACKUP. */
uint32_t bl_stage_read(const bl_stage_t *st, uint8_t slot, uint32_t offset, void *dst, uint32_t len);

/* Compute IEEE CRC32 for each block in STAGING (for wire-level diff & resume).
 * block_size must be a power-of-two multiple of 256 (0 defaults to 4096).
 * total_size == 0 defaults to layout->slot_size; non-zero caps the final block to exact image tail. */
uint32_t bl_stage_crc_map(const bl_stage_t *st, uint32_t block_size, uint32_t start_block,
                          uint32_t total_size, uint32_t max_blocks,
                          uint32_t *out_crcs, uint32_t *out_count);

/* Validate complete STAGING image (header + full CRC32) and persist PENDING_INSTALL META. */
uint32_t bl_stage_commit(bl_stage_t *st);

/* Validate BACKUP slot and persist ROLLING_BACK META. */
uint32_t bl_stage_rollback(bl_stage_t *st);

/* Abort active staging session (does not alter persistent META). */
void bl_stage_abort(bl_stage_t *st);

#endif /* CH32_BL_STAGE_H */
