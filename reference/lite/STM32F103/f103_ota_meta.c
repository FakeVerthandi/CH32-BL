/* Stack-only BL API exported at fixed address 0x08000200 for STM32F103 APPs.
 * Zero dependency on BL .bss so APPs can safely confirm trial or reboot to BL.
 */
#include "f103_bl.h"
#include "bl_core.h"

#include <stddef.h>
#include <string.h>

static bool stack_meta_load(bl_meta_t *out)
{
    const uint32_t bases[2] = { OTA_META0_BASE, OTA_META1_BASE };
    bl_meta_t recs[2];
    bool ok[2] = { false, false };

    for (unsigned i = 0; i < 2; ++i) {
        memcpy(&recs[i], (const void *)(uintptr_t)bases[i], sizeof(bl_meta_t));
        /* bl_crc32() uses const ROM nibble table (0 B RAM), safe to call from APP. */
        if (recs[i].magic == OTA_META_MAGIC &&
            recs[i].meta_crc32 == bl_crc32(&recs[i], offsetof(bl_meta_t, meta_crc32))) {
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

static bool stack_meta_save(const bl_meta_t *meta)
{
    const uint32_t bases[2] = { OTA_META0_BASE, OTA_META1_BASE };
    bl_meta_t cur;
    uint32_t next_seq = stack_meta_load(&cur) ? (cur.seq + 1U) : 1U;

    bl_meta_t rec = *meta;
    rec.magic = OTA_META_MAGIC;
    rec.seq = next_seq;
    rec.meta_crc32 = bl_crc32(&rec, offsetof(bl_meta_t, meta_crc32));

    uint32_t base = bases[next_seq & 1U];
    if (f103_flash_erase_raw(base, OTA_META_PAGE_SIZE) != 0) {
        return false;
    }
    if (f103_flash_write_raw(base, &rec, sizeof(rec)) != 0) {
        return false;
    }
    return memcmp((const void *)(uintptr_t)base, &rec, sizeof(rec)) == 0;
}

void Ota_ConfirmBootIfTrial(void)
{
    f103_bl_port.crash_count_set(0U);
    bl_meta_t meta;
    if (!stack_meta_load(&meta)) {
        f103_bl_keep_set((uint16_t)(f103_bl_keep_get() & ~F103_KEEP_TRIAL_MARK));
        return;
    }
    if (meta.state == BL_STATE_TRIAL) {
        IWDG->KR = 0xAAAAU; /* Reload watchdog before erasing META */
        meta.state = BL_STATE_CONFIRMED;
        meta.tries_left = 0U;
        meta.last_error = BL_OK;
        meta.reserved[0] = 0U;
        meta.reserved[1] = 0U;
        (void)stack_meta_save(&meta);
        uint16_t kv = f103_bl_keep_get();
        f103_bl_keep_set((uint16_t)(kv & ~F103_KEEP_TRIAL_MARK));
        if ((kv & F103_KEEP_TRIAL_MARK) != 0U) {
            /* Clean reset stops IWDG so normal APP runs without watchdog overhead. */
            NVIC_SystemReset();
            for (;;) {
                __NOP();
            }
        }
    } else {
        f103_bl_keep_set((uint16_t)(f103_bl_keep_get() & ~F103_KEEP_TRIAL_MARK));
    }
}

void Ota_RebootToBootloader(void)
{
    f103_bl_boot_request_set();
    f103_bl_port.crash_count_set(0U);
    NVIC_SystemReset();
    for (;;) {
        __NOP();
    }
}

__attribute__((used, section(".bl_api")))
const f103_bl_api_t g_f103_bl_api = {
    .magic                 = F103_BL_API_MAGIC,
    .version               = 0x00010301UL,
    .confirm_boot_if_trial = Ota_ConfirmBootIfTrial,
    .reboot_to_bootloader  = Ota_RebootToBootloader
};
