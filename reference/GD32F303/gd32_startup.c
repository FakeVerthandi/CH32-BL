#include <stdint.h>
#include "gd32f30x.h"
#include "gd32_bl.h"

/* GD32F303VET6 has 64 KiB SRAM: 0x20000000 .. 0x2000FFFF. */
__asm__(".globl __initial_sp\n.equ __initial_sp, 0x20010000\n");

extern int main(void);
extern void __main(void);

void Reset_Handler(void);
void Default_Handler(void);
void USBD_LP_CAN0_RX0_IRQHandler(void);
void USART0_IRQHandler(void);

void Default_Handler(void) { for (;;) { __NOP(); } }
void HardFault_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void NMI_Handler(void) { for (;;) { __NOP(); } }
void MemManage_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void BusFault_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void UsageFault_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void SVC_Handler(void) { for (;;) { __NOP(); } }
void PendSV_Handler(void) { for (;;) { __NOP(); } }
void SysTick_Handler(void) { for (;;) { __NOP(); } }

__attribute__((noreturn)) void Reset_Handler(void)
{
    gd32_bl_clock_init();
    __main();
    for (;;) {
        __NOP();
    }
}

__attribute__((used, section(".isr_vector")))
const uint32_t g_vectors[16 + (USART0_IRQn + 1)] = {
    [0]  = 0x20010000UL,
    [1]  = (uint32_t)Reset_Handler,
    [2]  = (uint32_t)NMI_Handler,
    [3]  = (uint32_t)HardFault_Handler,
    [4]  = (uint32_t)MemManage_Handler,
    [5]  = (uint32_t)BusFault_Handler,
    [6]  = (uint32_t)UsageFault_Handler,
    [11] = (uint32_t)SVC_Handler,
    [12] = (uint32_t)Default_Handler,
    [13] = (uint32_t)Default_Handler,
    [14] = (uint32_t)PendSV_Handler,
    [15] = (uint32_t)SysTick_Handler,
    [16 + USBD_LP_CAN0_RX0_IRQn] = (uint32_t)USBD_LP_CAN0_RX0_IRQHandler,
    [16 + USART0_IRQn]           = (uint32_t)USART0_IRQHandler
};
