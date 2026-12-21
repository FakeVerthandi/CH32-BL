/* CH585 OTA demo APP image descriptor at APP_BASE + 0x200 (.app_meta).
 * image_size / image_crc32 are sealed post-link by tools/pack_ota.py. */
#include "ota_meta.h"

#ifndef OTA_FW_VERSION
#define OTA_FW_VERSION 0x01000100UL
#endif
#ifndef OTA_TARGET_NAME
#define OTA_TARGET_NAME "CH585_USBHS"
#endif

const OtaImageHeader_t g_app_meta __attribute__((section(".app_meta"), used)) = {
    .magic = OTA_IMG_MAGIC,
    .fmt_ver = OTA_IMG_FMT_VER,
    .app_base = OTA_APP_BASE,
    .image_size = 0U,
    .image_crc32 = 0U,
    .fw_version = OTA_FW_VERSION,
    .flags = 0U,
    .reserved = 0U,
    .target = OTA_TARGET_NAME,
};
