#include <stdint.h>
typedef struct {
    uint32_t s[32];
    uint32_t r[13];
    uint32_t apsr;
    uint8_t buffer[320];
} State;
#define ROUNDS 24
extern void (*const tests[])(void);
extern void (*const tests_end[])(void);

static uint32_t seed;
static uint32_t next(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}
static const uint32_t special[] = {0, 1, 2, 31, 32, 33, 255, 0x7FFFFFFF, 0x80000000, 0x80000001,
                                   0xFFFFFFFF, 0xFFFFFFFE, 0x8000, 0x7FFF, 0xFFFF, 0x10000};
static const uint32_t floats[] = {0, 0x80000000, 0x3F800000, 0xBF800000, 0x7F800000, 0xFF800000, 0x7FC00000,
                                  0x4F000000, 0xCF000000, 0x4F800000, 0x3F000000, 0x3FC00000, 0x40200000,
                                  0xBF000000, 0x42C80000, 0x3DCCCCCD};
static void fill(State* state, uint32_t index, uint32_t round) {
    seed = (index * 64 + round) * 2654435761u + 1;
    next();
    for(int i = 0; i < 32; i++) {
        const uint32_t x = next();
        /* Ordinary numbers: exponents around zero */
        state->s[i] = x & 1 ? floats[x >> 8 & 15] : (x & 0x807FFFFF) | ((x >> 24 & 63) + 96) << 23;
    }
    for(int i = 0; i < 13; i++) state->r[i] = next() & 1 ? special[next() >> 9 & 15] : next();
    state->r[6] = next() >> 7 & 15;
    state->r[7] = (uint32_t)(uintptr_t)state->buffer + 144;
    state->apsr = next() & 0xF0000000;
    for(int i = 0; i < 320; i++) state->buffer[i] = next() >> 11;
}
