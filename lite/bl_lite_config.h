/* CH32-BL Lite default compile-time profile for resource-constrained MCUs
 * (e.g. STM32F103C8/CB, CH32V203: 64-128 KiB Flash, 16-20 KiB SRAM, 1-2 KiB pages).
 *
 * Include this header before CH32-BL headers (or pass -include bl_lite_config.h)
 * to switch from the default 3-slot v1.3 profile to A/B + Scratch Swap Lite mode.
 * Individual macros may be overridden on the compiler command line or in board config.
 */
#ifndef CH32_BL_LITE_CONFIG_H
#define CH32_BL_LITE_CONFIG_H

/* Storage architecture: Slot A (APP) + Slot B (STAGING/BACKUP) + Scratch Swap. */
#ifndef BL_STORAGE_MODE
#define BL_STORAGE_MODE 1 /* BL_STORAGE_AB_SWAP */
#endif

/* Shrink core I/O buffers from 2x4 KiB (8 KiB) to 2x256 B (512 B). */
#ifndef BL_IO_CHUNK_BYTES
#define BL_IO_CHUNK_BYTES 256U
#endif

/* 16-entry const nibble table: 64 B ROM, 0 B RAM (vs 1 KiB RAM table). */
#ifndef BL_CRC32_MODE
#define BL_CRC32_MODE 1
#endif

/* USB Lite transport defaults:
 * - Disable dual-buffered PIPE_4K (saves 8.2 KiB RAM + code).
 * - Share single RX/TX block buffer (saves 4 KiB RAM).
 * - Keep 4 KiB BLK_BEGIN / READ / CRC_MAP compatibility by default (~8 KiB total RAM). */
#ifndef USB_OTA_ENABLE_PIPE
#define USB_OTA_ENABLE_PIPE 0
#endif

#ifndef USB_OTA_SHARED_BUF
#define USB_OTA_SHARED_BUF 1
#endif

#ifndef USB_OTA_BLK_MAX
#define USB_OTA_BLK_MAX 4096U
#endif

#ifndef USB_OTA_ENABLE_WRITE_256
#define USB_OTA_ENABLE_WRITE_256 1
#endif

#ifndef USB_OTA_ENABLE_ECHO
#define USB_OTA_ENABLE_ECHO 1
#endif

/* UART Lite transport defaults:
 * - 1 KiB max frame payload + shared single RX/TX buffer (~1.1 KiB RAM). */
#ifndef UART_OTA_SHARED_BUF
#define UART_OTA_SHARED_BUF 1
#endif

#ifndef UART_OTA_MAX_PAYLOAD
#define UART_OTA_MAX_PAYLOAD 1024U
#endif

#ifndef UART_OTA_ENABLE_ECHO
#define UART_OTA_ENABLE_ECHO 1
#endif

#endif /* CH32_BL_LITE_CONFIG_H */
