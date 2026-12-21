#include "ota_meta.h"
#ifndef FW_VERSION
#define FW_VERSION 0x00010001UL
#endif
#ifndef FW_TARGET
#define FW_TARGET "CH32V307VCT6_USBHS"
#endif
const OtaImageHeader_t app_image __attribute__((section(".app_meta"), used)) = {
    .magic=OTA_IMG_MAGIC, .fmt_ver=OTA_IMG_FMT_VER, .app_base=OTA_APP_BASE,
    .fw_version=FW_VERSION, .target=FW_TARGET
};
