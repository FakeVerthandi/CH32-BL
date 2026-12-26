/* WinUSB FS descriptor (USB 2.1 + BOS + MS OS 2.0) for GD32F303 OTA Bootloader.
 * VID=0xFFFE, BL PID=0x0303, GUID={6D6889B8-293B-4663-BB47-C5DD42360303}.
 */
#include "usbd_core.h"
#include "ota_meta.h"

static const uint8_t bl_device[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_1, 0, 0, 0, OTA_USB_VID, OTA_USB_BL_PID, 0x0100, 1)
};

#define BL_CONFIG(header) \
    header(32, 1, 1, USB_CONFIG_BUS_POWERED, 500), \
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0, 2, 0xFF, 0x4F, 0x01, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_OUT, USB_ENDPOINT_TYPE_BULK, 64, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_IN,  USB_ENDPOINT_TYPE_BULK, 64, 0)

static const uint8_t bl_fs[] = { BL_CONFIG(USB_CONFIG_DESCRIPTOR_INIT) };
static const uint8_t bl_qualifier[] = { USB_DEVICE_QUALIFIER_DESCRIPTOR_INIT(USB_2_0, 0, 0, 0, 1) };

#define BL_OTHER_CONFIG(header) \
    header(32, 1, 1, USB_CONFIG_BUS_POWERED, 500), \
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0, 2, 0xFF, 0x4F, 0x01, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_OUT, USB_ENDPOINT_TYPE_BULK, 512, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_IN,  USB_ENDPOINT_TYPE_BULK, 512, 0)

static const uint8_t bl_other[] = { BL_OTHER_CONFIG(USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT) };

/* MS OS 2.0 Descriptor Set (162 bytes): auto-binds Microsoft WinUSB + dedicated GUID. */
static const uint8_t bl_msos2_set[] = {
    /* Set Header Descriptor (10 bytes) */
    10, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x03, 0x06, /* Windows 8.1+ (0x06030000) */
    162, 0x00,
    /* Compatible ID Descriptor (20 bytes) */
    20, 0x00, 0x03, 0x00,
    'W', 'I', 'N', 'U', 'S', 'B', 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    /* Registry Property Descriptor (132 bytes): DeviceInterfaceGUIDs (REG_MULTI_SZ = 7) */
    132, 0x00, 0x04, 0x00,
    0x07, 0x00,
    42, 0x00,
    'D',0,'e',0,'v',0,'i',0,'c',0,'e',0,'I',0,'n',0,'t',0,'e',0,'r',0,'f',0,'a',0,'c',0,'e',0,'G',0,'U',0,'I',0,'D',0,'s',0, 0,0,
    80, 0x00,
    '{',0,'6',0,'D',0,'6',0,'8',0,'8',0,'9',0,'B',0,'8',0,'-',0,'2',0,'9',0,'3',0,'B',0,'-',0,'4',0,'6',0,'6',0,'3',0,
    '-',0,'B',0,'B',0,'4',0,'7',0,'-',0,'C',0,'5',0,'D',0,'D',0,'4',0,'2',0,'3',0,'6',0,'0',0,'3',0,'0',0,'3',0,'}',0, 0,0, 0,0
};

static const uint8_t bl_msos2_bos[] = {
    /* BOS Descriptor (5 bytes) */
    0x05, 0x0FU, (uint8_t)(5 + 28), 0x00, 0x01,
    /* Platform Capability Descriptor: MS OS 2.0 (28 bytes) */
    0x1C, 0x10U, 0x05, 0x00,
    0xDF, 0x60, 0xDD, 0xD8, 0x89, 0x45, 0xC7, 0x4C,
    0x9C, 0xD2, 0x65, 0x9D, 0x9E, 0x64, 0x8A, 0x9F,
    0x00, 0x00, 0x03, 0x06,
    (uint8_t)(sizeof(bl_msos2_set) & 0xFFU), (uint8_t)((sizeof(bl_msos2_set) >> 8) & 0xFFU),
    0x18, 0x00 /* bMS_VendorCode = 0x18, bAltEnumCode = 0 */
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
    "CH32-BL GD32F303",
    "GD32F303 USB FS Bootloader",
    "G303-BL01"
};

static const uint8_t *get_dev(uint8_t speed) { (void)speed; return bl_device; }
static const uint8_t *get_cfg(uint8_t speed) { (void)speed; return bl_fs; }
static const uint8_t *get_qual(uint8_t speed) { (void)speed; return bl_qualifier; }
static const uint8_t *get_other(uint8_t speed) { (void)speed; return bl_other; }

static const char *get_str(uint8_t speed, uint8_t index)
{
    (void)speed;
    return index < (sizeof(bl_strings) / sizeof(bl_strings[0])) ? bl_strings[index] : NULL;
}

const struct usb_descriptor bl_usb_desc = {
    .device_descriptor_callback         = get_dev,
    .config_descriptor_callback         = get_cfg,
    .string_descriptor_callback         = get_str,
    .device_quality_descriptor_callback = get_qual,
    .other_speed_descriptor_callback    = get_other,
    .msosv2_descriptor                  = &bl_msosv2,
    .bos_descriptor                     = &bl_msos2_bosdesc
};
