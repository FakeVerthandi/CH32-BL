/* WinUSB FS descriptor for STM32F407 OTA Bootloader. VID=0xFFFE, BL PID=0x0408. */
#include "usbd_core.h"
#include "ota_meta.h"
#ifndef WCID_VENDOR_CODE
#define WCID_VENDOR_CODE 0x17
#endif

static const uint8_t bl_device[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_1, 0, 0, 0, 0xFFFE, 0x0408, 0x0100, 1)
};

#define BL_CONFIG(header) \
    header(32, 1, 1, USB_CONFIG_BUS_POWERED, 500), \
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0, 2, 0xff, 0x4F, 0x01, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_OUT, USB_ENDPOINT_TYPE_BULK, 64, 0), \
    USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_IN,  USB_ENDPOINT_TYPE_BULK, 64, 1)

static const uint8_t bl_fs[] = { BL_CONFIG(USB_CONFIG_DESCRIPTOR_INIT) };
static const uint8_t bl_qualifier[] = { USB_DEVICE_QUALIFIER_DESCRIPTOR_INIT(USB_2_0, 0, 0, 0, 1) };
#define BL_OTHER_CONFIG(header) header(32, 1, 1, USB_CONFIG_BUS_POWERED, 500), USB_INTERFACE_DESCRIPTOR_INIT(0, 0, 2, 0xff, 0x4F, 0x01, 0), USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_OUT, USB_ENDPOINT_TYPE_BULK, 512, 0), USB_ENDPOINT_DESCRIPTOR_INIT(OTA_USB_EP_IN, USB_ENDPOINT_TYPE_BULK, 512, 1)
static const uint8_t bl_other[] = { BL_OTHER_CONFIG(USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT) };

 const uint8_t bl_wcid_msos_string[18]  = {
    ///////////////////////////////////////
    /// MS OS string descriptor
    ///////////////////////////////////////
    0x12,                       /* bLength */
    USB_DESCRIPTOR_TYPE_STRING, /* bDescriptorType */
    /* MSFT100 */
    'M', 0x00, 'S', 0x00, 'F', 0x00, 'T', 0x00, /* wcChar_7 */
    '1', 0x00, '0', 0x00, '0', 0x00,            /* wcChar_7 */
    WCID_VENDOR_CODE,                           /* bVendorCode */
    0x00,                                       /* bReserved */
};
 const uint8_t bl_wcid_compat_id[40]  = {
    ///////////////////////////////////////
    /// WCID descriptor
    ///////////////////////////////////////
    0x28, 0x00, 0x00, 0x00,                   /* dwLength */
    0x00, 0x01,                               /* bcdVersion */
    0x04, 0x00,                               /* wIndex */
    0x01,                                     /* bCount */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* bReserved_7 */

    ///////////////////////////////////////
    /// WCID function descriptor
    ///////////////////////////////////////
    0x00, /* bFirstInterfaceNumber */
    0x01, /* bReserved */
    /* WINUSB */
    'W', 'I', 'N', 'U', 'S', 'B', 0x00, 0x00, /* cCID_8 */
    /*  */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* cSubCID_8 */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00,             /* bReserved_6 */
};
 const uint8_t bl_winusb_if0_properties [142]  = {
  ///////////////////////////////////////
  /// WCID property descriptor
  ///////////////////////////////////////
  0x8e, 0x00, 0x00, 0x00,                           /* dwLength */
  0x00, 0x01,                                       /* bcdVersion */
  0x05, 0x00,                                       /* wIndex */
  0x01, 0x00,                                       /* wCount */

  ///////////////////////////////////////
  /// registry propter descriptor
  ///////////////////////////////////////
  0x84, 0x00, 0x00, 0x00,                           /* dwSize */
  0x01, 0x00, 0x00, 0x00,                           /* dwPropertyDataType */
  0x28, 0x00,                                       /* wPropertyNameLength */
  /* DeviceInterfaceGUID */
  'D', 0x00, 'e', 0x00, 'v', 0x00, 'i', 0x00,       /* wcName_20 */
  'c', 0x00, 'e', 0x00, 'I', 0x00, 'n', 0x00,       /* wcName_20 */
  't', 0x00, 'e', 0x00, 'r', 0x00, 'f', 0x00,       /* wcName_20 */
  'a', 0x00, 'c', 0x00, 'e', 0x00, 'G', 0x00,       /* wcName_20 */
  'U', 0x00, 'I', 0x00, 'D', 0x00, 0x00, 0x00,      /* wcName_20 */
  0x4e, 0x00, 0x00, 0x00,                           /* dwPropertyDataLength */
  /* {1D4B2365-4749-48EA-B38A-7C6FDDDD7E26} */
  '{', 0x00, '1', 0x00, 'D', 0x00, '4', 0x00,       /* wcData_39 */
  'B', 0x00, '2', 0x00, '3', 0x00, '6', 0x00,       /* wcData_39 */
  '5', 0x00, '-', 0x00, '4', 0x00, '7', 0x00,       /* wcData_39 */
  '4', 0x00, '9', 0x00, '-', 0x00, '4', 0x00,       /* wcData_39 */
  '8', 0x00, 'E', 0x00, 'A', 0x00, '-', 0x00,       /* wcData_39 */
  'B', 0x00, '3', 0x00, '8', 0x00, 'A', 0x00,       /* wcData_39 */
  '-', 0x00, '7', 0x00, 'C', 0x00, '6', 0x00,       /* wcData_39 */
  'F', 0x00, 'D', 0x00, 'D', 0x00, 'D', 0x00,       /* wcData_39 */
  'D', 0x00, '7', 0x00, 'E', 0x00, '2', 0x00,       /* wcData_39 */
  '6', 0x00, '}', 0x00, 0x00, 0x00,                 /* wcData_39 */
};
static const uint8_t *bl_wcid_comp_id_property[] = { bl_winusb_if0_properties };

static struct usb_msosv1_descriptor bl_msosv1 = {
    .string = bl_wcid_msos_string,
    .vendor_code = 0x17,
    .compat_id = bl_wcid_compat_id,
    .comp_id_property = bl_wcid_comp_id_property
};

static const uint8_t bl_msos2_set[] = {
    ((10) & 0xFF), (((10) >> 8) & 0xFF), ((0x00) & 0xFF), (((0x00) >> 8) & 0xFF), ((0x06030000) & 0xFF), (((0x06030000) >> 8) & 0xFF), (((0x06030000) >> 16) & 0xFF), (((0x06030000) >> 24) & 0xFF), ((162) & 0xFF), (((162) >> 8) & 0xFF),
    ((20) & 0xFF), (((20) >> 8) & 0xFF), ((0x03) & 0xFF), (((0x03) >> 8) & 0xFF),
    'W','I','N','U','S','B',0,0, 0,0,0,0,0,0,0,0,
    ((132) & 0xFF), (((132) >> 8) & 0xFF), ((0x04) & 0xFF), (((0x04) >> 8) & 0xFF),
    ((0x07) & 0xFF), (((0x07) >> 8) & 0xFF), ((42) & 0xFF), (((42) >> 8) & 0xFF),
    'D',0,'e',0,'v',0,'i',0,'c',0,'e',0,'I',0,'n',0,'t',0,'e',0,'r',0,'f',0,'a',0,'c',0,'e',0,'G',0,'U',0,'I',0,'D',0,'s',0,0,0,
    ((80) & 0xFF), (((80) >> 8) & 0xFF),
    '{',0,'6',0,'D',0,'6',0,'8',0,'8',0,'9',0,'B',0,'8',0,'-',0,'2',0,'9',0,'3',0,'B',0,'-',0,'4',0,'6',0,'6',0,'3',0,
    '-',0,'B',0,'B',0,'4',0,'7',0,'-',0,'C',0,'5',0,'D',0,'D',0,'4',0,'2',0,'3',0,'6',0,'0',0,'5',0,'8',0,'6',0,'}',0,0,0,0,0
};
static const uint8_t bl_msos2_bos[] = {
    0x05, 0x0FU, ((5 + 28) & 0xFF), (((5 + 28) >> 8) & 0xFF), 1,
    0x1C, 0x10U, 5, 0x00, 0xDF, 0x60, 0xDD, 0xD8, 0x89, 0x45, 0xC7, 0x4C, 0x9C, 0xD2, 0x65, 0x9D, 0x9E, 0x64, 0x8A, 0x9F, ((0x06030000) & 0xFF), (((0x06030000) >> 8) & 0xFF), (((0x06030000) >> 16) & 0xFF), (((0x06030000) >> 24) & 0xFF), ((sizeof(bl_msos2_set)) & 0xFF), (((sizeof(bl_msos2_set)) >> 8) & 0xFF), 0x18, 0x00
};
static const struct usb_msosv2_descriptor bl_msosv2 = { .vendor_code = 0x18, .compat_id = bl_msos2_set, .compat_id_len = sizeof(bl_msos2_set) };
static const struct usb_bos_descriptor bl_msos2_bosdesc = { .string = bl_msos2_bos, .string_len = sizeof(bl_msos2_bos) };

static const char *const bl_strings[] = {
    "\x09\x04", "LCSC SkyStar STM32F407", "STM32F407 USB FS Bootloader", "F407-BL03"
};

static const uint8_t *get_dev(uint8_t speed) { (void)speed; return bl_device; }
static const uint8_t *get_cfg(uint8_t speed) { (void)speed; return bl_fs; }
static const uint8_t *get_qual(uint8_t speed) { (void)speed; return bl_qualifier; }
static const uint8_t *get_other(uint8_t speed) { (void)speed; return bl_other; }
static const char *get_str(uint8_t speed, uint8_t index)
{ (void)speed; return index < (sizeof(bl_strings)/sizeof(bl_strings[0])) ? bl_strings[index] : NULL; }

const struct usb_descriptor bl_usb_desc = {
    .device_descriptor_callback = get_dev,
    .config_descriptor_callback = get_cfg,
    .string_descriptor_callback = get_str,
    .device_quality_descriptor_callback = get_qual,
    .other_speed_descriptor_callback = get_other,
    .msosv2_descriptor = &bl_msosv2,
    .bos_descriptor = &bl_msos2_bosdesc
};
