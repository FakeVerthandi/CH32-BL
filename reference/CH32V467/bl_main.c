/* CH32V467WEU6 USB1 WinUSB Bootloader v1.2 (32 KiB slot @ 0x00000000).
 *
 * - Runs at standard 200 MHz HCLK (never overclocked).
 * - Manages APP (128 KiB), STAGING (128 KiB), BACKUP (128 KiB), META0/1 (8 KiB).
 * - Atomic power-loss-safe install & 3-strike IWDG trial rollback to BACKUP.
 * - Rescue entry: BKP magic (USB_BOOT), invalid APP, 3x crash, or PA0 pulled LOW.
 * - v1.1: Cached slot status, 4 KiB burst block writes with pre-write + inline Flash
 *   CRC32 verification, Flash readback (OTA_CMD_READ), and dry-run link test (OTA_CMD_ECHO).
 * - v1.2: Slice-by-4 SRAM CRC32, single-unlock multi-page FLASH_ROM_WRITE, 4 KiB smart diff
 *   sector copy & smart STAGING write (skip unchanged sectors), 1-phase dual-buffered
 *   pipelined 4 KiB write (OTA_CMD_PIPE_BEGIN: USBHS DMA RX overlaps Flash programming),
 *   and trimmed USB/PA0 transition delays.
 */
#include "usbd_core.h"
#include "ch32v4x7.h"
#include "debug.h"
#include "ota_meta.h"
#include <string.h>

#define BL_VERSION 0x00010200UL /* v1.2 */

extern uintptr_t scope_clock_init(void);
extern const struct usb_descriptor bl_usb_desc;

typedef struct __attribute__((packed, aligned(8))) {
    OtaPipeHdr_t hdr;
    uint8_t data[OTA_BLK_MAX_BYTES + 4U];
} PipeSlot_t;
_Static_assert(sizeof(PipeSlot_t) == OTA_PIPE_MAX_PKT, "PipeSlot_t size");

/* USB buffers (aligned for USBHS DMA; pipe_slot[0].data is shared as blk_buf outside pipe mode) */
static OtaUsbReq_t rx_buf __attribute__((aligned(8)));
static PipeSlot_t pipe_slot[2];
#define blk_buf (pipe_slot[0].data)
static struct __attribute__((packed, aligned(8))) {
    OtaUsbRsp_t rsp;
    uint8_t data[OTA_BLK_MAX_BYTES];
} tx_pkt;

static volatile uint8_t usb_configured, usb_hs, usb_rx_armed, usb_tx_busy;
static volatile uint8_t usb_rx_ready, usb_blk_ready;
static volatile uint32_t usb_rx_len;
static volatile uint8_t usb_reboot_pending;

/* RX modes: 0=512B command, 1=4K write block (v1.1), 2=4K echo block (v1.1), 3=pipelined 4K (v1.2) */
static volatile uint8_t rx_mode;
static uint32_t blk_offset, blk_len, blk_expect_crc;
static uint16_t blk_seq;

/* Dual-buffered pipelined 4 KiB RX state (v1.2) */
static volatile uint8_t pipe_wr_idx, pipe_rd_idx;
static volatile uint8_t pipe_ready[2];
static volatile uint32_t pipe_rx_len[2];
static volatile uint32_t pipe_rem_rx, pipe_rem_proc;

/* OTA session & cached slot summary (avoids re-hashing 150 KiB on every write ACK!) */
static uint8_t ota_active;
static uint8_t ota_smart;
static uint32_t ota_expect_size;
static uint32_t ota_expect_crc;
static uint32_t ota_written;
static OtaMeta_t g_meta;
static uint8_t g_meta_valid;

static uint8_t c_app_valid, c_bak_valid, c_stg_valid;
static uint32_t c_app_crc, c_app_size, c_bak_crc;

static void refresh_slot_cache(void)
{
    OtaImageHeader_t ah, bh, sh;
    c_app_valid = Ota_ValidateSlot(OTA_APP_BASE, &ah);
    c_bak_valid = Ota_ValidateSlot(OTA_BACKUP_BASE, &bh);
    c_stg_valid = Ota_ValidateSlot(OTA_STAGING_BASE, &sh);
    c_app_crc = c_app_valid ? ah.image_crc32 : 0U;
    c_app_size = c_app_valid ? ah.image_size : 0U;
    c_bak_crc = c_bak_valid ? bh.image_crc32 : 0U;
}

static inline uint32_t lock_usb(void)
{
    uint32_t en = NVIC_GetStatusIRQ(USBHS1_IRQn);
    NVIC_DisableIRQ(USBHS1_IRQn);
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    return en;
}

static inline void unlock_usb(uint32_t en)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if (en) {
        NVIC_EnableIRQ(USBHS1_IRQn);
    }
}

static void led_init(void)
{
    /* Petros Bet RJ45 LEDs on PE8/PE9 (unused while in USB1 BL). */
    RCC_PB2PeriphClockCmd(RCC_PB2Periph_GPIOE, ENABLE);
    GPIO_InitTypeDef io = {0};
    io.GPIO_Pin = GPIO_Pin_8 | GPIO_Pin_9;
    io.GPIO_Mode = GPIO_Mode_Out_PP;
    io.GPIO_Speed = GPIO_Speed_Low;
    GPIO_Init(GPIOE, &io);
    GPIO_SetBits(GPIOE, GPIO_Pin_8 | GPIO_Pin_9);
}

static void led_set(uint8_t on_green, uint8_t on_yellow)
{
    if (on_green) {
        GPIO_ResetBits(GPIOE, GPIO_Pin_8);
    } else {
        GPIO_SetBits(GPIOE, GPIO_Pin_8);
    }
    if (on_yellow) {
        GPIO_ResetBits(GPIOE, GPIO_Pin_9);
    } else {
        GPIO_SetBits(GPIOE, GPIO_Pin_9);
    }
}

static uint8_t check_pa0_rescue_low(void)
{
    RCC_PB2PeriphClockCmd(RCC_PB2Periph_GPIOA, ENABLE);
    GPIO_InitTypeDef io = {0};
    io.GPIO_Pin = GPIO_Pin_0;
    io.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(GPIOA, &io);
    /* Internal ~40k pull-up with ~10pF pin capacitance settles in <5 us; 200 us is >40x margin. */
    Delay_Us(200);
    uint8_t low_hits = 0;
    for (unsigned i = 0; i < 4U; ++i) {
        if (GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_0) == Bit_RESET) {
            ++low_hits;
        }
        Delay_Us(25);
    }
    GPIO_DeInit(GPIOA);
    RCC_PB2PeriphClockCmd(RCC_PB2Periph_GPIOA, DISABLE);
    return low_hits >= 3U;
}

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1U) & ~(a - 1U);
}

static uint8_t flash_sector_is_erased(uint32_t sector_off)
{
    const uint32_t *p = (const uint32_t *)(const void *)OTA_FLASH_PTR(sector_off);
    for (uint32_t i = 0U; i < (4096U / 4U); ++i) {
        uint32_t w = p[i];
        if (w != 0xE339E339UL && w != 0xFFFFFFFFUL) {
            return 0U;
        }
    }
    return 1U;
}

/* Single-unlock multi-page Flash write with optional 4 KiB smart diff skip/erase.
 * Caller guarantees src is 4-byte aligned and dst_off is 256-byte aligned (4 KiB aligned if smart). */
static uint32_t flash_write_chunk(uint32_t dst_off, const uint8_t *src, uint32_t len, uint8_t smart,
                                  uint8_t *skipped_out)
{
    if (skipped_out) {
        *skipped_out = 0U;
    }
    if (smart && (dst_off & 4095U) == 0U && len <= 4096U) {
        if (memcmp(OTA_FLASH_PTR(dst_off), src, len) == 0) {
            if (skipped_out) {
                *skipped_out = 1U;
            }
            return OTA_OK;
        }
        if (!flash_sector_is_erased(dst_off)) {
            if (FLASH_ROM_ERASE(OTA_FLASH_PROG(dst_off), 4096U) != FLASH_COMPLETE) {
                return OTA_ERR_FLASH;
            }
        }
    }

    uint32_t full = len & ~(OTA_FLASH_PAGE_BYTES - 1U);
    if (full > 0U) {
        if (FLASH_ROM_WRITE(OTA_FLASH_PROG(dst_off), (uint32_t *)(void *)src, full) != FLASH_COMPLETE) {
            return OTA_ERR_FLASH;
        }
    }
    uint32_t tail = len - full;
    if (tail > 0U) {
        uint32_t page[OTA_FLASH_PAGE_BYTES / 4U];
        memset(page, 0xFF, sizeof(page));
        memcpy(page, src + full, tail);
        if (FLASH_ROM_WRITE(OTA_FLASH_PROG(dst_off + full), page, OTA_FLASH_PAGE_BYTES) != FLASH_COMPLETE) {
            return OTA_ERR_FLASH;
        }
    }
    return OTA_OK;
}

/* Smart 4 KiB sector diff copy: skips identical 4 KiB sectors, coalesces dirty runs for
 * 32 KiB fast block erase + single-unlock 4 KiB SRAM-buffered FLASH_ROM_WRITE. */
static uint8_t copy_slot(uint32_t dst_off, uint32_t src_off, uint32_t size)
{
    if (size < (OTA_IMG_META_OFF + sizeof(OtaImageHeader_t)) || size > OTA_SLOT_SIZE) {
        return 0U;
    }

    uint32_t off = 0U;
    while (off < size) {
        /* Skip consecutive 4 KiB sectors already identical in dst. */
        uint32_t sec_len = size - off;
        if (sec_len > 4096U) {
            sec_len = 4096U;
        }
        if (memcmp(OTA_FLASH_PTR(dst_off + off), OTA_FLASH_PTR(src_off + off), sec_len) == 0) {
            off += 4096U;
            continue;
        }

        /* Find end of contiguous dirty sector run so FLASH_ROM_ERASE can use 32 KiB block erase. */
        uint32_t run_start = off;
        uint32_t run_end = off + sec_len;
        off += 4096U;
        while (off < size) {
            uint32_t n = size - off;
            if (n > 4096U) {
                n = 4096U;
            }
            if (memcmp(OTA_FLASH_PTR(dst_off + off), OTA_FLASH_PTR(src_off + off), n) == 0) {
                break;
            }
            run_end = off + n;
            off += 4096U;
        }

        uint32_t erase_len = align_up(run_end - run_start, 4096U);
        if (FLASH_ROM_ERASE(OTA_FLASH_PROG(dst_off + run_start), erase_len) != FLASH_COMPLETE) {
            return 0U;
        }

        /* Program dirty run in 4 KiB SRAM-staged chunks (single unlock per 4 KiB, zero Flash R/W hazard). */
        for (uint32_t cur = run_start; cur < run_end; cur += 4096U) {
            uint32_t chunk = run_end - cur;
            if (chunk > 4096U) {
                chunk = 4096U;
            }
            uint32_t prog_len = align_up(chunk, OTA_FLASH_PAGE_BYTES);
            memcpy(blk_buf, OTA_FLASH_PTR(src_off + cur), chunk);
            if (prog_len > chunk) {
                memset(blk_buf + chunk, 0xFF, prog_len - chunk);
            }
            if (FLASH_ROM_WRITE(OTA_FLASH_PROG(dst_off + cur), (uint32_t *)(void *)blk_buf, prog_len) !=
                FLASH_COMPLETE) {
                return 0U;
            }
        }
    }

    return memcmp(OTA_FLASH_PTR(dst_off), OTA_FLASH_PTR(src_off), size) == 0;
}

static void start_trial_iwdg(void)
{
    /* LSI ~40 kHz / 64 = 625 Hz; reload 4095 => ~6.55 s trial timeout. */
    IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
    IWDG_SetPrescaler(IWDG_Prescaler_64);
    IWDG_SetReload(4095U);
    IWDG_ReloadCounter();
    IWDG_Enable();
}

static void jump_to_app(uint8_t with_trial_wdg)
{
    if (usb_configured) {
        usbd_deinitialize(0);
        Delay_Ms(10);
    }
    NVIC_DisableIRQ(USBHS1_IRQn);
    NVIC_ClearPendingIRQ(USBHS1_IRQn);
    SysTick->CTLR = 0U;
    SysTick->SR = 0U;

    GPIO_DeInit(GPIOE);
    RCC_PB2PeriphClockCmd(RCC_PB2Periph_GPIOE, DISABLE);

    Ota_BkpSetTrialMark(with_trial_wdg ? 1U : 0U);
    if (with_trial_wdg) {
        start_trial_iwdg();
    }

    NVIC_EnableIRQ(Software_IRQn);
    NVIC_SetPendingIRQ(Software_IRQn);
    for (;;) {
        __NOP();
    }
}

/* ==================== USB1 WinUSB Callbacks ==================== */
static void arm_rx_cmd(void)
{
    if (usb_configured && !usb_rx_armed && !usb_rx_ready && !usb_blk_ready && !pipe_ready[0] &&
        !pipe_ready[1]) {
        rx_mode = 0U;
        if (usbd_ep_start_read(0, OTA_USB_EP_OUT, (uint8_t *)&rx_buf, sizeof(rx_buf)) == 0) {
            usb_rx_armed = 1U;
        }
    }
}

static void arm_rx_blk(uint8_t mode, uint32_t len)
{
    if (usb_configured && !usb_rx_armed && !usb_rx_ready && !usb_blk_ready) {
        rx_mode = mode;
        if (usbd_ep_start_read(0, OTA_USB_EP_OUT, blk_buf, len) == 0) {
            usb_rx_armed = 1U;
        }
    }
}

static void arm_rx_pipe(void)
{
    if (usb_configured && rx_mode == 3U && !usb_rx_armed && pipe_rem_rx > 0U && !pipe_ready[pipe_wr_idx]) {
        if (usbd_ep_start_read(0, OTA_USB_EP_OUT, (uint8_t *)&pipe_slot[pipe_wr_idx], sizeof(PipeSlot_t)) ==
            0) {
            usb_rx_armed = 1U;
        }
    }
}

static void on_out_done(uint8_t bus, uint8_t ep, uint32_t n)
{
    (void)bus;
    (void)ep;
    usb_rx_armed = 0U;
    if (rx_mode == 3U) {
        uint8_t s = pipe_wr_idx;
        pipe_rx_len[s] = n;
        pipe_ready[s] = 1U;
        pipe_wr_idx = s ^ 1U;
        if (pipe_rem_rx > 0U) {
            pipe_rem_rx--;
        }
        /* Immediately arm opposite slot so next USBHS bulk OUT overlaps current Flash program! */
        arm_rx_pipe();
        return;
    }
    usb_rx_len = n;
    if (rx_mode != 0U) {
        usb_blk_ready = 1U;
    } else if (n >= 16U && n <= sizeof(rx_buf)) {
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
        pipe_wr_idx = pipe_rd_idx = 0U;
        pipe_ready[0] = pipe_ready[1] = 0U;
        pipe_rem_rx = pipe_rem_proc = 0U;
        if (ev == USBD_EVENT_CONFIGURED) {
            usb_configured = 1U;
            usb_hs = (usbd_get_port_speed(bus) == USB_SPEED_HIGH) ? 1U : 0U;
            arm_rx_cmd();
        }
    }
}

static struct usbd_interface bl_intf;
static struct usbd_endpoint bl_eps[] = {{.ep_addr = OTA_USB_EP_OUT, .ep_cb = on_out_done},
                                        {.ep_addr = OTA_USB_EP_IN, .ep_cb = on_in_done}};

static void fill_status(OtaUsbRsp_t *rsp, uint16_t cmd, uint16_t seq, uint32_t status)
{
    memset(rsp, 0, sizeof(*rsp));
    rsp->magic = OTA_USB_MAGIC;
    rsp->cmd = cmd;
    rsp->seq = seq;
    rsp->status = status;
    rsp->state = g_meta_valid ? g_meta.state : 0xFFFFFFFFUL;
    rsp->app_crc32 = c_app_crc;
    rsp->app_size = c_app_size;
    rsp->backup_crc32 = c_bak_crc;
    rsp->slot_size = OTA_SLOT_SIZE;
    rsp->bl_version = BL_VERSION;
    rsp->flags = (usb_hs ? 1U : 0U) | (c_app_valid ? 2U : 0U) | (c_bak_valid ? 4U : 0U) |
                 (c_stg_valid ? 8U : 0U) | OTA_CAP_BLK_4K | OTA_CAP_READBACK | OTA_CAP_ECHO |
                 OTA_CAP_PIPE_4K | OTA_CAP_SMART_WR;
    rsp->last_error = g_meta_valid ? g_meta.last_error : 0U;
    rsp->written = ota_written;
}

static void send_reply(uint32_t total_len, uint8_t next_rx_mode, uint32_t next_blk_len)
{
    uint32_t key = lock_usb();
    if (usb_configured) {
        if (next_rx_mode == 3U) {
            rx_mode = 3U;
            arm_rx_pipe();
        } else if (next_rx_mode != 0U) {
            arm_rx_blk(next_rx_mode, next_blk_len);
        } else {
            arm_rx_cmd();
        }
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        if (usbd_ep_start_write(0, OTA_USB_EP_IN, (const uint8_t *)&tx_pkt, total_len) == 0) {
            usb_tx_busy = 1U;
        }
    }
    unlock_usb(key);
}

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

    OtaPipeHdr_t hdr;
    memcpy(&hdr, &pipe_slot[s].hdr, sizeof(hdr));
    uint32_t status = OTA_OK;
    uint8_t skipped = 0U;

    if (!ota_active) {
        status = OTA_ERR_BAD_STATE;
    } else if (got < sizeof(OtaPipeHdr_t) || hdr.magic != OTA_USB_MAGIC) {
        status = OTA_ERR_BAD_MAGIC;
    } else if (hdr.cmd != OTA_CMD_PIPE_BEGIN) {
        status = OTA_ERR_BAD_CMD;
    } else if ((hdr.offset & (OTA_FLASH_PAGE_BYTES - 1U)) != 0U ||
               (ota_smart && (hdr.offset & 4095U) != 0U)) {
        status = OTA_ERR_BAD_ALIGN;
    } else if (hdr.len == 0U || hdr.len > OTA_BLK_MAX_BYTES || got < (sizeof(OtaPipeHdr_t) + hdr.len) ||
               hdr.offset + hdr.len > ota_expect_size) {
        status = OTA_ERR_BAD_RANGE;
    } else {
        /* Pre-write RAM CRC32 guard: reject corrupted transfers BEFORE touching Flash! */
        uint32_t ram_crc = Ota_Crc32(pipe_slot[s].data, hdr.len);
        if (ram_crc != hdr.crc32) {
            status = OTA_ERR_CRC;
        } else {
            status = flash_write_chunk(OTA_STAGING_BASE + hdr.offset, pipe_slot[s].data, hdr.len, ota_smart,
                                       &skipped);
            if (status == OTA_OK) {
                uint32_t flash_crc = Ota_Crc32(OTA_FLASH_PTR(OTA_STAGING_BASE + hdr.offset), hdr.len);
                if (flash_crc != hdr.crc32) {
                    status = OTA_ERR_FLASH;
                } else {
                    if (hdr.offset + hdr.len > ota_written) {
                        ota_written = hdr.offset + hdr.len;
                    }
                    led_set(1U, (hdr.offset >> 12) & 1U);
                }
            }
        }
    }

    fill_status(&tx_pkt.rsp, OTA_CMD_PIPE_BEGIN, hdr.seq, status);
    tx_pkt.rsp.reserved[0] = hdr.crc32;
    tx_pkt.rsp.reserved[1] = skipped;

    key = lock_usb();
    pipe_ready[s] = 0U;
    pipe_rd_idx = s ^ 1U;
    if (pipe_rem_proc > 0U) {
        pipe_rem_proc--;
    }
    if (status != OTA_OK || pipe_rem_proc == 0U) {
        rx_mode = 0U;
        pipe_rem_rx = 0U;
        pipe_rem_proc = 0U;
        pipe_ready[0] = pipe_ready[1] = 0U;
        arm_rx_cmd();
    } else {
        arm_rx_pipe();
    }
    if (usb_configured) {
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        if (usbd_ep_start_write(0, OTA_USB_EP_IN, (const uint8_t *)&tx_pkt, sizeof(OtaUsbRsp_t)) == 0) {
            usb_tx_busy = 1U;
        }
    }
    unlock_usb(key);
}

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

    uint32_t status = OTA_OK;
    uint8_t skipped = 0U;
    uint16_t cmd = (mode == 1U) ? OTA_CMD_BLK_BEGIN : OTA_CMD_ECHO;
    if (got != blk_len) {
        status = OTA_ERR_BAD_RANGE;
    } else {
        /* Pre-write CRC32 guard: reject corrupted transfers BEFORE touching Flash! */
        uint32_t ram_crc = Ota_Crc32(blk_buf, blk_len);
        if (ram_crc != blk_expect_crc) {
            status = OTA_ERR_CRC;
        } else if (mode == 1U) {
            status =
                flash_write_chunk(OTA_STAGING_BASE + blk_offset, blk_buf, blk_len, ota_smart, &skipped);
            if (status == OTA_OK) {
                uint32_t flash_crc = Ota_Crc32(OTA_FLASH_PTR(OTA_STAGING_BASE + blk_offset), blk_len);
                if (flash_crc != blk_expect_crc) {
                    status = OTA_ERR_FLASH;
                } else {
                    if (blk_offset + blk_len > ota_written) {
                        ota_written = blk_offset + blk_len;
                    }
                    led_set(1U, (blk_offset >> 12) & 1U);
                }
            }
        }
    }

    fill_status(&tx_pkt.rsp, cmd, blk_seq, status);
    tx_pkt.rsp.reserved[0] = blk_expect_crc;
    tx_pkt.rsp.reserved[1] = skipped;
    send_reply(sizeof(OtaUsbRsp_t), 0U, 0U);
}

static void handle_ota_request(void)
{
    OtaUsbReq_t req;
    uint32_t key = lock_usb();
    if (!usb_rx_ready || usb_tx_busy) {
        unlock_usb(key);
        return;
    }
    memcpy(&req, &rx_buf, sizeof(req));
    usb_rx_ready = 0U;
    unlock_usb(key);

    uint32_t status = OTA_OK;
    uint32_t reply_len = sizeof(OtaUsbRsp_t);
    uint8_t next_rx_mode = 0U;
    uint32_t next_blk_len = 0U;

    if (req.magic != OTA_USB_MAGIC) {
        status = OTA_ERR_BAD_MAGIC;
    } else {
        switch (req.cmd) {
            case OTA_CMD_INFO:
                refresh_slot_cache();
                status = OTA_OK;
                break;

            case OTA_CMD_BEGIN: {
                uint32_t sz = req.arg0;
                uint8_t smart = (req.data[0] & OTA_BEGIN_FLAG_SMART) ? 1U : 0U;
                if (sz < (OTA_IMG_META_OFF + sizeof(OtaImageHeader_t)) || sz > OTA_SLOT_SIZE) {
                    status = OTA_ERR_BAD_RANGE;
                    break;
                }
                led_set(1U, 1U);
                if (!smart) {
                    uint32_t erase_len = align_up(sz, 4096U);
                    if (FLASH_ROM_ERASE(OTA_FLASH_PROG(OTA_STAGING_BASE), erase_len) != FLASH_COMPLETE) {
                        status = OTA_ERR_FLASH;
                        break;
                    }
                }
                ota_active = 1U;
                ota_smart = smart;
                ota_expect_size = sz;
                ota_expect_crc = req.arg1;
                ota_written = 0U;
                c_stg_valid = 0U;
                status = OTA_OK;
                break;
            }

            case OTA_CMD_WRITE: {
                uint32_t off = req.arg0;
                uint32_t len = req.arg1;
                if (!ota_active || ota_smart) {
                    status = OTA_ERR_BAD_STATE;
                    break;
                }
                if ((off & (OTA_FLASH_PAGE_BYTES - 1U)) != 0U) {
                    status = OTA_ERR_BAD_ALIGN;
                    break;
                }
                if (len == 0U || len > OTA_FLASH_PAGE_BYTES || off + len > ota_expect_size) {
                    status = OTA_ERR_BAD_RANGE;
                    break;
                }
                uint32_t page[OTA_FLASH_PAGE_BYTES / 4U];
                memset(page, 0xFF, sizeof(page));
                memcpy(page, req.data, len);
                if (FLASH_ROM_WRITE(OTA_FLASH_PROG(OTA_STAGING_BASE + off), page, OTA_FLASH_PAGE_BYTES) !=
                    FLASH_COMPLETE) {
                    status = OTA_ERR_FLASH;
                    break;
                }
                if (memcmp(OTA_FLASH_PTR(OTA_STAGING_BASE + off), req.data, len) != 0) {
                    status = OTA_ERR_FLASH;
                    break;
                }
                if (off + len > ota_written) {
                    ota_written = off + len;
                }
                led_set(1U, (off >> 8) & 1U);
                status = OTA_OK;
                break;
            }

            case OTA_CMD_BLK_BEGIN: {
                uint32_t off = req.arg0;
                uint32_t len = req.arg1;
                if (!ota_active) {
                    status = OTA_ERR_BAD_STATE;
                    break;
                }
                if ((off & (OTA_FLASH_PAGE_BYTES - 1U)) != 0U || (ota_smart && (off & 4095U) != 0U)) {
                    status = OTA_ERR_BAD_ALIGN;
                    break;
                }
                if (len == 0U || len > OTA_BLK_MAX_BYTES || off + len > ota_expect_size) {
                    status = OTA_ERR_BAD_RANGE;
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
                status = OTA_OK;
                break;
            }

            case OTA_CMD_PIPE_BEGIN: {
                uint32_t blk_cnt = req.arg0;
                if (!ota_active) {
                    status = OTA_ERR_BAD_STATE;
                    break;
                }
                if (blk_cnt == 0U || blk_cnt > (OTA_SLOT_SIZE / OTA_BLK_MAX_BYTES)) {
                    status = OTA_ERR_BAD_RANGE;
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
                status = OTA_OK;
                break;
            }

            case OTA_CMD_ECHO: {
                uint32_t len = req.arg0;
                if (len == 0U || len > OTA_BLK_MAX_BYTES) {
                    status = OTA_ERR_BAD_RANGE;
                    break;
                }
                blk_offset = 0U;
                blk_len = len;
                blk_expect_crc = req.arg1;
                blk_seq = req.seq;
                next_rx_mode = 2U;
                next_blk_len = len;
                status = OTA_OK;
                break;
            }

            case OTA_CMD_READ: {
                uint32_t slot = (req.arg0 >> 24) & 0xFFU;
                uint32_t off = req.arg0 & 0x00FFFFFFUL;
                uint32_t len = req.arg1;
                uint32_t base = (slot == 0U)   ? OTA_APP_BASE
                                : (slot == 1U) ? OTA_STAGING_BASE
                                : (slot == 2U) ? OTA_BACKUP_BASE
                                               : 0xFFFFFFFFUL;
                if (base == 0xFFFFFFFFUL || len == 0U || len > OTA_BLK_MAX_BYTES ||
                    off + len > OTA_SLOT_SIZE) {
                    status = OTA_ERR_BAD_RANGE;
                    break;
                }
                memcpy(tx_pkt.data, OTA_FLASH_PTR(base + off), len);
                reply_len = sizeof(OtaUsbRsp_t) + len;
                status = OTA_OK;
                break;
            }

            case OTA_CMD_COMMIT: {
                if (!ota_active || ota_written < ota_expect_size) {
                    status = OTA_ERR_BAD_STATE;
                    break;
                }
                OtaImageHeader_t sh;
                if (!Ota_ValidateSlot(OTA_STAGING_BASE, &sh)) {
                    status = OTA_ERR_HEADER;
                    break;
                }
                if (sh.image_size != ota_expect_size ||
                    (ota_expect_crc != 0U && sh.image_crc32 != ota_expect_crc)) {
                    status = OTA_ERR_CRC;
                    break;
                }
                OtaMeta_t next = g_meta_valid ? g_meta : (OtaMeta_t){0};
                next.state = OTA_STATE_PENDING_INSTALL;
                next.tries_left = OTA_TRIAL_MAX_TRIES;
                next.staging_size = sh.image_size;
                next.staging_crc32 = sh.image_crc32;
                next.last_error = OTA_OK;
                if (!Ota_MetaSave(&next)) {
                    status = OTA_ERR_FLASH;
                    break;
                }
                g_meta = next;
                g_meta_valid = 1U;
                ota_active = 0U;
                ota_smart = 0U;
                c_stg_valid = 1U;
                status = OTA_OK;
                break;
            }

            case OTA_CMD_REBOOT:
                usb_reboot_pending = 1U;
                status = OTA_OK;
                break;

            case OTA_CMD_ROLLBACK: {
                OtaImageHeader_t bh;
                if (!Ota_ValidateSlot(OTA_BACKUP_BASE, &bh)) {
                    status = OTA_ERR_NO_BACKUP;
                    break;
                }
                OtaMeta_t next = g_meta_valid ? g_meta : (OtaMeta_t){0};
                next.state = OTA_STATE_ROLLING_BACK;
                next.backup_size = bh.image_size;
                next.backup_crc32 = bh.image_crc32;
                next.last_error = OTA_OK;
                if (!Ota_MetaSave(&next)) {
                    status = OTA_ERR_FLASH;
                    break;
                }
                g_meta = next;
                g_meta_valid = 1U;
                usb_reboot_pending = 1U;
                status = OTA_OK;
                break;
            }

            case OTA_CMD_ABORT:
                ota_active = 0U;
                ota_smart = 0U;
                ota_written = 0U;
                status = OTA_OK;
                break;

            default:
                status = OTA_ERR_BAD_CMD;
                break;
        }
    }

    fill_status(&tx_pkt.rsp, req.cmd, req.seq, status);
    send_reply(reply_len, next_rx_mode, next_blk_len);
}

/* ==================== Boot Decision State Machine ==================== */
static void run_boot_fsm(void)
{
    uint8_t force_ota = Ota_BkpCheckBootReq(1U);
    if (check_pa0_rescue_low()) {
        force_ota = 1U;
    }

    g_meta_valid = Ota_MetaLoad(&g_meta);
    OtaImageHeader_t app_hdr, stg_hdr, bak_hdr;
    uint8_t app_ok = Ota_ValidateSlot(OTA_APP_BASE, &app_hdr);
    uint8_t stg_ok = Ota_ValidateSlot(OTA_STAGING_BASE, &stg_hdr);
    uint8_t bak_ok = Ota_ValidateSlot(OTA_BACKUP_BASE, &bak_hdr);

    /* 1. Pending or interrupted installation (power-loss-safe). */
    if (g_meta_valid && (g_meta.state == OTA_STATE_PENDING_INSTALL || g_meta.state == OTA_STATE_INSTALLING)) {
        if (stg_ok && stg_hdr.image_size == g_meta.staging_size &&
            stg_hdr.image_crc32 == g_meta.staging_crc32) {
            if (g_meta.state == OTA_STATE_PENDING_INSTALL && app_ok &&
                (!bak_ok || bak_hdr.image_crc32 != app_hdr.image_crc32 ||
                 bak_hdr.image_size != app_hdr.image_size)) {
                if (copy_slot(OTA_BACKUP_BASE, OTA_APP_BASE, app_hdr.image_size)) {
                    bak_ok = Ota_ValidateSlot(OTA_BACKUP_BASE, &bak_hdr);
                    if (bak_ok) {
                        g_meta.backup_size = bak_hdr.image_size;
                        g_meta.backup_crc32 = bak_hdr.image_crc32;
                    }
                }
            }
            g_meta.state = OTA_STATE_INSTALLING;
            (void)Ota_MetaSave(&g_meta);

            if (copy_slot(OTA_APP_BASE, OTA_STAGING_BASE, stg_hdr.image_size) &&
                Ota_ValidateSlot(OTA_APP_BASE, &app_hdr)) {
                g_meta.state = OTA_STATE_TRIAL;
                g_meta.tries_left = OTA_TRIAL_MAX_TRIES;
                g_meta.app_size = app_hdr.image_size;
                g_meta.app_crc32 = app_hdr.image_crc32;
                g_meta.last_error = OTA_OK;
                (void)Ota_MetaSave(&g_meta);
                Ota_BkpSetCrashCount(0U);
                app_ok = 1U;
            } else {
                g_meta.last_error = OTA_ERR_FLASH;
                g_meta.state = bak_ok ? OTA_STATE_ROLLING_BACK : OTA_STATE_CONFIRMED;
                (void)Ota_MetaSave(&g_meta);
                app_ok = Ota_ValidateSlot(OTA_APP_BASE, &app_hdr);
            }
        } else {
            g_meta.last_error = OTA_ERR_CRC;
            g_meta.state = OTA_STATE_CONFIRMED;
            (void)Ota_MetaSave(&g_meta);
        }
    }

    /* 2. Trial boot management (3-strike automatic rollback). */
    if (!force_ota && g_meta_valid && g_meta.state == OTA_STATE_TRIAL) {
        if (app_ok && g_meta.tries_left > 0U) {
            g_meta.tries_left -= 1U;
            (void)Ota_MetaSave(&g_meta);
            jump_to_app(1U);
        } else {
            g_meta.state = OTA_STATE_ROLLING_BACK;
            g_meta.last_error = OTA_ERR_CRC;
            (void)Ota_MetaSave(&g_meta);
        }
    }

    /* 3. Rollback from BACKUP -> APP. */
    if (g_meta_valid && g_meta.state == OTA_STATE_ROLLING_BACK) {
        if (bak_ok && copy_slot(OTA_APP_BASE, OTA_BACKUP_BASE, bak_hdr.image_size) &&
            Ota_ValidateSlot(OTA_APP_BASE, &app_hdr)) {
            g_meta.state = OTA_STATE_CONFIRMED;
            g_meta.tries_left = 0U;
            g_meta.app_size = app_hdr.image_size;
            g_meta.app_crc32 = app_hdr.image_crc32;
            (void)Ota_MetaSave(&g_meta);
            Ota_BkpSetCrashCount(0U);
            app_ok = 1U;
        } else {
            force_ota = 1U;
        }
    }

    /* 4. Normal confirmed boot (including factory first boot with blank META). */
    if (!force_ota && app_ok) {
        uint8_t crashes = Ota_BkpGetCrashCount();
        if (crashes >= OTA_TRIAL_MAX_TRIES) {
            Ota_BkpSetCrashCount(0U);
            force_ota = 1U;
        } else {
            if (!g_meta_valid) {
                OtaMeta_t init = {0};
                init.state = OTA_STATE_CONFIRMED;
                init.app_size = app_hdr.image_size;
                init.app_crc32 = app_hdr.image_crc32;
                if (copy_slot(OTA_BACKUP_BASE, OTA_APP_BASE, app_hdr.image_size) &&
                    Ota_ValidateSlot(OTA_BACKUP_BASE, &bak_hdr)) {
                    init.backup_size = bak_hdr.image_size;
                    init.backup_crc32 = bak_hdr.image_crc32;
                }
                (void)Ota_MetaSave(&init);
            }
            Ota_BkpSetCrashCount((uint8_t)(crashes + 1U));
            jump_to_app(0U);
        }
    }
}

int main(void)
{
    SystemCoreClockUpdate();
    Delay_Init();
    led_init();
    led_set(1U, 0U);

    run_boot_fsm();
    refresh_slot_cache();

    uintptr_t base = scope_clock_init();
    if (base) {
        usbd_desc_register(0, &bl_usb_desc);
        usbd_add_interface(0, &bl_intf);
        usbd_add_endpoint(0, &bl_eps[0]);
        usbd_add_endpoint(0, &bl_eps[1]);
        if (usbd_initialize(0, base, on_usb_event) == 0) {
            NVIC_EnableIRQ(USBHS1_IRQn);
        }
    }

    uint32_t blink = 0U;
    for (;;) {
        if (pipe_ready[pipe_rd_idx] && !usb_tx_busy) {
            handle_pipe_block();
        } else if (usb_blk_ready && !usb_tx_busy) {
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
            Delay_Ms(2);
            usbd_deinitialize(0);
            Delay_Ms(12);
            NVIC_SystemReset();
            for (;;) {
                __NOP();
            }
        }
        if (!ota_active && (++blink & 0xFFFFFUL) == 0U) {
            led_set((blink >> 20) & 1U, usb_configured);
        }
    }
}
