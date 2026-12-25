#ifndef SF32_RTCONFIG_H
#define SF32_RTCONFIG_H

/* Bare-metal minimal configuration for SiFli-SDK HAL (no RT-Thread) */
#define SOC_BF0_HCPU              1
#define SF32LB52X                 1
#define BSP_USING_NO_OS           1
#define BSP_USING_MPI1            1
#define BSP_USING_NOR_FLASH       1
#define BSP_ENABLE_QSPI1          1
#define BSP_QSPI1_MODE            0
#define BSP_QSPI1_MEM_SIZE        4
#define RT_TICK_PER_SECOND        1000
#define HAL_TICK_PER_SECOND       1000

#endif /* SF32_RTCONFIG_H */
