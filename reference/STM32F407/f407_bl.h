#ifndef F407_BL_H
#define F407_BL_H
#include "stm32f4xx.h"
#include "bl_core.h"
#include "ota_meta.h"
extern const bl_layout_t f407_bl_layout;
extern const bl_port_ops_t f407_bl_port;
void f407_bl_clock_init(void);
void f407_bl_delay_ms(uint32_t ms);
void f407_bl_delay_us(uint32_t us);
uint32_t f407_bl_get_sysclock(void);
void f407_bl_keep_init(void);
uint32_t f407_bl_keep_get(void);
void f407_bl_keep_set(uint32_t v);
bool f407_bl_boot_request_take(void);
void f407_bl_boot_request_set(void);
bool f407_bl_rescue_pin_low(void);
void f407_bl_trial_watchdog_start(void);
void f407_bl_trial_mark_clear(void);
void f407_bl_jump_to_app(void);
int f407_flash_erase_raw(uint32_t addr, uint32_t len);
int f407_flash_write_raw(uint32_t addr, const void *src, uint32_t len);
#endif
