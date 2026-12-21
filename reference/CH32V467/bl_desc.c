/* WinUSB HS/FS descriptor for CH32V467 USB1 OTA Bootloader (VID=0xFFFE, PID=0x0468). */
#include "usbd_core.h"
#include "ota_meta.h"

// clang-format off
static const uint8_t bl_device[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_1, 0, 0, 0, 0xFFFE, 0x0468, 0x0100, 1)
};
static const uint8_t bl_qualifier[] = {
    USB_DEVICE_QUALIFIER_DESCRIPTOR_INIT(USB_2_1, 0, 0, 0, 1)
};

#define BL_CONFIG(header, mps) \
    header(32, 1, 1, USB_CONFIG_BUS_POWERED, 500), \
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0, 2, 0xff, 0x4F, 0x01, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_OUT, USB_ENDPOINT_TYPE_BULK, mps, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_IN,  USB_ENDPOINT_TYPE_BULK, mps, 0)

static const uint8_t bl_hs[] = { BL_CONFIG(USB_CONFIG_DESCRIPTOR_INIT, 512) };
static const uint8_t bl_fs[] = { BL_CONFIG(USB_CONFIG_DESCRIPTOR_INIT, 64) };
static const uint8_t bl_other_hs[] = { BL_CONFIG(USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT, 64) };
static const uint8_t bl_other_fs[] = { BL_CONFIG(USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT, 512) };

/* MS OS 2.0 WinUSB auto-driver descriptor with dedicated BL interface GUID:
 * {6D6889B8-293B-4663-BB47-C5DD42360468} */
static const uint8_t bl_ms[] = {
    USB_MSOSV2_COMP_ID_SET_HEADER_DESCRIPTOR_INIT(162),
    WBVAL(20), WBVAL(WINUSB_FEATURE_COMPATIBLE_ID_TYPE),
    'W','I','N','U','S','B',0,0, 0,0,0,0,0,0,0,0,
    WBVAL(132), WBVAL(WINUSB_FEATURE_REG_PROPERTY_TYPE),
    WBVAL(WINUSB_PROP_DATA_TYPE_REG_MULTI_SZ), WBVAL(42),
    'D',0,'e',0,'v',0,'i',0,'c',0,'e',0,'I',0,'n',0,'t',0,'e',0,'r',0,'f',0,'a',0,'c',0,'e',0,'G',0,'U',0,'I',0,'D',0,'s',0,0,0,
    WBVAL(80),
    '{',0,'6',0,'D',0,'6',0,'8',0,'8',0,'9',0,'B',0,'8',0,'-',0,'2',0,'9',0,'3',0,'B',0,'-',0,'4',0,'6',0,'6',0,'3',0,
    '-',0,'B',0,'B',0,'4',0,'7',0,'-',0,'C',0,'5',0,'D',0,'D',0,'4',0,'2',0,'3',0,'6',0,'0',0,'4',0,'6',0,'8',0,'}',0,0,0,0,0
};
_Static_assert(sizeof(bl_ms) == 162U && sizeof(bl_hs) == 32U, "BL USB descriptor length");

static const uint8_t bl_bos[] = {
    USB_BOS_HEADER_DESCRIPTOR_INIT(5 + USB_BOS_CAP_PLATFORM_WINUSB_DESCRIPTOR_LEN, 1),
    USB_BOS_CAP_PLATFORM_WINUSB_DESCRIPTOR_INIT(0x18, sizeof(bl_ms))
};
static const struct usb_msosv2_descriptor bl_os = {
    .vendor_code = 0x18, .compat_id = bl_ms, .compat_id_len = sizeof(bl_ms)
};
static const struct usb_bos_descriptor bl_caps = {
    .string = bl_bos, .string_len = sizeof(bl_bos)
};

static const char *const bl_strings[] = {
    "\x09\x04", "Petros Lab", "CH32V467 USB1 Bootloader", "SCOPE467-BL01"
};
// clang-format on

static const uint8_t *get_dev(uint8_t speed)
{
    (void)speed;
    return bl_device;
}
static const uint8_t *get_qual(uint8_t speed)
{
    (void)speed;
    return bl_qualifier;
}
static const uint8_t *get_cfg(uint8_t speed)
{
    return speed == USB_SPEED_HIGH ? bl_hs : bl_fs;
}
static const uint8_t *get_other(uint8_t speed)
{
    return speed == USB_SPEED_HIGH ? bl_other_hs : bl_other_fs;
}
static const char *get_str(uint8_t speed, uint8_t index)
{
    (void)speed;
    return index < (sizeof(bl_strings) / sizeof(bl_strings[0])) ? bl_strings[index] : NULL;
}

const struct usb_descriptor bl_usb_desc = {
    .device_descriptor_callback = get_dev,
    .config_descriptor_callback = get_cfg,
    .device_quality_descriptor_callback = get_qual,
    .other_speed_descriptor_callback = get_other,
    .string_descriptor_callback = get_str,
    .msosv2_descriptor = &bl_os,
    .bos_descriptor = &bl_caps,
};
