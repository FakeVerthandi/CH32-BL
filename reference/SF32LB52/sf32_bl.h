#ifndef SF32_BL_H
#define SF32_BL_H

#include <stdbool.h>
#include <stdint.h>
#include "bl_port.h"
#include "bl_stage.h"

struct chry_norflash;
void sf32_mpi1_configure_xip(const struct chry_norflash *nor);

void sf32_bl_board_init(void);
void sf32_bl_relocate_vtor_to_sram(void);
void sf32_bl_reboot(void);
void sf32_bl_delay_ms(uint32_t ms);
void sf32_bl_wdt_stop(void);

#ifndef SF32_APP_BUILD
const bl_layout_t *sf32_bl_get_layout(void);
const bl_port_ops_t *sf32_bl_get_ops(void);

/* USART1 (CH340) transport glue */
void sf32_uart_deinit(void);
void sf32_uart_flush_tx(void);
void sf32_uart_ota_init(bl_stage_t *stage);
void sf32_uart_ota_poll(void);
#else
/* APP-side helpers (implemented in sf32_bl_port.c) */
bool Ota_ConfirmBootIfTrial(void);
void Ota_RebootToBootloader(void);
#endif

#endif /* SF32_BL_H */
