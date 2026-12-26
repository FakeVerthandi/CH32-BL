/* CH32-BL Lite: Power-loss-safe A/B + Scratch Smart Swap engine.
 *
 * Uses Slot A (app_base) as fixed-address execution slot and Slot B
 * (staging_base == backup_base) as shared STAGING/BACKUP slot, with a small
 * Scratch area (1-2 erase pages) and an Append-only progress log appended in
 * the active META page (offset 0x40..meta_erase_bytes) to avoid erasing META
 * on every block step.
 */
#ifndef CH32_BL_SWAP_H
#define CH32_BL_SWAP_H

#include <stdbool.h>
#include <stdint.h>

#include "bl_core.h"

/* Stored in bl_meta_t.reserved[0] during BL_STATE_INSTALLING. */
#define BL_SWAP_OP_NONE      0U
#define BL_SWAP_OP_COPY_ONLY 1U /* Slot A invalid on install: one-way B -> A copy */
#define BL_SWAP_OP_AB_SWAP   2U /* Slot A valid: power-safe A <-> B Smart Swap */

typedef struct bl_swap_slots {
    bl_image_header_t app;
    bl_image_header_t backup;
    bool app_valid;
    bool backup_valid;
} bl_swap_slots_t;

/* Handle PENDING_INSTALL or resume an interrupted INSTALLING (power-loss recovery).
 * On success, persists BL_STATE_TRIAL (or BL_STATE_CONFIRMED on invalid staging) and
 * refreshes *meta and *slots. Returns false only on unrecoverable Flash I/O failure. */
bool bl_swap_install(const bl_layout_t *layout, const bl_port_ops_t *port,
                     bl_meta_t *meta, uint32_t active_meta_page,
                     bl_swap_slots_t *slots);

/* One-way Smart rollback from Slot B (BACKUP) to Slot A (APP).
 * Naturally idempotent on power loss, avoids Scratch writes, and keeps Slot B intact. */
bool bl_swap_rollback(const bl_layout_t *layout, const bl_port_ops_t *port,
                      bl_meta_t *meta, bl_swap_slots_t *slots);

#endif /* CH32_BL_SWAP_H */
