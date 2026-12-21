#ifndef CH32_USB_OTA_SERVER_H
#define CH32_USB_OTA_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#include "bl_stage.h"

struct usb_descriptor;

typedef struct usb_ota_cfg {
    bl_stage_t *stage;
    const struct usb_descriptor *desc;
    uintptr_t usb_base;
    uint32_t bl_version;

    uint32_t (*irq_lock)(void);
    void (*irq_unlock)(uint32_t key);
    void (*delay_ms)(uint32_t ms);
    void (*system_reset)(void);
    void (*led_set)(uint8_t a, uint8_t b); /* Optional; may be NULL. */
} usb_ota_cfg_t;

bool usb_ota_server_init(const usb_ota_cfg_t *cfg);
void usb_ota_server_poll(void);
void usb_ota_server_deinit(void);
bool usb_ota_server_is_configured(void);

#endif /* CH32_USB_OTA_SERVER_H */
