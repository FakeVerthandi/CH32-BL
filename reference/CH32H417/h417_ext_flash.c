/* 板上外部 SPI1 NOR Flash 封装（GD25Q64ESIG / 通用 SFDP NOR，底层为 CherryFlash）。 */
#include "h417_bl.h"

#include <string.h>
#include "ch32h417.h"
#include "chry_norflash.h"

#define EXT_FLASH_SPI_IDX       1U
#define EXT_FLASH_CS_PIN        GPIO_Pin_4
#define EXT_FLASH_FREQ_HZ       12500000U
#define EXT_FLASH_WAKE_FREQ_HZ  1000000U
#define EXT_FLASH_JEDEC_MFR_GD  0xC8U
#define EXT_FLASH_JEDEC_TYPE_Q  0x40U
#define EXT_FLASH_JEDEC_CAP_64M 0x17U

static struct chry_spi_host g_spi_host;
static chry_norflash_t      g_norflash;
static ExtFlashInfo         g_info;
static uint8_t              g_spi_inited = 0U;

/* 唤醒等待不改写 SysTick0。若计数器异常，有限次轮询后明确返回超时。 */
static int release_power_down(void)
{
    struct chry_spi_request req = {0};
    req.cs_pin = EXT_FLASH_CS_PIN;
    req.freq = EXT_FLASH_WAKE_FREQ_HZ;
    req.cmd_phase.cmd = NORFLASH_CMD_RELEASE_POWER_DOWN;
    req.cmd_phase.cmd_mode = CHRY_SPI_CMDMODE_1LINES;

    int ret = chry_spi_transfer(&g_spi_host, &req);
    if (ret != 0) {
        return ret;
    }

    uint32_t start = chry_spi_get_time_us();
    for (uint32_t i = 0U; i < 100000U; ++i) {
        if ((uint32_t)(chry_spi_get_time_us() - start) >= 50U) {
            return 0;
        }
    }
    return -CHRY_SPI_ERR_TIMEOUT;
}

static uint8_t ensure_host_init(void)
{
    int ret;

    if (g_spi_inited != 0U) {
        return 1U;
    }

    memset(&g_spi_host, 0, sizeof(g_spi_host));
    g_spi_host.spi_idx = EXT_FLASH_SPI_IDX;
    g_spi_host.iomode = CHRY_SPI_IOMODE_SINGLE;
    g_spi_host.format = CHRY_SPI_FORMAT_MODE0;
    g_spi_host.dma_enable = false;

    ret = chry_spi_init(&g_spi_host);
    if (ret != 0) {
        g_info.last_err = (int32_t)ret;
        return 0U;
    }

    chry_spi_cs_init(&g_spi_host, EXT_FLASH_CS_PIN);
    g_spi_inited = 1U;
    return 1U;
}

static uint8_t is_board_flash(void)
{
    return g_info.jedec[0] == EXT_FLASH_JEDEC_MFR_GD &&
           g_info.jedec[1] == EXT_FLASH_JEDEC_TYPE_Q &&
           g_info.jedec[2] == EXT_FLASH_JEDEC_CAP_64M;
}

static int record_result(int ret)
{
    g_info.last_err = ret;
    return ret;
}

void ExtFlash_Init(void)
{
    (void)ExtFlash_Probe();
}

/* 即使 SFDP 解析失败，已启动的 SPI1 仍须在跳转前释放。 */
void ExtFlash_DeInit(void)
{
    if (g_spi_inited) {
        GPIO_SetBits(GPIOA, EXT_FLASH_CS_PIN);
        (void)chry_spi_deinit(&g_spi_host);
        GPIO_PinAFConfig(GPIOA, GPIO_PinSource5, 0);
        GPIO_PinAFConfig(GPIOA, GPIO_PinSource6, 0);
        GPIO_PinAFConfig(GPIOA, GPIO_PinSource7, 0);
        g_spi_inited = 0U;
    }
    memset(&g_info, 0, sizeof(g_info));
    memset(&g_norflash, 0, sizeof(g_norflash));
}

/* 按 SFDP 实际探测到的容量与几何参数判定 OTA 可用性，不强绑定单一 JEDEC ID。 */
uint8_t ExtFlash_OtaReady(void)
{
    return g_info.detected && g_info.size_bytes >= 0x100000UL &&
           g_info.sector_size == 4096U &&
           g_info.page_size > 0U && g_info.page_size <= 256U && (256U % g_info.page_size) == 0U &&
           (g_info.address_bytes == 3U || g_info.address_bytes == 4U);
}

const char *ExtFlash_Probe(void)
{
    uint8_t sr1 = 0xFFU;
    int ret;

    memset(&g_info, 0, sizeof(g_info));
    g_info.sr1 = 0xFFU;

    if (ensure_host_init() == 0U) {
        return "NOT_DETECTED";
    }

    ret = release_power_down();
    if (!ret) {
        ret = chry_norflash_init(&g_norflash, &g_spi_host, EXT_FLASH_CS_PIN, EXT_FLASH_FREQ_HZ);
        memcpy(g_info.jedec, g_norflash.id, sizeof(g_info.jedec));
    }
    if (!ret) {
        ret = chry_norflash_read_status_register(&g_norflash, NORFLASH_CMD_READ_STATUS_REG1, &sr1);
        if (!ret && sr1 == 0xFFU) {
            ret = -CHRY_SPI_ERR_IO;
        }
    }
    g_info.sr1 = sr1;
    g_info.last_err = ret;
    if (ret) {
        return "NOT_DETECTED";
    }

    g_info.detected = 1U;
    g_info.address_bytes = g_norflash.address_bytes;
    g_info.read_opcode = g_norflash.read_opcode;
    g_info.program_opcode = g_norflash.program_opcode;
    g_info.erase_opcode = g_norflash.erase_opcode;
    g_info.size_bytes = g_norflash.size;
    g_info.page_size = g_norflash.page_size;
    g_info.sector_size = g_norflash.sector_size;
    g_info.block_size = g_norflash.block_size;

    return is_board_flash() ? "GD25Q64E_OK" : "FLASH_OTHER_OK";
}

uint8_t ExtFlash_IsReady(void)
{
    return g_info.detected;
}

void ExtFlash_GetInfo(ExtFlashInfo *info)
{
    if (info != NULL) {
        *info = g_info;
    }
}

/* 读状态失败时保留错误，禁止把上次有效的 SR1 当作本次结果。 */
void ExtFlash_RefreshInfo(ExtFlashInfo *info)
{
    if (!info) {
        return;
    }
    if (g_info.detected) {
        uint8_t sr1 = 0xFFU;
        int ret = ExtFlash_ReadStatusReg(NORFLASH_CMD_READ_STATUS_REG1, &sr1);
        if (!ret && sr1 == 0xFFU) {
            ret = -CHRY_SPI_ERR_IO;
        }
        g_info.sr1 = ret ? 0xFFU : sr1;
        if (ret) {
            g_info.detected = 0U;
            g_info.last_err = ret;
        }
    }
    *info = g_info;
}

int ExtFlash_Read(uint32_t address, uint8_t *buf, uint32_t len)
{
    if (g_info.detected == 0U) {
        return -CHRY_SPI_ERR_IO;
    }
    return record_result(chry_norflash_read(&g_norflash, address, buf, len));
}

int ExtFlash_Write(uint32_t address, const uint8_t *buf, uint32_t len)
{
    if (g_info.detected == 0U) {
        return -CHRY_SPI_ERR_IO;
    }
    return record_result(chry_norflash_write(&g_norflash, address, buf, len));
}

int ExtFlash_Erase(uint32_t start_address, uint32_t len)
{
    if (g_info.detected == 0U) {
        return -CHRY_SPI_ERR_IO;
    }
    return record_result(chry_norflash_erase(&g_norflash, start_address, len));
}

int ExtFlash_ReadStatusReg(uint8_t read_opcode, uint8_t *value)
{
    if (!g_info.detected || !g_spi_inited || g_norflash.host == NULL) {
        return -CHRY_SPI_ERR_IO;
    }
    return record_result(chry_norflash_read_status_register(&g_norflash, read_opcode, value));
}

int ExtFlash_WriteStatusReg(uint8_t opcode, const uint8_t *data, uint32_t len)
{
    if (!g_info.detected) {
        return -CHRY_SPI_ERR_IO;
    }
    return record_result(chry_norflash_write_status_register(&g_norflash, opcode, data, len));
}
