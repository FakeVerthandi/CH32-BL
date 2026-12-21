#include "ch585_usb_compat.h"
#include "ota_meta.h"
#include <string.h>
#include <stdio.h>

extern const struct usb_descriptor app_usb_desc;
extern uintptr_t board_usb_base(void);
static uint8_t rx[512] __attribute__((aligned(4)));
static uint8_t tx[1024] __attribute__((aligned(4)));
static volatile uint8_t ready, configured, reset_pending, sent;
static struct usbd_interface intf;

static void arm(void)
{
    if (configured) usbd_ep_start_read(0, OTA_USB_EP_OUT, rx, sizeof(rx));
}

static void event(uint8_t bus, uint8_t ev)
{
    if (ev == USBD_EVENT_CONFIGURED || ev == USBD_EVENT_RESET ||
        ev == USBD_EVENT_DISCONNECTED || ev == USBD_EVENT_DEINIT) {
        configured = (ev == USBD_EVENT_CONFIGURED);
        ready = reset_pending = sent = 0;
        arm();
    }
}

static void received(uint8_t bus, uint8_t ep, uint32_t len)
{
    if (len == sizeof(rx)) ready = 1;
    else arm();
}

static void replied(uint8_t bus, uint8_t ep, uint32_t len)
{
    if (reset_pending) sent = 1;
    else arm();
}

static struct usbd_endpoint out_ep = {.ep_addr=OTA_USB_EP_OUT, .ep_cb=received};
static struct usbd_endpoint in_ep = {.ep_addr=OTA_USB_EP_IN, .ep_cb=replied};

#include "ota_service.h"

void OtaUsb_Init(void)
{
    /* Flag layout/magic and callback flow are shared with the CH32 OTA framework. */
    /* Confirm trial boot before enabling USBHS so a confirmed trial performs one
     * clean soft reset (stopping trial IWDG) without double USB enumeration. */
    Ota_ConfirmBootIfTrial();

    usbd_desc_register(0, &app_usb_desc);
    usbd_add_interface(0, &intf);
    usbd_add_endpoint(0, &out_ep);
    usbd_add_endpoint(0, &in_ep);
    if (usbd_initialize(0, board_usb_base(), event) != 0) for (;;) __nop();
    PFIC_EnableIRQ(USB2_DEVICE_IRQn);
}

void OtaUsb_Poll(void)
{
    const volatile OtaImageHeader_t *img =
        (const volatile OtaImageHeader_t *)(OTA_APP_BASE + OTA_IMG_META_OFF);
    if (sent) {
        DelayMs(3);
        usbd_deinitialize(0);
        DelayMs(20);
        Ota_RebootToBootloader();
    }
    if (!ready) return;
    ready = 0;
    memset(tx, 0, sizeof(tx));
    memcpy(tx, rx, 4);
    rx[511] = 0;
    char *reply = (char *)(tx + 4);
    if (!strcmp((char *)rx+4, "USB_BOOT")) {
        reset_pending = 1;
        strcpy(reply, "{\"ok\":1,\"boot\":1}");
    } else if (!strcmp((char *)rx+4, "USB_STATS")) {
        snprintf(reply, sizeof(tx)-4, "{\"ota\":1,\"fw_version\":%lu,\"image_crc32\":%lu,\"hs\":%u,\"hclk\":%lu}",
            (unsigned long)img->fw_version, (unsigned long)img->image_crc32,
            (unsigned)(usbd_get_port_speed(0) == USB_SPEED_HIGH), (unsigned long)GetSysClock());
    } else strcpy(reply, "{\"ok\":0}");
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if (usbd_ep_start_write(0, OTA_USB_EP_IN, tx, sizeof(tx))) {
        reset_pending = 0;
        arm();
    }
}
