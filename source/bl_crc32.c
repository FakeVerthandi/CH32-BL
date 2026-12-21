#include "bl_core.h"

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

uint32_t bl_crc32(const void *buf, uint32_t len)
{
    return bl_crc32_update(0xFFFFFFFFU, (const uint8_t *)buf, len) ^ 0xFFFFFFFFU;
}
