/* STM32F103C8T6 CH32-BL Lite USB Bootloader (~60 lines).
 *
 * Reuses CH32-BL common modules with Lite compile profile (bl_lite_config.h):
 *   - Core boot FSM + A/B Smart Swap: source/bl_core.c + lite/source/bl_swap.c
 *   - Staging session + CRC_MAP:      source/bl_stage.c
 *   - USB OTA1 server (shared 4K):    transports/usb-ota/usb_ota_server.c
 */
#include "f103_bl.h"
#include "bl_core.h"
#include "bl_stage.h"
#include "usb_ota_server.h"

#include <stddef.h>

#define BL_VERSION 0x00010301UL /* v1.3.1 Lite */

extern uintptr_t board_usb_base(void);
extern const struct usb_descriptor bl_usb_desc;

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

    const usb_ota_cfg_t usb_cfg = {
        .stage        = &g_stage,
        .desc         = &bl_usb_desc,
        .usb_base     = board_usb_base(),
        .bl_version   = BL_VERSION,
        .irq_lock     = irq_lock,
        .irq_unlock   = irq_unlock,
        .delay_ms     = f103_bl_delay_ms,
        .system_reset = system_reset,
        .led_set      = NULL
    };
    (void)usb_ota_server_init(&usb_cfg);

    for (;;) {
        usb_ota_server_poll();
    }
}
