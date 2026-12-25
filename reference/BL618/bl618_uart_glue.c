/* BL618 UART0 (GPIO21 TX / GPIO22 RX -> 板载 CH340) 1 Mbps 传输胶水。
 *
 * 严格单生产者/单消费者（SPSC）8 KiB 环形队列：
 *   - 仅 UART0 中断更新 s_rx_head（从 32 B 硬件 RX FIFO 排空全部字节）
 *   - 仅主循环更新 s_rx_tail，零竞态丢字节
 */
#include "bl618_bl.h"
#include "ota_meta.h"
#include "uart_ota_server.h"

#include "bflb_clock.h"
#include "bflb_core.h"
#include "bflb_gpio.h"
#include "bflb_mtimer.h"
#include "bflb_uart.h"
#include "bl616_glb.h"
#include "bl616_hbn.h"
#include "hardware/uart_reg.h"
#include <csi_core.h>
#include <string.h>

#define BL618_RX_RING_SIZE  8192U
#define BL618_RX_RING_MASK  (BL618_RX_RING_SIZE - 1U)

static struct bflb_device_s *g_uart0 = NULL;

static uint8_t s_rx_ring[BL618_RX_RING_SIZE];
static volatile uint32_t s_rx_head = 0U;
static volatile uint32_t s_rx_tail = 0U;

static void uart_drain_hw_fifo(void)
{
    uint32_t base = g_uart0->reg_base;
    while ((getreg32(base + UART_FIFO_CONFIG_1_OFFSET) & UART_RX_FIFO_CNT_MASK) != 0U) {
        uint8_t ch = (uint8_t)(getreg32(base + UART_FIFO_RDATA_OFFSET) & 0xFFU);
        uint32_t h = s_rx_head;
        uint32_t next = (h + 1U) & BL618_RX_RING_MASK;
        if (next != s_rx_tail) {
            s_rx_ring[h] = ch;
            __asm__ volatile("fence rw, rw" ::: "memory");
            s_rx_head = next;
        }
    }
}

void bl618_uart0_isr(void)
{
    if (!g_uart0) {
        return;
    }
    uint32_t base = g_uart0->reg_base;
    uint32_t intsts = getreg32(base + UART_INT_STS_OFFSET);

    /* 排空硬件 32 B RX FIFO */
    uart_drain_hw_fifo();

    if (intsts & UART_INTSTS_RTO) {
        putreg32(UART_INTCLR_RTO, base + UART_INT_CLEAR_OFFSET);
    }
    if (intsts & (UART_INTSTS_RX_FER | UART_INTSTS_PCE | UART_INTSTS_RX_LSE)) {
        putreg32(UART_INTCLR_PCE | UART_INTCLR_RX_LSE, base + UART_INT_CLEAR_OFFSET);
        /* 清除 RX FIFO 溢出错误 */
        uint32_t cfg0 = getreg32(base + UART_FIFO_CONFIG_0_OFFSET);
        putreg32(cfg0 | UART_RX_FIFO_CLR, base + UART_FIFO_CONFIG_0_OFFSET);
    }
}

static bool uart_rx_pop(uint8_t *out)
{
    uint32_t t = s_rx_tail;
    if (t == s_rx_head) {
        if (g_uart0 &&
            (getreg32(g_uart0->reg_base + UART_FIFO_CONFIG_1_OFFSET) & UART_RX_FIFO_CNT_MASK) != 0U) {
            CLIC->CLICINT[UART0_IRQn].IE = 0;
            uart_drain_hw_fifo();
            CLIC->CLICINT[UART0_IRQn].IE = 1;
        }
        if (t == s_rx_head) {
            return false;
        }
    }
    __asm__ volatile("fence rw, rw" ::: "memory");
    *out = s_rx_ring[t];
    s_rx_tail = (t + 1U) & BL618_RX_RING_MASK;
    return true;
}

static void uart_tx_write(const uint8_t *data, uint32_t len)
{
    if (!g_uart0) {
        return;
    }
    uint32_t base = g_uart0->reg_base;
    for (uint32_t i = 0U; i < len; ++i) {
        while ((getreg32(base + UART_FIFO_CONFIG_1_OFFSET) & UART_TX_FIFO_CNT_MASK) == 0U) {
            __NOP();
        }
        putreg32((uint32_t)data[i], base + UART_FIFO_WDATA_OFFSET);
    }
}

void bl618_uart_flush_tx(void)
{
    if (!g_uart0) {
        return;
    }
    uint32_t base = g_uart0->reg_base;
    uint32_t timeout = 2000000U;
    while (timeout-- > 0U) {
        uint32_t tx_free = (getreg32(base + UART_FIFO_CONFIG_1_OFFSET) & UART_TX_FIFO_CNT_MASK) >>
                           UART_TX_FIFO_CNT_SHIFT;
        uint32_t bus_busy = getreg32(base + UART_STATUS_OFFSET) & UART_STS_UTX_BUS_BUSY;
        if (tx_free >= UART_FIFO_MAX && bus_busy == 0U) {
            break;
        }
    }
    bflb_mtimer_delay_us(200U);
}

static void uart_delay_ms(uint32_t ms)
{
    bl618_delay_ms(ms);
}

static void uart_system_reset(void)
{
    bl618_reboot();
}

void bl618_uart_ota_init(bl_stage_t *stage)
{
    struct bflb_device_s *gpio = bflb_device_get_by_name(BFLB_NAME_GPIO);
    g_uart0 = bflb_device_get_by_name(BFLB_NAME_UART0);

    /* UART0 时钟使用 40 MHz XTAL 不分频 -> 1,000,000 bps 精确 40 分频 */
    PERIPHERAL_CLOCK_UART0_ENABLE();
    HBN_Set_MCU_XCLK_Sel(HBN_MCU_XCLK_XTAL);
    HBN_Set_Xtal_Type(GLB_XTAL_40M);
    GLB_Set_UART_CLK(ENABLE, HBN_UART_CLK_XCLK, 0);

    bflb_gpio_uart_init(gpio, GPIO_PIN_21, GPIO_UART_FUNC_UART0_TX);
    bflb_gpio_uart_init(gpio, GPIO_PIN_22, GPIO_UART_FUNC_UART0_RX);

    struct bflb_uart_config_s cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.baudrate          = BL618_UART_BAUD;
    cfg.data_bits         = UART_DATA_BITS_8;
    cfg.stop_bits         = UART_STOP_BITS_1;
    cfg.parity            = UART_PARITY_NONE;
    cfg.flow_ctrl         = UART_FLOWCTRL_NONE;
    cfg.tx_fifo_threshold = 7;
    cfg.rx_fifo_threshold = 7; /* >= 8 B 触发 RX_FIFO 中断，尾字节由 RTO 触发 */
    cfg.bit_order         = UART_LSB_FIRST;
    bflb_uart_init(g_uart0, &cfg);

    /* 显式写入 40 MHz / BL618_UART_BAUD 分频值，确保波特率零误差 */
    uint32_t bit_prd = (40000000UL / BL618_UART_BAUD) - 1UL;
    putreg32((bit_prd << 16) | (bit_prd & 0xFFFFU), g_uart0->reg_base + UART_BIT_PRD_OFFSET);

    /* 开启 RX FIFO 阈值中断 + 接收超时中断（RTO = 16 bit-time）并显式使能 INT_EN */
    bflb_uart_feature_control(g_uart0, UART_CMD_SET_RTO_VALUE, 16);
    putreg32(0xFFFFFFFFUL, g_uart0->reg_base + UART_INT_EN_OFFSET);
    bflb_uart_rxint_mask(g_uart0, false);

    s_rx_head = 0U;
    s_rx_tail = 0U;

    /* 在 CLIC 使能 UART0_IRQn（非向量模式，由 bl618_trap_dispatch 分发） */
    CLIC->CLICINT[UART0_IRQn].IP = 0;
    CLIC->CLICINT[UART0_IRQn].ATTR = 0;
    CLIC->CLICINT[UART0_IRQn].CTL = 0xFF;
    CLIC->CLICINT[UART0_IRQn].IE = 1;
    __enable_irq();

    uart_ota_cfg_t ucfg = {
        .stage         = stage,
        .bl_version    = 0x00010200UL,
        .rx_pop        = uart_rx_pop,
        .tx_write      = uart_tx_write,
        .before_reboot = bl618_uart_flush_tx,
        .delay_ms      = uart_delay_ms,
        .system_reset  = uart_system_reset,
    };
    uart_ota_server_init(&ucfg);
}

void bl618_uart_deinit(void)
{
    CLIC->CLICINT[UART0_IRQn].IE = 0;
    CLIC->CLICINT[UART0_IRQn].IP = 0;
    if (g_uart0) {
        bflb_uart_rxint_mask(g_uart0, true);
        bflb_uart_deinit(g_uart0);
        g_uart0 = NULL;
    }
}

void bl618_uart_ota_poll(void)
{
    uart_ota_server_poll();
}
