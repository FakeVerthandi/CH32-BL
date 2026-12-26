#include "bl_core.h"

#include <stddef.h>
#include <string.h>

#if BL_STORAGE_MODE == BL_STORAGE_AB_SWAP
#include "bl_swap.h"
#endif

#define CHUNK_BYTES BL_IO_CHUNK_BYTES

/* Shared scratch space for validation, META readback and slot copies. */
static uint8_t block_buf[CHUNK_BYTES];
static uint8_t compare_buf[CHUNK_BYTES];

static uint32_t chunk_size(uint32_t remaining)
{
    return remaining < CHUNK_BYTES ? remaining : CHUNK_BYTES;
}

/* Image validation */

bool bl_image_valid(const bl_layout_t *layout, const bl_port_ops_t *port,
                    uint32_t base, bl_image_header_t *out)
{
    bl_image_header_t header;
    uint32_t first_word;

    if (!port->flash_read(base + BL_IMAGE_META_OFF, &header, sizeof header)) {
        return false;
    }

    /* All slots contain images linked for the APP address. */
    if (header.magic != layout->image_magic || header.fmt_ver != 1U ||
        header.app_base != layout->app_base ||
        header.image_size < BL_IMAGE_META_OFF + sizeof header ||
        header.image_size > layout->slot_size) {
        return false;
    }
    if (!port->flash_read(base, &first_word, sizeof first_word)) {
        return false;
    }
    if (first_word == 0xFFFFFFFFU || first_word == layout->erased_word) {
        return false;
    }

    const uint32_t crc_pos = BL_IMAGE_META_OFF + offsetof(bl_image_header_t, image_crc32);
    uint32_t crc = 0xFFFFFFFFU;

    for (uint32_t off = 0; off < header.image_size; off += CHUNK_BYTES) {
        uint32_t len = chunk_size(header.image_size - off);
        if (!port->flash_read(base + off, block_buf, len)) {
            return false;
        }

        /* The packer computes the CRC with the stored CRC field zeroed. */
        if (off <= crc_pos && crc_pos + 4U <= off + len) {
            memset(block_buf + (crc_pos - off), 0, 4U);
        }
        crc = bl_crc32_update(crc, block_buf, len);
    }
    if ((crc ^ 0xFFFFFFFFU) != header.image_crc32) {
        return false;
    }

    if (out) {
        *out = header;
    }
    return true;
}

/* Alternating META records */

static uint32_t meta_crc(const bl_meta_t *record)
{
    return bl_crc32(record, offsetof(bl_meta_t, meta_crc32));
}

bool bl_meta_load_ex(const bl_layout_t *layout, const bl_port_ops_t *port,
                     bl_meta_t *out, uint32_t *active_base_out)
{
    bl_meta_t records[2];
    bool valid[2] = {false, false};

    for (unsigned i = 0; i < 2; i++) {
        bl_meta_t *record = &records[i];
        if (port->flash_read(layout->meta_base[i], record, sizeof *record) &&
            record->magic == layout->meta_magic &&
            record->meta_crc32 == meta_crc(record)) {
            valid[i] = true;
        }
    }
    if (!valid[0] && !valid[1]) {
        return false;
    }

    /* Compare modulo 2^32. Page zero wins a tie. */
    bool use_first = valid[0] &&
                     (!valid[1] || (int32_t)(records[0].seq - records[1].seq) >= 0);
    *out = use_first ? records[0] : records[1];
    if (active_base_out) {
        *active_base_out = layout->meta_base[use_first ? 0U : 1U];
    }
    return true;
}

bool bl_meta_load(const bl_layout_t *layout, const bl_port_ops_t *port, bl_meta_t *out)
{
    return bl_meta_load_ex(layout, port, out, NULL);
}

bool bl_meta_save_ex(const bl_layout_t *layout, const bl_port_ops_t *port,
                     const bl_meta_t *meta, uint32_t *written_base_out)
{
    bl_meta_t current;
    uint32_t next_seq = bl_meta_load(layout, port, &current) ? current.seq + 1U : 1U;
    bl_meta_t record = *meta;
    record.magic = layout->meta_magic;
    record.seq = next_seq;
    record.meta_crc32 = meta_crc(&record);

    uint32_t base = layout->meta_base[next_seq & 1U];
    uint32_t erase_bytes = layout->meta_erase_bytes ? layout->meta_erase_bytes
                                                   : layout->erase_sector_bytes;
    if (!port->flash_erase(base, erase_bytes)) {
        return false;
    }
    if (!port->flash_write(base, &record, sizeof record)) {
        return false;
    }
    if (!port->flash_read(base, block_buf, sizeof record) ||
        memcmp(block_buf, &record, sizeof record) != 0) {
        return false;
    }
    if (written_base_out) {
        *written_base_out = base;
    }
    return true;
}

bool bl_meta_save(const bl_layout_t *layout, const bl_port_ops_t *port,
                  const bl_meta_t *meta)
{
    return bl_meta_save_ex(layout, port, meta, NULL);
}

/* Slot copy */

bool bl_ranges_equal(const bl_port_ops_t *port, uint32_t dst, uint32_t src,
                     uint32_t size)
{
    for (uint32_t off = 0; off < size; off += CHUNK_BYTES) {
        uint32_t len = chunk_size(size - off);
        if (!port->flash_read(dst + off, block_buf, len) ||
            !port->flash_read(src + off, compare_buf, len) ||
            memcmp(block_buf, compare_buf, len) != 0) {
            return false;
        }
    }
    return true;
}

bool bl_copy_range(const bl_port_ops_t *port, uint32_t dst, uint32_t src,
                   uint32_t size)
{
    if (!port->flash_erase(dst, size)) {
        return false;
    }
    for (uint32_t off = 0; off < size; off += CHUNK_BYTES) {
        uint32_t len = chunk_size(size - off);
        if (!port->flash_read(src + off, block_buf, len) ||
            !port->flash_write(dst + off, block_buf, len)) {
            return false;
        }
    }
    return true;
}

bool bl_copy_slot(const bl_layout_t *layout, const bl_port_ops_t *port,
                  uint32_t dst, uint32_t src, uint32_t size, bool smart)
{
    if (size < BL_IMAGE_META_OFF + BL_IMAGE_HEADER_SIZE || size > layout->slot_size) {
        return false;
    }

    uint32_t block = layout->erase_sector_bytes ? layout->erase_sector_bytes : CHUNK_BYTES;
    for (uint32_t off = 0; off < size; off += block) {
        uint32_t len = size - off < block ? size - off : block;
        /* A failed pre-read falls through to copying. Final verification is mandatory. */
        if (smart && bl_ranges_equal(port, dst + off, src + off, len)) {
            continue;
        }
        if (!bl_copy_range(port, dst + off, src + off, len)) {
            return false;
        }
    }
    return bl_ranges_equal(port, dst, src, size);
}

/* Boot state machine */

/* Slot validity changes as the same boot progresses through install and rollback. */
typedef struct {
    bl_image_header_t app;
#if BL_STORAGE_MODE == BL_STORAGE_3SLOT
    bl_image_header_t staging;
    bool staging_valid;
#endif
    bl_image_header_t backup;
    bool app_valid;
    bool backup_valid;
} slot_images_t;

static bool copy_and_validate(const bl_layout_t *layout, const bl_port_ops_t *port,
                              uint32_t dst, uint32_t src, uint32_t size,
                              bl_image_header_t *header)
{
    return bl_copy_slot(layout, port, dst, src, size, true) &&
           bl_image_valid(layout, port, dst, header);
}

static bool backup_app(const bl_layout_t *layout, const bl_port_ops_t *port,
                       bl_meta_t *meta, slot_images_t *slots)
{
    if (!copy_and_validate(layout, port, layout->backup_base, layout->app_base,
                           slots->app.image_size, &slots->backup)) {
        return false;
    }
    slots->backup_valid = true;
    meta->backup_size = slots->backup.image_size;
    meta->backup_crc32 = slots->backup.image_crc32;
    return true;
}

#if BL_STORAGE_MODE == BL_STORAGE_3SLOT

static bool save_app_state(const bl_layout_t *layout, const bl_port_ops_t *port,
                           bl_meta_t *meta, slot_images_t *slots,
                           bl_state_t state, uint32_t tries)
{
    meta->state = state;
    meta->tries_left = tries;
    meta->app_size = slots->app.image_size;
    meta->app_crc32 = slots->app.image_crc32;
    meta->last_error = BL_OK;
    if (!bl_meta_save(layout, port, meta)) {
        return false;
    }
    port->crash_count_set(0U);
    slots->app_valid = true;
    return true;
}

static bool install_staging(const bl_layout_t *layout, const bl_port_ops_t *port,
                            bl_meta_t *meta, slot_images_t *slots)
{
    if (!slots->staging_valid || slots->staging.image_size != meta->staging_size ||
        slots->staging.image_crc32 != meta->staging_crc32) {
        meta->state = BL_STATE_CONFIRMED;
        meta->last_error = BL_ERR_CRC;
        return bl_meta_save(layout, port, meta);
    }

    /* On resume, APP may already be partially overwritten. Keep the earlier backup. */
    if (meta->state == BL_STATE_PENDING_INSTALL && slots->app_valid &&
        (!slots->backup_valid || slots->backup.image_crc32 != slots->app.image_crc32 ||
         slots->backup.image_size != slots->app.image_size)) {
        if (!backup_app(layout, port, meta, slots)) {
            return false;
        }
    }

    meta->state = BL_STATE_INSTALLING;
    meta->last_error = BL_OK;
    if (!bl_meta_save(layout, port, meta)) {
        return false;
    }
    if (copy_and_validate(layout, port, layout->app_base, layout->staging_base,
                          slots->staging.image_size, &slots->app)) {
        return save_app_state(layout, port, meta, slots, BL_STATE_TRIAL, layout->trial_max_tries);
    }

    meta->last_error = BL_ERR_FLASH;
    meta->state = slots->backup_valid ? BL_STATE_ROLLING_BACK : BL_STATE_CONFIRMED;
    if (!bl_meta_save(layout, port, meta)) {
        return false;
    }
    slots->app_valid = bl_image_valid(layout, port, layout->app_base, &slots->app);
    return true;
}

static bool restore_backup(const bl_layout_t *layout, const bl_port_ops_t *port,
                           bl_meta_t *meta, slot_images_t *slots)
{
    if (!slots->backup_valid ||
        !copy_and_validate(layout, port, layout->app_base, layout->backup_base,
                           slots->backup.image_size, &slots->app)) {
        return false;
    }
    return save_app_state(layout, port, meta, slots, BL_STATE_CONFIRMED, 0U);
}

#endif /* BL_STORAGE_MODE == BL_STORAGE_3SLOT */

static bool boot_confirmed(const bl_layout_t *layout, const bl_port_ops_t *port,
                           bl_meta_t *meta, slot_images_t *slots, bool meta_valid)
{
    uint8_t crashes = port->crash_count_get();
    if (crashes >= layout->trial_max_tries) {
        port->crash_count_set(0U);
        return false;
    }

    if (!meta_valid) {
        /* First boot: backup and META initialization are best effort. */
        *meta = (bl_meta_t){0};
        meta->state = BL_STATE_CONFIRMED;
        meta->app_size = slots->app.image_size;
        meta->app_crc32 = slots->app.image_crc32;
        (void)backup_app(layout, port, meta, slots);
        (void)bl_meta_save(layout, port, meta);
    }
    port->crash_count_set((uint8_t)(crashes + 1U));
    port->jump_to_app();
    return true;
}

bool bl_core_boot(const bl_layout_t *layout, const bl_port_ops_t *port)
{
    bl_meta_t meta = {0};
    uint32_t active_meta_page = layout->meta_base[0];
    bool meta_valid = bl_meta_load_ex(layout, port, &meta, &active_meta_page);

    slot_images_t slots = {0};
#if BL_STORAGE_MODE == BL_STORAGE_AB_SWAP
    /* Avoid redundant scan when resuming an interrupted A/B swap. */
    if (!meta_valid || meta.state != BL_STATE_INSTALLING) {
        slots.app_valid = bl_image_valid(layout, port, layout->app_base, &slots.app);
    }
#else
    slots.app_valid = bl_image_valid(layout, port, layout->app_base, &slots.app);
    slots.staging_valid = bl_image_valid(layout, port, layout->staging_base, &slots.staging);
    slots.backup_valid = bl_image_valid(layout, port, layout->backup_base, &slots.backup);
#endif

    bool force_bl = port->boot_request_take();
    if (port->rescue_pin_low()) {
        force_bl = true;
    }

    /* A single boot can install, then start a trial or restore the backup. */
    if (meta_valid && (meta.state == BL_STATE_PENDING_INSTALL ||
                       meta.state == BL_STATE_INSTALLING)) {
#if BL_STORAGE_MODE == BL_STORAGE_AB_SWAP
        bl_swap_slots_t sw = {
            .app          = slots.app,
            .backup       = slots.backup,
            .app_valid    = slots.app_valid,
            .backup_valid = slots.backup_valid
        };
        if (!bl_swap_install(layout, port, &meta, active_meta_page, &sw)) {
            return false;
        }
        slots.app = sw.app;
        slots.backup = sw.backup;
        slots.app_valid = sw.app_valid;
        slots.backup_valid = sw.backup_valid;
#else
        if (!install_staging(layout, port, &meta, &slots)) {
            return false;
        }
#endif
    }

    if (!force_bl && meta_valid && meta.state == BL_STATE_TRIAL) {
        if (slots.app_valid && meta.tries_left > 0U) {
            meta.tries_left--;
            if (!bl_meta_save(layout, port, &meta)) {
                return false;
            }
            port->trial_watchdog_start();
            port->jump_to_app();
            return true;
        }
        meta.state = BL_STATE_ROLLING_BACK;
        meta.last_error = BL_ERR_CRC;
        if (!bl_meta_save(layout, port, &meta)) {
            return false;
        }
    }

    if (meta_valid && meta.state == BL_STATE_ROLLING_BACK) {
#if BL_STORAGE_MODE == BL_STORAGE_AB_SWAP
        bl_swap_slots_t sw = {
            .app          = slots.app,
            .backup       = slots.backup,
            .app_valid    = slots.app_valid,
            .backup_valid = slots.backup_valid
        };
        if (!bl_swap_rollback(layout, port, &meta, &sw)) {
            return false;
        }
        slots.app = sw.app;
        slots.backup = sw.backup;
        slots.app_valid = sw.app_valid;
        slots.backup_valid = sw.backup_valid;
#else
        if (!restore_backup(layout, port, &meta, &slots)) {
            return false;
        }
#endif
    }

    if (force_bl || !slots.app_valid) {
        return false;
    }
    return boot_confirmed(layout, port, &meta, &slots, meta_valid);
}
