#include "bl_core.h"

/* BL_CRC32_MODE:
 *   0 (default): 256-entry runtime table (1 KiB RAM, fastest single-byte)
 *   1 (Lite):    16-entry const nibble table (64 B ROM, 0 B RAM, ~4x faster than bitwise)
 *   2 (Tiny):    pure bitwise (0 B table, smallest ROM)
 */
#ifndef BL_CRC32_MODE
#define BL_CRC32_MODE 0
#endif

#if BL_CRC32_MODE == 0

static uint32_t crc_table[256];
static int table_ready;

static void init_crc_table(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t value = i;
        for (int bit = 0; bit < 8; bit++) {
            value = (value & 1U) ? (value >> 1) ^ 0xEDB88320U : value >> 1;
        }
        crc_table[i] = value;
    }
    table_ready = 1;
}

uint32_t bl_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    if (!table_ready) {
        init_crc_table();
    }
    while (len--) {
        crc = (crc >> 8) ^ crc_table[(crc ^ *data++) & 0xFFU];
    }
    return crc;
}

#elif BL_CRC32_MODE == 1

static const uint32_t crc_nibble_table[16] = {
    0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL,
    0x76DC4190UL, 0x6B6B51F4UL, 0x4DB26158UL, 0x5005713CUL,
    0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
    0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL
};

uint32_t bl_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    while (len--) {
        crc ^= *data++;
        crc = (crc >> 4) ^ crc_nibble_table[crc & 0x0FU];
        crc = (crc >> 4) ^ crc_nibble_table[crc & 0x0FU];
    }
    return crc;
}

#else

uint32_t bl_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    while (len--) {
        crc ^= *data++;
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return crc;
}

#endif

uint32_t bl_crc32(const void *buf, uint32_t len)
{
    return bl_crc32_update(0xFFFFFFFFU, (const uint8_t *)buf, len) ^ 0xFFFFFFFFU;
}
