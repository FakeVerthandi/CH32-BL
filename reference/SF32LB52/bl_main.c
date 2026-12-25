#include "sf32_bl.h"
#include "bl_core.h"
#include "bl_stage.h"
#include "register.h"

static bl_stage_t g_stage;

int main(void)
{
    /* Relocate VTOR to SRAM so interrupts never fetch from XIP Flash during erase/write */
    sf32_bl_relocate_vtor_to_sram();
    sf32_bl_board_init();

    const bl_layout_t *layout = sf32_bl_get_layout();
    const bl_port_ops_t *ops  = sf32_bl_get_ops();

    /* Public core boot FSM: install, resume, trial, rollback, or jump to APP */
    if (bl_core_boot(layout, ops)) {
        for (;;) {
            __NOP();
        }
    }

    /* Stay in BL: start transport-agnostic staging session + 1 Mbps CH340 UART server */
    bl_stage_init(&g_stage, layout, ops);
    sf32_uart_ota_init(&g_stage);
    __enable_irq();

    for (;;) {
        sf32_uart_ota_poll();
    }
}
