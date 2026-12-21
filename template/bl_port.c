/* Template for a new BL port.  None of these are implemented by the core. */
#include "bl_core.h"
/* typedef struct bl_layout... see bl_port.h; fill from bl_config_template.h */
static bool p_flash_read(uint32_t off, void *dst, uint32_t len) { (void)off; (void)dst; (void)len; return false; }
static bool p_flash_erase(uint32_t off, uint32_t len) { (void)off; (void)len; return false; }
static bool p_flash_write(uint32_t off, const void *src, uint32_t len) { (void)off; (void)src; (void)len; return false; }
static bool p_boot_request_take(void) { return false; }
static bool p_rescue_pin_low(void) { return false; }
static uint8_t p_crash_count_get(void) { return 0; }
static void p_crash_count_set(uint8_t n) { (void)n; }
static void p_trial_watchdog_start(void) {}
static void p_jump_to_app(void) {}

const bl_port_ops_t bl_port = {
    .flash_read = p_flash_read, .flash_erase = p_flash_erase, .flash_write = p_flash_write,
    .boot_request_take = p_boot_request_take, .rescue_pin_low = p_rescue_pin_low,
    .crash_count_get = p_crash_count_get, .crash_count_set = p_crash_count_set,
    .trial_watchdog_start = p_trial_watchdog_start, .jump_to_app = p_jump_to_app,
};

/* const bl_layout_t bl_layout = { ... see bl_config_template.h ... }; */
/* int main(void) { return bl_core_boot(&bl_layout, &bl_port) ? 0 : 1; } */
