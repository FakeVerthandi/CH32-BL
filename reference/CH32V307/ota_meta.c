#include "ota_meta.h"
#include "ch32v30x.h"
#include <string.h>

#ifdef BL_FAST_CRC
/* Slice-by-4 IEEE CRC32 in zero-wait SRAM (4 KiB .bss, 0 B Flash table overhead, ~5-6x faster). */
static uint32_t s_crc_t[4][256];
static uint8_t s_crc_ready;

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

    /* Disable global interrupts during Flash erase/write so Flash-resident ISRs
     * (e.g. TIM2 1ms / UART / DMA / USB) never fetch Flash while ROM is busy. */
    uint32_t irq_state;
    __asm__ volatile("csrr %0, 0x800" : "=r"(irq_state));
    __asm__ volatile("csrc 0x800, %0" : : "r"(0x08U));

    FLASH_Status st = FLASH_ROM_ERASE(dst_addr, OTA_META_PAGE_SIZE);
    if (st == FLASH_COMPLETE) {
        st = FLASH_ROM_WRITE(dst_addr, page, OTA_FLASH_PAGE_BYTES);
    }

    if ((irq_state & 0x08U) != 0U) {
        __asm__ volatile("csrs 0x800, %0" : : "r"(0x08U));
    }
    if (st != FLASH_COMPLETE) {
        return 0U;
    }
    return memcmp(OTA_FLASH_PTR(dst_off), &rec, sizeof(rec)) == 0;
}

void Ota_BkpEnable(void)
{
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR | RCC_APB1Periph_BKP, ENABLE);
    PWR_BackupAccessCmd(ENABLE);
}

uint8_t Ota_BkpCheckBootReq(uint8_t clear)
{
    Ota_BkpEnable();
    uint8_t hit = (BKP_ReadBackupRegister(BKP_DR1) == OTA_BKP_MAGIC_LO &&
                   BKP_ReadBackupRegister(BKP_DR2) == OTA_BKP_MAGIC_HI);
    if (hit && clear) {
        BKP_WriteBackupRegister(BKP_DR1, 0U);
        BKP_WriteBackupRegister(BKP_DR2, 0U);
    }
    return hit;
}

void Ota_BkpSetBootReq(void)
{
    Ota_BkpEnable();
    BKP_WriteBackupRegister(BKP_DR1, OTA_BKP_MAGIC_LO);
    BKP_WriteBackupRegister(BKP_DR2, OTA_BKP_MAGIC_HI);
}

uint8_t Ota_BkpGetCrashCount(void)
{
    Ota_BkpEnable();
    uint16_t v = BKP_ReadBackupRegister(BKP_DR3);
    if ((v & 0xF000U) != OTA_BKP_CRASH_TAG) {
        return 0U;
    }
    return (uint8_t)(v & 0xFFU);
}

void Ota_BkpSetCrashCount(uint8_t count)
{
    Ota_BkpEnable();
    BKP_WriteBackupRegister(BKP_DR3, (uint16_t)(OTA_BKP_CRASH_TAG | count));
}

uint8_t Ota_BkpIsTrialMark(void)
{
    Ota_BkpEnable();
    return BKP_ReadBackupRegister(BKP_DR4) == OTA_BKP_TRIAL_MARK;
}

void Ota_BkpSetTrialMark(uint8_t on)
{
    Ota_BkpEnable();
    BKP_WriteBackupRegister(BKP_DR4, on ? OTA_BKP_TRIAL_MARK : 0U);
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
        IWDG_ReloadCounter();
        meta.state = OTA_STATE_CONFIRMED;
        meta.tries_left = 0U;
        meta.last_error = OTA_OK;
        (void)Ota_MetaSave(&meta);
        uint8_t was_trial = Ota_BkpIsTrialMark();
        Ota_BkpSetTrialMark(0U);
        if (was_trial) {
            /* Clean soft reset stops IWDG so normal runtime has zero WDG burden. */
            NVIC_SystemReset();
            for (;;) {
                __NOP();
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
    NVIC_SystemReset();
    for (;;) {
        __NOP();
    }
}
