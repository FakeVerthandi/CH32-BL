/* CH32H417 双核 OTA 核心元数据、CRC32、镜像头校验与外存槽搬运。
 *
 * 片上地址为执行偏移（0x00008000 / 0x00028000），外部地址为 SPI1 NOR 字节偏移。
 * 校验、备份与安装互斥执行，共用静态 4 KiB 缓冲，不占用调用栈。
 */
#include "h417_bl.h"
#include <string.h>

static __attribute__((aligned(4))) uint8_t g_verify_buf[OTA_BLK_MAX_BYTES];

/* ==================== 1. IEEE CRC32 (64 B Nibble Table) ==================== */
static const uint32_t k_crc32_nib[16] = {
    0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL,
    0x76DC4190UL, 0x6B6B51F4UL, 0x4DB26158UL, 0x5005713CUL,
    0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
    0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL
};

uint32_t Ota_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    uint32_t i;
    for (i = 0U; i < len; ++i) {
        crc ^= buf[i];
        crc = (crc >> 4) ^ k_crc32_nib[crc & 0x0FU];
        crc = (crc >> 4) ^ k_crc32_nib[crc & 0x0FU];
    }
    return crc;
}

uint32_t Ota_Crc32Final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFUL;
}

uint32_t Ota_Crc32(const void *buf, uint32_t len)
{
    return Ota_Crc32Final(Ota_Crc32Update(0xFFFFFFFFUL, (const uint8_t *)buf, len));
}

/* ==================== 2. Dual-Core Image Header & On-Chip Validation ==================== */
uint8_t Ota_CheckHeaderFields(const H417OtaImageHeader_t *hdr, uint8_t expected_core, uint32_t first_word)
{
    uint32_t expected_base;
    uint32_t slot_limit;

    if (hdr == NULL) {
        return 0U;
    }
    if (expected_core == OTA_CORE_V3F) {
        expected_base = OTA_V3F_BASE;
        slot_limit = OTA_V3F_SLOT_SIZE;
    } else if (expected_core == OTA_CORE_V5F) {
        expected_base = OTA_V5F_BASE;
        slot_limit = OTA_V5F_SLOT_SIZE;
    } else {
        return 0U;
    }

    if (hdr->magic != OTA_IMG_MAGIC || hdr->fmt_ver != OTA_IMG_FMT_VER) {
        return 0U;
    }
    if (hdr->target_core != expected_core || hdr->app_base != expected_base) {
        return 0U;
    }
    if (hdr->image_size < (OTA_IMG_META_OFF + sizeof(H417OtaImageHeader_t)) ||
        hdr->image_size > slot_limit) {
        return 0U;
    }

    /* 启动入口须向前跳至头部之后、镜像内部的复位代码，且首指令为 jal x0, handle_reset。 */
    uint32_t target = (first_word & 0xff000U) | ((first_word >> 20 & 1U) << 11) |
                      ((first_word >> 21 & 1023U) << 1);
    if (first_word >> 31 || target < OTA_IMG_META_OFF + sizeof(*hdr) || target >= hdr->image_size) {
        return 0U;
    }
    if ((first_word & 0xFFFU) != 0x06FU) {
        return 0U;
    }
    return 1U;
}

uint8_t Ota_ValidateOnChipSlot(uint8_t core, H417OtaImageHeader_t *hdr_out)
{
    uint32_t slot_off;
    const uint8_t *base;
    H417OtaImageHeader_t hdr;
    uint32_t first_word;
    uint32_t crc;
    uint32_t crc_field_off;
    uint32_t zero = 0U;

    if (core == OTA_CORE_V3F) {
        slot_off = OTA_V3F_BASE;
    } else if (core == OTA_CORE_V5F) {
        slot_off = OTA_V5F_BASE;
    } else {
        return 0U;
    }

    base = OTA_FLASH_PTR(slot_off);
    memcpy(&hdr, base + OTA_IMG_META_OFF, sizeof(hdr));
    memcpy(&first_word, base, sizeof(first_word));
    if (!Ota_CheckHeaderFields(&hdr, core, first_word)) {
        return 0U;
    }

    crc = 0xFFFFFFFFUL;
    crc_field_off = OTA_IMG_META_OFF + (uint32_t)offsetof(H417OtaImageHeader_t, image_crc32);
    crc = Ota_Crc32Update(crc, base, crc_field_off);
    crc = Ota_Crc32Update(crc, (const uint8_t *)&zero, 4U);
    crc = Ota_Crc32Update(crc, base + crc_field_off + 4U, hdr.image_size - (crc_field_off + 4U));
    crc = Ota_Crc32Final(crc);
    if (crc != hdr.image_crc32) {
        return 0U;
    }
    if (hdr_out != NULL) {
        *hdr_out = hdr;
    }
    return 1U;
}

/* ==================== 3. Ping-Pong META0 / META1 Persistence ==================== */
static uint8_t meta_page_valid(uint32_t page_off, H417OtaMeta_t *out)
{
    H417OtaMeta_t tmp;
    uint32_t expected;

    memcpy(&tmp, OTA_FLASH_PTR(page_off), sizeof(tmp));
    if (tmp.magic != OTA_META_MAGIC || ((tmp.seq & 1U) != (page_off == OTA_META1_BASE))) {
        return 0U;
    }
    expected = Ota_Crc32(&tmp, sizeof(tmp) - 4U);
    if (tmp.meta_crc32 != expected) {
        return 0U;
    }
    if (out != NULL) {
        *out = tmp;
    }
    return 1U;
}

uint8_t Ota_MetaBlank(void)
{
    return OtaFlash_RangeIsBlank(OTA_META0_BASE, OTA_META_PAGE_SIZE) &&
           OtaFlash_RangeIsBlank(OTA_META1_BASE, OTA_META_PAGE_SIZE);
}

uint8_t Ota_MetaLoad(H417OtaMeta_t *out)
{
    H417OtaMeta_t m0, m1;
    uint8_t v0 = meta_page_valid(OTA_META0_BASE, &m0);
    uint8_t v1 = meta_page_valid(OTA_META1_BASE, &m1);

    if (!v0 && !v1) {
        return 0U;
    }
    if (v0 && (!v1 || (int32_t)(m0.seq - m1.seq) >= 0)) {
        if (out != NULL) {
            *out = m0;
        }
    } else {
        if (out != NULL) {
            *out = m1;
        }
    }
    return 1U;
}

uint8_t Ota_MetaSave(const H417OtaMeta_t *meta)
{
    H417OtaMeta_t cur;
    H417OtaMeta_t rec;
    uint32_t next_seq = 1U;
    uint32_t dst_off;

    if (meta == NULL) {
        return 0U;
    }
    if (Ota_MetaLoad(&cur)) {
        next_seq = cur.seq + 1U;
    }

    rec = *meta;
    rec.magic = OTA_META_MAGIC;
    rec.seq = next_seq;
    rec.meta_crc32 = Ota_Crc32(&rec, sizeof(rec) - 4U);

    dst_off = (next_seq & 1U) ? OTA_META1_BASE : OTA_META0_BASE;
    if (!OtaFlash_EraseRange(dst_off, OTA_META_PAGE_SIZE)) {
        return 0U;
    }
    return OtaFlash_WriteRange(dst_off, (const uint8_t *)&rec, sizeof(rec));
}

/* ==================== 4. External CherryFlash Slot Operations ==================== */
uint32_t BlSlot_OnChip(uint8_t core)
{
    return (core == OTA_CORE_V3F) ? OTA_V3F_BASE : OTA_V5F_BASE;
}

uint32_t BlSlot_Limit(uint8_t core)
{
    return (core == OTA_CORE_V3F) ? OTA_V3F_SLOT_SIZE : OTA_V5F_SLOT_SIZE;
}

uint32_t BlSlot_Staging(uint8_t core)
{
    return (core == OTA_CORE_V3F) ? OTA_EXT_STAGING_V3F : OTA_EXT_STAGING_V5F;
}

uint32_t BlSlot_Backup(uint8_t core)
{
    return (core == OTA_CORE_V3F) ? OTA_EXT_BACKUP_V3F : OTA_EXT_BACKUP_V5F;
}

uint32_t BlSlot_AlignUp(uint32_t v, uint32_t a)
{
    return (v + a - 1U) & ~(a - 1U);
}

/* 首字和镜像头先过范围检查，再按真实长度计算 CRC，计算时将 CRC 字段归零。 */
uint8_t BlSlot_Validate(uint32_t ext_base, uint8_t expected_core, H417OtaImageHeader_t *hdr_out)
{
    H417OtaImageHeader_t hdr;
    uint32_t first_word = 0xFFFFFFFFUL;
    uint32_t crc = 0xFFFFFFFFUL;
    uint32_t crc_field_off = OTA_IMG_META_OFF + (uint32_t)offsetof(H417OtaImageHeader_t, image_crc32);
    uint32_t off;

    if (!ExtFlash_OtaReady()) {
        return 0U;
    }
    if (ExtFlash_Read(ext_base, (uint8_t *)&first_word, 4U) != 0) {
        return 0U;
    }
    if (ExtFlash_Read(ext_base + OTA_IMG_META_OFF, (uint8_t *)&hdr, sizeof(hdr)) != 0) {
        return 0U;
    }
    if (!Ota_CheckHeaderFields(&hdr, expected_core, first_word)) {
        return 0U;
    }

    for (off = 0U; off < hdr.image_size; off += OTA_BLK_MAX_BYTES) {
        uint32_t chunk = hdr.image_size - off;
        if (chunk > OTA_BLK_MAX_BYTES) {
            chunk = OTA_BLK_MAX_BYTES;
        }
        if (ExtFlash_Read(ext_base + off, g_verify_buf, chunk) != 0) {
            return 0U;
        }
        if (off <= crc_field_off && (off + chunk) >= (crc_field_off + 4U)) {
            memset(g_verify_buf + (crc_field_off - off), 0, 4U);
        }
        crc = Ota_Crc32Update(crc, g_verify_buf, chunk);
    }
    crc = Ota_Crc32Final(crc);
    if (crc != hdr.image_crc32) {
        return 0U;
    }
    if (hdr_out != NULL) {
        *hdr_out = hdr;
    }
    return 1U;
}

/* 备份与上传使用同一回读规则。外存写失败不原地重写已编程的 NOR 页。 */
uint8_t BlSlot_WriteVerified(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (!ExtFlash_OtaReady() || !data || !length || length > sizeof(g_verify_buf)) {
        return 0U;
    }
    return ExtFlash_Write(address, data, length) == 0 &&
           ExtFlash_Read(address, g_verify_buf, length) == 0 &&
           memcmp(g_verify_buf, data, length) == 0;
}

uint8_t BlSlot_BackupCurrent(uint8_t core, uint32_t image_size)
{
    if (core != OTA_CORE_V3F && core != OTA_CORE_V5F) {
        return 0U;
    }
    uint32_t src_base = BlSlot_OnChip(core);
    uint32_t dst_ext = BlSlot_Backup(core);
    uint32_t erase_len = BlSlot_AlignUp(image_size, OTA_EXT_SECTOR_SIZE);
    uint32_t off;

    if (!ExtFlash_OtaReady() || image_size == 0U || image_size > BlSlot_Limit(core)) {
        return 0U;
    }
    if (ExtFlash_Erase(dst_ext, erase_len) != 0) {
        return 0U;
    }
    for (off = 0U; off < image_size; off += OTA_BLK_MAX_BYTES) {
        uint32_t chunk = image_size - off;
        if (chunk > OTA_BLK_MAX_BYTES) {
            chunk = OTA_BLK_MAX_BYTES;
        }
        if (!BlSlot_WriteVerified(dst_ext + off, OTA_FLASH_PTR(src_base + off), chunk)) {
            return 0U;
        }
        BlLed_Set((off >> 12) & 1U, ((off >> 12) & 1U) ^ 1U, 0U);
    }
    return 1U;
}

uint8_t BlSlot_Install(uint8_t core, uint32_t src_ext, uint32_t image_size)
{
    if ((core != OTA_CORE_V3F && core != OTA_CORE_V5F) ||
        (src_ext != BlSlot_Backup(core) && src_ext != BlSlot_Staging(core))) {
        return 0U;
    }
    uint32_t dst_base = BlSlot_OnChip(core);
    uint32_t page_sz = OtaFlash_GetPageSize();
    uint32_t erase_len = BlSlot_AlignUp(image_size, page_sz);
    uint32_t off;

    if (!ExtFlash_OtaReady() || image_size == 0U || image_size > BlSlot_Limit(core)) {
        return 0U;
    }
    if (!OtaFlash_EraseRange(dst_base, erase_len)) {
        return 0U;
    }
    for (off = 0U; off < image_size; off += OTA_BLK_MAX_BYTES) {
        uint32_t chunk = image_size - off;
        uint32_t src_crc;
        if (chunk > OTA_BLK_MAX_BYTES) {
            chunk = OTA_BLK_MAX_BYTES;
        }
        if (ExtFlash_Read(src_ext + off, g_verify_buf, chunk) != 0) {
            return 0U;
        }
        src_crc = Ota_Crc32(g_verify_buf, chunk);
        if (!OtaFlash_WriteRange(dst_base + off, g_verify_buf, chunk)) {
            return 0U;
        }
        /* 即使页回读通过，仍以片上实际字节复核整块 CRC，末块不含补齐字节。 */
        if (Ota_Crc32(OTA_FLASH_PTR(dst_base + off), chunk) != src_crc) {
            return 0U;
        }
        BlLed_Set((off >> 12) & 1U, ((off >> 12) & 1U) ^ 1U, 0U);
    }
    return 1U;
}
