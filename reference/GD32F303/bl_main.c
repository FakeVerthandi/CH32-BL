/* GD32F303VET6 Dual-Transport Bootloader v1.2 (USB FS WinUSB + USART0 Framed Serial).
 *
 * Thin glue (~75 lines):
 *   - Core boot FSM:     CH32-BL/source/bl_core.c (unmodified)
 *   - Staging session:   CH32-BL/source/bl_stage.c (transport-agnostic)
 *   - USB OTA1 server:   CH32-BL/transports/usb-ota/usb_ota_server.c
 *   - UART OTA server:   CH32-BL/transports/uart-ota/uart_ota_server.c
 */
#include "gd32_bl.h"
#include "bl_core.h"
#include "bl_stage.h"
#include <stddef.h>
#undef BIT
#include "usb_ota_server.h"
#include "uart_ota_server.h"

#define BL_VERSION 0x00010200UL /* v1.2 */

extern uintptr_t board_usb_base(void);
extern const struct usb_descriptor bl_usb_desc;
extern void gd32_uart_init(void);
extern void gd32_uart_deinit(void);
extern bool gd32_uart_rx_pop(uint8_t *byte_out);
extern void gd32_uart_tx_write(const uint8_t *buf, uint32_t len);

static bl_stage_t g_stage;

static uint32_t irq_lock(void)
{
    uint32_t pm = __get_PRIMASK();
    __disable_irq();
    __DSB();
    return pm;
}

static void irq_unlock(uint32_t pm)
{
    __DSB();
    __set_PRIMASK(pm);
}

static void system_reset(void)
{
    gd32_uart_deinit();
    NVIC_SystemReset();
    for (;;) {
        __NOP();
    }
}

static void uart_before_reboot(void)
{
    usb_ota_server_deinit();
}

int main(void)
{
    /* Restore SystemCoreClock after C runtime .data initialization. */
    SystemCoreClock = 120000000UL;
    gd32_bl_keep_init();

    if (bl_core_boot(&gd32_bl_layout, &gd32_bl_port)) {
        for (;;) {
            __NOP();
        }
    }

    bl_stage_init(&g_stage, &gd32_bl_layout, &gd32_bl_port);

    const usb_ota_cfg_t usb_cfg = {
        .stage        = &g_stage,
        .desc         = &bl_usb_desc,
        .usb_base     = board_usb_base(),
        .bl_version   = BL_VERSION,
        .irq_lock     = irq_lock,
        .irq_unlock   = irq_unlock,
        .delay_ms     = gd32_bl_delay_ms,
        .system_reset = system_reset,
        .led_set      = NULL
    };
    (void)usb_ota_server_init(&usb_cfg);

    gd32_uart_init();
    const uart_ota_cfg_t uart_cfg = {
        .stage         = &g_stage,
        .bl_version    = BL_VERSION,
        .rx_pop        = gd32_uart_rx_pop,
        .tx_write      = gd32_uart_tx_write,
        .before_reboot = uart_before_reboot,
        .delay_ms      = gd32_bl_delay_ms,
        .system_reset  = system_reset
    };
    uart_ota_server_init(&uart_cfg);

    for (;;) {
        usb_ota_server_poll();
        uart_ota_server_poll();
    }
}
