#ifndef GD32_BL_H
#define GD32_BL_H

#include "gd32f30x.h"
#include "bl_core.h"
#include "ota_meta.h"

/* Fixed-address BL API table at 0x08000200 so APPs never depend on link addresses. */
#define GD32_BL_API_ADDR   0x08000200UL
#define GD32_BL_API_MAGIC  0x4C423347UL /* "G3BL" */

typedef struct {
    uint32_t magic;
    uint32_t version;
    void (*confirm_boot_if_trial)(void);
    void (*reboot_to_bootloader)(void);
} gd32_bl_api_t;

extern const bl_layout_t gd32_bl_layout;
extern const bl_port_ops_t gd32_bl_port;

void gd32_bl_clock_init(void);
void gd32_bl_delay_ms(uint32_t ms);
void gd32_bl_delay_us(uint32_t us);
uint32_t gd32_bl_get_sysclock(void);

void gd32_bl_keep_init(void);
uint16_t gd32_bl_keep_get(void);
void gd32_bl_keep_set(uint16_t v);

bool gd32_bl_boot_request_take(void);
void gd32_bl_boot_request_set(void);
bool gd32_bl_rescue_pin_low(void);
void gd32_bl_trial_watchdog_start(void);
void gd32_bl_trial_mark_clear(void);
void gd32_bl_jump_to_app(void);

int gd32_flash_erase_raw(uint32_t addr, uint32_t len);
int gd32_flash_write_raw(uint32_t addr, const void *src, uint32_t len);

#endif /* GD32_BL_H */
