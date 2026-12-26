/*
 * SF32LB52x MPI1 (QSPI1) host port for CherryFlash (SFDP-driven 1/2/4-line NOR).
 *
 * Executes entirely from SRAM (via sf32_bl.sct / sf32_app.sct) so manual MPI1
 * command-engine transactions never conflict with XIP execution. Also configures
 * MPI1's dedicated AHB XIP read engine (HCMDR/HRCCR) from SFDP-discovered params.
 */
#include "chry_spi.h"
#include "chry_norflash.h"
#include "sf32_bl.h"
#include "register.h"
#include "bf0_hal.h"
#include "bf0_hal_rcc.h"
#include <stddef.h>

#define SF32_MPI1_SRC_CLK_HZ   288000000UL /* DLL2 = 288 MHz */
#define SF32_MPI1_POLL_LIMIT   2000000UL
#define SF32_MPI1_FIFO_WORDS   16U         /* 64-byte hardware TX/RX FIFO */

static uint32_t s_mpi1_freq_hz = 0U;
static uint32_t s_time_last_cyc = 0U;
static uint32_t s_time_accum_us = 0U;
static uint32_t s_time_rem_cyc  = 0U;
static bool     s_time_inited   = false;

static inline uint32_t lines_to_mpi(uint8_t lines)
{
    switch (lines) {
        case 1U: return 1U;
        case 2U: return 2U;
        case 4U: return 3U;
        default: return 0U;
    }
}

static bool mpi1_wait_not_busy(void)
{
    for (uint32_t i = 0U; i < SF32_MPI1_POLL_LIMIT; i++) {
        if ((hwp_mpi1->SR & MPI_SR_BUSY) == 0U) {
            return true;
        }
    }
    return false;
}

static bool mpi1_wait_tcf(void)
{
    for (uint32_t i = 0U; i < SF32_MPI1_POLL_LIMIT; i++) {
        if ((hwp_mpi1->SR & MPI_SR_TCF) != 0U) {
            hwp_mpi1->SCR = MPI_SCR_TCFC;
            return true;
        }
    }
    return false;
}

uint32_t chry_spi_get_time_us(void)
{
    if (!s_time_inited) {
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        s_time_last_cyc = DWT->CYCCNT;
        s_time_accum_us = 0U;
        s_time_rem_cyc  = 0U;
        s_time_inited   = true;
        return 0U;
    }

    uint32_t now = DWT->CYCCNT;
    uint32_t delta = now - s_time_last_cyc;
    s_time_last_cyc = now;

    uint32_t cyc_per_us = SystemCoreClock / 1000000UL;
    if (cyc_per_us == 0U) cyc_per_us = 48U;

    uint64_t total = (uint64_t)s_time_rem_cyc + (uint64_t)delta;
    uint32_t us = (uint32_t)(total / cyc_per_us);
    s_time_rem_cyc = (uint32_t)(total % cyc_per_us);
    s_time_accum_us += us;
    return s_time_accum_us;
}

int chry_spi_init(struct chry_spi_host *host)
{
    if (host == NULL || host->spi_idx != 1U) {
        return -CHRY_SPI_ERR_INVAL;
    }
    if (host->iomode > CHRY_SPI_IOMODE_QUAD || host->format > CHRY_SPI_FORMAT_MODE3) {
        return -CHRY_SPI_ERR_SUPPORT;
    }

    /* Clock MPI1 from DLL2 (288 MHz) and start at safe ~10 MHz probe rate */
    HAL_RCC_HCPU_EnableDLL2(SF32_MPI1_SRC_CLK_HZ);
    HAL_RCC_HCPU_ClockSelect(RCC_CLK_MOD_FLASH1, RCC_CLK_FLASH_DLL2);

    if (!mpi1_wait_not_busy()) {
        return -CHRY_SPI_ERR_TIMEOUT;
    }

    /* Keep MPI1 enabled in clean non-DMA single-command mode */
    hwp_mpi1->CR &= ~(MPI_CR_DMAE | MPI_CR_CMD2E | MPI_CR_SME1 | MPI_CR_SME2 | MPI_CR_CTRE | MPI_CR_AHBDIS);
    hwp_mpi1->CR |= MPI_CR_EN;
    hwp_mpi1->PSCLR = 29U; /* 288 / 29 = 9.93 MHz */
    hwp_mpi1->FIFOCR |= MPI_FIFOCR_RXCLR | MPI_FIFOCR_TXCLR;
    HAL_Delay_us(5U);
    hwp_mpi1->SCR = 0x3FUL;

    s_mpi1_freq_hz = 0U;
    s_time_inited = false;
    (void)chry_spi_get_time_us();
    return 0;
}

int chry_spi_deinit(struct chry_spi_host *host)
{
    if (host == NULL || host->spi_idx != 1U) {
        return -CHRY_SPI_ERR_INVAL;
    }
    if (!mpi1_wait_not_busy()) {
        return -CHRY_SPI_ERR_TIMEOUT;
    }
    return 0;
}

void chry_spi_cs_init(struct chry_spi_host *host, uint16_t cs_pin)
{
    /* Hardware MPI1_CS is driven automatically by the QSPI controller */
    (void)host;
    (void)cs_pin;
}

int chry_spi_set_frequency(struct chry_spi_host *host, uint32_t freq)
{
    if (host == NULL || host->spi_idx != 1U || freq == 0U) {
        return -CHRY_SPI_ERR_INVAL;
    }
    if (!mpi1_wait_not_busy()) {
        return -CHRY_SPI_ERR_TIMEOUT;
    }

    uint32_t div = (SF32_MPI1_SRC_CLK_HZ + freq - 1U) / freq;
    if (div < 2U) div = 2U;
    if (div > 255U) div = 255U;

    hwp_mpi1->PSCLR = div;
    s_mpi1_freq_hz = freq;
    return 0;
}

int chry_spi_transfer(struct chry_spi_host *host, struct chry_spi_request *req)
{
    if (host == NULL || req == NULL || host->spi_idx != 1U) {
        return -CHRY_SPI_ERR_INVAL;
    }
    if (req->data_phase.len > 0U && req->data_phase.buf == NULL) {
        return -CHRY_SPI_ERR_INVAL;
    }

    if (req->freq != 0U && req->freq != s_mpi1_freq_hz) {
        int r = chry_spi_set_frequency(host, req->freq);
        if (r != 0) return r;
    }

    if (!mpi1_wait_not_busy()) {
        return -CHRY_SPI_ERR_TIMEOUT;
    }

    uint32_t imode  = lines_to_mpi(req->cmd_phase.cmd_mode);
    uint32_t admode = lines_to_mpi(req->addr_phase.addr_mode);
    uint32_t adsize = (req->addr_phase.addr_size > 0U) ? (uint32_t)(req->addr_phase.addr_size - 1U) : 0U;
    uint32_t dmode  = (req->data_phase.len > 0U) ? lines_to_mpi(req->data_phase.data_mode) : 0U;
    uint32_t fmode  = (req->data_phase.len > 0U && req->data_phase.direction == CHRY_SPI_DATA_WRITE) ? 1U : 0U;

    uint32_t addr_lines = (req->addr_phase.addr_mode > 0U) ? (uint32_t)req->addr_phase.addr_mode : 1U;
    uint32_t dcyc = ((uint32_t)req->dummy_phase.dummy_bytes * 8U) / addr_lines;
    uint32_t abmode = 0U;
    uint32_t absize = 0U;

    /* For 1-4-4 Quad I/O fast read (0xEB / 0xEC), drive 1 mode byte = 0x00 (2 clocks) explicitly
     * to guarantee non-continuous read mode across PUYA/GD/Winbond flashes. */
    if ((req->cmd_phase.cmd == 0xEBU || req->cmd_phase.cmd == 0xECU) && admode == 3U && dcyc >= 2U) {
        abmode = 3U; /* 4-line alternate byte */
        absize = 0U; /* 1 byte (2 QSPI clocks) */
        hwp_mpi1->ABR1 = 0x00U;
        dcyc -= 2U;
    }

    hwp_mpi1->SCR = 0x3FUL;
    hwp_mpi1->AR1 = (admode != 0U) ? req->addr_phase.addr : 0U;
    hwp_mpi1->DLR1 = (req->data_phase.len > 0U) ? ((req->data_phase.len - 1U) & MPI_DLR1_DLEN_Msk) : 0U;
    hwp_mpi1->CCR1 = (imode  << MPI_CCR1_IMODE_Pos)  |
                     (admode << MPI_CCR1_ADMODE_Pos) |
                     (adsize << MPI_CCR1_ADSIZE_Pos) |
                     (abmode << MPI_CCR1_ABMODE_Pos) |
                     (absize << MPI_CCR1_ABSIZE_Pos) |
                     ((dcyc & 0x1FU) << MPI_CCR1_DCYC_Pos) |
                     (dmode  << MPI_CCR1_DMODE_Pos)  |
                     (fmode  << MPI_CCR1_FMODE_Pos);

    uint32_t len = req->data_phase.len;

    if (len == 0U) {
        hwp_mpi1->CMDR1 = req->cmd_phase.cmd;
        return mpi1_wait_tcf() ? 0 : -CHRY_SPI_ERR_TIMEOUT;
    }

    if (fmode == 1U) {
        /* Streaming TX: pre-fill up to hardware FIFO depth (64 B), then start and stream rest */
        const uint8_t *src = req->data_phase.buf;
        uint32_t total_words = (len + 3U) >> 2;
        uint32_t prefill = (total_words < SF32_MPI1_FIFO_WORDS) ? total_words : SF32_MPI1_FIFO_WORDS;
        uint32_t w = 0U;

        for (; w < prefill; w++) {
            uint32_t off = w << 2;
            uint32_t word = 0U;
            for (uint32_t b = 0U; b < 4U && (off + b) < len; b++) {
                word |= ((uint32_t)src[off + b]) << (b << 3);
            }
            hwp_mpi1->DR = word;
        }

        hwp_mpi1->CMDR1 = req->cmd_phase.cmd;

        for (; w < total_words; w++) {
            uint32_t off = w << 2;
            uint32_t word = 0U;
            for (uint32_t b = 0U; b < 4U && (off + b) < len; b++) {
                word |= ((uint32_t)src[off + b]) << (b << 3);
            }
            uint32_t t = SF32_MPI1_POLL_LIMIT;
            while ((hwp_mpi1->FIFOCR & MPI_FIFOCR_TXF) != 0U) {
                if (--t == 0U) return -CHRY_SPI_ERR_TIMEOUT;
            }
            hwp_mpi1->DR = word;
        }

        return mpi1_wait_tcf() ? 0 : -CHRY_SPI_ERR_TIMEOUT;
    } else {
        /* Streaming RX: trigger command then drain 32-bit words as RX FIFO fills.
         * Note: MPI_FIFOCR_RXE remains set for partial (<4 B) trailing words even after TCF,
         * so break out of the RXE wait once TCF is asserted. */
        uint8_t *dst = req->data_phase.buf;
        uint32_t total_words = (len + 3U) >> 2;

        hwp_mpi1->CMDR1 = req->cmd_phase.cmd;

        if (len <= (SF32_MPI1_FIFO_WORDS * 4U)) {
            if (!mpi1_wait_tcf()) {
                return -CHRY_SPI_ERR_TIMEOUT;
            }
            for (uint32_t w = 0U; w < total_words; w++) {
                uint32_t word = hwp_mpi1->DR;
                uint32_t off = w << 2;
                for (uint32_t b = 0U; b < 4U && (off + b) < len; b++) {
                    dst[off + b] = (uint8_t)(word >> (b << 3));
                }
            }
            return 0;
        }

        for (uint32_t w = 0U; w < total_words; w++) {
            uint32_t t = SF32_MPI1_POLL_LIMIT;
            while ((hwp_mpi1->FIFOCR & MPI_FIFOCR_RXE) != 0U && (hwp_mpi1->SR & MPI_SR_TCF) == 0U) {
                if (--t == 0U) return -CHRY_SPI_ERR_TIMEOUT;
            }
            uint32_t word = hwp_mpi1->DR;
            uint32_t off = w << 2;
            for (uint32_t b = 0U; b < 4U && (off + b) < len; b++) {
                dst[off + b] = (uint8_t)(word >> (b << 3));
            }
        }

        return mpi1_wait_tcf() ? 0 : -CHRY_SPI_ERR_TIMEOUT;
    }
}

void sf32_mpi1_configure_xip(const chry_norflash_t *nor)
{
    if (nor == NULL) return;
    (void)mpi1_wait_not_busy();

    uint32_t imode  = 1U;
    uint32_t admode = lines_to_mpi(nor->read_address_lines);
    uint32_t adsize = (nor->address_bytes > 0U) ? (uint32_t)(nor->address_bytes - 1U) : 2U;
    uint32_t dmode  = lines_to_mpi(nor->read_lines);
    uint32_t addr_lines = (nor->read_address_lines > 0U) ? (uint32_t)nor->read_address_lines : 1U;
    uint32_t dcyc = ((uint32_t)nor->read_dummy_bytes * 8U) / addr_lines;
    uint32_t abmode = 0U;
    uint32_t absize = 0U;

    if ((nor->read_opcode == 0xEBU || nor->read_opcode == 0xECU) && admode == 3U && dcyc >= 2U) {
        abmode = 3U;
        absize = 0U;
        hwp_mpi1->HRABR = 0x00U;
        dcyc -= 2U;
    }

    uint32_t hcmdr = hwp_mpi1->HCMDR & ~MPI_HCMDR_RCMD_Msk;
    hcmdr |= ((uint32_t)nor->read_opcode << MPI_HCMDR_RCMD_Pos);
    hwp_mpi1->HCMDR = hcmdr;

    hwp_mpi1->HRCCR = (imode  << MPI_HRCCR_IMODE_Pos)  |
                      (admode << MPI_HRCCR_ADMODE_Pos) |
                      (adsize << MPI_HRCCR_ADSIZE_Pos) |
                      (abmode << MPI_HRCCR_ABMODE_Pos) |
                      (absize << MPI_HRCCR_ABSIZE_Pos) |
                      ((dcyc & 0x1FU) << MPI_HRCCR_DCYC_Pos) |
                      (dmode  << MPI_HRCCR_DMODE_Pos);
    __DSB();
    __ISB();
}
