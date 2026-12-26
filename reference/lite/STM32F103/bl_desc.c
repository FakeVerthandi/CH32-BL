/* Compact WinUSB FS descriptor (USB 2.1 + BOS + MS OS 2.0) for STM32F103 CH32-BL Lite.
 * VID=0xFFFE, BL PID=0x0103, GUID={6D6889B8-293B-4663-BB47-C5DD42360103}.
 */
#include "usbd_core.h"
#include "ota_meta.h"

static const uint8_t bl_device[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_1, 0, 0, 0, OTA_USB_VID, OTA_USB_BL_PID, 0x0103, 1)
};

static const uint8_t bl_fs[] = {
    USB_CONFIG_DESCRIPTOR_INIT(32, 1, 1, USB_CONFIG_BUS_POWERED, 500),
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0, 2, 0xFF, 0x4F, 0x01, 0),
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_OUT, USB_ENDPOINT_TYPE_BULK, 64, 0),
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_IN,  USB_ENDPOINT_TYPE_BULK, 64, 0)
};

/* MS OS 2.0 Descriptor Set (162 bytes): auto-binds Microsoft WinUSB + dedicated GUID. */
static const uint8_t bl_msos2_set[] = {
    /* Set Header Descriptor (10 bytes) */
    10, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x03, 0x06,
    162, 0x00,
    /* Compatible ID Descriptor (20 bytes) */
    20, 0x00, 0x03, 0x00,
    'W', 'I', 'N', 'U', 'S', 'B', 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    /* Registry Property Descriptor (132 bytes): DeviceInterfaceGUIDs */
    132, 0x00, 0x04, 0x00,
    0x07, 0x00,
    42, 0x00,
    'D',0,'e',0,'v',0,'i',0,'c',0,'e',0,'I',0,'n',0,'t',0,'e',0,'r',0,'f',0,'a',0,'c',0,'e',0,'G',0,'U',0,'I',0,'D',0,'s',0, 0,0,
    80, 0x00,
    '{',0,'6',0,'D',0,'6',0,'8',0,'8',0,'9',0,'B',0,'8',0,'-',0,'2',0,'9',0,'3',0,'B',0,'-',0,'4',0,'6',0,'6',0,'3',0,
    '-',0,'B',0,'B',0,'4',0,'7',0,'-',0,'C',0,'5',0,'D',0,'D',0,'4',0,'2',0,'3',0,'6',0,'0',0,'1',0,'0',0,'3',0,'}',0, 0,0, 0,0
};

static const uint8_t bl_msos2_bos[] = {
    0x05, 0x0FU, (uint8_t)(5 + 28), 0x00, 0x01,
    0x1C, 0x10U, 0x05, 0x00,
    0xDF, 0x60, 0xDD, 0xD8, 0x89, 0x45, 0xC7, 0x4C,
    0x9C, 0xD2, 0x65, 0x9D, 0x9E, 0x64, 0x8A, 0x9F,
    0x00, 0x00, 0x03, 0x06,
    (uint8_t)(sizeof(bl_msos2_set) & 0xFFU), (uint8_t)((sizeof(bl_msos2_set) >> 8) & 0xFFU),
    0x18, 0x00
};

static const struct usb_msosv2_descriptor bl_msosv2 = {
    .vendor_code   = 0x18,
    .compat_id     = bl_msos2_set,
    .compat_id_len = sizeof(bl_msos2_set)
};

static const struct usb_bos_descriptor bl_msos2_bosdesc = {
    .string     = bl_msos2_bos,
    .string_len = sizeof(bl_msos2_bos)
};

static const char *const bl_strings[] = {
    "\x09\x04",
    "CH32-BL Lite",
    "STM32F103 USB Bootloader",
    "F103-BL01"
};

static const uint8_t *get_dev(uint8_t speed) { (void)speed; return bl_device; }
static const uint8_t *get_cfg(uint8_t speed) { (void)speed; return bl_fs; }

static const char *get_str(uint8_t speed, uint8_t index)
{
    (void)speed;
    return index < (sizeof(bl_strings) / sizeof(bl_strings[0])) ? bl_strings[index] : NULL;
}

const struct usb_descriptor bl_usb_desc = {
    .device_descriptor_callback = get_dev,
    .config_descriptor_callback = get_cfg,
    .string_descriptor_callback = get_str,
    .msosv2_descriptor          = &bl_msosv2,
    .bos_descriptor             = &bl_msos2_bosdesc
};
