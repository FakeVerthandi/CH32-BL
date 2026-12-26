#ifndef CH32_BL_PORT_H
#define CH32_BL_PORT_H

#include <stdbool.h>
#include <stdint.h>

/* All bases use the same address convention as the Flash callbacks. */
typedef struct bl_layout {
    uint32_t app_base;
    uint32_t staging_base;
    uint32_t backup_base;
    uint32_t meta_base[2];
    uint32_t slot_size;          /* Capacity of each image slot in bytes. */

    uint32_t image_magic;
    uint32_t meta_magic;
    uint32_t flash_page_bytes;   /* The port handles programming granularity. */
    uint32_t erase_sector_bytes; /* Slot copy step; zero selects 4096 bytes. */
    uint32_t meta_erase_bytes;   /* Zero uses erase_sector_bytes. */
    uint32_t erased_word;
    uint8_t trial_max_tries;

    /* Optional A/B + Scratch Swap parameters (zero on 3-slot platforms). */
    uint32_t scratch_base;
    uint32_t scratch_size;       /* Swap step in bytes; must be a multiple of erase_sector_bytes. */
} bl_layout_t;

typedef struct bl_port_ops {
    /* Lengths are in bytes. The final block may be shorter than a sector. */
    bool (*flash_read)(uint32_t offset, void *dst, uint32_t len);
    bool (*flash_erase)(uint32_t offset, uint32_t len);
    bool (*flash_write)(uint32_t offset, const void *src, uint32_t len);

    bool (*boot_request_take)(void); /* Read and clear the retained request. */
    bool (*rescue_pin_low)(void);
    uint8_t (*crash_count_get)(void);
    void (*crash_count_set)(uint8_t count);

    void (*trial_watchdog_start)(void);
    void (*jump_to_app)(void);
} bl_port_ops_t;

#endif
