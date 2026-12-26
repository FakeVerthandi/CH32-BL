#include <stdint.h>
#include <string.h>
#include "register.h"

/* Cortex-M33 vector table for SF32LB52x HCPU (16 core + 100 external IRQs).
 * USART1_IRQn = 59 (vector slot 16 + 59 = 75). */

extern uint32_t Image$$ARM_LIB_STACK$$ZI$$Limit;
extern void __main(void);

void Reset_Handler(void);
void Default_Handler(void);
void SysTick_Handler(void);
void USART1_IRQHandler(void);

__attribute__((weak)) void NMI_Handler(void)         { Default_Handler(); }
__attribute__((weak)) void HardFault_Handler(void)   { Default_Handler(); }
__attribute__((weak)) void MemManage_Handler(void)   { Default_Handler(); }
__attribute__((weak)) void BusFault_Handler(void)    { Default_Handler(); }
__attribute__((weak)) void UsageFault_Handler(void)  { Default_Handler(); }
__attribute__((weak)) void SecureFault_Handler(void) { Default_Handler(); }
__attribute__((weak)) void SVC_Handler(void)         { Default_Handler(); }
__attribute__((weak)) void DebugMon_Handler(void)    { Default_Handler(); }
__attribute__((weak)) void PendSV_Handler(void)      { Default_Handler(); }
__attribute__((weak)) void SysTick_Handler(void)     { }
__attribute__((weak)) void USART1_IRQHandler(void)   { Default_Handler(); }

void Default_Handler(void)
{
    for (;;) {
        __NOP();
    }
}

typedef void (*vec_fn_t)(void);

__attribute__((section("RESET"), used))
const vec_fn_t __Vectors[16 + 100] = {
    [0]       = (vec_fn_t)(uintptr_t)&Image$$ARM_LIB_STACK$$ZI$$Limit,
    [1]       = Reset_Handler,
    [2]       = NMI_Handler,
    [3]       = HardFault_Handler,
    [4]       = MemManage_Handler,
    [5]       = BusFault_Handler,
    [6]       = UsageFault_Handler,
    [7]       = SecureFault_Handler,
    [11]      = SVC_Handler,
    [12]      = DebugMon_Handler,
    [14]      = PendSV_Handler,
    [15]      = SysTick_Handler,
    [16 + 59] = USART1_IRQHandler,
};

/* SRAM mirror of the vector table so IRQs never fetch from XIP Flash during erase/write */
static vec_fn_t s_sram_vectors[16 + 100] __attribute__((aligned(512)));

void sf32_bl_relocate_vtor_to_sram(void)
{
    memcpy(s_sram_vectors, __Vectors, sizeof(s_sram_vectors));
    __DSB();
    __ISB();
    SCB->VTOR = (uint32_t)(uintptr_t)s_sram_vectors;
    __DSB();
    __ISB();
}

void Reset_Handler(void)
{
    __disable_irq();
    __set_MSPLIM(0U);
    SCB->VTOR = (uint32_t)(uintptr_t)__Vectors;
    __DSB();
    __ISB();
    __main();
    for (;;) {
        __NOP();
    }
}
