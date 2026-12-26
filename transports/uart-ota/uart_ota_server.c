/* Transport-agnostic framed UART / RS485 / serial OTA server backed by CH32-BL/source/bl_stage.c.
 * Shares the exact same bl_stage_t instance, command set, and CRC_MAP resume logic as USB OTA1.
 *
 * Compile-time Lite shrink knobs (default matches v1.3):
 *   UART_OTA_MAX_PAYLOAD (4096): max frame payload (Lite sets 1024 B)
 *   UART_OTA_SHARED_BUF  (0):    share one half-duplex RX/TX frame buffer (saves ~4 KiB RAM)
 *   UART_OTA_ENABLE_ECHO (1):    enable CMD_ECHO loopback self-test
 */
#include "uart_ota_server.h"
#include "uart_ota_protocol.h"

#include <string.h>

#ifndef UART_OTA_SHARED_BUF
#define UART_OTA_SHARED_BUF 0
#endif

#ifndef UART_OTA_ENABLE_ECHO
#define UART_OTA_ENABLE_ECHO 1
#endif

static uart_ota_cfg_t g_ucfg;

#if UART_OTA_SHARED_BUF
/* Half-duplex protocol: request payload and response extra data never coexist. */
static uint8_t g_frame_buf[UART_OTA_HDR_BYTES + CH32BL_USB_RSP_BYTES + UART_OTA_MAX_PAYLOAD + UART_OTA_CRC_BYTES]
    __attribute__((aligned(4)));
#define g_rx_frame g_frame_buf
#define g_tx_frame g_frame_buf
#else
/* Frame RX parser buffer: header(16) + payload(up to UART_OTA_MAX_PAYLOAD) + crc32(4). */
static uint8_t g_rx_frame[UART_OTA_HDR_BYTES + UART_OTA_MAX_PAYLOAD + UART_OTA_CRC_BYTES]
    __attribute__((aligned(4)));
/* Response scratch buffer: header(16) + ch32bl_rsp_t(64) + extra + crc32(4). */
static uint8_t g_tx_frame[UART_OTA_HDR_BYTES + CH32BL_USB_RSP_BYTES + UART_OTA_MAX_PAYLOAD + UART_OTA_CRC_BYTES]
    __attribute__((aligned(4)));
#endif

static uint32_t g_rx_pos;
static uint32_t g_rx_need;
static uint32_t g_idle_polls;
static bool g_uart_reboot_pending;

static void reset_rx(void)
{
    g_rx_pos = 0U;
    g_rx_need = 0U;
    g_idle_polls = 0U;
}

static void fill_rsp(ch32bl_rsp_t *rsp, uint8_t cmd, uint16_t seq, uint32_t status)
{
    bl_stage_info_t info;
    bl_stage_get_info(g_ucfg.stage, &info);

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
    rsp->bl_version   = g_ucfg.bl_version;
    rsp->flags        = (info.app_valid ? 2U : 0U) |
                        (info.backup_valid ? 4U : 0U) |
                        (info.staging_valid ? 8U : 0U) |
                        ((UART_OTA_MAX_PAYLOAD >= CH32BL_BLK_MAX_BYTES) ? CH32BL_CAP_BLK_4K : 0U) |
                        CH32BL_CAP_READBACK |
#if UART_OTA_ENABLE_ECHO
                        CH32BL_CAP_ECHO |
#endif
                        CH32BL_CAP_CRC_MAP |
                        (info.smart_capable ? CH32BL_CAP_SMART_WR : 0U) |
                        (info.is_ab_swap ? CH32BL_CAP_SWAP_AB : 0U);
    rsp->last_error   = info.last_error;
    rsp->written      = info.written;
    rsp->reserved[2]  = UART_OTA_MAX_PAYLOAD;
}

static void send_frame(uint8_t cmd, uint16_t seq, uint32_t status,
                       const ch32bl_rsp_t *rsp, uint32_t extra_len)
{
    uint16_t pay_len = (uint16_t)(sizeof(ch32bl_rsp_t) + extra_len);
    uart_ota_hdr_t hdr;
    hdr.sof0        = UART_OTA_SOF0;
    hdr.sof1        = UART_OTA_SOF1;
    hdr.cmd         = cmd;
    hdr.flags       = (uint8_t)(status & 0xFFU);
    hdr.seq         = seq;
    hdr.arg0        = status;
    hdr.arg1        = extra_len;
    hdr.payload_len = pay_len;

    memcpy(g_tx_frame, &hdr, sizeof(hdr));
    memcpy(g_tx_frame + sizeof(hdr), rsp, sizeof(*rsp));
    /* Extra bytes (if any) are already placed at g_tx_frame + sizeof(hdr) + sizeof(*rsp). */
    uint32_t body_len = (uint32_t)sizeof(hdr) + (uint32_t)pay_len;
    uint32_t crc = bl_crc32(g_tx_frame, body_len);
    memcpy(g_tx_frame + body_len, &crc, 4U);

    if (g_ucfg.tx_write) {
        g_ucfg.tx_write(g_tx_frame, body_len + 4U);
    }
}

static void handle_frame(void)
{
    uart_ota_hdr_t hdr;
    memcpy(&hdr, g_rx_frame, sizeof(hdr));
    uint32_t body_len = (uint32_t)sizeof(hdr) + (uint32_t)hdr.payload_len;
    uint32_t rx_crc = 0U;
    memcpy(&rx_crc, g_rx_frame + body_len, 4U);

    const uint8_t *payload = g_rx_frame + sizeof(hdr);
    uint8_t *tx_extra = g_tx_frame + sizeof(uart_ota_hdr_t) + sizeof(ch32bl_rsp_t);
    bl_stage_t *st = g_ucfg.stage;

    uint32_t status = CH32BL_OK;
    uint32_t extra_len = 0U;
    uint32_t r0 = 0U, r1 = 0U;

    if (bl_crc32(g_rx_frame, body_len) != rx_crc) {
        status = CH32BL_ERR_CRC;
    } else {
        switch (hdr.cmd) {
            case CH32BL_CMD_INFO:
                bl_stage_refresh(st);
                status = CH32BL_OK;
                break;

            case CH32BL_CMD_BEGIN: {
                bool smart = (hdr.flags & CH32BL_BEGIN_FLAG_SMART) != 0U;
                status = bl_stage_begin(st, hdr.arg0, hdr.arg1, smart);
                break;
            }

            case CH32BL_CMD_WRITE:
            case CH32BL_CMD_BLK_BEGIN: {
                /* Direct framed write: arg0 = offset, arg1 = optional chunk crc32 (if flags&1),
                 * payload = chunk bytes (1..UART_OTA_MAX_PAYLOAD). */
                bool verify_crc = (hdr.flags & 1U) != 0U;
                bool skipped = false;
                status = bl_stage_write(st, hdr.arg0, payload, hdr.payload_len,
                                        verify_crc, hdr.arg1, &skipped);
                r0 = verify_crc ? hdr.arg1 : bl_crc32(payload, hdr.payload_len);
                r1 = skipped ? 1U : 0U;
                break;
            }

#if UART_OTA_ENABLE_ECHO
            case CH32BL_CMD_ECHO: {
                uint32_t c = bl_crc32(payload, hdr.payload_len);
                if (hdr.arg1 != 0U && c != hdr.arg1) {
                    status = CH32BL_ERR_CRC;
                } else {
                    status = CH32BL_OK;
                }
                r0 = c;
                r1 = hdr.payload_len;
                break;
            }
#endif

            case CH32BL_CMD_READ: {
                uint8_t slot = (uint8_t)((hdr.arg0 >> 24) & 0xFFU);
                uint32_t off = hdr.arg0 & 0x00FFFFFFUL;
                uint32_t len = hdr.arg1;
                if (len > UART_OTA_MAX_PAYLOAD) {
                    status = CH32BL_ERR_BAD_RANGE;
                } else {
                    status = bl_stage_read(st, slot, off, tx_extra, len);
                    if (status == CH32BL_OK) {
                        extra_len = len;
                    }
                }
                break;
            }

            case CH32BL_CMD_CRC_MAP: {
                uint32_t blk_sz = (hdr.arg0 >> 16) & 0xFFFFU;
                uint32_t start_blk = hdr.arg0 & 0xFFFFU;
                uint32_t total_sz = hdr.arg1;
                if (blk_sz == 0U) {
                    blk_sz = UART_OTA_MAX_PAYLOAD;
                }
                uint32_t cnt = 0U;
                uint32_t max_cnt = UART_OTA_MAX_PAYLOAD / 4U;
                if (max_cnt > 256U) {
                    max_cnt = 256U;
                }
                /* tx_extra is 4-byte aligned (offset 80 into 4-byte aligned buffer). */
                status = bl_stage_crc_map(st, blk_sz, start_blk, total_sz, max_cnt,
                                          (uint32_t *)(void *)tx_extra, &cnt);
                if (status == CH32BL_OK) {
                    extra_len = cnt * 4U;
                    r0 = cnt;
                    r1 = blk_sz;
                }
                break;
            }

            case CH32BL_CMD_COMMIT:
                status = bl_stage_commit(st);
                break;

            case CH32BL_CMD_REBOOT:
                g_uart_reboot_pending = true;
                status = CH32BL_OK;
                break;

            case CH32BL_CMD_ROLLBACK:
                status = bl_stage_rollback(st);
                if (status == CH32BL_OK) {
                    g_uart_reboot_pending = true;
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

    ch32bl_rsp_t rsp;
    fill_rsp(&rsp, hdr.cmd, hdr.seq, status);
    rsp.reserved[0] = r0;
    rsp.reserved[1] = r1;
    send_frame(hdr.cmd, hdr.seq, status, &rsp, extra_len);
}

void uart_ota_server_init(const uart_ota_cfg_t *cfg)
{
    if (!cfg) {
        return;
    }
    g_ucfg = *cfg;
    g_uart_reboot_pending = false;
    reset_rx();
}

void uart_ota_server_poll(void)
{
    if (!g_ucfg.rx_pop) {
        return;
    }

    bool got_any = false;
    uint8_t b = 0U;
    while (g_ucfg.rx_pop(&b)) {
        got_any = true;
        g_idle_polls = 0U;

        if (g_rx_pos == 0U) {
            if (b == UART_OTA_SOF0) {
                g_rx_frame[g_rx_pos++] = b;
            }
            continue;
        }
        if (g_rx_pos == 1U) {
            if (b == UART_OTA_SOF1) {
                g_rx_frame[g_rx_pos++] = b;
            } else if (b == UART_OTA_SOF0) {
                g_rx_pos = 1U;
                g_rx_frame[0] = b;
            } else {
                reset_rx();
            }
            continue;
        }

        g_rx_frame[g_rx_pos++] = b;
        if (g_rx_pos == UART_OTA_HDR_BYTES) {
            uint16_t pay_len = (uint16_t)g_rx_frame[14] | ((uint16_t)g_rx_frame[15] << 8);
            if (pay_len > UART_OTA_MAX_PAYLOAD) {
                reset_rx();
                continue;
            }
            g_rx_need = UART_OTA_HDR_BYTES + (uint32_t)pay_len + UART_OTA_CRC_BYTES;
        }
        if (g_rx_need > 0U && g_rx_pos >= g_rx_need) {
            handle_frame();
            reset_rx();
            break;
        }
    }

    if (!got_any && g_rx_pos > 0U) {
        if (++g_idle_polls > 2000000UL) {
            /* Inter-frame idle timeout: resync parser cleanly on truncated stream. */
            reset_rx();
        }
    }

    if (g_uart_reboot_pending) {
        if (g_ucfg.delay_ms) {
            g_ucfg.delay_ms(10U);
        }
        if (g_ucfg.before_reboot) {
            g_ucfg.before_reboot();
        }
        if (g_ucfg.delay_ms) {
            g_ucfg.delay_ms(10U);
        }
        if (g_ucfg.system_reset) {
            g_ucfg.system_reset();
        }
        for (;;) {
        }
    }
}
