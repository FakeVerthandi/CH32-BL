#ifndef BL618_BL_H_
#define BL618_BL_H_

#include <stdbool.h>
#include <stdint.h>
#include "bl_port.h"
#include "bl_stage.h"

void bl618_early_init(void);
void bl618_board_init(void);
void bl618_reboot(void);
void bl618_delay_ms(uint32_t ms);
void bl618_wdt_stop(void);

#ifndef BL618_APP_BUILD
const bl_layout_t   *bl618_bl_get_layout(void);
const bl_port_ops_t *bl618_bl_get_ops(void);

void bl618_uart_deinit(void);
void bl618_uart_flush_tx(void);
void bl618_uart_ota_init(bl_stage_t *stage);
void bl618_uart_ota_poll(void);
#else
bool Ota_ConfirmBootIfTrial(void);
void Ota_RebootToBootloader(void);
#endif

#endif /* BL618_BL_H_ */
