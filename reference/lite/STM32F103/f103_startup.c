#include <stdint.h>
#include "f103_bl.h"

/* STM32F103C8T6 / CBT6 has 20 KiB SRAM: 0x20000000 .. 0x20004FFF. */
__asm__(".globl __initial_sp\n.equ __initial_sp, 0x20005000\n");

extern int main(void);
extern void __main(void);

void Reset_Handler(void);
void Default_Handler(void);

void Default_Handler(void) { for (;;) { __NOP(); } }
void HardFault_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void NMI_Handler(void) { for (;;) { __NOP(); } }
void MemManage_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void BusFault_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void UsageFault_Handler(void) { NVIC_SystemReset(); for (;;) { __NOP(); } }
void SVC_Handler(void) { for (;;) { __NOP(); } }
void PendSV_Handler(void) { for (;;) { __NOP(); } }
void SysTick_Handler(void) { for (;;) { __NOP(); } }

/* Weak aliases let USB Lite and UART Lite share one startup file with zero dead code. */
void USB_LP_CAN1_RX0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART1_IRQHandler(void)          __attribute__((weak, alias("Default_Handler")));

__attribute__((noreturn)) void Reset_Handler(void)
{
    f103_bl_clock_init();
    __main();
    for (;;) {
        __NOP();
    }
}

__attribute__((used, section(".isr_vector")))
const uint32_t g_vectors[16 + (USART1_IRQn + 1)] = {
    [0]  = 0x20005000UL,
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
    [16 + USB_LP_CAN1_RX0_IRQn] = (uint32_t)USB_LP_CAN1_RX0_IRQHandler,
    [16 + USART1_IRQn]          = (uint32_t)USART1_IRQHandler
};
