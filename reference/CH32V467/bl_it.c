/* Bootloader interrupt handlers (pure scalar).
 * SW_Handler executes in M-mode so APP's handle_reset can legally write
 * mtvec, mstatus and QingKe CSRs before entering APP main(). */
#include "ch32v4x7.h"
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
    __asm__ volatile("li t0, %0\n"
                     "jr t0\n"
                     :
                     : "i"(OTA_APP_BASE)
                     : "t0");
    for (;;) {
        __NOP();
    }
}
