/* Bootloader interrupt handlers (pure scalar).
 * SW_Handler executes in M-mode so APP's handle_reset can legally write
 * mtvec, mstatus and QingKe CSRs before entering APP main(). */
#include "CH58x_common.h"
#include "ota_meta.h"

void NMI_Handler(void) __INTERRUPT;
void HardFault_Handler(void) __INTERRUPT;
void SW_Handler(void) __INTERRUPT;

void NMI_Handler(void)
{
    for (;;) {
        __nop();
    }
}

void HardFault_Handler(void)
{
    PFIC_SystemReset();
    for (;;) {
        __nop();
    }
}

void SW_Handler(void)
{
    PFIC_ClearPendingIRQ(SWI_IRQn);
    PFIC_DisableIRQ(SWI_IRQn);
    __asm__ volatile("li t0, %0\n"
                     "jr t0\n"
                     :
                     : "i"(OTA_APP_BASE)
                     : "t0");
    for (;;) {
        __nop();
    }
}
