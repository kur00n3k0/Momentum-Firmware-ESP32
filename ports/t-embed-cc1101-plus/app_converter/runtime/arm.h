/**
 * @file arm.h
 * Interpreter for the code of Flipper Zero applications: Thumb-2 of the Cortex-M4 with its FPU
 *
 * The application shares the address space with the firmware, there is no translation of
 * addresses. Everything outside of its code is reached through the functions at the end.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The return address of a call from outside. Odd like all code addresses, in no valid region. */
#define ARM_EXIT 0xFFFFFFFDU

typedef struct {
    uint32_t r[16];
    union {
        uint32_t s[32];
        float f[32];
    };
    /* N is the top bit of n, Z is set when z is zero */
    uint32_t n, z;
    uint32_t c, v; /**< 0 or 1 */
    uint32_t q;
    uint32_t fpscr;
    uint32_t exclusive; /**< value read by the last LDREX */
    void* thread; /**< for the bridge */
} ArmCpu;

/* Where the code is, set once before the first call */
extern uint32_t arm_code_start;
extern uint32_t arm_code_size;

/** Run from r[15] until the code returns to ARM_EXIT */
void arm_run(ArmCpu* cpu);

/* Provided by the bridge */

/** A jump out of the code. The arguments are in the registers, the result goes there as well.
 *
 * @return where to go on, usually r[14]
 */
uint32_t arm_leave(ArmCpu* cpu, uint32_t address);

/** Access to an address that is not ordinary memory of the ESP32-S3 */
uint32_t arm_slow_load(ArmCpu* cpu, uint32_t address, uint32_t size);
void arm_slow_store(ArmCpu* cpu, uint32_t address, uint32_t size, uint32_t value);

/** Is this thread in an interrupt or are interrupts off, for MRS */
uint32_t arm_read_special(uint32_t number);
void arm_interrupts(bool enable);

/** Compare and swap that no other thread can interrupt */
bool arm_store_exclusive(uint32_t address, uint32_t size, uint32_t expected, uint32_t value);

_Noreturn void arm_fault(ArmCpu* cpu, uint32_t address, const char* reason);
