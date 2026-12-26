/* Reusable CherryUSB OTA1 v1.2 transport server backed by CH32-BL/source/bl_stage.c.
 * Zero MCU-specific dependencies: compiles unchanged on ARM Cortex-M and RISC-V.
 *
 * Compile-time Lite shrink knobs (all default to full v1.3 behavior):
 *   USB_OTA_ENABLE_PIPE      (1): enable dual-buffered 4 KiB PIPE_BEGIN (~8.2 KiB RAM)
 *   USB_OTA_SHARED_BUF       (0): when PIPE=0, share single RX/TX block buffer (saves 4 KiB RAM)
 *   USB_OTA_BLK_MAX          (4096): max synchronous block / readback payload size
 *   USB_OTA_ENABLE_WRITE_256 (1): enable legacy 256 B CMD_WRITE
 *   USB_OTA_ENABLE_ECHO      (1): enable CMD_ECHO loopback self-test
 */
#include "usb_ota_server.h"
#include "ota_protocol.h"
#include "usbd_core.h"

#include <string.h>

#ifndef USB_OTA_ENABLE_PIPE
#define USB_OTA_ENABLE_PIPE 1
#endif

#ifndef USB_OTA_SHARED_BUF
#define USB_OTA_SHARED_BUF 0
#endif

#ifndef USB_OTA_BLK_MAX
#define USB_OTA_BLK_MAX CH32BL_BLK_MAX_BYTES
#endif

#ifndef USB_OTA_ENABLE_WRITE_256
#define USB_OTA_ENABLE_WRITE_256 1
#endif

#ifndef USB_OTA_ENABLE_ECHO
#define USB_OTA_ENABLE_ECHO 1
#endif

static usb_ota_cfg_t g_cfg;
static ch32bl_req_t rx_buf __attribute__((aligned(8)));

static struct __attribute__((packed, aligned(8))) {
    ch32bl_rsp_t rsp;
    uint8_t data[USB_OTA_BLK_MAX];
} tx_pkt;

#if USB_OTA_ENABLE_PIPE
#define USB_OTA_PIPE_MAX_PKT (sizeof(ch32bl_pipe_hdr_t) + USB_OTA_BLK_MAX + 4U)
typedef struct __attribute__((packed, aligned(8))) {
    ch32bl_pipe_hdr_t hdr;
    uint8_t data[USB_OTA_BLK_MAX + 4U];
} usb_pipe_slot_t;
_Static_assert(sizeof(usb_pipe_slot_t) == USB_OTA_PIPE_MAX_PKT, "usb_pipe_slot_t size");
static usb_pipe_slot_t pipe_slot[2];
#define blk_buf (pipe_slot[0].data)
#elif USB_OTA_SHARED_BUF
/* Half-duplex protocol: synchronous BLK_BEGIN/ECHO RX never overlaps READ/CRC_MAP TX. */
#define blk_buf (tx_pkt.data)
#else
static uint8_t blk_buf[USB_OTA_BLK_MAX] __attribute__((aligned(8)));
#endif

static volatile uint8_t usb_configured, usb_hs, usb_rx_armed, usb_tx_busy;
static volatile uint8_t usb_rx_ready, usb_blk_ready;
static volatile uint32_t usb_rx_len;
static volatile uint8_t usb_reboot_pending;

/* RX modes: 0=512B command, 1=write block (v1.1), 2=echo block (v1.1), 3=pipelined (v1.2) */
static volatile uint8_t rx_mode;
static uint32_t blk_offset, blk_len, blk_expect_crc;
static uint16_t blk_seq;

#if USB_OTA_ENABLE_PIPE
/* Dual-buffered pipelined 4 KiB RX state (v1.2) */
static volatile uint8_t pipe_wr_idx, pipe_rd_idx;
static volatile uint8_t pipe_ready[2];
static volatile uint32_t pipe_rx_len[2];
static volatile uint32_t pipe_rem_rx, pipe_rem_proc;
#endif

static inline uint32_t lock_usb(void)
{
    return g_cfg.irq_lock ? g_cfg.irq_lock() : 0U;
}

static inline void unlock_usb(uint32_t key)
{
    if (g_cfg.irq_unlock) {
        g_cfg.irq_unlock(key);
    }
}

static inline void led_notify(uint8_t a, uint8_t b)
{
    if (g_cfg.led_set) {
        g_cfg.led_set(a, b);
    }
}

static void arm_rx_cmd(void)
{
    if (usb_configured && !usb_rx_armed && !usb_rx_ready && !usb_blk_ready
#if USB_OTA_ENABLE_PIPE
        && !pipe_ready[0] && !pipe_ready[1]
#endif
    ) {
        rx_mode = 0U;
        if (usbd_ep_start_read(0, CH32BL_USB_EP_OUT, (uint8_t *)&rx_buf, sizeof(rx_buf)) == 0) {
            usb_rx_armed = 1U;
        }
    }
}

static void arm_rx_blk(uint8_t mode, uint32_t len)
{
    if (usb_configured && !usb_rx_armed && !usb_rx_ready && !usb_blk_ready) {
        rx_mode = mode;
        if (usbd_ep_start_read(0, CH32BL_USB_EP_OUT, blk_buf, len) == 0) {
            usb_rx_armed = 1U;
        }
    }
}

#if USB_OTA_ENABLE_PIPE
static void arm_rx_pipe(void)
{
    if (usb_configured && rx_mode == 3U && !usb_rx_armed && pipe_rem_rx > 0U && !pipe_ready[pipe_wr_idx]) {
        if (usbd_ep_start_read(0, CH32BL_USB_EP_OUT, (uint8_t *)&pipe_slot[pipe_wr_idx],
                               sizeof(usb_pipe_slot_t)) == 0) {
            usb_rx_armed = 1U;
        }
    }
}
#endif

static void on_out_done(uint8_t bus, uint8_t ep, uint32_t n)
{
    (void)bus;
    (void)ep;
    usb_rx_armed = 0U;
#if USB_OTA_ENABLE_PIPE
    if (rx_mode == 3U) {
        uint8_t s = pipe_wr_idx;
        pipe_rx_len[s] = n;
        pipe_ready[s] = 1U;
        pipe_wr_idx = s ^ 1U;
        if (pipe_rem_rx > 0U) {
            pipe_rem_rx--;
        }
        arm_rx_pipe();
        return;
    }
#endif
    usb_rx_len = n;
    if (rx_mode != 0U) {
        usb_blk_ready = 1U;
    } else if (n == sizeof(rx_buf)) {
        usb_rx_ready = 1U;
    } else {
        arm_rx_cmd();
    }
}

static void on_in_done(uint8_t bus, uint8_t ep, uint32_t n)
{
    (void)bus;
    (void)ep;
    (void)n;
    usb_tx_busy = 0U;
}

static void on_usb_event(uint8_t bus, uint8_t ev)
{
    if (ev == USBD_EVENT_RESET || ev == USBD_EVENT_DISCONNECTED || ev == USBD_EVENT_DEINIT ||
        ev == USBD_EVENT_CONFIGURED) {
        usb_configured = usb_hs = usb_rx_armed = usb_rx_ready = usb_blk_ready = usb_tx_busy = 0U;
        rx_mode = 0U;
#if USB_OTA_ENABLE_PIPE
        pipe_wr_idx = pipe_rd_idx = 0U;
        pipe_ready[0] = pipe_ready[1] = 0U;
        pipe_rem_rx = pipe_rem_proc = 0U;
#endif
        if (ev == USBD_EVENT_CONFIGURED) {
            usb_configured = 1U;
            usb_hs = (usbd_get_port_speed(bus) == USB_SPEED_HIGH) ? 1U : 0U;
            arm_rx_cmd();
        }
    }
}

static struct usbd_interface bl_intf;
static struct usbd_endpoint bl_eps[] = {
    { .ep_addr = CH32BL_USB_EP_OUT, .ep_cb = on_out_done },
    { .ep_addr = CH32BL_USB_EP_IN,  .ep_cb = on_in_done  }
};

static void fill_status(ch32bl_rsp_t *rsp, uint16_t cmd, uint16_t seq, uint32_t status)
{
    bl_stage_info_t info;
    bl_stage_get_info(g_cfg.stage, &info);

    memset(rsp, 0, sizeof(*rsp));
    rsp->magic        = CH32BL_USB_MAGIC;
    rsp->cmd          = cmd;
    rsp->seq          = seq;
    rsp->status       = status;
    rsp->state        = info.state;
    rsp->app_crc32    = info.app_crc32;
    rsp->app_size     = info.app_size;
    rsp->backup_crc32 = info.backup_crc32;
    rsp->slot_size    = info.slot_size;
    rsp->bl_version   = g_cfg.bl_version;
    rsp->flags        = (usb_hs ? 1U : 0U) |
                        (info.app_valid ? 2U : 0U) |
                        (info.backup_valid ? 4U : 0U) |
                        (info.staging_valid ? 8U : 0U) |
                        ((USB_OTA_BLK_MAX >= CH32BL_BLK_MAX_BYTES) ? CH32BL_CAP_BLK_4K : 0U) |
                        CH32BL_CAP_READBACK |
#if USB_OTA_ENABLE_ECHO
                        CH32BL_CAP_ECHO |
#endif
#if USB_OTA_ENABLE_PIPE
                        CH32BL_CAP_PIPE_4K |
#endif
                        CH32BL_CAP_CRC_MAP |
                        (info.smart_capable ? CH32BL_CAP_SMART_WR : 0U) |
                        (info.is_ab_swap ? CH32BL_CAP_SWAP_AB : 0U);
    rsp->last_error   = info.last_error;
    rsp->written      = info.written;
    rsp->reserved[2]  = USB_OTA_BLK_MAX;
}

static void send_reply(uint32_t total_len, uint8_t next_rx_mode, uint32_t next_blk_len)
{
    uint32_t key = lock_usb();
    if (usb_configured) {
#if USB_OTA_ENABLE_PIPE
        if (next_rx_mode == 3U) {
            rx_mode = 3U;
            arm_rx_pipe();
        } else
#endif
        if (next_rx_mode != 0U) {
            arm_rx_blk(next_rx_mode, next_blk_len);
        } else {
            arm_rx_cmd();
        }
        if (usbd_ep_start_write(0, CH32BL_USB_EP_IN, (const uint8_t *)&tx_pkt, total_len) == 0) {
            usb_tx_busy = 1U;
        }
    }
    unlock_usb(key);
}

#if USB_OTA_ENABLE_PIPE
static void handle_pipe_block(void)
{
    uint32_t key = lock_usb();
    uint8_t s = pipe_rd_idx;
    if (!pipe_ready[s] || usb_tx_busy) {
        unlock_usb(key);
        return;
    }
    uint32_t got = pipe_rx_len[s];
    unlock_usb(key);

    ch32bl_pipe_hdr_t hdr;
    memcpy(&hdr, &pipe_slot[s].hdr, sizeof(hdr));
    uint32_t status = CH32BL_OK;
    bool skipped = false;

    if (!g_cfg.stage->active) {
        status = CH32BL_ERR_BAD_STATE;
    } else if (got < sizeof(ch32bl_pipe_hdr_t) || hdr.magic != CH32BL_USB_MAGIC) {
        status = CH32BL_ERR_BAD_MAGIC;
    } else if (hdr.cmd != CH32BL_CMD_PIPE_BEGIN) {
        status = CH32BL_ERR_BAD_CMD;
    } else if (got < (sizeof(ch32bl_pipe_hdr_t) + hdr.len)) {
        status = CH32BL_ERR_BAD_RANGE;
    } else {
        status = bl_stage_write(g_cfg.stage, hdr.offset, pipe_slot[s].data, hdr.len,
                                true, hdr.crc32, &skipped);
        if (status == CH32BL_OK) {
            led_notify(1U, (uint8_t)((hdr.offset >> 12) & 1U));
        }
    }

    fill_status(&tx_pkt.rsp, CH32BL_CMD_PIPE_BEGIN, hdr.seq, status);
    tx_pkt.rsp.reserved[0] = hdr.crc32;
    tx_pkt.rsp.reserved[1] = skipped ? 1U : 0U;

    key = lock_usb();
    pipe_ready[s] = 0U;
    pipe_rd_idx = s ^ 1U;
    if (pipe_rem_proc > 0U) {
        pipe_rem_proc--;
    }
    if (status != CH32BL_OK || pipe_rem_proc == 0U) {
        rx_mode = 0U;
        pipe_rem_rx = 0U;
        pipe_rem_proc = 0U;
        pipe_ready[0] = pipe_ready[1] = 0U;
        arm_rx_cmd();
    } else {
        arm_rx_pipe();
    }
    if (usb_configured) {
        if (usbd_ep_start_write(0, CH32BL_USB_EP_IN, (const uint8_t *)&tx_pkt, sizeof(ch32bl_rsp_t)) == 0) {
            usb_tx_busy = 1U;
        }
    }
    unlock_usb(key);
}
#endif

static void handle_blk_payload(void)
{
    uint32_t key = lock_usb();
    if (!usb_blk_ready || usb_tx_busy) {
        unlock_usb(key);
        return;
    }
    uint8_t mode = rx_mode;
    uint32_t got = usb_rx_len;
    usb_blk_ready = 0U;
    rx_mode = 0U;
    unlock_usb(key);

    uint32_t status = CH32BL_OK;
    bool skipped = false;
    uint16_t cmd = (mode == 1U) ? CH32BL_CMD_BLK_BEGIN : CH32BL_CMD_ECHO;

    if (got != blk_len) {
        status = CH32BL_ERR_BAD_RANGE;
    } else if (mode == 1U) {
        status = bl_stage_write(g_cfg.stage, blk_offset, blk_buf, blk_len,
                                true, blk_expect_crc, &skipped);
        if (status == CH32BL_OK) {
            led_notify(1U, (uint8_t)((blk_offset >> 12) & 1U));
        }
    } else {
#if USB_OTA_ENABLE_ECHO
        if (bl_crc32(blk_buf, blk_len) != blk_expect_crc) {
            status = CH32BL_ERR_CRC;
        }
#else
        status = CH32BL_ERR_BAD_CMD;
#endif
    }

    fill_status(&tx_pkt.rsp, cmd, blk_seq, status);
    tx_pkt.rsp.reserved[0] = blk_expect_crc;
    tx_pkt.rsp.reserved[1] = skipped ? 1U : 0U;
    send_reply(sizeof(ch32bl_rsp_t), 0U, 0U);
}

static void handle_ota_request(void)
{
    ch32bl_req_t req;
    uint32_t key = lock_usb();
    if (!usb_rx_ready || usb_tx_busy) {
        unlock_usb(key);
        return;
    }
    memcpy(&req, &rx_buf, sizeof(req));
    usb_rx_ready = 0U;
    unlock_usb(key);

    bl_stage_t *st = g_cfg.stage;
    uint32_t status = CH32BL_OK;
    uint32_t reply_len = sizeof(ch32bl_rsp_t);
    uint8_t next_rx_mode = 0U;
    uint32_t next_blk_len = 0U;
    uint32_t extra_r0 = 0U, extra_r1 = 0U;

    if (req.magic != CH32BL_USB_MAGIC) {
        status = CH32BL_ERR_BAD_MAGIC;
    } else {
        switch (req.cmd) {
            case CH32BL_CMD_INFO:
                bl_stage_refresh(st);
                status = CH32BL_OK;
                break;

            case CH32BL_CMD_BEGIN: {
                bool smart = (req.data[0] & CH32BL_BEGIN_FLAG_SMART) != 0U;
                led_notify(1U, 1U);
                status = bl_stage_begin(st, req.arg0, req.arg1, smart);
                break;
            }

#if USB_OTA_ENABLE_WRITE_256
            case CH32BL_CMD_WRITE: {
                uint32_t off = req.arg0;
                uint32_t len = req.arg1;
                if (!st->active || st->smart) {
                    status = CH32BL_ERR_BAD_STATE;
                    break;
                }
                if (len == 0U || len > CH32BL_FLASH_PAGE_BYTES) {
                    status = CH32BL_ERR_BAD_RANGE;
                    break;
                }
                status = bl_stage_write(st, off, req.data, len, false, 0U, NULL);
                if (status == CH32BL_OK) {
                    led_notify(1U, (uint8_t)((off >> 8) & 1U));
                }
                break;
            }
#endif

            case CH32BL_CMD_BLK_BEGIN: {
                uint32_t off = req.arg0;
                uint32_t len = req.arg1;
                uint32_t pu = st->layout->flash_page_bytes ? st->layout->flash_page_bytes : 256U;
                uint32_t eu = st->layout->erase_sector_bytes ? st->layout->erase_sector_bytes : 4096U;
                if (!st->active) {
                    status = CH32BL_ERR_BAD_STATE;
                    break;
                }
                if ((off & (pu - 1U)) != 0U || (st->smart && (off & (eu - 1U)) != 0U)) {
                    status = CH32BL_ERR_BAD_ALIGN;
                    break;
                }
                if (len == 0U || len > USB_OTA_BLK_MAX || off > st->expect_size ||
                    len > st->expect_size - off) {
                    status = CH32BL_ERR_BAD_RANGE;
                    break;
                }
                uint32_t expect_crc;
                memcpy(&expect_crc, req.data, 4U);
                blk_offset = off;
                blk_len = len;
                blk_expect_crc = expect_crc;
                blk_seq = req.seq;
                next_rx_mode = 1U;
                next_blk_len = len;
                status = CH32BL_OK;
                break;
            }

#if USB_OTA_ENABLE_PIPE
            case CH32BL_CMD_PIPE_BEGIN: {
                uint32_t blk_cnt = req.arg0;
                if (!st->active) {
                    status = CH32BL_ERR_BAD_STATE;
                    break;
                }
                if (blk_cnt == 0U || blk_cnt > (st->layout->slot_size / USB_OTA_BLK_MAX)) {
                    status = CH32BL_ERR_BAD_RANGE;
                    break;
                }
                uint32_t k2 = lock_usb();
                pipe_wr_idx = 0U;
                pipe_rd_idx = 0U;
                pipe_ready[0] = pipe_ready[1] = 0U;
                pipe_rem_rx = blk_cnt;
                pipe_rem_proc = blk_cnt;
                unlock_usb(k2);
                next_rx_mode = 3U;
                status = CH32BL_OK;
                break;
            }
#endif

#if USB_OTA_ENABLE_ECHO
            case CH32BL_CMD_ECHO: {
                uint32_t len = req.arg0;
                if (len == 0U || len > USB_OTA_BLK_MAX) {
                    status = CH32BL_ERR_BAD_RANGE;
                    break;
                }
                blk_offset = 0U;
                blk_len = len;
                blk_expect_crc = req.arg1;
                blk_seq = req.seq;
                next_rx_mode = 2U;
                next_blk_len = len;
                status = CH32BL_OK;
                break;
            }
#endif

            case CH32BL_CMD_READ: {
                uint8_t slot = (uint8_t)((req.arg0 >> 24) & 0xFFU);
                uint32_t off = req.arg0 & 0x00FFFFFFUL;
                uint32_t len = req.arg1;
                if (len > USB_OTA_BLK_MAX) {
                    status = CH32BL_ERR_BAD_RANGE;
                } else {
                    status = bl_stage_read(st, slot, off, tx_pkt.data, len);
                    if (status == CH32BL_OK) {
                        reply_len = sizeof(ch32bl_rsp_t) + len;
                    }
                }
                break;
            }

            case CH32BL_CMD_CRC_MAP: {
                uint32_t blk_sz = (req.arg0 >> 16) & 0xFFFFU;
                uint32_t start_blk = req.arg0 & 0xFFFFU;
                uint32_t total_sz = req.arg1;
                if (blk_sz == 0U) {
                    blk_sz = USB_OTA_BLK_MAX;
                }
                uint32_t cnt = 0U;
                uint32_t max_cnt = USB_OTA_BLK_MAX / 4U;
                if (max_cnt > 256U) {
                    max_cnt = 256U;
                }
                /* Write CRCs directly into aligned tx_pkt.data (zero 1 KiB stack array). */
                status = bl_stage_crc_map(st, blk_sz, start_blk, total_sz, max_cnt,
                                          (uint32_t *)(void *)tx_pkt.data, &cnt);
                if (status == CH32BL_OK) {
                    reply_len = sizeof(ch32bl_rsp_t) + cnt * 4U;
                    extra_r0 = cnt;
                    extra_r1 = blk_sz;
                }
                break;
            }

            case CH32BL_CMD_COMMIT:
                status = bl_stage_commit(st);
                break;

            case CH32BL_CMD_REBOOT:
                usb_reboot_pending = 1U;
                status = CH32BL_OK;
                break;

            case CH32BL_CMD_ROLLBACK:
                status = bl_stage_rollback(st);
                if (status == CH32BL_OK) {
                    usb_reboot_pending = 1U;
                }
                break;

            case CH32BL_CMD_ABORT:
                bl_stage_abort(st);
                status = CH32BL_OK;
                break;

            default:
                status = CH32BL_ERR_BAD_CMD;
                break;
        }
    }

    fill_status(&tx_pkt.rsp, req.cmd, req.seq, status);
    if (req.cmd == CH32BL_CMD_CRC_MAP) {
        tx_pkt.rsp.reserved[0] = extra_r0;
        tx_pkt.rsp.reserved[1] = extra_r1;
    }
    send_reply(reply_len, next_rx_mode, next_blk_len);
}

bool usb_ota_server_init(const usb_ota_cfg_t *cfg)
{
    if (!cfg || !cfg->stage || !cfg->desc || !cfg->usb_base) {
        return false;
    }
    g_cfg = *cfg;
    usb_configured = usb_hs = usb_rx_armed = usb_tx_busy = 0U;
    usb_rx_ready = usb_blk_ready = usb_reboot_pending = 0U;
    rx_mode = 0U;
#if USB_OTA_ENABLE_PIPE
    pipe_wr_idx = pipe_rd_idx = 0U;
    pipe_ready[0] = pipe_ready[1] = 0U;
    pipe_rem_rx = pipe_rem_proc = 0U;
#endif

    usbd_desc_register(0, g_cfg.desc);
    usbd_add_interface(0, &bl_intf);
    usbd_add_endpoint(0, &bl_eps[0]);
    usbd_add_endpoint(0, &bl_eps[1]);
    return usbd_initialize(0, g_cfg.usb_base, on_usb_event) == 0;
}

void usb_ota_server_deinit(void)
{
    usbd_deinitialize(0);
    usb_configured = 0U;
}

bool usb_ota_server_is_configured(void)
{
    return usb_configured != 0U;
}

void usb_ota_server_poll(void)
{
#if USB_OTA_ENABLE_PIPE
    if (pipe_ready[pipe_rd_idx] && !usb_tx_busy) {
        handle_pipe_block();
    } else
#endif
    if (usb_blk_ready && !usb_tx_busy) {
        handle_blk_payload();
    } else if (usb_rx_ready && !usb_tx_busy) {
        handle_ota_request();
    }

    if (usb_configured && !usb_rx_armed && !usb_rx_ready && !usb_blk_ready && rx_mode == 0U) {
        uint32_t key = lock_usb();
        arm_rx_cmd();
        unlock_usb(key);
    }

    if (usb_reboot_pending && !usb_tx_busy) {
        if (g_cfg.delay_ms) {
            g_cfg.delay_ms(5U);
        }
        usbd_deinitialize(0);
        if (g_cfg.delay_ms) {
            g_cfg.delay_ms(10U);
        }
        if (g_cfg.system_reset) {
            g_cfg.system_reset();
        }
        for (;;) {
        }
    }
}
