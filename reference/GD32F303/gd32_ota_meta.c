/* GD32F303 thin wrapper around CH32-BL/source/bl_core.c + RAM-independent BL API. */
#include "ota_meta.h"
#include "gd32_bl.h"
#include "gd32f30x_fwdgt.h"
#include "bl_core.h"
#include <stddef.h>
#include <string.h>

#define GD32_KEEP_TRIAL_MARK 0x0002U

uint32_t Ota_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    return bl_crc32_update(crc, buf, len);
}

uint32_t Ota_Crc32Final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFUL;
}

uint32_t Ota_Crc32(const void *buf, uint32_t len)
{
    return bl_crc32(buf, len);
}

uint8_t Ota_ValidateSlot(uint32_t slot_off, OtaImageHeader_t *hdr_out)
{
    return bl_image_valid(&gd32_bl_layout, &gd32_bl_port, slot_off, hdr_out) ? 1U : 0U;
}

uint8_t Ota_MetaLoad(OtaMeta_t *out)
{
    return bl_meta_load(&gd32_bl_layout, &gd32_bl_port, out) ? 1U : 0U;
}

uint8_t Ota_MetaSave(const OtaMeta_t *meta)
{
    return bl_meta_save(&gd32_bl_layout, &gd32_bl_port, meta) ? 1U : 0U;
}

void Ota_BkpEnable(void)
{
    gd32_bl_keep_init();
}

uint8_t Ota_BkpCheckBootReq(uint8_t clear)
{
    uint8_t hit = gd32_bl_boot_request_take() ? 1U : 0U;
    if (hit && !clear) {
        gd32_bl_boot_request_set();
    }
    return hit;
}

void Ota_BkpSetBootReq(void)
{
    gd32_bl_boot_request_set();
}

uint8_t Ota_BkpGetCrashCount(void)
{
    return gd32_bl_port.crash_count_get();
}

void Ota_BkpSetCrashCount(uint8_t count)
{
    gd32_bl_port.crash_count_set(count);
}

uint8_t Ota_BkpIsTrialMark(void)
{
    return (gd32_bl_keep_get() & GD32_KEEP_TRIAL_MARK) ? 1U : 0U;
}

void Ota_BkpSetTrialMark(uint8_t on)
{
    uint16_t v = gd32_bl_keep_get();
    if (on) {
        v |= GD32_KEEP_TRIAL_MARK;
    } else {
        v &= (uint16_t)~GD32_KEEP_TRIAL_MARK;
    }
    gd32_bl_keep_set(v);
}

/* Stack-only IEEE CRC32 so APPs can safely invoke BL API without touching BL .bss. */
static uint32_t stack_crc32(const void *buf, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t crc = 0xFFFFFFFFUL;
    while (len--) {
        crc ^= *p++;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFUL;
}

static bool stack_meta_load(OtaMeta_t *out)
{
    const uint32_t bases[2] = { OTA_META0_BASE, OTA_META1_BASE };
    OtaMeta_t recs[2];
    bool ok[2] = { false, false };

    for (unsigned i = 0; i < 2; ++i) {
        memcpy(&recs[i], (const void *)(uintptr_t)bases[i], sizeof(OtaMeta_t));
        if (recs[i].magic == OTA_META_MAGIC &&
            recs[i].meta_crc32 == stack_crc32(&recs[i], offsetof(OtaMeta_t, meta_crc32))) {
            ok[i] = true;
        }
    }
    if (!ok[0] && !ok[1]) {
        return false;
    }
    bool use0 = ok[0] && (!ok[1] || (int32_t)(recs[0].seq - recs[1].seq) >= 0);
    *out = use0 ? recs[0] : recs[1];
    return true;
}

static bool stack_meta_save(const OtaMeta_t *meta)
{
    const uint32_t bases[2] = { OTA_META0_BASE, OTA_META1_BASE };
    OtaMeta_t cur;
    uint32_t next_seq = stack_meta_load(&cur) ? (cur.seq + 1U) : 1U;

    OtaMeta_t rec = *meta;
    rec.magic = OTA_META_MAGIC;
    rec.seq = next_seq;
    rec.meta_crc32 = stack_crc32(&rec, offsetof(OtaMeta_t, meta_crc32));

    uint32_t base = bases[next_seq & 1U];
    if (gd32_flash_erase_raw(base, OTA_META_PAGE_SIZE) != 0) {
        return false;
    }
    if (gd32_flash_write_raw(base, &rec, sizeof(rec)) != 0) {
        return false;
    }
    return memcmp((const void *)(uintptr_t)base, &rec, sizeof(rec)) == 0;
}

void Ota_ConfirmBootIfTrial(void)
{
    Ota_BkpSetCrashCount(0U);
    OtaMeta_t meta;
    if (!stack_meta_load(&meta)) {
        Ota_BkpSetTrialMark(0U);
        return;
    }
    if (meta.state == OTA_STATE_TRIAL) {
        FWDGT_CTL = FWDGT_KEY_RELOAD;
        meta.state = OTA_STATE_CONFIRMED;
        meta.tries_left = 0U;
        meta.last_error = OTA_OK;
        (void)stack_meta_save(&meta);
        uint8_t was_trial = Ota_BkpIsTrialMark();
        Ota_BkpSetTrialMark(0U);
        if (was_trial) {
            /* Clean reset stops FWDGT so normal APP runs without watchdog overhead. */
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

/* Fixed-address API descriptor placed at 0x08000200 by gd32_bl.sct. */
__attribute__((used, section(".bl_api")))
const gd32_bl_api_t g_gd32_bl_api = {
    .magic                 = GD32_BL_API_MAGIC,
    .version               = 0x00010200UL,
    .confirm_boot_if_trial = Ota_ConfirmBootIfTrial,
    .reboot_to_bootloader  = Ota_RebootToBootloader
};
