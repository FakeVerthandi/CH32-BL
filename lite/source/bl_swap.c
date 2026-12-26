/* CH32-BL Lite: Power-loss-safe A/B + Scratch Smart Swap engine.
 *
 * Append-only progress log layout inside the active META page:
 *   [0x00 .. 0x3F] : 64 B standard bl_meta_t record (magic + seq + CRC32)
 *   [0x40 .. end ) : 4 B write-once progress entries, never overwritten in place
 *
 * Each 4 B entry encodes:
 *   payload16 = (block_index << 2) | phase     (phase in {1, 2, 3}, never 0)
 *   entry32   = ((uint32_t)(uint16_t)(~payload16) << 16) | payload16
 *
 * On 16-bit halfword Flash (e.g. STM32F103), programming writes low halfword
 * first and high halfword (~payload16) last as the atomic commit marker.
 * A torn write leaves hi16 == 0xFFFF != ~lo16, which scan ignores and skips.
 */
#include "bl_swap.h"

#include <stddef.h>

enum {
    SWAP_PHASE_NONE    = 0U,
    SWAP_PHASE_A_SAVED = 1U, /* Step 1 done: A[k] saved to Scratch */
    SWAP_PHASE_B_TO_A  = 2U, /* Step 2 done: B[k] copied to A[k]   */
    SWAP_PHASE_DONE    = 3U  /* Step 3 done: Scratch copied to B[k] */
};

#define SWAP_LOG_ENTRY_BYTES 4U
#define SWAP_LOG_MIN_FREE    (3U * SWAP_LOG_ENTRY_BYTES) /* 3 phases per block */

static uint32_t meta_page_bytes(const bl_layout_t *L)
{
    if (L->meta_erase_bytes != 0U) {
        return L->meta_erase_bytes;
    }
    return L->erase_sector_bytes ? L->erase_sector_bytes : 1024U;
}

static bool swap_layout_valid(const bl_layout_t *L)
{
    uint32_t eu = L->erase_sector_bytes ? L->erase_sector_bytes : 1024U;
    uint32_t mp = meta_page_bytes(L);
    if (L->scratch_size == 0U || (L->scratch_size % eu) != 0U) {
        return false;
    }
    if ((L->slot_size % L->scratch_size) != 0U) {
        return false;
    }
    if (mp < BL_META_SIZE + SWAP_LOG_MIN_FREE) {
        return false;
    }
    return true;
}

static bool swap_log_decode(uint32_t word, uint32_t *blk_out, uint8_t *phase_out)
{
    uint16_t lo = (uint16_t)(word & 0xFFFFU);
    uint16_t hi = (uint16_t)(word >> 16);
    if (hi != (uint16_t)(~lo)) {
        return false;
    }
    uint8_t phase = (uint8_t)(lo & 0x3U);
    if (phase < SWAP_PHASE_A_SAVED || phase > SWAP_PHASE_DONE) {
        return false;
    }
    *blk_out = (uint32_t)(lo >> 2);
    *phase_out = phase;
    return true;
}

static uint32_t swap_log_encode(uint32_t blk, uint8_t phase)
{
    uint16_t lo = (uint16_t)((blk << 2) | (phase & 0x3U));
    uint16_t hi = (uint16_t)(~lo);
    return ((uint32_t)hi << 16) | (uint32_t)lo;
}

/* Scan active META page log area [0x40 .. meta_page_bytes).
 * Returns the last valid committed entry (if any) and sets *next_off_out past
 * the last non-erased word so torn writes are never overwritten in place. */
static bool swap_log_scan(const bl_layout_t *L, const bl_port_ops_t *port,
                          uint32_t page_base, bool *has_entry_out,
                          uint32_t *last_blk_out, uint8_t *last_phase_out,
                          uint32_t *next_off_out)
{
    uint32_t limit = meta_page_bytes(L);
    bool has_entry = false;
    uint32_t last_blk = 0U;
    uint8_t last_phase = SWAP_PHASE_NONE;
    uint32_t next_off = BL_META_SIZE;

    for (uint32_t off = BL_META_SIZE; off + SWAP_LOG_ENTRY_BYTES <= limit;
         off += SWAP_LOG_ENTRY_BYTES) {
        uint32_t word = L->erased_word;
        if (!port->flash_read(page_base + off, &word, sizeof(word))) {
            return false;
        }
        if (word == L->erased_word) {
            continue;
        }
        /* Always advance next_off past any non-erased (including torn) slot. */
        next_off = off + SWAP_LOG_ENTRY_BYTES;

        uint32_t blk = 0U;
        uint8_t phase = SWAP_PHASE_NONE;
        if (swap_log_decode(word, &blk, &phase)) {
            has_entry = true;
            last_blk = blk;
            last_phase = phase;
        }
    }

    *has_entry_out = has_entry;
    *last_blk_out = last_blk;
    *last_phase_out = last_phase;
    *next_off_out = next_off;
    return true;
}

static bool swap_log_append(const bl_layout_t *L, const bl_port_ops_t *port,
                            uint32_t page_base, uint32_t *next_off,
                            uint32_t blk, uint8_t phase)
{
    uint32_t limit = meta_page_bytes(L);
    if (*next_off + SWAP_LOG_ENTRY_BYTES > limit) {
        return false;
    }

    uint32_t entry = swap_log_encode(blk, phase);
    uint32_t addr = page_base + *next_off;
    if (!port->flash_write(addr, &entry, sizeof(entry))) {
        return false;
    }

    uint32_t verify = 0U;
    if (!port->flash_read(addr, &verify, sizeof(verify)) || verify != entry) {
        return false;
    }

    *next_off += SWAP_LOG_ENTRY_BYTES;
    return true;
}

static bool copy_and_verify_chunk(const bl_port_ops_t *port, uint32_t dst,
                                  uint32_t src, uint32_t size)
{
    return bl_copy_range(port, dst, src, size) && bl_ranges_equal(port, dst, src, size);
}

static bool finish_trial_state(const bl_layout_t *L, const bl_port_ops_t *port,
                               bl_meta_t *meta, bl_swap_slots_t *slots)
{
    meta->state = BL_STATE_TRIAL;
    meta->tries_left = L->trial_max_tries;
    meta->app_size = slots->app.image_size;
    meta->app_crc32 = slots->app.image_crc32;
    meta->backup_size = slots->backup_valid ? slots->backup.image_size : 0U;
    meta->backup_crc32 = slots->backup_valid ? slots->backup.image_crc32 : 0U;
    meta->last_error = BL_OK;
    meta->reserved[0] = BL_SWAP_OP_NONE;
    meta->reserved[1] = 0U;

    if (!bl_meta_save(L, port, meta)) {
        return false;
    }
    port->crash_count_set(0U);
    slots->app_valid = true;
    return true;
}

static bool run_ab_swap(const bl_layout_t *L, const bl_port_ops_t *port,
                        bl_meta_t *meta, uint32_t active_page,
                        bl_swap_slots_t *slots)
{
    if (!swap_layout_valid(L)) {
        return false;
    }

    uint32_t step = L->scratch_size;
    uint32_t max_bytes = (meta->staging_size > meta->backup_size)
                             ? meta->staging_size
                             : meta->backup_size;
    if (max_bytes == 0U || max_bytes > L->slot_size) {
        return false;
    }
    uint32_t total_blocks = (max_bytes + step - 1U) / step;
    if (total_blocks > (L->slot_size / step)) {
        total_blocks = L->slot_size / step;
    }

    bool has_entry = false;
    uint32_t last_blk = 0U;
    uint8_t last_phase = SWAP_PHASE_NONE;
    uint32_t next_off = BL_META_SIZE;
    if (!swap_log_scan(L, port, active_page, &has_entry, &last_blk, &last_phase, &next_off)) {
        return false;
    }

    uint32_t start_blk = meta->reserved[1];
    uint8_t phase = SWAP_PHASE_NONE;
    if (has_entry) {
        if (last_phase == SWAP_PHASE_DONE) {
            start_blk = last_blk + 1U;
            phase = SWAP_PHASE_NONE;
        } else {
            start_blk = last_blk;
            phase = last_phase;
        }
    }

    uint32_t page_limit = meta_page_bytes(L);

    for (uint32_t k = start_blk; k < total_blocks; ++k) {
        uint32_t off = k * step;
        uint32_t a_addr = L->app_base + off;
        uint32_t b_addr = L->staging_base + off;

        if (phase == SWAP_PHASE_NONE) {
            /* Smart Swap: skip identical blocks with zero Flash wear and zero log entries. */
            if (bl_ranges_equal(port, a_addr, b_addr, step)) {
                continue;
            }

            /* Roll over to the alternate META page before starting a block if fewer
             * than 3 log slots remain on the current page. */
            if (next_off + SWAP_LOG_MIN_FREE > page_limit) {
                meta->reserved[1] = k;
                if (!bl_meta_save_ex(L, port, meta, &active_page)) {
                    return false;
                }
                next_off = BL_META_SIZE;
            }

            /* Step 1: Save A[k] -> Scratch. */
            if (!copy_and_verify_chunk(port, L->scratch_base, a_addr, step) ||
                !swap_log_append(L, port, active_page, &next_off, k, SWAP_PHASE_A_SAVED)) {
                return false;
            }
            phase = SWAP_PHASE_A_SAVED;
        }

        if (phase == SWAP_PHASE_A_SAVED) {
            /* Step 2: Copy B[k] -> A[k]. */
            if (!copy_and_verify_chunk(port, a_addr, b_addr, step) ||
                !swap_log_append(L, port, active_page, &next_off, k, SWAP_PHASE_B_TO_A)) {
                return false;
            }
            phase = SWAP_PHASE_B_TO_A;
        }

        if (phase == SWAP_PHASE_B_TO_A) {
            /* Step 3: Copy Scratch -> B[k]. */
            if (!copy_and_verify_chunk(port, b_addr, L->scratch_base, step) ||
                !swap_log_append(L, port, active_page, &next_off, k, SWAP_PHASE_DONE)) {
                return false;
            }
        }

        phase = SWAP_PHASE_NONE;
    }

    /* Post-swap full-slot verification. */
    slots->app_valid = bl_image_valid(L, port, L->app_base, &slots->app);
    slots->backup_valid = bl_image_valid(L, port, L->staging_base, &slots->backup);

    if (slots->app_valid &&
        slots->app.image_size == meta->staging_size &&
        slots->app.image_crc32 == meta->staging_crc32) {
        if (!slots->backup_valid ||
            slots->backup.image_size != meta->backup_size ||
            slots->backup.image_crc32 != meta->backup_crc32) {
            slots->backup_valid = false;
        }
        return finish_trial_state(L, port, meta, slots);
    }

    /* Swap finished but Slot A failed validation: fall back if Slot B holds valid backup. */
    meta->last_error = BL_ERR_FLASH;
    meta->reserved[0] = BL_SWAP_OP_NONE;
    meta->reserved[1] = 0U;
    meta->state = slots->backup_valid ? BL_STATE_ROLLING_BACK : BL_STATE_CONFIRMED;
    return bl_meta_save(L, port, meta);
}

static bool run_copy_only(const bl_layout_t *L, const bl_port_ops_t *port,
                          bl_meta_t *meta, bl_swap_slots_t *slots)
{
    if (bl_copy_slot(L, port, L->app_base, L->staging_base, meta->staging_size, true) &&
        bl_image_valid(L, port, L->app_base, &slots->app) &&
        slots->app.image_size == meta->staging_size &&
        slots->app.image_crc32 == meta->staging_crc32) {
        /* Empty-slot first install: no distinct older firmware exists to roll back to. */
        slots->backup_valid = false;
        return finish_trial_state(L, port, meta, slots);
    }

    meta->last_error = BL_ERR_FLASH;
    meta->reserved[0] = BL_SWAP_OP_NONE;
    meta->reserved[1] = 0U;
    meta->state = BL_STATE_CONFIRMED;
    slots->app_valid = bl_image_valid(L, port, L->app_base, &slots->app);
    return bl_meta_save(L, port, meta);
}

bool bl_swap_install(const bl_layout_t *L, const bl_port_ops_t *port,
                     bl_meta_t *meta, uint32_t active_meta_page,
                     bl_swap_slots_t *slots)
{
    if (meta->state == BL_STATE_INSTALLING) {
        if (meta->reserved[0] == BL_SWAP_OP_AB_SWAP) {
            return run_ab_swap(L, port, meta, active_meta_page, slots);
        }
        return run_copy_only(L, port, meta, slots);
    }

    /* Fresh PENDING_INSTALL: verify staged image in Slot B first. */
    bl_image_header_t stg;
    if (!bl_image_valid(L, port, L->staging_base, &stg) ||
        stg.image_size != meta->staging_size ||
        stg.image_crc32 != meta->staging_crc32) {
        meta->state = BL_STATE_CONFIRMED;
        meta->last_error = BL_ERR_CRC;
        meta->reserved[0] = BL_SWAP_OP_NONE;
        meta->reserved[1] = 0U;
        return bl_meta_save(L, port, meta);
    }

    /* Same image already in Slot A: skip Flash swap completely and start trial. */
    if (slots->app_valid &&
        slots->app.image_size == stg.image_size &&
        slots->app.image_crc32 == stg.image_crc32) {
        slots->backup = stg;
        slots->backup_valid = true;
        return finish_trial_state(L, port, meta, slots);
    }

    meta->state = BL_STATE_INSTALLING;
    meta->last_error = BL_OK;
    meta->reserved[1] = 0U;

    if (slots->app_valid) {
        meta->backup_size = slots->app.image_size;
        meta->backup_crc32 = slots->app.image_crc32;
        meta->reserved[0] = BL_SWAP_OP_AB_SWAP;
    } else {
        meta->backup_size = 0U;
        meta->backup_crc32 = 0U;
        meta->reserved[0] = BL_SWAP_OP_COPY_ONLY;
    }

    uint32_t new_page = active_meta_page;
    if (!bl_meta_save_ex(L, port, meta, &new_page)) {
        return false;
    }

    if (meta->reserved[0] == BL_SWAP_OP_AB_SWAP) {
        return run_ab_swap(L, port, meta, new_page, slots);
    }
    return run_copy_only(L, port, meta, slots);
}

bool bl_swap_rollback(const bl_layout_t *L, const bl_port_ops_t *port,
                      bl_meta_t *meta, bl_swap_slots_t *slots)
{
    bl_image_header_t bak;
    if (!bl_image_valid(L, port, L->staging_base, &bak)) {
        return false;
    }
    if (meta->backup_size != 0U &&
        (bak.image_size != meta->backup_size || bak.image_crc32 != meta->backup_crc32)) {
        return false;
    }

    /* One-way Smart copy Slot B -> Slot A: idempotent on power loss, keeps Slot B intact. */
    if (!bl_copy_slot(L, port, L->app_base, L->staging_base, bak.image_size, true) ||
        !bl_image_valid(L, port, L->app_base, &slots->app) ||
        slots->app.image_size != bak.image_size ||
        slots->app.image_crc32 != bak.image_crc32) {
        return false;
    }

    slots->backup = bak;
    slots->backup_valid = true;
    slots->app_valid = true;

    meta->state = BL_STATE_CONFIRMED;
    meta->tries_left = 0U;
    meta->app_size = slots->app.image_size;
    meta->app_crc32 = slots->app.image_crc32;
    meta->backup_size = bak.image_size;
    meta->backup_crc32 = bak.image_crc32;
    meta->last_error = BL_OK;
    meta->reserved[0] = BL_SWAP_OP_NONE;
    meta->reserved[1] = 0U;

    if (!bl_meta_save(L, port, meta)) {
        return false;
    }
    port->crash_count_set(0U);
    return true;
}
