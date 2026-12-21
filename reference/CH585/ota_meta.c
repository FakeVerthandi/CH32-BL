#include "ota_meta.h"
#include "CH58x_common.h"
#include <string.h>

#ifdef BL_FAST_CRC
/* Slice-by-4 IEEE CRC32 in zero-wait SRAM (4 KiB .bss, 0 B Flash table overhead, ~5-6x faster). */
static uint32_t s_crc_t[4][256];
static uint8_t s_crc_ready;

__HIGH_CODE
static void crc_s4_init(void)
{
    for (uint32_t i = 0U; i < 256U; ++i) {
        uint32_t c = i;
        for (uint32_t b = 0U; b < 8U; ++b) {
            c = (c & 1U) ? ((c >> 1) ^ 0xEDB88320UL) : (c >> 1);
        }
        s_crc_t[0][i] = c;
    }
    for (uint32_t i = 0U; i < 256U; ++i) {
        uint32_t c = s_crc_t[0][i];
        for (uint32_t t = 1U; t < 4U; ++t) {
            c = (c >> 8) ^ s_crc_t[0][c & 0xFFU];
            s_crc_t[t][i] = c;
        }
    }
    s_crc_ready = 1U;
}

__HIGH_CODE
uint32_t Ota_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    if (!s_crc_ready) {
        crc_s4_init();
    }
    while (len > 0U && (((uintptr_t)buf) & 3U) != 0U) {
        crc = (crc >> 8) ^ s_crc_t[0][(crc ^ *buf++) & 0xFFU];
        --len;
    }
    const uint32_t *p32 = (const uint32_t *)(const void *)buf;
    while (len >= 4U) {
        uint32_t d = crc ^ *p32++;
        crc = s_crc_t[3][d & 0xFFU] ^ s_crc_t[2][(d >> 8) & 0xFFU] ^
              s_crc_t[1][(d >> 16) & 0xFFU] ^ s_crc_t[0][(d >> 24) & 0xFFU];
        len -= 4U;
    }
    buf = (const uint8_t *)(const void *)p32;
    while (len-- > 0U) {
        crc = (crc >> 8) ^ s_crc_t[0][(crc ^ *buf++) & 0xFFU];
    }
    return crc;
}
#else
/* 16-entry nibble lookup table IEEE CRC32 (64 B table, ~4x faster than bit-by-bit). */
static const uint32_t k_crc32_nib[16] = {0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL,
                                         0x76DC4190UL, 0x6B6B51F4UL, 0x4DB26158UL, 0x5005713CUL,
                                         0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
                                         0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL};

uint32_t Ota_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    for (uint32_t i = 0; i < len; ++i) {
        crc ^= buf[i];
        crc = (crc >> 4) ^ k_crc32_nib[crc & 0x0FU];
        crc = (crc >> 4) ^ k_crc32_nib[crc & 0x0FU];
    }
    return crc;
}
#endif

uint32_t Ota_Crc32Final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFUL;
}

uint32_t Ota_Crc32(const void *buf, uint32_t len)
{
    return Ota_Crc32Final(Ota_Crc32Update(0xFFFFFFFFUL, (const uint8_t *)buf, len));
}

uint8_t Ota_ValidateSlot(uint32_t slot_off, OtaImageHeader_t *hdr_out)
{
    const uint8_t *base = OTA_FLASH_PTR(slot_off);
    OtaImageHeader_t hdr;
    memcpy(&hdr, base + OTA_IMG_META_OFF, sizeof(hdr));
    if (hdr.magic != OTA_IMG_MAGIC || hdr.fmt_ver != OTA_IMG_FMT_VER) {
        return 0U;
    }
    if (hdr.app_base != OTA_APP_BASE) {
        return 0U;
    }
    if (hdr.image_size < (OTA_IMG_META_OFF + sizeof(hdr)) || hdr.image_size > OTA_SLOT_SIZE) {
        return 0U;
    }
    /* First word must not be erased Flash (0xFFFFFFFF or 0xE339E339). */
    uint32_t first_word;
    memcpy(&first_word, base, sizeof(first_word));
    if (first_word == 0xFFFFFFFFUL || first_word == 0xE339E339UL) {
        return 0U;
    }
    uint32_t crc = 0xFFFFFFFFUL;
    uint32_t crc_field_off = OTA_IMG_META_OFF + 16U; /* offsetof(OtaImageHeader_t, image_crc32) */
    uint32_t zero = 0U;
    crc = Ota_Crc32Update(crc, base, crc_field_off);
    crc = Ota_Crc32Update(crc, (const uint8_t *)&zero, 4U);
    crc = Ota_Crc32Update(crc, base + crc_field_off + 4U, hdr.image_size - (crc_field_off + 4U));
    crc = Ota_Crc32Final(crc);
    if (crc != hdr.image_crc32) {
        return 0U;
    }
    if (hdr_out) {
        *hdr_out = hdr;
    }
    return 1U;
}

static uint8_t meta_page_valid(uint32_t page_off, OtaMeta_t *out)
{
    OtaMeta_t tmp;
    memcpy(&tmp, OTA_FLASH_PTR(page_off), sizeof(tmp));
    if (tmp.magic != OTA_META_MAGIC) {
        return 0U;
    }
    uint32_t expected = Ota_Crc32(&tmp, sizeof(tmp) - 4U);
    if (tmp.meta_crc32 != expected) {
        return 0U;
    }
    if (out) {
        *out = tmp;
    }
    return 1U;
}

uint8_t Ota_MetaLoad(OtaMeta_t *out)
{
    OtaMeta_t m0, m1;
    uint8_t v0 = meta_page_valid(OTA_META0_BASE, &m0);
    uint8_t v1 = meta_page_valid(OTA_META1_BASE, &m1);
    if (!v0 && !v1) {
        return 0U;
    }
    if (v0 && (!v1 || (int32_t)(m0.seq - m1.seq) >= 0)) {
        if (out) {
            *out = m0;
        }
    } else {
        if (out) {
            *out = m1;
        }
    }
    return 1U;
}

__HIGH_CODE
uint8_t Ota_MetaSave(const OtaMeta_t *meta)
{
    OtaMeta_t cur;
    uint32_t next_seq = 1U;
    if (Ota_MetaLoad(&cur)) {
        next_seq = cur.seq + 1U;
    }
    OtaMeta_t rec = *meta;
    rec.magic = OTA_META_MAGIC;
    rec.seq = next_seq;
    rec.meta_crc32 = Ota_Crc32(&rec, sizeof(rec) - 4U);

    uint32_t dst_off = (next_seq & 1U) ? OTA_META1_BASE : OTA_META0_BASE;
    uint32_t dst_addr = OTA_FLASH_PROG(dst_off);
    uint32_t page[OTA_FLASH_PAGE_BYTES / 4U];
    memset(page, 0xFF, sizeof(page));
    memcpy(page, &rec, sizeof(rec));

    /* CH585: temporarily mask the global interrupt enable state while the
     * FlashROM command runs, preserving the V307 safety hardening. */
    uint32_t irq_state = __risc_v_disable_irq();
    uint32_t st = FLASH_ROM_ERASE(dst_addr, OTA_META_PAGE_SIZE);
    if (st == 0U) {
        st = FLASH_ROM_WRITE(dst_addr, page, OTA_FLASH_PAGE_BYTES);
    }
    __risc_v_enable_irq(irq_state);
    if (st != 0U) {
        return 0U;
    }
    return memcmp(OTA_FLASH_PTR(dst_off), &rec, sizeof(rec)) == 0;
}

/* CH585 replacement for CH32 BKP_DR1..DR4: one reset-retained byte. */
static uint8_t ota_keep_read(void)
{
    return R8_GLOB_RESET_KEEP;
}

static void ota_keep_write(uint8_t v)
{
    R8_GLOB_RESET_KEEP = v;
}

void Ota_BkpEnable(void)
{
    /* The CH585 reset-keep register needs no clock/backup-domain enable. */
}

uint8_t Ota_BkpCheckBootReq(uint8_t clear)
{
    uint8_t v = ota_keep_read();
    uint8_t hit = (v & OTA_KEEP_BOOT_REQ) ? 1U : 0U;
    if (hit && clear) {
        ota_keep_write((uint8_t)(v & (uint8_t)~OTA_KEEP_BOOT_REQ));
    }
    return hit;
}

void Ota_BkpSetBootReq(void)
{
    ota_keep_write((uint8_t)(ota_keep_read() | OTA_KEEP_BOOT_REQ));
}

uint8_t Ota_BkpGetCrashCount(void)
{
    uint8_t v = ota_keep_read();
    if ((v & OTA_KEEP_CRASH_TAG) == 0U) {
        return 0U;
    }
    return (uint8_t)(v & OTA_KEEP_CRASH_MASK);
}

void Ota_BkpSetCrashCount(uint8_t count)
{
    uint8_t v = ota_keep_read();
    if (count > OTA_KEEP_CRASH_MASK) {
        count = OTA_KEEP_CRASH_MASK;
    }
    v = (uint8_t)(v & (uint8_t)~(OTA_KEEP_CRASH_TAG | OTA_KEEP_CRASH_MASK));
    v = (uint8_t)(v | OTA_KEEP_CRASH_TAG | (count & OTA_KEEP_CRASH_MASK));
    ota_keep_write(v);
}

uint8_t Ota_BkpIsTrialMark(void)
{
    return (ota_keep_read() & OTA_KEEP_TRIAL_MARK) ? 1U : 0U;
}

void Ota_BkpSetTrialMark(uint8_t on)
{
    uint8_t v = ota_keep_read();
    if (on) {
        v = (uint8_t)(v | OTA_KEEP_TRIAL_MARK);
    } else {
        v = (uint8_t)(v & (uint8_t)~OTA_KEEP_TRIAL_MARK);
    }
    ota_keep_write(v);
}

void Ota_ConfirmBootIfTrial(void)
{
    Ota_BkpSetCrashCount(0U);
    OtaMeta_t meta;
    if (!Ota_MetaLoad(&meta)) {
        Ota_BkpSetTrialMark(0U);
        return;
    }
    if (meta.state == OTA_STATE_TRIAL) {
        IWDG_Feed();
        meta.state = OTA_STATE_CONFIRMED;
        meta.tries_left = 0U;
        meta.last_error = OTA_OK;
        (void)Ota_MetaSave(&meta);
        uint8_t was_trial = Ota_BkpIsTrialMark();
        Ota_BkpSetTrialMark(0U);
        if (was_trial) {
            /* Clean soft reset stops IWDG so normal runtime has zero WDG burden. */
            PFIC_SystemReset();
            for (;;) {
                __nop();
            }
        }
    } else if (Ota_BkpIsTrialMark()) {
        Ota_BkpSetTrialMark(0U);
    }
}

void Ota_RebootToBootloader(void)
{
    Ota_BkpSetBootReq();
    Ota_BkpSetCrashCount(0U);
    PFIC_SystemReset();
    for (;;) {
        __nop();
    }
}
