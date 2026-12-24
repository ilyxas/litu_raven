#pragma once
#include "board.h"
#ifdef __cplusplus
extern "C" {
#endif
void raven_panic(void) __attribute__((noreturn));
#ifdef __cplusplus
}
#endif
#define configASSERT(x)                                                                                      \
    do {                                                                                                     \
        if (!(x))                                                                                            \
            raven_panic();                                                                                   \
    } while (0)

#define configCPU_CLOCK_HZ BOARD_SYSCLK_HZ
#define configTICK_RATE_HZ 1000
#define configTICK_TYPE_WIDTH_IN_BITS TICK_TYPE_WIDTH_32_BITS
#define configUSE_PREEMPTION 1
#define configUSE_TIME_SLICING 0
#define configMAX_PRIORITIES 3
#define configMINIMAL_STACK_SIZE 192
#define configMAX_TASK_NAME_LEN 12
#define configUSE_IDLE_HOOK 1
#define configUSE_TICK_HOOK 0
#define configUSE_TIMERS 0
#define configUSE_MUTEXES 1
#define configUSE_CO_ROUTINES 0
#define configSUPPORT_STATIC_ALLOCATION 1
#define configSUPPORT_DYNAMIC_ALLOCATION 0
#define configKERNEL_PROVIDED_STATIC_MEMORY 1
#define configCHECK_FOR_STACK_OVERFLOW 2
#define configKERNEL_INTERRUPT_PRIORITY (15U << 4)
#define configMAX_SYSCALL_INTERRUPT_PRIORITY (5U << 4)
#define INCLUDE_vTaskDelay 1
#define INCLUDE_vTaskSuspend 1
#define INCLUDE_uxTaskGetStackHighWaterMark 1
#define vPortSVCHandler SVC_Handler
#define xPortPendSVHandler PendSV_Handler
#define xPortSysTickHandler SysTick_Handler
