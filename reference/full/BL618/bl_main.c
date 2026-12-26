/* BL618 (Ai-M61-32S) CH32-BL Bootloader 主入口。
 *
 * 复用公共 bl_core.c + bl_stage.c + uart_ota_server.c，
 * 通过板载 CH340（UART0 GPIO21/22 @ 1 Mbps）提供全链路 OTA 服务。
 */
#include "bl_core.h"
#include "bl_stage.h"
#include "bl618_bl.h"

static bl_stage_t g_stage;

int main(void)
{
    bl618_board_init();

    const bl_layout_t *layout = bl618_bl_get_layout();
    const bl_port_ops_t *ops  = bl618_bl_get_ops();

    /* 启动决策状态机：安装 / 备份 / 掉电续装 / 试跑 / 回滚 / 跳转 APP */
    (void)bl_core_boot(layout, ops);

    /* 停留在 Bootloader：进入 1 Mbps UART OTA 服务循环 */
    bl_stage_init(&g_stage, layout, ops);
    bl618_uart_ota_init(&g_stage);

    for (;;) {
        bl618_uart_ota_poll();
    }
}
