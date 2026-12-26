#include "bl_stage.h"

#include <string.h>

#define STAGE_IO_BUF_BYTES 256U
#define STAGE_MAX_CHUNK    4096U

static uint32_t erase_unit(const bl_layout_t *L)
{
    return L->erase_sector_bytes ? L->erase_sector_bytes : 4096U;
}

static uint32_t page_unit(const bl_layout_t *L)
{
    return L->flash_page_bytes ? L->flash_page_bytes : 256U;
}

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1U) & ~(a - 1U);
}

static bool flash_range_equal(const bl_port_ops_t *port, uint32_t addr, const uint8_t *src, uint32_t len)
{
    uint8_t tmp[STAGE_IO_BUF_BYTES];
    for (uint32_t off = 0U; off < len; off += sizeof(tmp)) {
        uint32_t n = (len - off < sizeof(tmp)) ? (len - off) : (uint32_t)sizeof(tmp);
        if (!port->flash_read(addr + off, tmp, n)) {
            return false;
        }
        if (memcmp(tmp, src + off, n) != 0) {
            return false;
        }
    }
    return true;
}

static bool flash_range_is_erased(const bl_layout_t *L, const bl_port_ops_t *port,
                                  uint32_t addr, uint32_t len)
{
    uint32_t tmp[STAGE_IO_BUF_BYTES / 4U];
    for (uint32_t off = 0U; off < len; off += sizeof(tmp)) {
        uint32_t n = (len - off < sizeof(tmp)) ? (len - off) : (uint32_t)sizeof(tmp);
        if (!port->flash_read(addr + off, tmp, n)) {
            return false;
        }
        for (uint32_t i = 0U; i < n / 4U; ++i) {
            if (tmp[i] != L->erased_word) {
                return false;
            }
        }
    }
    return true;
}

static bool flash_range_crc32(const bl_port_ops_t *port, uint32_t addr, uint32_t len, uint32_t *crc_out)
{
    uint8_t tmp[STAGE_IO_BUF_BYTES];
    uint32_t crc = 0xFFFFFFFFUL;
    for (uint32_t off = 0U; off < len; off += sizeof(tmp)) {
        uint32_t n = (len - off < sizeof(tmp)) ? (len - off) : (uint32_t)sizeof(tmp);
        if (!port->flash_read(addr + off, tmp, n)) {
            return false;
        }
        crc = bl_crc32_update(crc, tmp, n);
    }
    *crc_out = crc ^ 0xFFFFFFFFUL;
    return true;
}

bool bl_stage_smart_capable(const bl_stage_t *st)
{
    uint32_t eu = erase_unit(st->layout);
    return eu > 0U && eu <= STAGE_MAX_CHUNK && ((eu & (eu - 1U)) == 0U);
}

static bool is_ab_shared_slot(const bl_layout_t *L)
{
    return L->staging_base == L->backup_base;
}

void bl_stage_refresh(bl_stage_t *st)
{
    bl_image_header_t ah, bh, sh;
    st->meta_valid = bl_meta_load(st->layout, st->port, &st->meta);
    st->app_valid = bl_image_valid(st->layout, st->port, st->layout->app_base, &ah);
    st->staging_valid = bl_image_valid(st->layout, st->port, st->layout->staging_base, &sh);

    if (is_ab_shared_slot(st->layout)) {
        /* In A/B Swap mode Slot B holds STAGING or BACKUP; only report backup_valid
         * when Slot B still matches the persisted backup record in META. */
        st->backup_valid = st->staging_valid && st->meta_valid &&
                           st->meta.backup_size != 0U &&
                           sh.image_size == st->meta.backup_size &&
                           sh.image_crc32 == st->meta.backup_crc32;
        st->backup_crc32 = st->backup_valid ? sh.image_crc32 : 0U;
    } else {
        st->backup_valid = bl_image_valid(st->layout, st->port, st->layout->backup_base, &bh);
        st->backup_crc32 = st->backup_valid ? bh.image_crc32 : 0U;
    }

    st->app_crc32 = st->app_valid ? ah.image_crc32 : 0U;
    st->app_size = st->app_valid ? ah.image_size : 0U;
}

void bl_stage_init(bl_stage_t *st, const bl_layout_t *layout, const bl_port_ops_t *port)
{
    memset(st, 0, sizeof(*st));
    st->layout = layout;
    st->port = port;
    bl_stage_refresh(st);
}

void bl_stage_get_info(const bl_stage_t *st, bl_stage_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->state = st->meta_valid ? st->meta.state : 0xFFFFFFFFUL;
    out->app_crc32 = st->app_crc32;
    out->app_size = st->app_size;
    out->backup_crc32 = st->backup_crc32;
    out->slot_size = st->layout->slot_size;
    out->last_error = st->meta_valid ? st->meta.last_error : 0U;
    out->written = st->written;
    out->app_valid = st->app_valid;
    out->backup_valid = st->backup_valid;
    out->staging_valid = st->staging_valid;
    out->smart_capable = bl_stage_smart_capable(st);
    out->is_ab_swap = is_ab_shared_slot(st->layout);
}

uint32_t bl_stage_begin(bl_stage_t *st, uint32_t image_size, uint32_t expect_crc32, bool smart)
{
    const bl_layout_t *L = st->layout;
    if (image_size < (BL_IMAGE_META_OFF + BL_IMAGE_HEADER_SIZE) || image_size > L->slot_size) {
        return BL_STAGE_ERR_BAD_RANGE;
    }

    bool use_smart = smart && bl_stage_smart_capable(st);
    if (!use_smart) {
        uint32_t erase_len = align_up(image_size, erase_unit(L));
        if (erase_len > L->slot_size) {
            erase_len = L->slot_size;
        }
        if (!st->port->flash_erase(L->staging_base, erase_len)) {
            return BL_STAGE_ERR_FLASH;
        }
    }

    st->active = true;
    st->smart = use_smart;
    st->expect_size = image_size;
    st->expect_crc32 = expect_crc32;
    st->written = 0U;
    st->staging_valid = false;
    return BL_STAGE_OK;
}

uint32_t bl_stage_write(bl_stage_t *st, uint32_t offset, const uint8_t *data, uint32_t len,
                        bool verify_crc, uint32_t chunk_crc32, bool *skipped_out)
{
    if (skipped_out) {
        *skipped_out = false;
    }
    if (!st->active) {
        return BL_STAGE_ERR_BAD_STATE;
    }

    const bl_layout_t *L = st->layout;
    uint32_t pu = page_unit(L);
    uint32_t eu = erase_unit(L);

    if ((offset & (pu - 1U)) != 0U || (st->smart && (offset & (eu - 1U)) != 0U)) {
        return BL_STAGE_ERR_BAD_ALIGN;
    }
    if (len == 0U || len > STAGE_MAX_CHUNK || offset > st->expect_size || len > st->expect_size - offset) {
        return BL_STAGE_ERR_BAD_RANGE;
    }

    uint32_t ram_crc = bl_crc32(data, len);
    if (verify_crc && ram_crc != chunk_crc32) {
        return BL_STAGE_ERR_CRC;
    }

    uint32_t dst_addr = L->staging_base + offset;
    if (st->smart && (offset & (eu - 1U)) == 0U) {
        /* Handle chunks spanning one or multiple physical erase pages (e.g. 4 KiB
         * transfer chunk over 1 KiB or 2 KiB pages): skip unchanged pages and erase
         * only dirty pages on demand. */
        bool all_skipped = true;
        for (uint32_t sub = 0U; sub < len; sub += eu) {
            uint32_t seg = (len - sub < eu) ? (len - sub) : eu;
            uint32_t seg_addr = dst_addr + sub;
            const uint8_t *seg_data = data + sub;

            if (flash_range_equal(st->port, seg_addr, seg_data, seg)) {
                continue;
            }
            all_skipped = false;
            if (!flash_range_is_erased(L, st->port, seg_addr, eu)) {
                if (!st->port->flash_erase(seg_addr, eu)) {
                    return BL_STAGE_ERR_FLASH;
                }
            }
            if (!st->port->flash_write(seg_addr, seg_data, seg)) {
                return BL_STAGE_ERR_FLASH;
            }
        }
        if (all_skipped) {
            if (skipped_out) {
                *skipped_out = true;
            }
            if (offset + len > st->written) {
                st->written = offset + len;
            }
            return BL_STAGE_OK;
        }
    } else {
        if (!st->port->flash_write(dst_addr, data, len)) {
            return BL_STAGE_ERR_FLASH;
        }
    }

    uint32_t flash_crc = 0U;
    if (!flash_range_crc32(st->port, dst_addr, len, &flash_crc) || flash_crc != ram_crc) {
        return BL_STAGE_ERR_FLASH;
    }

    if (offset + len > st->written) {
        st->written = offset + len;
    }
    return BL_STAGE_OK;
}

uint32_t bl_stage_read(const bl_stage_t *st, uint8_t slot, uint32_t offset, void *dst, uint32_t len)
{
    const bl_layout_t *L = st->layout;
    uint32_t base = (slot == BL_SLOT_APP)     ? L->app_base
                    : (slot == BL_SLOT_STAGING) ? L->staging_base
                    : (slot == BL_SLOT_BACKUP)  ? L->backup_base
                                                : 0xFFFFFFFFUL;
    if (base == 0xFFFFFFFFUL || len == 0U || len > STAGE_MAX_CHUNK ||
        offset > L->slot_size || len > L->slot_size - offset) {
        return BL_STAGE_ERR_BAD_RANGE;
    }
    if (!st->port->flash_read(base + offset, dst, len)) {
        return BL_STAGE_ERR_FLASH;
    }
    return BL_STAGE_OK;
}

uint32_t bl_stage_crc_map(const bl_stage_t *st, uint32_t block_size, uint32_t start_block,
                          uint32_t total_size, uint32_t max_blocks,
                          uint32_t *out_crcs, uint32_t *out_count)
{
    const bl_layout_t *L = st->layout;
    if (block_size == 0U) {
        block_size = STAGE_MAX_CHUNK;
    }
    if (block_size < 256U || block_size > STAGE_MAX_CHUNK || (block_size & (block_size - 1U)) != 0U) {
        return BL_STAGE_ERR_BAD_ALIGN;
    }
    if (total_size == 0U) {
        total_size = L->slot_size;
    }
    if (total_size > L->slot_size) {
        return BL_STAGE_ERR_BAD_RANGE;
    }
    uint32_t total_blocks = (total_size + block_size - 1U) / block_size;
    if (start_block >= total_blocks || max_blocks == 0U) {
        return BL_STAGE_ERR_BAD_RANGE;
    }
    uint32_t count = total_blocks - start_block;
    if (count > max_blocks) {
        count = max_blocks;
    }

    for (uint32_t i = 0U; i < count; ++i) {
        uint32_t off = (start_block + i) * block_size;
        uint32_t len = (total_size - off < block_size) ? (total_size - off) : block_size;
        uint32_t crc = 0U;
        if (!flash_range_crc32(st->port, L->staging_base + off, len, &crc)) {
            return BL_STAGE_ERR_FLASH;
        }
        out_crcs[i] = crc;
    }
    if (out_count) {
        *out_count = count;
    }
    return BL_STAGE_OK;
}

uint32_t bl_stage_commit(bl_stage_t *st)
{
    const bl_layout_t *L = st->layout;
    if (!st->active) {
        return BL_STAGE_ERR_BAD_STATE;
    }
    /* In non-smart mode require full sequential coverage; in smart/resume mode
     * bl_image_valid() validates the entire image CRC across STAGING. */
    if (!st->smart && st->written < st->expect_size) {
        return BL_STAGE_ERR_BAD_STATE;
    }

    bl_image_header_t sh;
    if (!bl_image_valid(L, st->port, L->staging_base, &sh)) {
        return BL_STAGE_ERR_HEADER;
    }
    if (sh.image_size != st->expect_size ||
        (st->expect_crc32 != 0U && sh.image_crc32 != st->expect_crc32)) {
        return BL_STAGE_ERR_CRC;
    }

    bl_meta_t next = st->meta_valid ? st->meta : (bl_meta_t){0};
    next.state = BL_STATE_PENDING_INSTALL;
    next.tries_left = L->trial_max_tries;
    next.staging_size = sh.image_size;
    next.staging_crc32 = sh.image_crc32;
    next.last_error = BL_OK;
    if (!bl_meta_save(L, st->port, &next)) {
        return BL_STAGE_ERR_FLASH;
    }

    st->meta = next;
    st->meta_valid = true;
    st->active = false;
    st->smart = false;
    st->staging_valid = true;
    return BL_STAGE_OK;
}

uint32_t bl_stage_rollback(bl_stage_t *st)
{
    const bl_layout_t *L = st->layout;
    bl_image_header_t bh;
    if (!bl_image_valid(L, st->port, L->backup_base, &bh)) {
        return BL_STAGE_ERR_NO_BACKUP;
    }
    if (is_ab_shared_slot(L)) {
        /* Guard against rolling back a freshly staged (uncommitted) image in Slot B. */
        if (!st->meta_valid || st->meta.backup_size == 0U ||
            bh.image_size != st->meta.backup_size ||
            bh.image_crc32 != st->meta.backup_crc32) {
            return BL_STAGE_ERR_NO_BACKUP;
        }
    }

    bl_meta_t next = st->meta_valid ? st->meta : (bl_meta_t){0};
    next.state = BL_STATE_ROLLING_BACK;
    next.backup_size = bh.image_size;
    next.backup_crc32 = bh.image_crc32;
    next.last_error = BL_OK;
    if (!bl_meta_save(L, st->port, &next)) {
        return BL_STAGE_ERR_FLASH;
    }

    st->meta = next;
    st->meta_valid = true;
    st->active = false;
    st->smart = false;
    return BL_STAGE_OK;
}

void bl_stage_abort(bl_stage_t *st)
{
    st->active = false;
    st->smart = false;
    st->written = 0U;
}
