#ifndef CH32_BL_CORE_H
#define CH32_BL_CORE_H

#include "bl_image.h"
#include "bl_port.h"

enum {
    BL_OK            = 0,
    BL_ERR_BAD_MAGIC = 1,
    BL_ERR_BAD_RANGE = 3,
    BL_ERR_FLASH     = 6,
    BL_ERR_CRC       = 7
};

/* For incremental CRC, start at 0xFFFFFFFF and XOR once after the last chunk. */
uint32_t bl_crc32(const void *buf, uint32_t len);
uint32_t bl_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len);

/* Flash operations share two scratch buffers. Call them serially. */

/* Validate any slot. If supplied, out receives the header on success. */
bool bl_image_valid(const bl_layout_t *layout, const bl_port_ops_t *port,
                    uint32_t base, bl_image_header_t *out);

/* Load the newest valid record. Save assigns the sequence and CRC to a copy. */
bool bl_meta_load(const bl_layout_t *layout, const bl_port_ops_t *port, bl_meta_t *out);
bool bl_meta_save(const bl_layout_t *layout, const bl_port_ops_t *port,
                  const bl_meta_t *meta);

/* Smart copying skips equal erase blocks. Both modes verify the full range. */
bool bl_copy_slot(const bl_layout_t *layout, const bl_port_ops_t *port,
                  uint32_t dst, uint32_t src, uint32_t size, bool smart);

/* False keeps the bootloader active. True means jump_to_app was called and returned. */
bool bl_core_boot(const bl_layout_t *layout, const bl_port_ops_t *port);

#endif
