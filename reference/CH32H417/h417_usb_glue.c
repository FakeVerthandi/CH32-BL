/* CH32H417 USBFS 全速设备胶水层（PA11/PA12，USBHSPLL/10 提供 48 MHz 时钟）。 */
#include "h417_bl.h"

#include "ch32h417.h"
#include "ch32h417_rcc.h"
#include "debug.h"
#include "usbd_core.h"

/* USBFS 串行接口引擎复位与清空标志位 */
#define BL_USBFS_SIE_RESET_CLR  0x06U

extern const struct usb_descriptor g_bl_usb_desc;
extern void USBD_IRQHandler(uint8_t busid);

static BlUsbOnConfigCb g_cb_cfg;
static BlUsbOnRxDoneCb g_cb_rx;
static BlUsbOnTxDoneCb g_cb_tx;
static volatile uint8_t g_configured;
static uint8_t g_inited;

/* ==================== 1. Low-Level Clock & PFIC Routing ==================== */
void usb_dc_low_level_init(uint8_t busid)
{
    (void)busid;
    if ((RCC->PLLCFGR & RCC_SYSPLL_SEL) != RCC_SYSPLL_USBHS) {
        RCC_USBHS_PLLCmd(DISABLE);
        RCC_USBHSPLLCLKConfig((RCC->CTLR & RCC_HSERDY) ? RCC_USBHSPLLSource_HSE : RCC_USBHSPLLSource_HSI);
        RCC_USBHSPLLReferConfig(RCC_USBHSPLLRefer_25M);
        RCC_USBHSPLLClockSourceDivConfig(RCC_USBHSPLL_IN_Div1);
        RCC_USBHS_PLLCmd(ENABLE);
        uint32_t budget = 2000000U;
        while (!(RCC->CTLR & RCC_USBHS_PLLRDY)) {
            if (!--budget) {
                NVIC_SystemReset();
                for (;;) {}
            }
        }
    }
    RCC_USBFSCLKConfig(RCC_USBFSCLKSource_USBHSPLL);
    RCC_USBFS48ClockSourceDivConfig(RCC_USBFS_Div10);
    RCC_HBPeriphClockCmd(RCC_HBPeriph_OTG_FS, ENABLE);
    RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOA, ENABLE);

    /* 打开端点前先复位 SIE。 */
    USBFSH->BASE_CTRL = BL_USBFS_SIE_RESET_CLR;
    Delay_Us(20U);
    USBFSH->BASE_CTRL = 0x00U;

    /* 绕开 SDK core_riscv.h 中 NVIC_SetAllocateIRQ() 的条件笔误，直接将 USBFS_IRQn 路由至 V3F。 */
    NVIC->IALLOCR[(uint32_t)USBFS_IRQn] = Core_ID_V3F;
    NVIC_ClearPendingIRQ(USBFS_IRQn);
    NVIC_EnableIRQ(USBFS_IRQn);
}

void usb_dc_low_level_deinit(uint8_t busid)
{
    (void)busid;
    NVIC_DisableIRQ(USBFS_IRQn);
    NVIC_ClearPendingIRQ(USBFS_IRQn);
    USBFSD->INT_EN = 0U;
    USBFSD->UDEV_CTRL = 0U;
    USBFSH->BASE_CTRL = BL_USBFS_SIE_RESET_CLR;
    Delay_Us(20U);
    USBFSH->BASE_CTRL = 0x00U;
    RCC_HBPeriphClockCmd(RCC_HBPeriph_OTG_FS, DISABLE);
}

void USBFS_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void USBFS_IRQHandler(void)
{
    USBD_IRQHandler(0U);
}

/* ==================== 2. CherryUSB Endpoint & Event Callbacks ==================== */
static void on_out_done(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    if (g_cb_rx != NULL) {
        g_cb_rx(nbytes);
    }
}

static void on_in_done(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    (void)nbytes;
    if (g_cb_tx != NULL) {
        g_cb_tx();
    }
}

static void on_usb_event(uint8_t busid, uint8_t event)
{
    (void)busid;
    if (event == USBD_EVENT_CONFIGURED || event == USBD_EVENT_SET_INTERFACE) {
        g_configured = 1U;
        if (g_cb_cfg != NULL) {
            g_cb_cfg(1U);
        }
    } else if (event == USBD_EVENT_RESET ||
               event == USBD_EVENT_DISCONNECTED ||
               event == USBD_EVENT_DEINIT) {
        g_configured = 0U;
        if (g_cb_cfg != NULL) {
            g_cb_cfg(0U);
        }
    }
}

static struct usbd_interface g_bl_intf;
static struct usbd_endpoint g_bl_ep_out = {
    .ep_addr = OTA_USB_EP_OUT,
    .ep_cb   = on_out_done
};
static struct usbd_endpoint g_bl_ep_in = {
    .ep_addr = OTA_USB_EP_IN,
    .ep_cb   = on_in_done
};

/* ==================== 3. Foreground Transfer API ==================== */
void BlUsb_Init(BlUsbOnConfigCb on_cfg, BlUsbOnRxDoneCb on_rx, BlUsbOnTxDoneCb on_tx)
{
    g_cb_cfg = on_cfg;
    g_cb_rx = on_rx;
    g_cb_tx = on_tx;
    g_configured = 0U;

    usbd_desc_register(0U, &g_bl_usb_desc);
    usbd_add_interface(0U, &g_bl_intf);
    usbd_add_endpoint(0U, &g_bl_ep_out);
    usbd_add_endpoint(0U, &g_bl_ep_in);
    if (usbd_initialize(0U, USBFS_BASE, on_usb_event) == 0) {
        g_inited = 1U;
    }
}

void BlUsb_DeInit(void)
{
    if (g_inited) {
        NVIC_DisableIRQ(USBFS_IRQn);
        (void)usbd_deinitialize(0U);
        g_inited = 0U;
    } else {
        NVIC_DisableIRQ(USBFS_IRQn);
        NVIC_ClearPendingIRQ(USBFS_IRQn);
    }
    g_configured = 0U;
}

uint8_t BlUsb_StartRead(uint8_t *dst, uint32_t expect_len)
{
    if (!g_configured || dst == NULL || expect_len == 0U) {
        return 0U;
    }
    return (usbd_ep_start_read(0U, OTA_USB_EP_OUT, dst, expect_len) == 0) ? 1U : 0U;
}

uint8_t BlUsb_StartWrite(const uint8_t *src, uint32_t total_len)
{
    if (!g_configured || src == NULL || total_len == 0U) {
        return 0U;
    }
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    return (usbd_ep_start_write(0U, OTA_USB_EP_IN, src, total_len) == 0) ? 1U : 0U;
}
