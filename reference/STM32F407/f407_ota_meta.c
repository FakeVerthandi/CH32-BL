/* F407 wrapper around CH32-BL/source: do not fork the BL state machine. */
#include "ota_meta.h"
#include "f407_bl.h"
#include "bl_core.h"

#define F407_KEEP_BOOT_REQ   0x00000001UL
#define F407_KEEP_TRIAL_MARK 0x00000002UL

uint32_t Ota_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len)
{ return bl_crc32_update(crc, buf, len); }
uint32_t Ota_Crc32Final(uint32_t crc) { return crc ^ 0xFFFFFFFFUL; }
uint32_t Ota_Crc32(const void *buf, uint32_t len) { return bl_crc32(buf, len); }

uint8_t Ota_ValidateSlot(uint32_t slot_off, OtaImageHeader_t *hdr_out)
{ return bl_image_valid(&f407_bl_layout, &f407_bl_port, slot_off, hdr_out) ? 1U : 0U; }
uint8_t Ota_MetaLoad(OtaMeta_t *out)
{ return bl_meta_load(&f407_bl_layout, &f407_bl_port, out) ? 1U : 0U; }
uint8_t Ota_MetaSave(const OtaMeta_t *meta)
{ return bl_meta_save(&f407_bl_layout, &f407_bl_port, meta) ? 1U : 0U; }

void Ota_BkpEnable(void) { f407_bl_keep_init(); }
uint8_t Ota_BkpCheckBootReq(uint8_t clear)
{
    uint8_t hit = f407_bl_boot_request_take() ? 1U : 0U;
    if (hit && !clear) f407_bl_boot_request_set();
    return hit;
}
void Ota_BkpSetBootReq(void) { f407_bl_boot_request_set(); }
uint8_t Ota_BkpGetCrashCount(void) { return f407_bl_port.crash_count_get(); }
void Ota_BkpSetCrashCount(uint8_t count) { f407_bl_port.crash_count_set(count); }
uint8_t Ota_BkpIsTrialMark(void) { return (f407_bl_keep_get() & F407_KEEP_TRIAL_MARK) ? 1U : 0U; }
void Ota_BkpSetTrialMark(uint8_t on)
{
    uint32_t v = f407_bl_keep_get();
    if (on) v |= F407_KEEP_TRIAL_MARK; else v &= ~F407_KEEP_TRIAL_MARK;
    f407_bl_keep_set(v);
}

void Ota_ConfirmBootIfTrial(void)
{
    Ota_BkpSetCrashCount(0U);
    OtaMeta_t meta;
    if (!Ota_MetaLoad(&meta)) { Ota_BkpSetTrialMark(0U); return; }
    if (meta.state == OTA_STATE_TRIAL) {
        IWDG->KR = 0xAAAAUL;
        meta.state = OTA_STATE_CONFIRMED;
        meta.tries_left = 0U;
        meta.last_error = OTA_OK;
        (void)Ota_MetaSave(&meta);
        uint8_t was_trial = Ota_BkpIsTrialMark();
        Ota_BkpSetTrialMark(0U);
        if (was_trial) { NVIC_SystemReset(); for (;;) { __NOP(); } }
    } else if (Ota_BkpIsTrialMark()) {
        Ota_BkpSetTrialMark(0U);
    }
}

void Ota_RebootToBootloader(void)
{
    Ota_BkpSetBootReq();
    Ota_BkpSetCrashCount(0U);
    NVIC_SystemReset();
    for (;;) { __NOP(); }
}
