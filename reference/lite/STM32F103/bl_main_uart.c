/* STM32F103C8T6 CH32-BL Lite UART Bootloader (~40 lines). */
#include "f103_bl.h"
#include "bl_core.h"
#include "bl_stage.h"
#include "uart_ota_server.h"

#include <stddef.h>

#define BL_VERSION 0x00010301UL /* v1.3.1 Lite */

extern void f103_uart_init(void);
extern void f103_uart_deinit(void);
extern bool f103_uart_rx_pop(uint8_t *byte_out);
extern void f103_uart_tx_write(const uint8_t *buf, uint32_t len);

static bl_stage_t g_stage;

static void system_reset(void)
{
    f103_uart_deinit();
    NVIC_SystemReset();
    for (;;) {
        __NOP();
    }
}

int main(void)
{
    SystemCoreClock = 72000000UL;
    f103_bl_keep_init();

    if (bl_core_boot(&f103_bl_layout, &f103_bl_port)) {
        for (;;) {
            __NOP();
        }
    }

    bl_stage_init(&g_stage, &f103_bl_layout, &f103_bl_port);
    f103_uart_init();

    const uart_ota_cfg_t uart_cfg = {
        .stage         = &g_stage,
        .bl_version    = BL_VERSION,
        .rx_pop        = f103_uart_rx_pop,
        .tx_write      = f103_uart_tx_write,
        .before_reboot = NULL,
        .delay_ms      = f103_bl_delay_ms,
        .system_reset  = system_reset
    };
    uart_ota_server_init(&uart_cfg);

    for (;;) {
        uart_ota_server_poll();
    }
}
