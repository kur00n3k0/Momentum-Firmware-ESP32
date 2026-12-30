@ Runs one test with the registers of a State, see test.h
    .syntax unified
    .thumb
    .cpu cortex-m4
    .fpu fpv4-sp-d16
    .text
    .global run_test
    .thumb_func
run_test: @ r0: state, r1: test
    push {r4-r12, lr}
    vpush {s16-s31}
    push {r0, r1}
    vldmia r0!, {s0-s31}
    ldr r1, [r0, #52]
    msr apsr_nzcvq, r1
    ldm r0, {r0-r12}
    ldr lr, [sp, #4]
    blx lr
    str r0, [sp, #4]
    mrs r0, apsr
    push {r0, r1}
    ldr r0, [sp, #8]
    add r0, #128 + 4
    stm r0!, {r1-r12}
    ldr r1, [sp, #0]
    and r1, r1, #0xF8000000
    str r1, [r0]
    ldr r1, [sp, #12]
    str r1, [r0, #-52]
    sub r0, #128 + 52
    vstmia r0, {s0-s31}
    add sp, #16
    vpop {s16-s31}
    pop {r4-r12, pc}
