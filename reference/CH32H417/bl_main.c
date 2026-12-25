/* CH32H417 双核 Bootloader 主入口与启动决策状态机。
 *
 * 仅 V3F 单核在 Flash (0x00000000) XIP 运行，V5F 由应用负责唤醒。
 * 旧核备份完成后才允许持久化 INSTALLING；必须先落盘试跑次数再跳转。
 */
#include "h417_bl.h"
#include "debug.h"
#include <string.h>

H417OtaMeta_t g_meta;
uint8_t       g_meta_valid;

/* ==================== 1. Persistent Meta Helpers ==================== */
/* 空白页允许首次出厂启动；双页均坏时进入 RECOVERY，仅接受双核完整恢复。 */
void BlMeta_Reload(void)
{
    g_meta_valid = Ota_MetaLoad(&g_meta);
    if (!g_meta_valid) {
        memset(&g_meta, 0, sizeof(g_meta));
        if (!Ota_MetaBlank()) {
            g_meta.state = OTA_STATE_RECOVERY;
            g_meta.last_error = OTA_ERR_FLASH;
            g_meta_valid = 1U;
        }
    }
}

static uint8_t save_state(uint32_t state)
{
    g_meta.state = state;
    if (!Ota_MetaSave(&g_meta)) {
        BlMeta_Reload();
        return 0U;
    }
    g_meta_valid = 1U;
    return 1U;
}

/* ==================== 2. Dual-Core Backup / Install Primitives ==================== */
static uint8_t source_matches(uint8_t core, uint8_t rollback, H417OtaImageHeader_t *hdr)
{
    uint8_t v3 = (core == OTA_CORE_V3F);
    uint32_t size = rollback ? (v3 ? g_meta.v3f_bak_size : g_meta.v5f_bak_size)
                             : (v3 ? g_meta.v3f_stg_size : g_meta.v5f_stg_size);
    uint32_t crc = rollback ? (v3 ? g_meta.v3f_bak_crc32 : g_meta.v5f_bak_crc32)
                            : (v3 ? g_meta.v3f_stg_crc32 : g_meta.v5f_stg_crc32);
    return size &&
           BlSlot_Validate(rollback ? BlSlot_Backup(core) : BlSlot_Staging(core), core, hdr) &&
           hdr->image_size == size && hdr->image_crc32 == crc;
}

static uint8_t preflight(uint8_t rollback)
{
    H417OtaImageHeader_t hdr;
    uint32_t mask = g_meta.pending_mask;
    return ExtFlash_OtaReady() && mask && !(mask & ~OTA_CORE_MASK_BOTH) &&
           (!(mask & OTA_CORE_MASK_V3F) || source_matches(OTA_CORE_V3F, rollback, &hdr)) &&
           (!(mask & OTA_CORE_MASK_V5F) || source_matches(OTA_CORE_V5F, rollback, &hdr));
}

static uint8_t backup_current(uint8_t core)
{
    H417OtaImageHeader_t cur, bak;
    uint32_t *size = (core == OTA_CORE_V3F) ? &g_meta.v3f_bak_size : &g_meta.v5f_bak_size;
    uint32_t *crc  = (core == OTA_CORE_V3F) ? &g_meta.v3f_bak_crc32 : &g_meta.v5f_bak_crc32;

    if (!Ota_ValidateOnChipSlot(core, &cur)) {
        /* 原核损坏时，仍可使用与已持久化记录一致的备份。 */
        if (source_matches(core, 1U, &bak)) {
            return 1U;
        }
        /* 没有可信旧版本时清空身份，禁止自动选择其他历史镜像。 */
        *size = *crc = 0U;
        return 1U;
    }
    *size = cur.image_size;
    *crc  = cur.image_crc32;
    if (source_matches(core, 1U, &bak)) {
        return 1U;
    }
    return BlSlot_BackupCurrent(core, cur.image_size) && source_matches(core, 1U, &bak);
}

static uint8_t copy_one(uint8_t core, uint8_t rollback)
{
    H417OtaImageHeader_t src, cur;
    if (!source_matches(core, rollback, &src)) {
        return 0U;
    }
    if (Ota_ValidateOnChipSlot(core, &cur) && cur.image_size == src.image_size &&
        cur.image_crc32 == src.image_crc32) {
        return 1U;
    }
    /* 仅重装不一致的核；断电残页必须重新擦除后再写。 */
    uint32_t base = rollback ? BlSlot_Backup(core) : BlSlot_Staging(core);
    return BlSlot_Install(core, base, src.image_size) &&
           Ota_ValidateOnChipSlot(core, &cur) &&
           cur.image_size == src.image_size && cur.image_crc32 == src.image_crc32;
}

static uint8_t capture_pair(void)
{
    H417OtaImageHeader_t a, b;
    if (!Ota_ValidateOnChipSlot(OTA_CORE_V3F, &a) ||
        !Ota_ValidateOnChipSlot(OTA_CORE_V5F, &b)) {
        return 0U;
    }
    g_meta.v3f_app_size  = a.image_size;
    g_meta.v3f_app_crc32 = a.image_crc32;
    g_meta.v5f_app_size  = b.image_size;
    g_meta.v5f_app_crc32 = b.image_crc32;
    return 1U;
}

static uint8_t copy_pair(uint8_t rollback)
{
    uint32_t mask = g_meta.pending_mask;
    return preflight(rollback) &&
           (!(mask & OTA_CORE_MASK_V3F) || copy_one(OTA_CORE_V3F, rollback)) &&
           (!(mask & OTA_CORE_MASK_V5F) || copy_one(OTA_CORE_V5F, rollback)) &&
           capture_pair();
}

static uint8_t confirmed(void)
{
    g_meta.pending_mask = 0U;
    g_meta.tries_left = 0U;
    if (!save_state(OTA_STATE_CONFIRMED)) {
        return 0U;
    }
    Ota_HandoffSetCrashCount(0U);
    Ota_HandoffSetTrialMark(0U);
    return 1U;
}

/* ==================== 3. Dual-Core Boot Decision FSM ==================== */
static void run_boot_fsm(void)
{
    uint8_t force   = Ota_HandoffCheckBootReq(1U);
    uint8_t confirm = Ota_HandoffCheckConfirmReq(1U);

    BlMeta_Reload();
    if (force || BlPort_RescueKeyHeld() || g_meta.state == OTA_STATE_RECOVERY) {
        return;
    }

    if (!g_meta_valid) {
        if (!capture_pair()) {
            return;
        }
        if (ExtFlash_OtaReady()) {
            if (!backup_current(OTA_CORE_V3F)) {
                g_meta.v3f_bak_size = g_meta.v3f_bak_crc32 = 0U;
            }
            if (!backup_current(OTA_CORE_V5F)) {
                g_meta.v5f_bak_size = g_meta.v5f_bak_crc32 = 0U;
            }
        }
        if (!save_state(OTA_STATE_CONFIRMED)) {
            return;
        }
    }

    if (g_meta.state == OTA_STATE_PENDING_INSTALL) {
        /* 即使只升级一个核，也要绑定同一代旧镜像，供双核手动回滚。 */
        if (!preflight(0U) || !backup_current(OTA_CORE_V3F) || !backup_current(OTA_CORE_V5F)) {
            /* 保留 PENDING，两个片上槽均未擦除。 */
            BlMeta_Reload();
            g_meta.last_error = OTA_ERR_EXT_FLASH;
            return;
        }
        if (!save_state(OTA_STATE_INSTALLING)) {
            return;
        }
    }

    if (g_meta.state == OTA_STATE_INSTALLING) {
        if (!ExtFlash_OtaReady()) {
            return;
        }
        if (copy_pair(0U)) {
            g_meta.tries_left = OTA_TRIAL_MAX_TRIES;
            g_meta.last_error = OTA_OK;
            if (!save_state(OTA_STATE_TRIAL)) {
                return;
            }
            Ota_HandoffSetCrashCount(0U);
        } else {
            g_meta.last_error = OTA_ERR_FLASH;
            if (!save_state(OTA_STATE_ROLLING_BACK)) {
                return;
            }
        }
    }

    if (g_meta.state == OTA_STATE_TRIAL) {
        uint8_t valid = capture_pair() && g_meta.pending_mask &&
            !(g_meta.pending_mask & ~OTA_CORE_MASK_BOTH) &&
            (!(g_meta.pending_mask & OTA_CORE_MASK_V3F) ||
             (g_meta.v3f_app_crc32 == g_meta.v3f_stg_crc32 && g_meta.v3f_app_size == g_meta.v3f_stg_size)) &&
            (!(g_meta.pending_mask & OTA_CORE_MASK_V5F) ||
             (g_meta.v5f_app_crc32 == g_meta.v5f_stg_crc32 && g_meta.v5f_app_size == g_meta.v5f_stg_size));
        if (valid && confirm) {
            g_meta.last_error = OTA_OK;
            if (!confirmed()) {
                return;
            }
        } else if (valid && g_meta.tries_left && g_meta.tries_left <= OTA_TRIAL_MAX_TRIES) {
            --g_meta.tries_left;
            if (!save_state(OTA_STATE_TRIAL)) {
                return;
            }
            BlPort_JumpToV3fApp(1U);
            return;
        } else {
            g_meta.last_error = valid ? OTA_ERR_BAD_STATE : OTA_ERR_CRC;
            if (!save_state(OTA_STATE_ROLLING_BACK)) {
                return;
            }
        }
    }

    if (g_meta.state == OTA_STATE_ROLLING_BACK) {
        if (!copy_pair(1U) || !confirmed()) {
            return;
        }
    }

    if (g_meta.state != OTA_STATE_CONFIRMED || g_meta.pending_mask || !capture_pair()) {
        return;
    }

    uint8_t crashes = Ota_HandoffGetCrashCount();
    if (crashes >= OTA_TRIAL_MAX_TRIES) {
        Ota_HandoffSetCrashCount(0U);
        return;
    }
    Ota_HandoffSetCrashCount(crashes + 1U);
    BlPort_JumpToV3fApp(0U);
}

int main(void)
{
    BlClock_Init();
    Delay_Init();
    BlLed_Init();
    BlLed_Set(0U, 1U, 0U);
    ExtFlash_Init();
    run_boot_fsm();
    BlOta_Run();
    return 0;
}
