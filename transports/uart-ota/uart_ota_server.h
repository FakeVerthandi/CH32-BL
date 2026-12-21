#ifndef CH32_UART_OTA_SERVER_H
#define CH32_UART_OTA_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#include "bl_stage.h"

typedef struct uart_ota_cfg {
    bl_stage_t *stage;
    uint32_t bl_version;

    /* Non-blocking single-byte pop from UART RX ring buffer; returns false when empty. */
    bool (*rx_pop)(uint8_t *byte_out);
    /* Blocking transmit of complete response frame. */
    void (*tx_write)(const uint8_t *buf, uint32_t len);
    /* Optional hook invoked right before system_reset (e.g. deinit USB if dual-transport). */
    void (*before_reboot)(void);
    void (*delay_ms)(uint32_t ms);
    void (*system_reset)(void);
} uart_ota_cfg_t;

void uart_ota_server_init(const uart_ota_cfg_t *cfg);
void uart_ota_server_poll(void);

#endif /* CH32_UART_OTA_SERVER_H */
