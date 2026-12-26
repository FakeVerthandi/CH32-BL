#ifndef F103_BL_H
#define F103_BL_H

#include <stdbool.h>
#include <stdint.h>

#include "stm32f10x.h"
#include "bl_port.h"
#include "ota_meta.h"

#define F103_USB_BASE        (APB1PERIPH_BASE + 0x5C00UL) /* 0x40005C00 */
#define F103_BL_API_ADDR     0x08000200UL
#define F103_BL_API_MAGIC    0x4C423146UL /* "F1BL" */
#define F103_KEEP_TRIAL_MARK 0x0002U

/* Fixed-address, stack-only BL API table placed at 0x08000200 for APP calls. */
typedef struct {
    uint32_t magic;
    uint32_t version;
    void (*confirm_boot_if_trial)(void);
    void (*reboot_to_bootloader)(void);
} f103_bl_api_t;

extern const bl_layout_t f103_bl_layout;
extern const bl_port_ops_t f103_bl_port;

void f103_bl_clock_init(void);
void f103_bl_delay_us(uint32_t us);
void f103_bl_delay_ms(uint32_t ms);

void f103_bl_keep_init(void);
uint16_t f103_bl_keep_get(void);
void f103_bl_keep_set(uint16_t v);
bool f103_bl_boot_request_take(void);
void f103_bl_boot_request_set(void);
bool f103_bl_rescue_pin_low(void);
void f103_bl_trial_watchdog_start(void);
void f103_bl_jump_to_app(void);

int f103_flash_erase_raw(uint32_t addr, uint32_t len);
int f103_flash_write_raw(uint32_t addr, const void *src, uint32_t len);

void Ota_ConfirmBootIfTrial(void);
void Ota_RebootToBootloader(void);

#endif /* F103_BL_H */
