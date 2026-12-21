#ifndef CH32_UART_OTA_PROTOCOL_H
#define CH32_UART_OTA_PROTOCOL_H

#include <stdint.h>

#include "../usb-ota/ota_protocol.h"

/* CH32-BL Framed Serial OTA protocol (UART / RS485 / 4G-DTU / TCP stream).
 * Reuses the exact same ch32bl_cmd / ch32bl_status / ch32bl_rsp_t semantics as USB OTA1,
 * wrapped in a variable-length framed packet with IEEE CRC32 protection:
 *
 *   [sof0=0x55][sof1=0xAA][cmd:u8][flags:u8][seq:u16][arg0:u32][arg1:u32][payload_len:u16]
 *   [payload: 0..UART_OTA_MAX_PAYLOAD bytes]
 *   [frame_crc32: u32 over header(16B) + payload]
 *
 * Response frame uses the same 16B header (flags = low 8 bits of status),
 * payload = ch32bl_rsp_t (64B) + optional trailing data (READ / CRC_MAP),
 * followed by 4B IEEE CRC32.
 */

#define UART_OTA_SOF0        0x55U
#define UART_OTA_SOF1        0xAAU
#define UART_OTA_HDR_BYTES   16U
#define UART_OTA_CRC_BYTES   4U

#ifndef UART_OTA_MAX_PAYLOAD
#define UART_OTA_MAX_PAYLOAD 4096U
#endif

typedef struct __attribute__((packed, aligned(4))) {
    uint8_t  sof0;
    uint8_t  sof1;
    uint8_t  cmd;
    uint8_t  flags;
    uint16_t seq;
    uint32_t arg0;
    uint32_t arg1;
    uint16_t payload_len;
} uart_ota_hdr_t;
_Static_assert(sizeof(uart_ota_hdr_t) == UART_OTA_HDR_BYTES, "uart_ota_hdr_t size");

#endif /* CH32_UART_OTA_PROTOCOL_H */
