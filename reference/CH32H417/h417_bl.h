/* CH32H417 双核 Bootloader 内部模块总接口。 */
#ifndef H417_BL_H_
#define H417_BL_H_

#include <stdint.h>
#include "ota_meta.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== Global Boot Metadata State ==================== */
/* META 仅允许前台修改；USB 中断不得调用外存或片上 Flash 操作。 */
extern H417OtaMeta_t g_meta;
extern uint8_t       g_meta_valid;

void BlMeta_Reload(void);
void BlOta_Run(void);

/* ==================== Board / Clock / Flash Port ==================== */
void    BlClock_Init(void);
void    BlClock_ResetToHsi(void);
void    BlLed_Init(void);
void    BlLed_Set(uint8_t green, uint8_t yellow, uint8_t red);
uint8_t BlPort_RescueKeyHeld(void);
void    BlPort_JumpToV3fApp(uint8_t with_trial_wdg);
uint8_t OtaFlash_RangeIsBlank(uint32_t offset, uint32_t length);

/* ==================== External SPI1 NOR Flash (CherryFlash) ==================== */
typedef struct {
    uint8_t  jedec[3];
    uint8_t  sr1;
    uint8_t  detected;
    uint8_t  address_bytes;
    uint8_t  read_opcode;
    uint8_t  program_opcode;
    uint8_t  erase_opcode;
    uint32_t size_bytes;
    uint32_t page_size;
    uint32_t sector_size;
    uint32_t block_size;
    int32_t  last_err;
} ExtFlashInfo;

void        ExtFlash_Init(void);
void        ExtFlash_DeInit(void);
uint8_t     ExtFlash_OtaReady(void);
const char *ExtFlash_Probe(void);
uint8_t     ExtFlash_IsReady(void);
void        ExtFlash_GetInfo(ExtFlashInfo *info);
void        ExtFlash_RefreshInfo(ExtFlashInfo *info);
int         ExtFlash_Read(uint32_t address, uint8_t *buf, uint32_t len);
int         ExtFlash_Write(uint32_t address, const uint8_t *buf, uint32_t len);
int         ExtFlash_Erase(uint32_t start_address, uint32_t len);
int         ExtFlash_ReadStatusReg(uint8_t read_opcode, uint8_t *value);
int         ExtFlash_WriteStatusReg(uint8_t opcode, const uint8_t *data, uint32_t len);

/* ==================== Dual-Core Slot Operations ==================== */
uint32_t BlSlot_OnChip(uint8_t core);
uint32_t BlSlot_Limit(uint8_t core);
uint32_t BlSlot_Staging(uint8_t core);
uint32_t BlSlot_Backup(uint8_t core);
uint32_t BlSlot_AlignUp(uint32_t value, uint32_t alignment);
uint8_t  BlSlot_Validate(uint32_t base, uint8_t core, H417OtaImageHeader_t *out);
uint8_t  BlSlot_BackupCurrent(uint8_t core, uint32_t size);
uint8_t  BlSlot_Install(uint8_t core, uint32_t source, uint32_t size);
uint8_t  BlSlot_WriteVerified(uint32_t address, const uint8_t *data, uint32_t length);

/* ==================== USBFS Full-Speed WinUSB Glue ==================== */
typedef void (*BlUsbOnConfigCb)(uint8_t configured);
typedef void (*BlUsbOnRxDoneCb)(uint32_t rx_len);
typedef void (*BlUsbOnTxDoneCb)(void);

void    BlUsb_Init(BlUsbOnConfigCb on_cfg, BlUsbOnRxDoneCb on_rx, BlUsbOnTxDoneCb on_tx);
void    BlUsb_DeInit(void);
uint8_t BlUsb_StartRead(uint8_t *dst, uint32_t expect_len);
uint8_t BlUsb_StartWrite(const uint8_t *src, uint32_t total_len);
uint8_t H417_UsbPartialOut(void);

#ifdef __cplusplus
}
#endif

#endif /* H417_BL_H_ */
