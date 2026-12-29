#pragma once

#include <FreeRTOS.h>
#include <task.h>

/* furi/core/thread.c peeks into the TCB for the stack bounds. ESP-IDF keeps TCB_t
 * private, but StaticTask_t is its public mirror and the kernel asserts that both
 * have the same size. pxDummy6 mirrors pxStack, pxDummy8 mirrors pxEndOfStack. */
#if configRECORD_STACK_HIGH_ADDRESS != 1
#error "configRECORD_STACK_HIGH_ADDRESS is required"
#endif

typedef StaticTask_t TaskControlBlock;

#define pxStack      pxDummy6
#define pxEndOfStack pxDummy8
