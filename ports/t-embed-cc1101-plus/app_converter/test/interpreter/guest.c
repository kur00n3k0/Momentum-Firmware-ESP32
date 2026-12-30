#include "test.h"
void run_test(State* state, void (*test)(void));
static State state __attribute__((section(".state"), aligned(16)));

static int syscall3(int number, int a, int b, int c) {
    register int r7 __asm__("r7") = number;
    register int r0 __asm__("r0") = a;
    register int r1 __asm__("r1") = b;
    register int r2 __asm__("r2") = c;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}
void _start(void) {
    for(uint32_t i = 0; tests + i < tests_end; i++) {
        for(uint32_t round = 0; round < ROUNDS; round++) {
            fill(&state, i, round);
            run_test(&state, tests[i]);
            state.r[7] -= (uint32_t)state.buffer;
            syscall3(4, 1, (int)&state, sizeof(state));
        }
    }
    syscall3(1, 0, 0, 0);
}
void* memset(void* p, int c, unsigned n) {
    for(char* q = p; n--;) *q++ = c;
    return p;
}
