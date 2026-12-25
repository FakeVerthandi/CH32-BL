/* CH32H417 双核 USBFS WinUSB OTA1 前台服务。
 *
 * 中断仅更新配置代次与收发标志；协议解析、CRC32、外存擦写及回读校验均在主循环执行。
 */
#include "h417_bl.h"

#include "ch32h417.h"
#include "debug.h"
#include "system_ch32h417.h"
#include <string.h>

#define BL_VERSION              0x00010001UL /* v1.1 */
#define BL_USB_TIMEOUT_SECONDS  5U

enum { RX_COMMAND, RX_WRITE, RX_ECHO };

/* ==================== 1. USB Buffers & Session State ==================== */
static __attribute__((aligned(4))) OtaUsbReq_t g_rx_cmd_buf;
static __attribute__((aligned(4))) uint8_t     g_blk_buf[OTA_BLK_MAX_BYTES];
static __attribute__((aligned(4))) struct {
    OtaUsbRsp_t rsp;
    uint8_t     data[OTA_BLK_MAX_BYTES];
} g_tx_pkt;

/* INFO 刷新槽缓存，普通命令响应复用最近一次结果。 */
static uint8_t  c_v3f_app_ok, c_v5f_app_ok;
static uint8_t  c_v3f_bak_ok, c_v5f_bak_ok;
static uint8_t  c_v3f_stg_ok, c_v5f_stg_ok;
static uint32_t c_v3f_crc, c_v3f_size, c_v3f_ver;
static uint32_t c_v5f_crc, c_v5f_size, c_v5f_ver;

/* 中断与前台共享的同步标志 */
static volatile uint32_t g_config_epoch;
static uint32_t          g_work_epoch, session_epoch;
static volatile uint8_t  g_usb_fault;
static volatile uint8_t  g_usb_cfg;
static volatile uint8_t  g_usb_rx_armed;
static volatile uint8_t  g_usb_cmd_ready;
static volatile uint8_t  g_usb_blk_ready;
static volatile uint8_t  g_usb_tx_busy;
static volatile uint8_t  g_usb_rx_mode;
static volatile uint32_t g_usb_rx_len;
static uint8_t           g_reboot_pending;

/* 上传会话状态（仅驻留 RAM，只有 COMMIT 成功才会修改持久 META） */
static uint8_t  g_ota_active;
static uint8_t  g_ota_core;
static uint32_t g_ota_ext_base;
static uint32_t g_ota_expect_size;
static uint32_t g_ota_expect_crc;
static uint32_t g_ota_written;

static uint32_t g_blk_offset;
static uint32_t g_blk_len;
static uint32_t g_blk_expect_crc;
static uint16_t g_blk_seq;

/* ==================== 2. Slot Cache & USB IRQ Synchronization ==================== */
static void refresh_slot_cache(void)
{
    H417OtaImageHeader_t h;

    c_v3f_app_ok = Ota_ValidateOnChipSlot(OTA_CORE_V3F, &h);
    c_v3f_crc    = c_v3f_app_ok ? h.image_crc32 : 0U;
    c_v3f_size   = c_v3f_app_ok ? h.image_size  : 0U;
    c_v3f_ver    = c_v3f_app_ok ? h.fw_version  : 0U;

    c_v5f_app_ok = Ota_ValidateOnChipSlot(OTA_CORE_V5F, &h);
    c_v5f_crc    = c_v5f_app_ok ? h.image_crc32 : 0U;
    c_v5f_size   = c_v5f_app_ok ? h.image_size  : 0U;
    c_v5f_ver    = c_v5f_app_ok ? h.fw_version  : 0U;

    c_v3f_bak_ok = ExtFlash_OtaReady() ? BlSlot_Validate(OTA_EXT_BACKUP_V3F, OTA_CORE_V3F, NULL) : 0U;
    c_v5f_bak_ok = ExtFlash_OtaReady() ? BlSlot_Validate(OTA_EXT_BACKUP_V5F, OTA_CORE_V5F, NULL) : 0U;
    c_v3f_stg_ok = ExtFlash_OtaReady() ? BlSlot_Validate(OTA_EXT_STAGING_V3F, OTA_CORE_V3F, NULL) : 0U;
    c_v5f_stg_ok = ExtFlash_OtaReady() ? BlSlot_Validate(OTA_EXT_STAGING_V5F, OTA_CORE_V5F, NULL) : 0U;
}

static uint32_t usb_enabled;

static inline void lock_usb(void)
{
    usb_enabled = NVIC_GetStatusIRQ(USBFS_IRQn);
    NVIC_DisableIRQ(USBFS_IRQn);
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

static inline void unlock_usb(void)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if (usb_enabled) {
        NVIC_EnableIRQ(USBFS_IRQn);
    }
}

static void arm_rx_cmd(void)
{
    if (g_usb_cfg && !g_usb_rx_armed && !g_usb_cmd_ready && !g_usb_blk_ready) {
        g_usb_rx_mode = RX_COMMAND;
        if (BlUsb_StartRead((uint8_t *)&g_rx_cmd_buf, sizeof(g_rx_cmd_buf))) {
            g_usb_rx_armed = 1U;
        }
    }
}

static void arm_rx_blk(uint8_t mode, uint32_t len)
{
    if (g_usb_cfg && !g_usb_rx_armed && !g_usb_cmd_ready && !g_usb_blk_ready) {
        g_usb_rx_mode = mode;
        if (BlUsb_StartRead(g_blk_buf, len)) {
            g_usb_rx_armed = 1U;
        }
    }
}

static void on_usb_cfg(uint8_t configured)
{
    ++g_config_epoch;
    g_usb_cfg = configured;
    g_usb_rx_armed = 0U;
    g_usb_cmd_ready = 0U;
    g_usb_blk_ready = 0U;
    g_usb_tx_busy = 0U;
    g_usb_rx_mode = RX_COMMAND;
    if (configured) {
        arm_rx_cmd();
    }
}

static void on_usb_rx(uint32_t rx_len)
{
    g_usb_rx_armed = 0U;
    g_usb_rx_len = rx_len;
    if (g_usb_rx_mode != RX_COMMAND) {
        g_usb_blk_ready = 1U;
    } else if (rx_len == sizeof(g_rx_cmd_buf)) {
        g_usb_cmd_ready = 1U;
    } else {
        arm_rx_cmd();
    }
}

static void on_usb_tx(void)
{
    g_usb_tx_busy = 0U;
}

static void fill_rsp(OtaUsbRsp_t *rsp, uint16_t cmd, uint16_t seq, uint32_t status)
{
    uint32_t flags = OTA_CAP_BLK_4K | OTA_CAP_READBACK | OTA_CAP_ECHO | OTA_CAP_DUAL_CORE | OTA_CAP_ATOMIC_PAIR;
    uint32_t page_size = OtaFlash_GetPageSize();

    if (ExtFlash_OtaReady())  { flags |= OTA_FLAG_EXT_FLASH_OK; }
    if (c_v3f_app_ok)         { flags |= OTA_FLAG_V3F_APP_OK; }
    if (c_v5f_app_ok)         { flags |= OTA_FLAG_V5F_APP_OK; }
    if (c_v3f_bak_ok)         { flags |= OTA_FLAG_V3F_BAK_OK; }
    if (c_v5f_bak_ok)         { flags |= OTA_FLAG_V5F_BAK_OK; }
    if (c_v3f_stg_ok)         { flags |= OTA_FLAG_V3F_STG_OK; }
    if (c_v5f_stg_ok)         { flags |= OTA_FLAG_V5F_STG_OK; }
    if (page_size == 8192U)   { flags |= OTA_FLAG_FLASH_960K; }

    memset(rsp, 0, sizeof(*rsp));
    rsp->magic         = OTA_USB_MAGIC;
    rsp->cmd           = cmd;
    rsp->seq           = seq;
    rsp->status        = status;
    rsp->state         = g_meta_valid ? g_meta.state : 0xFFFFFFFFUL;
    rsp->v3f_crc32     = c_v3f_crc;
    rsp->v3f_size      = c_v3f_size;
    rsp->v5f_crc32     = c_v5f_crc;
    rsp->v5f_size      = c_v5f_size;
    rsp->bl_version    = BL_VERSION;
    rsp->flags         = flags;
    rsp->last_error    = g_meta_valid ? g_meta.last_error : 0U;
    rsp->written       = g_ota_written;
    rsp->pending_mask  = g_meta_valid ? (uint8_t)(g_meta.pending_mask & 0xFFU) : 0U;
    rsp->tries_left    = g_meta_valid ? (uint8_t)(g_meta.tries_left & 0xFFU) : 0U;
    rsp->flash_page_kb = (uint8_t)(page_size >> 10);
    rsp->active_core   = g_ota_active ? g_ota_core : 0U;
    rsp->v3f_fw_ver    = c_v3f_ver;
    rsp->v5f_fw_ver    = c_v5f_ver;
}

static void send_reply(uint32_t total_len, uint8_t next_rx_mode, uint32_t next_blk_len)
{
    lock_usb();
    if (g_usb_cfg && g_work_epoch == g_config_epoch) {
        if (!g_reboot_pending) {
            if (next_rx_mode != RX_COMMAND) {
                arm_rx_blk(next_rx_mode, next_blk_len);
            } else {
                arm_rx_cmd();
            }
        }
        if ((!g_reboot_pending && !g_usb_rx_armed) ||
            !BlUsb_StartWrite((const uint8_t *)&g_tx_pkt, total_len)) {
            g_usb_fault = 1U; /* 挂接失败时重新枚举，不能把未完成的块解释成命令。 */
        } else {
            g_usb_tx_busy = 1U;
        }
    }
    unlock_usb();
}

/* ==================== 3. Staging Write & Command Handlers ==================== */
/* 只接受连续写。先验证 off 再做减法，防止 32 位回绕绕过槽边界。 */
static uint32_t check_write(uint32_t off, uint32_t len, uint32_t limit)
{
    if (!g_ota_active) {
        return OTA_ERR_BAD_STATE;
    }
    if (!ExtFlash_OtaReady()) {
        return OTA_ERR_EXT_FLASH;
    }
    if (off & (OTA_FLASH_PAGE_BYTES - 1U)) {
        return OTA_ERR_BAD_ALIGN;
    }
    if (!len || len > limit || off != g_ota_written || off > g_ota_expect_size ||
        len > g_ota_expect_size - off) {
        return OTA_ERR_BAD_RANGE;
    }
    if (len != g_ota_expect_size - off && (len & (OTA_FLASH_PAGE_BYTES - 1U))) {
        return OTA_ERR_BAD_RANGE;
    }
    return OTA_OK;
}

/* 页写和块写共用唯一的进度提交点。块已在 RAM 校验 CRC，写后再逐字节回读核对。 */
static uint32_t stage_write(uint32_t off, const uint8_t *data, uint32_t len, uint32_t limit)
{
    uint32_t status = check_write(off, len, limit);
    if (status != OTA_OK) {
        return status;
    }
    if (!BlSlot_WriteVerified(g_ota_ext_base + off, data, len)) {
        return OTA_ERR_EXT_FLASH;
    }
    g_ota_written = off + len;
    uint8_t phase = (off / limit) & 1U;
    BlLed_Set(phase, phase ^ 1U, 0U);
    return OTA_OK;
}

static void handle_blk_payload(void)
{
    uint8_t mode;
    uint32_t got;
    uint32_t status = OTA_OK;
    uint16_t cmd;

    lock_usb();
    if (session_epoch != g_config_epoch || !g_usb_blk_ready || g_usb_tx_busy) {
        unlock_usb();
        return;
    }
    g_work_epoch = g_config_epoch;
    mode = g_usb_rx_mode;
    got = g_usb_rx_len;
    g_usb_blk_ready = 0U;
    g_usb_rx_mode = RX_COMMAND;
    unlock_usb();

    cmd = (mode == RX_WRITE) ? (uint16_t)OTA_CMD_BLK_BEGIN : (uint16_t)OTA_CMD_ECHO;
    if (got != g_blk_len) {
        status = OTA_ERR_BAD_RANGE;
    } else {
        uint32_t ram_crc = Ota_Crc32(g_blk_buf, g_blk_len);
        if (ram_crc != g_blk_expect_crc) {
            status = OTA_ERR_CRC;
        } else if (mode == RX_WRITE) {
            status = stage_write(g_blk_offset, g_blk_buf, g_blk_len, OTA_BLK_MAX_BYTES);
        }
    }

    fill_rsp(&g_tx_pkt.rsp, cmd, g_blk_seq, status);
    g_tx_pkt.rsp.echo_crc32 = g_blk_expect_crc;
    send_reply(sizeof(OtaUsbRsp_t), 0U, 0U);
}

static uint8_t persist_request(H417OtaMeta_t *next)
{
    if (!Ota_MetaSave(next)) {
        g_ota_active = 0U;
        BlMeta_Reload();
        return 0U;
    }
    g_meta = *next;
    g_meta_valid = 1U;
    return 1U;
}

static uint32_t cmd_begin(const OtaUsbReq_t *req)
{
    uint8_t core = (uint8_t)((req->arg0 >> 24) & 0xFFU);
    uint32_t sz = req->arg0 & 0x00FFFFFFUL;
    uint32_t limit;
    uint32_t ext_base;
    uint32_t erase_len;

    if (core == 0U) {
        core = OTA_CORE_V3F; /* 兼容早期工具默认 V3F */
    }
    if (core != OTA_CORE_V3F && core != OTA_CORE_V5F) {
        return OTA_ERR_BAD_CORE;
    }
    if (!ExtFlash_OtaReady()) {
        return OTA_ERR_EXT_FLASH;
    }
    limit = BlSlot_Limit(core);
    if (sz < (OTA_IMG_META_OFF + sizeof(H417OtaImageHeader_t)) || sz > limit) {
        return OTA_ERR_BAD_RANGE;
    }
    if (g_meta_valid && g_meta.state != OTA_STATE_CONFIRMED &&
        g_meta.state != OTA_STATE_RECOVERY) {
        return OTA_ERR_BAD_STATE;
    }

    g_ota_active = 0U;
    g_ota_written = 0U;
    ext_base = BlSlot_Staging(core);
    erase_len = BlSlot_AlignUp(sz, OTA_EXT_SECTOR_SIZE);
    BlLed_Set(0U, 1U, 0U);
    if (core == OTA_CORE_V3F) {
        c_v3f_stg_ok = 0U;
    } else {
        c_v5f_stg_ok = 0U;
    }
    if (ExtFlash_Erase(ext_base, erase_len) != 0) {
        return OTA_ERR_EXT_FLASH;
    }
    g_ota_active = 1U;
    g_ota_core = core;
    g_ota_ext_base = ext_base;
    g_ota_expect_size = sz;
    g_ota_expect_crc = req->arg1;
    return OTA_OK;
}

static uint32_t cmd_read(const OtaUsbReq_t *req, uint32_t *reply_len)
{
    uint32_t slot = (req->arg0 >> 24) & 0xFFU;
    uint32_t off = req->arg0 & 0x00FFFFFFUL;
    uint32_t len = req->arg1;
    uint32_t limit = 0U;
    uint32_t base = 0U;
    uint8_t is_ext = 0U;

    switch (slot) {
    case OTA_READ_SLOT_ONCHIP_V3F:  base = OTA_V3F_BASE;        limit = OTA_V3F_SLOT_SIZE; is_ext = 0U; break;
    case OTA_READ_SLOT_ONCHIP_V5F:  base = OTA_V5F_BASE;        limit = OTA_V5F_SLOT_SIZE; is_ext = 0U; break;
    case OTA_READ_SLOT_EXT_STG_V3F: base = OTA_EXT_STAGING_V3F; limit = OTA_V3F_SLOT_SIZE; is_ext = 1U; break;
    case OTA_READ_SLOT_EXT_STG_V5F: base = OTA_EXT_STAGING_V5F; limit = OTA_V5F_SLOT_SIZE; is_ext = 1U; break;
    case OTA_READ_SLOT_EXT_BAK_V3F: base = OTA_EXT_BACKUP_V3F;  limit = OTA_V3F_SLOT_SIZE; is_ext = 1U; break;
    case OTA_READ_SLOT_EXT_BAK_V5F: base = OTA_EXT_BACKUP_V5F;  limit = OTA_V5F_SLOT_SIZE; is_ext = 1U; break;
    default: return OTA_ERR_BAD_RANGE;
    }

    if (len == 0U || len > OTA_BLK_MAX_BYTES || off > limit || len > (limit - off)) {
        return OTA_ERR_BAD_RANGE;
    }
    if (is_ext) {
        if (!ExtFlash_OtaReady() || ExtFlash_Read(base + off, g_tx_pkt.data, len) != 0) {
            return OTA_ERR_EXT_FLASH;
        }
    } else {
        memcpy(g_tx_pkt.data, OTA_FLASH_PTR(base + off), len);
    }
    *reply_len = sizeof(OtaUsbRsp_t) + len;
    return OTA_OK;
}

static uint32_t cmd_commit(const OtaUsbReq_t *req)
{
    H417OtaImageHeader_t sh;
    H417OtaMeta_t next;
    uint8_t core = (uint8_t)(req->arg0 & 0xFFU);
    uint8_t pair = (req->cmd == OTA_CMD_COMMIT_PAIR);

    if (!g_ota_active || g_ota_written < g_ota_expect_size) {
        return OTA_ERR_BAD_STATE;
    }
    if ((pair && g_ota_core != OTA_CORE_V5F) ||
        (!pair && req->arg0 != 0U && (req->arg0 > 2U || core != g_ota_core))) {
        return OTA_ERR_BAD_CORE;
    }
    if (!BlSlot_Validate(g_ota_ext_base, g_ota_core, &sh)) {
        return OTA_ERR_HEADER;
    }
    if (sh.image_size != g_ota_expect_size ||
        sh.image_crc32 != g_ota_expect_crc) {
        return OTA_ERR_CRC;
    }

    if (g_meta_valid) {
        next = g_meta;
    } else {
        memset(&next, 0, sizeof(next));
    }
    if (g_meta_valid && next.state != OTA_STATE_CONFIRMED &&
        !(pair && next.state == OTA_STATE_RECOVERY)) {
        return OTA_ERR_BAD_STATE;
    }

    next.pending_mask = 0U;
    if (pair) {
        H417OtaImageHeader_t first;
        if (!BlSlot_Validate(OTA_EXT_STAGING_V3F, OTA_CORE_V3F, &first) ||
            first.image_size != req->arg0 || first.image_crc32 != req->arg1) {
            return OTA_ERR_CRC;
        }
        next.pending_mask = OTA_CORE_MASK_V3F;
        next.v3f_stg_size = first.image_size;
        next.v3f_stg_crc32 = first.image_crc32;
        c_v3f_stg_ok = 1U;
    } else if (!Ota_ValidateOnChipSlot(g_ota_core == OTA_CORE_V3F ?
                                       OTA_CORE_V5F : OTA_CORE_V3F, NULL)) {
        return OTA_ERR_BAD_STATE;
    }

    uint8_t rescue = g_meta_valid && next.state == OTA_STATE_RECOVERY;
    /* 恢复时片上可能是两个不同版本，禁止覆盖可信备份。 */
    next.state = rescue ? OTA_STATE_INSTALLING : OTA_STATE_PENDING_INSTALL;
    next.tries_left = OTA_TRIAL_MAX_TRIES;
    next.last_error = OTA_OK;
    if (g_ota_core == OTA_CORE_V3F) {
        next.pending_mask |= OTA_CORE_MASK_V3F;
        next.v3f_stg_size = sh.image_size;
        next.v3f_stg_crc32 = sh.image_crc32;
        c_v3f_stg_ok = 1U;
    } else {
        next.pending_mask |= OTA_CORE_MASK_V5F;
        next.v5f_stg_size = sh.image_size;
        next.v5f_stg_crc32 = sh.image_crc32;
        c_v5f_stg_ok = 1U;
    }
    if (!persist_request(&next)) {
        return OTA_ERR_FLASH;
    }
    g_ota_active = 0U;
    BlLed_Set(1U, 0U, 0U);
    return OTA_OK;
}

static uint32_t cmd_rollback(const OtaUsbReq_t *req)
{
    uint8_t mask = (uint8_t)(req->arg0 & OTA_CORE_MASK_BOTH);
    H417OtaImageHeader_t b3, b5;
    H417OtaMeta_t next;

    if (req->arg0 > OTA_CORE_MASK_BOTH || g_ota_active ||
        (g_meta_valid && g_meta.state != OTA_STATE_CONFIRMED &&
         g_meta.state != OTA_STATE_RECOVERY && mask != g_meta.pending_mask)) {
        return OTA_ERR_BAD_STATE;
    }
    /* 指定单核时跳过无关备份；mask=0 时探测两个备份。 */
    uint8_t ok3 = (!mask || (mask & OTA_CORE_MASK_V3F)) &&
                  BlSlot_Validate(OTA_EXT_BACKUP_V3F, OTA_CORE_V3F, &b3);
    uint8_t ok5 = (!mask || (mask & OTA_CORE_MASK_V5F)) &&
                  BlSlot_Validate(OTA_EXT_BACKUP_V5F, OTA_CORE_V5F, &b5);
    if (mask == 0U) {
        mask = (uint8_t)((ok3 ? OTA_CORE_MASK_V3F : 0U) | (ok5 ? OTA_CORE_MASK_V5F : 0U));
    }
    if (mask == 0U ||
        ((mask & OTA_CORE_MASK_V3F) && !ok3) ||
        ((mask & OTA_CORE_MASK_V5F) && !ok5)) {
        return OTA_ERR_NO_BACKUP;
    }
    if (g_meta_valid) {
        next = g_meta;
    } else {
        memset(&next, 0, sizeof(next));
    }
    if (g_meta_valid &&
        (((mask & OTA_CORE_MASK_V3F) && (b3.image_size != next.v3f_bak_size ||
          b3.image_crc32 != next.v3f_bak_crc32)) ||
         ((mask & OTA_CORE_MASK_V5F) && (b5.image_size != next.v5f_bak_size ||
          b5.image_crc32 != next.v5f_bak_crc32)))) {
        return OTA_ERR_NO_BACKUP;
    }
    next.state = OTA_STATE_ROLLING_BACK;
    next.pending_mask = mask;
    if (mask & OTA_CORE_MASK_V3F) {
        next.v3f_bak_size = b3.image_size;
        next.v3f_bak_crc32 = b3.image_crc32;
    }
    if (mask & OTA_CORE_MASK_V5F) {
        next.v5f_bak_size = b5.image_size;
        next.v5f_bak_crc32 = b5.image_crc32;
    }
    next.last_error = OTA_OK;
    if (!persist_request(&next)) {
        return OTA_ERR_FLASH;
    }
    g_reboot_pending = 1U;
    return OTA_OK;
}

static void handle_ota_request(void)
{
    OtaUsbReq_t req;
    uint32_t status = OTA_OK;
    uint32_t reply_len = sizeof(OtaUsbRsp_t);
    uint8_t  next_rx_mode = RX_COMMAND;
    uint32_t next_blk_len = 0U;

    lock_usb();
    if (session_epoch != g_config_epoch || !g_usb_cmd_ready || g_usb_tx_busy) {
        unlock_usb();
        return;
    }
    g_work_epoch = g_config_epoch;
    memcpy(&req, &g_rx_cmd_buf, sizeof(req));
    g_usb_cmd_ready = 0U;
    unlock_usb();

    if (req.magic != OTA_USB_MAGIC) {
        status = OTA_ERR_BAD_MAGIC;
    } else {
        switch (req.cmd) {
        case OTA_CMD_INFO:
            refresh_slot_cache();
            break;

        case OTA_CMD_BEGIN:
            status = cmd_begin(&req);
            break;

        case OTA_CMD_WRITE:
            status = stage_write(req.arg0, req.data, req.arg1, OTA_FLASH_PAGE_BYTES);
            break;

        case OTA_CMD_BLK_BEGIN: {
            uint32_t off = req.arg0;
            uint32_t len = req.arg1;
            status = check_write(off, len, OTA_BLK_MAX_BYTES);
            if (status != OTA_OK) {
                break;
            }
            memcpy(&g_blk_expect_crc, req.data, sizeof(g_blk_expect_crc));
            g_blk_offset = off;
            g_blk_len = len;
            g_blk_seq = req.seq;
            next_rx_mode = RX_WRITE;
            next_blk_len = len;
            break;
        }

        case OTA_CMD_ECHO: {
            uint32_t len = req.arg0;
            if (len == 0U || len > OTA_BLK_MAX_BYTES) {
                status = OTA_ERR_BAD_RANGE;
                break;
            }
            g_blk_offset = 0U;
            g_blk_len = len;
            g_blk_expect_crc = req.arg1;
            g_blk_seq = req.seq;
            next_rx_mode = RX_ECHO;
            next_blk_len = len;
            break;
        }

        case OTA_CMD_READ:
            status = cmd_read(&req, &reply_len);
            break;

        case OTA_CMD_COMMIT_PAIR:
        case OTA_CMD_COMMIT:
            status = cmd_commit(&req);
            break;

        case OTA_CMD_REBOOT:
            g_reboot_pending = 1U;
            break;

        case OTA_CMD_ROLLBACK:
            status = cmd_rollback(&req);
            break;

        case OTA_CMD_ABORT:
            /* 仅显式取消（arg0=1）可修改持久状态，普通 ABORT 只中止 RAM 会话。 */
            if (req.arg0 == 1U && g_meta_valid && g_meta.state != OTA_STATE_CONFIRMED) {
                H417OtaMeta_t next = g_meta;
                next.state = (next.state == OTA_STATE_PENDING_INSTALL)
                                 ? OTA_STATE_CONFIRMED
                                 : OTA_STATE_RECOVERY;
                next.pending_mask = 0U;
                next.tries_left = 0U;
                if (!persist_request(&next)) {
                    status = OTA_ERR_FLASH;
                    break;
                }
            }
            g_ota_active = 0U;
            g_ota_written = 0U;
            break;

        default:
            status = OTA_ERR_BAD_CMD;
            break;
        }
    }

    fill_rsp(&g_tx_pkt.rsp, req.cmd, req.seq, status);
    send_reply(reply_len, next_rx_mode, next_blk_len);
}

/* ==================== 4. Main USB Rescue Loop ==================== */
void BlOta_Run(void)
{
    uint32_t blink = 0U;
    uint32_t started = 0U;
    uint8_t timing = 0U;

    refresh_slot_cache();
    BlUsb_Init(on_usb_cfg, on_usb_rx, on_usb_tx);

    for (;;) {
        if (session_epoch != g_config_epoch) {
            lock_usb();
            session_epoch = g_config_epoch;
            g_ota_active = 0U;
            g_ota_written = 0U;
            unlock_usb();
        }

        /* 仅半包及在途 IN 计时，空闲枚举不超时。 */
        uint8_t waiting = g_usb_tx_busy || (g_usb_rx_armed &&
                          (g_usb_rx_mode != RX_COMMAND || H417_UsbPartialOut()));
        if (waiting && !timing) {
            started = __get_UCYCLE();
            timing = 1U;
        } else if (waiting && (uint32_t)(__get_UCYCLE() - started) >=
                              BL_USB_TIMEOUT_SECONDS * SystemCoreClock) {
            g_usb_fault = 1U;
        }
        if (!waiting || g_usb_fault) {
            timing = 0U;
        }
        if (g_usb_fault) {
            BlUsb_DeInit();
            Delay_Ms(100U);
            g_usb_fault = 0U;
            BlUsb_Init(on_usb_cfg, on_usb_rx, on_usb_tx);
            continue;
        }

        if (!g_reboot_pending && g_usb_blk_ready && !g_usb_tx_busy) {
            handle_blk_payload();
        } else if (!g_reboot_pending && g_usb_cmd_ready && !g_usb_tx_busy) {
            handle_ota_request();
        }

        if (!g_reboot_pending && g_usb_cfg && !g_usb_rx_armed &&
            !g_usb_cmd_ready && !g_usb_blk_ready && g_usb_rx_mode == RX_COMMAND) {
            lock_usb();
            arm_rx_cmd();
            unlock_usb();
        }

        if (g_reboot_pending && !g_usb_tx_busy) {
            Delay_Ms(20U);
            BlUsb_DeInit();
            Delay_Ms(30U);
            NVIC_SystemReset();
            for (;;) {
                __NOP();
            }
        }

        if (!g_ota_active && (++blink & 0x3FFFFUL) == 0U) {
            uint8_t phase = (uint8_t)((blink >> 18) & 1U);
            if (!c_v3f_app_ok || !c_v5f_app_ok) {
                /* 任一片上槽无效时红黄交替。 */
                BlLed_Set(0U, phase, phase ^ 1U);
            } else {
                /* 待机黄灯闪烁，配置成功后绿灯常亮。 */
                BlLed_Set(g_usb_cfg ? 1U : 0U, phase, 0U);
            }
        }
    }
}
