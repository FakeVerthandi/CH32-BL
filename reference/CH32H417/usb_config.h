/* CherryUSB configuration for CH32H417 32 KiB XIP USBFS WinUSB Bootloader. */
#ifndef H417_BL_USB_CONFIG_H_
#define H417_BL_USB_CONFIG_H_

#define CONFIG_H417_BL_USBFS
#define CONFIG_USBDEV_MAX_BUS             1
#define CONFIG_USBDEV_MAX_INTERFACES      1
#define CONFIG_USBDEV_REQUEST_BUFFER_LEN  256
#define CONFIG_USBDEV_EP_NUM              8   /* Required by cherryusb_port_ch32h417_usbfs/usb_dc_usbfs.c */
#define CONFIG_USB_ALIGN_SIZE             4
#define CONFIG_USB_PRINTF(...)            ((void)0)
#define CONFIG_USB_DBG_LEVEL              0
#define USB_NOCACHE_RAM_SECTION

#endif /* H417_BL_USB_CONFIG_H_ */
