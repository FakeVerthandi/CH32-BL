/* 软件中断使 V3F 在 M 模式进入应用复位入口，以便重建 CSR 与向量表。 */
#include "ch32h417.h"
#include "ota_meta.h"

void NMI_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void SW_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

void NMI_Handler(void)
{
    for (;;) {
        __NOP();
    }
}

void HardFault_Handler(void)
{
    NVIC_SystemReset();
    for (;;) {
        __NOP();
    }
}

void SW_Handler(void)
{
    NVIC_ClearPendingIRQ(Software_IRQn);
    NVIC_DisableIRQ(Software_IRQn);
    __asm__ volatile(
        "fence iorw, iorw\n"
        "fence.i\n"
        "li t0, %0\n"
        "jr t0\n"
        :
        : "i"(OTA_V3F_BASE)
        : "t0");
    for (;;) {
        __NOP();
    }
}
