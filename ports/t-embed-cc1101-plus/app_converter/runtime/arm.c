/**
 * @file arm.c
 * See arm.h. The numbers of encodings are those of the ARMv7-M Architecture Reference Manual.
 */
#include "arm.h"

#include <math.h>
#include <string.h>

uint32_t arm_code_start;
uint32_t arm_code_size;

#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define NOINLINE    __attribute__((noinline))

/* Data bus of the ESP32-S3: flash and PSRAM from 0x3C000000, internal RAM up to 0x3FFFFFFF */
#define IS_MEMORY(address) LIKELY(((address) >> 26) == 0x0F)

#define PTR(type, address) ((type*)(uintptr_t)(address))

typedef uint32_t __attribute__((aligned(1), may_alias)) u32_any;
typedef uint16_t __attribute__((aligned(1), may_alias)) u16_any;

/* The hardware can do unaligned accesses, the compiler would split those of a packed type */
#ifdef __XTENSA__
#define MEM32(address) (*PTR(volatile uint32_t, address))
#define MEM16(address) (*PTR(volatile uint16_t, address))
#else
#define MEM32(address) (*PTR(u32_any, address))
#define MEM16(address) (*PTR(u16_any, address))
#endif
#define MEM8(address) (*PTR(volatile uint8_t, address))

static inline uint32_t load32(ArmCpu* cpu, uint32_t a) {
    return IS_MEMORY(a) ? MEM32(a) : arm_slow_load(cpu, a, 4);
}
static inline uint32_t load16(ArmCpu* cpu, uint32_t a) {
    return IS_MEMORY(a) ? MEM16(a) : arm_slow_load(cpu, a, 2);
}
static inline uint32_t load8(ArmCpu* cpu, uint32_t a) {
    return IS_MEMORY(a) ? MEM8(a) : arm_slow_load(cpu, a, 1);
}
static inline void store32(ArmCpu* cpu, uint32_t a, uint32_t value) {
    if(IS_MEMORY(a)) {
        MEM32(a) = value;
    } else {
        arm_slow_store(cpu, a, 4, value);
    }
}
static inline void store16(ArmCpu* cpu, uint32_t a, uint32_t value) {
    if(IS_MEMORY(a)) {
        MEM16(a) = value;
    } else {
        arm_slow_store(cpu, a, 2, value);
    }
}
static inline void store8(ArmCpu* cpu, uint32_t a, uint32_t value) {
    if(IS_MEMORY(a)) {
        MEM8(a) = value;
    } else {
        arm_slow_store(cpu, a, 1, value);
    }
}

static inline uint32_t ror32(uint32_t x, uint32_t n) {
    n &= 31;
    return n ? (x >> n) | (x << (32 - n)) : x;
}

static NOINLINE bool condition(uint32_t cond, uint32_t n, uint32_t z, uint32_t c, uint32_t v) {
    const uint32_t neg = n >> 31;
    bool result;
    switch(cond >> 1) {
    case 0: /* EQ */
        result = z == 0;
        break;
    case 1: /* CS */
        result = c;
        break;
    case 2: /* MI */
        result = neg;
        break;
    case 3: /* VS */
        result = v;
        break;
    case 4: /* HI */
        result = c && z;
        break;
    case 5: /* GE */
        result = neg == v;
        break;
    case 6: /* GT */
        result = z && neg == v;
        break;
    default: /* AL, and 15 is the same in an IT block */
        return true;
    }
    return result != (cond & 1);
}

/* Floating point. In functions of its own: an interrupt handler must not touch the FPU of the
 * ESP32-S3, and does not unless the application calculates with floats in there. */

static NOINLINE int32_t float_to_int(float x, bool is_signed, bool nearest) {
    if(isnan(x)) return 0;
    if(is_signed) {
        if(x >= 2147483648.0f) return INT32_MAX;
        if(x <= -2147483648.0f) return INT32_MIN;
        return nearest ? (int32_t)lrintf(x) : (int32_t)x;
    }
    if(x <= 0.0f) return 0;
    if(x >= 4294967296.0f) return (int32_t)UINT32_MAX;
    if(nearest) {
        /* Integers from 2^24 */
        if(x < 16777216.0f) return (int32_t)lrintf(x);
    }
    return (int32_t)(uint32_t)x;
}

static NOINLINE float expand_float(uint32_t imm8) {
    const uint32_t bits = (imm8 & 0x80) << 24 | ((imm8 & 0x40) ? 0x3E000000 : 0x40000000) |
                          (imm8 & 0x3F) << 19;
    float value;
    memcpy(&value, &bits, 4);
    return value;
}

static NOINLINE bool float_compute(ArmCpu* cpu, uint32_t h1, uint32_t h2) {
    if((h2 >> 8 & 15) != 10) return false; /* the M4 only has single precision */
    float* f = cpu->f;
    uint32_t* s = cpu->s;
    const uint32_t d = (h2 >> 12 & 15) << 1 | (h1 >> 6 & 1);
    const uint32_t n = (h1 & 15) << 1 | (h2 >> 7 & 1);
    const uint32_t m = (h2 & 15) << 1 | (h2 >> 5 & 1);
    const bool op = h2 & 0x40;

    switch((h1 >> 4 & 0x8) | (h1 >> 4 & 3)) {
    case 0: /* VMLA, VMLS: rounds twice */
    {
        volatile float product = f[n] * f[m];
        f[d] = op ? f[d] - product : f[d] + product;
        return true;
    }
    case 1: /* VNMLA, VNMLS */
    {
        volatile float product = f[n] * f[m];
        f[d] = op ? -f[d] - product : -f[d] + product;
        return true;
    }
    case 2: /* VMUL, VNMUL */
        f[d] = op ? -(f[n] * f[m]) : f[n] * f[m];
        return true;
    case 3: /* VADD, VSUB */
        f[d] = op ? f[n] - f[m] : f[n] + f[m];
        return true;
    case 8: /* VDIV */
        if(op) return false;
        f[d] = f[n] / f[m];
        return true;
    case 9: /* VFNMA, VFNMS */
        f[d] = fmaf(op ? -f[n] : f[n], f[m], -f[d]);
        return true;
    case 10: /* VFMA, VFMS */
        f[d] = fmaf(op ? -f[n] : f[n], f[m], f[d]);
        return true;
    case 11:
        break;
    default:
        return false;
    }

    if(!op) {
        f[d] = expand_float((h1 & 15) << 4 | (h2 & 15));
        return true;
    }
    const bool top = h2 & 0x80;
    switch(h1 & 15) {
    case 0: /* VMOV, VABS */
        s[d] = top ? s[m] & 0x7FFFFFFF : s[m];
        return true;
    case 1: /* VNEG, VSQRT */
        if(top) {
            f[d] = sqrtf(f[m]);
        } else {
            s[d] = s[m] ^ 0x80000000;
        }
        return true;
    case 4: /* VCMP */
    case 5: /* VCMP with zero */
    {
        const float a = f[d], b = (h1 & 1) ? 0.0f : f[m];
        uint32_t flags;
        if(isnan(a) || isnan(b)) {
            flags = 3;
        } else if(a == b) {
            flags = 6;
        } else {
            flags = a < b ? 8 : 2;
        }
        cpu->fpscr = (cpu->fpscr & 0x0FFFFFFF) | flags << 28;
        return true;
    }
    case 8: /* VCVT from integer */
        f[d] = top ? (float)(int32_t)s[m] : (float)s[m];
        return true;
    case 12: /* VCVT to unsigned, VCVTR rounds */
        s[d] = float_to_int(f[m], false, !top);
        return true;
    case 13:
        s[d] = float_to_int(f[m], true, !top);
        return true;
    case 10: /* VCVT from fixed point */
    case 11:
    case 14: /* to fixed point */
    case 15: {
        const uint32_t size = top ? 32 : 16;
        const uint32_t fraction = size - ((h2 & 15) << 1 | (h2 >> 5 & 1));
        const bool is_signed = !(h1 & 1);
        if(h1 & 4) {
            const float x = ldexpf(f[d], fraction);
            if(size == 32) {
                s[d] = float_to_int(x, is_signed, false);
            } else if(is_signed) {
                const int32_t value = float_to_int(x, true, false);
                s[d] = value > 32767 ? 32767 : value < -32768 ? -32768 : value;
            } else {
                const uint32_t value = float_to_int(x, false, false);
                s[d] = value > 65535 ? 65535 : value;
            }
        } else {
            float value;
            if(size == 32) {
                value = is_signed ? (float)(int32_t)s[d] : (float)s[d];
            } else {
                value = is_signed ? (float)(int16_t)s[d] : (float)(uint16_t)s[d];
            }
            f[d] = ldexpf(value, -(int)fraction);
        }
        return true;
    }
    default:
        return false;
    }
}

/* Coprocessor instructions 10 and 11 other than arithmetic: copies between registers and memory.
 * Does not use the FPU. */
static NOINLINE bool float_move(ArmCpu* cpu, uint32_t h1, uint32_t h2, uint32_t pc) {
    uint32_t* r = cpu->r;
    uint32_t* s = cpu->s;
    const bool is_double = h2 & 0x100;
    const uint32_t t = h2 >> 12;

    if((h1 & 0xFF00) == 0xEE00) { /* one core register */
        const uint32_t n = (h1 & 15) << 1 | (h2 >> 7 & 1);
        const bool load = h1 & 0x10;
        switch(h1 >> 5 & 7) {
        case 0:
            if(is_double) { /* half of a double register */
                const uint32_t index = (h1 & 15) << 1;
                if(load) {
                    r[t] = s[index];
                } else {
                    s[index] = r[t];
                }
            } else if(load) {
                r[t] = s[n];
            } else {
                s[n] = r[t];
            }
            return true;
        case 1:
            if(!is_double) return false;
            if(load) {
                r[t] = s[((h1 & 15) << 1) + 1];
            } else {
                s[((h1 & 15) << 1) + 1] = r[t];
            }
            return true;
        case 7: /* VMRS, VMSR */
            if((h1 & 15) != 1) return false;
            if(!load) {
                cpu->fpscr = r[t];
            } else if(t == 15) {
                cpu->n = cpu->fpscr;
                cpu->z = !(cpu->fpscr & 0x40000000);
                cpu->c = cpu->fpscr >> 29 & 1;
                cpu->v = cpu->fpscr >> 28 & 1;
            } else {
                r[t] = cpu->fpscr;
            }
            return true;
        default:
            return false;
        }
    }

    const uint32_t rn = h1 & 15;
    if((h1 & 0xFFE0) == 0xEC40) { /* two core registers */
        const uint32_t m = is_double ? (h2 & 15) << 1 : (h2 & 15) << 1 | (h2 >> 5 & 1);
        if(m > 30) return false;
        if(h1 & 0x10) {
            r[t] = s[m];
            r[rn] = s[m + 1];
        } else {
            s[m] = r[t];
            s[m + 1] = r[rn];
        }
        return true;
    }

    /* Memory */
    const uint32_t d = is_double ? t << 1 : t << 1 | (h1 >> 6 & 1);
    const uint32_t imm = (h2 & 0xFF) << 2;
    const bool load = h1 & 0x10;
    uint32_t address = rn == 15 ? pc & ~3U : r[rn];
    uint32_t count;
    if((h1 & 0x120) == 0x100) { /* VLDR, VSTR */
        address = (h1 & 0x80) ? address + imm : address - imm;
        count = is_double ? 2 : 1;
    } else {
        count = is_double ? (h2 & 0xFE) : (h2 & 0xFF);
        if(h1 & 0x100) address -= imm;
        if(h1 & 0x20) r[rn] = (h1 & 0x100) ? address : address + imm;
    }
    if(d + count > 32) return false;
    for(uint32_t i = 0; i < count; i++, address += 4) {
        if(load) {
            s[d + i] = load32(cpu, address);
        } else {
            store32(cpu, address, s[d + i]);
        }
    }
    return true;
}

/* 32-bit multiplications and the rare rest of the data processing with registers */
static NOINLINE bool multiply(ArmCpu* cpu, uint32_t h1, uint32_t h2) {
    uint32_t* r = cpu->r;
    const uint32_t a = r[h1 & 15], b = r[h2 & 15];
    const uint32_t rd = h2 >> 8 & 15, ra = h2 >> 12;
    const uint32_t op2 = h2 >> 4 & 15;

    if(h1 & 0x80) { /* 64 bit, and divisions */
        const uint64_t accumulator = (uint64_t)r[rd] << 32 | r[ra];
        uint64_t result;
        switch(h1 >> 4 & 7) {
        case 0:
            result = (int64_t)(int32_t)a * (int32_t)b;
            break;
        case 1:
            if(b == 0) {
                r[rd] = 0;
            } else if(a == 0x80000000 && b == 0xFFFFFFFF) {
                r[rd] = a;
            } else {
                r[rd] = (int32_t)a / (int32_t)b;
            }
            return true;
        case 2:
            result = (uint64_t)a * b;
            break;
        case 3:
            r[rd] = b ? a / b : 0;
            return true;
        case 4:
            if(op2 == 0) {
                result = accumulator + (int64_t)(int32_t)a * (int32_t)b;
            } else if((op2 & 12) == 8) {
                const int32_t x = (int16_t)(op2 & 2 ? a >> 16 : a);
                const int32_t y = (int16_t)(op2 & 1 ? b >> 16 : b);
                result = accumulator + (int64_t)(x * y);
            } else if((op2 & 14) == 12) {
                const uint32_t w = op2 & 1 ? ror32(b, 16) : b;
                result = accumulator + (int64_t)((int32_t)(int16_t)a * (int16_t)w) +
                         (int64_t)((int32_t)(int16_t)(a >> 16) * (int16_t)(w >> 16));
            } else {
                return false;
            }
            break;
        case 6:
            if(op2 == 0) {
                result = accumulator + (uint64_t)a * b;
            } else if(op2 == 6) {
                result = (uint64_t)a * b + r[rd] + r[ra];
            } else {
                return false;
            }
            break;
        default:
            return false;
        }
        r[ra] = (uint32_t)result;
        r[rd] = (uint32_t)(result >> 32);
        return true;
    }

    const uint32_t add = ra == 15 ? 0 : r[ra];
    const int32_t x = (int16_t)(op2 & 2 ? a >> 16 : a);
    const int32_t y = (int16_t)(op2 & 1 ? b >> 16 : b);
    int64_t sum;
    switch(h1 >> 4 & 7) {
    case 0:
        if(op2 == 0) {
            r[rd] = a * b + add;
        } else if(op2 == 1) {
            r[rd] = r[ra] - a * b;
        } else {
            return false;
        }
        return true;
    case 1: /* SMLAxy, SMULxy */
        sum = (int64_t)(x * y) + (int32_t)add;
        break;
    case 2: /* SMLAD, SMUAD */
    case 4: /* SMLSD, SMUSD */
    {
        const uint32_t w = op2 & 1 ? ror32(b, 16) : b;
        const int64_t low = (int32_t)(int16_t)a * (int16_t)w;
        const int64_t high = (int32_t)(int16_t)(a >> 16) * (int16_t)(w >> 16);
        sum = ((h1 >> 4 & 7) == 2 ? low + high : low - high) + (int32_t)add;
        break;
    }
    case 3: /* SMLAWy, SMULWy */
        sum = ((int64_t)(int32_t)a * y >> 16) + (int32_t)add;
        break;
    case 5: /* SMMLA, SMMUL */
        r[rd] =
            (((uint64_t)add << 32) + (int64_t)(int32_t)a * (int32_t)b + (op2 & 1 ? 1U << 31 : 0)) >>
            32;
        return true;
    default:
        return false;
    }
    if(sum != (int32_t)sum) cpu->q = 1;
    r[rd] = (uint32_t)sum;
    return true;
}

/* SXTB and so on with an addition, bit operations: 0xFA80 to 0xFABF, 0xFA00 with bit 7 */
static NOINLINE bool extend_and_misc(ArmCpu* cpu, uint32_t h1, uint32_t h2) {
    uint32_t* r = cpu->r;
    const uint32_t rn = h1 & 15, rd = h2 >> 8 & 15;
    const uint32_t m = r[h2 & 15];

    if(!(h1 & 0x80)) {
        if((h2 & 0x40) != 0) return false;
        const uint32_t x = ror32(m, (h2 >> 4 & 3) << 3);
        const uint32_t add = rn == 15 ? 0 : r[rn];
        switch(h1 >> 4 & 7) {
        case 0:
            r[rd] = add + (int16_t)x;
            return true;
        case 1:
            r[rd] = add + (uint16_t)x;
            return true;
        case 2:
            r[rd] = ((add + (int8_t)x) & 0xFFFF) |
                    ((add >> 16) + (uint32_t)(int8_t)(x >> 16)) << 16;
            return true;
        case 3:
            r[rd] = ((add + (uint8_t)x) & 0xFFFF) | ((add >> 16) + (uint8_t)(x >> 16)) << 16;
            return true;
        case 4:
            r[rd] = add + (int8_t)x;
            return true;
        case 5:
            r[rd] = add + (uint8_t)x;
            return true;
        default:
            return false;
        }
    }
    if((h2 & 0xC0) != 0x80) return false; /* several additions in one register */
    switch((h1 >> 4 & 7) << 2 | (h2 >> 4 & 3)) {
    case 0: /* QADD */
    case 2: /* QSUB */
    {
        const int64_t a = (int32_t)m, b = (int32_t)r[rn];
        const int64_t sum = h2 & 0x20 ? a - b : a + b;
        const int64_t clamped = sum > INT32_MAX ? INT32_MAX : sum < INT32_MIN ? INT32_MIN : sum;
        if(clamped != sum) cpu->q = 1;
        r[rd] = (uint32_t)clamped;
        return true;
    }
    case 4:
        r[rd] = __builtin_bswap32(m);
        return true;
    case 5:
        r[rd] = (m >> 8 & 0x00FF00FF) | (m << 8 & 0xFF00FF00);
        return true;
    case 6: {
        uint32_t x = (m >> 1 & 0x55555555) | (m << 1 & 0xAAAAAAAA);
        x = (x >> 2 & 0x33333333) | (x << 2 & 0xCCCCCCCC);
        x = (x >> 4 & 0x0F0F0F0F) | (x << 4 & 0xF0F0F0F0);
        r[rd] = __builtin_bswap32(x);
        return true;
    }
    case 7:
        r[rd] = (int16_t)((m >> 8 & 0xFF) | (m << 8 & 0xFF00));
        return true;
    case 12:
        r[rd] = m ? __builtin_clz(m) : 32;
        return true;
    default:
        return false;
    }
}

/* LDREX, STREX and those for bytes and half words. TBB and TBH are not here. */
static NOINLINE bool exclusive(ArmCpu* cpu, uint32_t h1, uint32_t h2) {
    uint32_t* r = cpu->r;
    uint32_t address = r[h1 & 15];
    const uint32_t rt = h2 >> 12;
    uint32_t size, rd;
    if((h1 & 0xFFE0) == 0xE840) {
        size = 4;
        address += (h2 & 0xFF) << 2;
        rd = h2 >> 8 & 15;
    } else {
        const uint32_t op = h2 >> 4 & 15;
        if(op != 4 && op != 5) return false;
        size = op == 4 ? 1 : 2;
        rd = h2 & 15;
    }
    if(h1 & 0x10) {
        const uint32_t value = size == 4 ? load32(cpu, address) :
                               size == 2 ? load16(cpu, address) :
                                           load8(cpu, address);
        cpu->exclusive = value;
        r[rt] = value;
    } else {
        r[rd] = !arm_store_exclusive(address, size, cpu->exclusive, r[rt]);
    }
    return true;
}

void arm_run(ArmCpu* cpu) {
    uint32_t* const r = cpu->r;
    uint32_t pc = r[15] & ~1U;
    uint32_t n = cpu->n, z = cpu->z, c = cpu->c, v = cpu->v;
    /* State of the IT block, 0x100 marks a new one */
    uint32_t it = 0;
    uint32_t op, h2 = 0;
    uint32_t target;

#define LO0     (op & 7)
#define LO3     (op >> 3 & 7)
#define LO6     (op >> 6 & 7)
#define LO8     (op >> 8 & 7)
#define SETFLAGS LIKELY(!it)
#define SET_NZ(x) (n = z = (x))
#define UNDEFINED \
    do {          \
        goto undefined; \
    } while(0)

#define ADD_FLAGS(a, b, result) \
    do {                        \
        c = (result) < (a);     \
        v = (~((a) ^ (b)) & ((a) ^ (result))) >> 31; \
        SET_NZ(result);         \
    } while(0)
#define SUB_FLAGS(a, b, result) \
    do {                        \
        c = (a) >= (b);         \
        v = (((a) ^ (b)) & ((a) ^ (result))) >> 31; \
        SET_NZ(result);         \
    } while(0)

    for(;;) {
        op = *PTR(const uint16_t, pc);

        if(UNLIKELY(it)) {
            if(it & 0x100) {
                it &= 0xFF;
            } else {
                it = (it & 7) ? (it & 0xE0) | (it << 1 & 0x1F) : 0;
            }
            if(it && !condition(it >> 4, n, z, c, v)) {
                pc += op >= 0xE800 ? 4 : 2;
                continue;
            }
        }
        pc += 2;

        switch(op >> 8) {
        case 0x00 ... 0x07: { /* LSL */
            const uint32_t shift = op >> 6 & 31;
            const uint32_t m = r[LO3];
            const uint32_t result = m << shift;
            if(SETFLAGS) {
                if(shift) c = m >> (32 - shift) & 1;
                SET_NZ(result);
            }
            r[LO0] = result;
            break;
        }
        case 0x08 ... 0x0F: { /* LSR */
            const uint32_t shift = op >> 6 & 31;
            const uint32_t m = r[LO3];
            const uint32_t result = shift ? m >> shift : 0;
            if(SETFLAGS) {
                c = m >> ((shift - 1) & 31) & 1;
                SET_NZ(result);
            }
            r[LO0] = result;
            break;
        }
        case 0x10 ... 0x17: { /* ASR */
            const uint32_t shift = op >> 6 & 31;
            const uint32_t m = r[LO3];
            const uint32_t result = (int32_t)m >> (shift ? shift : 31);
            if(SETFLAGS) {
                c = m >> ((shift - 1) & 31) & 1;
                SET_NZ(result);
            }
            r[LO0] = result;
            break;
        }
        case 0x18 ... 0x19: {
            const uint32_t a = r[LO3], b = r[LO6];
            const uint32_t result = a + b;
            if(SETFLAGS) ADD_FLAGS(a, b, result);
            r[LO0] = result;
            break;
        }
        case 0x1A ... 0x1B: {
            const uint32_t a = r[LO3], b = r[LO6];
            const uint32_t result = a - b;
            if(SETFLAGS) SUB_FLAGS(a, b, result);
            r[LO0] = result;
            break;
        }
        case 0x1C ... 0x1D: {
            const uint32_t a = r[LO3], b = LO6;
            const uint32_t result = a + b;
            if(SETFLAGS) ADD_FLAGS(a, b, result);
            r[LO0] = result;
            break;
        }
        case 0x1E ... 0x1F: {
            const uint32_t a = r[LO3], b = LO6;
            const uint32_t result = a - b;
            if(SETFLAGS) SUB_FLAGS(a, b, result);
            r[LO0] = result;
            break;
        }
        case 0x20 ... 0x27: {
            const uint32_t result = op & 0xFF;
            if(SETFLAGS) SET_NZ(result);
            r[LO8] = result;
            break;
        }
        case 0x28 ... 0x2F: {
            const uint32_t a = r[LO8], b = op & 0xFF;
            const uint32_t result = a - b;
            SUB_FLAGS(a, b, result);
            break;
        }
        case 0x30 ... 0x37: {
            const uint32_t a = r[LO8], b = op & 0xFF;
            const uint32_t result = a + b;
            if(SETFLAGS) ADD_FLAGS(a, b, result);
            r[LO8] = result;
            break;
        }
        case 0x38 ... 0x3F: {
            const uint32_t a = r[LO8], b = op & 0xFF;
            const uint32_t result = a - b;
            if(SETFLAGS) SUB_FLAGS(a, b, result);
            r[LO8] = result;
            break;
        }
        case 0x40 ... 0x43: {
            const uint32_t rd = LO0;
            const uint32_t a = r[rd], b = r[LO3];
            uint32_t result;
            switch(op >> 6 & 15) {
            case 0:
                result = a & b;
                break;
            case 1:
                result = a ^ b;
                break;
            case 2: /* LSL */
            {
                const uint32_t shift = b & 0xFF;
                result = shift < 32 ? a << shift : 0;
                if(SETFLAGS && shift) c = shift <= 32 ? a >> (32 - shift) & 1 : 0;
                break;
            }
            case 3: /* LSR */
            {
                const uint32_t shift = b & 0xFF;
                result = shift < 32 ? a >> shift : 0;
                if(SETFLAGS && shift) c = shift <= 32 ? a >> (shift - 1) & 1 : 0;
                break;
            }
            case 4: /* ASR */
            {
                const uint32_t shift = b & 0xFF;
                result = (int32_t)a >> (shift < 32 ? shift : 31);
                if(SETFLAGS && shift) c = (shift <= 32 ? a >> (shift - 1) : a >> 31) & 1;
                break;
            }
            case 5: /* ADC */
            {
                const uint64_t sum = (uint64_t)a + b + c;
                result = (uint32_t)sum;
                if(SETFLAGS) {
                    c = sum >> 32;
                    v = (~(a ^ b) & (a ^ result)) >> 31;
                }
                break;
            }
            case 6: /* SBC */
            {
                const uint64_t sum = (uint64_t)a + (uint32_t)~b + c;
                result = (uint32_t)sum;
                if(SETFLAGS) {
                    c = sum >> 32;
                    v = ((a ^ b) & (a ^ result)) >> 31;
                }
                break;
            }
            case 7: /* ROR */
            {
                const uint32_t shift = b & 0xFF;
                result = ror32(a, shift);
                if(SETFLAGS && shift) c = result >> 31;
                break;
            }
            case 8:
                SET_NZ(a & b);
                continue;
            case 9: /* RSB #0 */
                result = -b;
                if(SETFLAGS) {
                    c = b == 0;
                    v = (b & result) >> 31;
                }
                break;
            case 10:
                result = a - b;
                SUB_FLAGS(a, b, result);
                continue;
            case 11:
                result = a + b;
                ADD_FLAGS(a, b, result);
                continue;
            case 12:
                result = a | b;
                break;
            case 13:
                result = a * b;
                break;
            case 14:
                result = a & ~b;
                break;
            default:
                result = ~b;
                break;
            }
            if(SETFLAGS) SET_NZ(result);
            r[rd] = result;
            break;
        }
        case 0x44: { /* ADD with any register */
            const uint32_t rd = LO0 | (op >> 4 & 8), rm = op >> 3 & 15;
            const uint32_t b = rm == 15 ? pc + 2 : r[rm];
            if(UNLIKELY(rd == 15)) {
                target = (pc + 2 + b) | 1;
                goto jump;
            }
            r[rd] += b;
            break;
        }
        case 0x45: {
            const uint32_t rn = LO0 | (op >> 4 & 8), rm = op >> 3 & 15;
            const uint32_t a = rn == 15 ? pc + 2 : r[rn], b = rm == 15 ? pc + 2 : r[rm];
            const uint32_t result = a - b;
            SUB_FLAGS(a, b, result);
            break;
        }
        case 0x46: {
            const uint32_t rd = LO0 | (op >> 4 & 8), rm = op >> 3 & 15;
            const uint32_t value = rm == 15 ? pc + 2 : r[rm];
            if(UNLIKELY(rd == 15)) {
                target = value | 1;
                goto jump;
            }
            r[rd] = value;
            break;
        }
        case 0x47: /* BX, BLX */
            target = r[op >> 3 & 15];
            if(op & 0x80) r[14] = pc | 1;
            goto jump;
        case 0x48 ... 0x4F: {
            /* Next to the code, always memory */
            r[LO8] = *PTR(const uint32_t, ((pc + 2) & ~3U) + ((op & 0xFF) << 2));
            break;
        }
        case 0x50 ... 0x51:
            store32(cpu, r[LO3] + r[LO6], r[LO0]);
            break;
        case 0x52 ... 0x53:
            store16(cpu, r[LO3] + r[LO6], r[LO0]);
            break;
        case 0x54 ... 0x55:
            store8(cpu, r[LO3] + r[LO6], r[LO0]);
            break;
        case 0x56 ... 0x57:
            r[LO0] = (int8_t)load8(cpu, r[LO3] + r[LO6]);
            break;
        case 0x58 ... 0x59:
            r[LO0] = load32(cpu, r[LO3] + r[LO6]);
            break;
        case 0x5A ... 0x5B:
            r[LO0] = load16(cpu, r[LO3] + r[LO6]);
            break;
        case 0x5C ... 0x5D:
            r[LO0] = load8(cpu, r[LO3] + r[LO6]);
            break;
        case 0x5E ... 0x5F:
            r[LO0] = (int16_t)load16(cpu, r[LO3] + r[LO6]);
            break;
        case 0x60 ... 0x67:
            store32(cpu, r[LO3] + (op >> 4 & 0x7C), r[LO0]);
            break;
        case 0x68 ... 0x6F:
            r[LO0] = load32(cpu, r[LO3] + (op >> 4 & 0x7C));
            break;
        case 0x70 ... 0x77:
            store8(cpu, r[LO3] + (op >> 6 & 31), r[LO0]);
            break;
        case 0x78 ... 0x7F:
            r[LO0] = load8(cpu, r[LO3] + (op >> 6 & 31));
            break;
        case 0x80 ... 0x87:
            store16(cpu, r[LO3] + (op >> 5 & 0x3E), r[LO0]);
            break;
        case 0x88 ... 0x8F:
            r[LO0] = load16(cpu, r[LO3] + (op >> 5 & 0x3E));
            break;
        case 0x90 ... 0x97:
            store32(cpu, r[13] + ((op & 0xFF) << 2), r[LO8]);
            break;
        case 0x98 ... 0x9F:
            r[LO8] = load32(cpu, r[13] + ((op & 0xFF) << 2));
            break;
        case 0xA0 ... 0xA7:
            r[LO8] = ((pc + 2) & ~3U) + ((op & 0xFF) << 2);
            break;
        case 0xA8 ... 0xAF:
            r[LO8] = r[13] + ((op & 0xFF) << 2);
            break;
        case 0xB0:
            if(op & 0x80) {
                r[13] -= (op & 0x7F) << 2;
            } else {
                r[13] += (op & 0x7F) << 2;
            }
            break;
        case 0xB1:
        case 0xB3:
            if(r[LO0] == 0) pc += 2 + ((op >> 2 & 0x3E) | (op >> 3 & 0x40));
            break;
        case 0xB9:
        case 0xBB:
            if(r[LO0] != 0) pc += 2 + ((op >> 2 & 0x3E) | (op >> 3 & 0x40));
            break;
        case 0xB2: {
            const uint32_t m = r[LO3];
            const uint32_t kind = op >> 6 & 3;
            r[LO0] = kind == 0 ? (uint32_t)(int16_t)m :
                     kind == 1 ? (uint32_t)(int8_t)m :
                     kind == 2 ? (uint16_t)m :
                                 (uint8_t)m;
            break;
        }
        case 0xB4:
        case 0xB5: {
            uint32_t list = (op & 0xFF) | (op & 0x100) << 6;
            uint32_t address = r[13] - 4 * __builtin_popcount(list);
            r[13] = address;
            for(uint32_t i = 0; list; i++, list >>= 1) {
                if(list & 1) {
                    MEM32(address) = r[i];
                    address += 4;
                }
            }
            break;
        }
        case 0xB6:
            if((op & 0xFFEC) != 0xB660) UNDEFINED;
            if(op & 3) arm_interrupts(!(op & 0x10));
            break;
        case 0xBA: {
            const uint32_t m = r[LO3];
            switch(op >> 6 & 3) {
            case 0:
                r[LO0] = __builtin_bswap32(m);
                break;
            case 1:
                r[LO0] = (m >> 8 & 0x00FF00FF) | (m << 8 & 0xFF00FF00);
                break;
            case 3:
                r[LO0] = (int16_t)((m >> 8 & 0xFF) | (m << 8 & 0xFF00));
                break;
            default:
                UNDEFINED;
            }
            break;
        }
        case 0xBC:
        case 0xBD: {
            uint32_t list = op & 0xFF;
            uint32_t address = r[13];
            for(uint32_t i = 0; list; i++, list >>= 1) {
                if(list & 1) {
                    r[i] = MEM32(address);
                    address += 4;
                }
            }
            if(op & 0x100) {
                target = MEM32(address);
                r[13] = address + 4;
                goto jump;
            }
            r[13] = address;
            break;
        }
        case 0xBE:
            r[15] = pc - 2;
            arm_fault(cpu, pc - 2, "Breakpoint in ARM code");
        case 0xBF: /* IT, or a hint */
            if(op & 15) it = 0x100 | (op & 0xFF);
            break;
        case 0xC0 ... 0xC7: {
            uint32_t address = r[LO8];
            for(uint32_t i = 0, list = op & 0xFF; list; i++, list >>= 1) {
                if(list & 1) {
                    store32(cpu, address, r[i]);
                    address += 4;
                }
            }
            r[LO8] = address;
            break;
        }
        case 0xC8 ... 0xCF: {
            const uint32_t rn = LO8;
            uint32_t address = r[rn];
            for(uint32_t i = 0, list = op & 0xFF; list; i++, list >>= 1) {
                if(list & 1) {
                    r[i] = load32(cpu, address);
                    address += 4;
                }
            }
            if(!(op >> rn & 1)) r[rn] = address;
            break;
        }

#define BRANCH_IF(test) \
    if(test) pc += 2 + ((int32_t)(int8_t)op << 1); \
    break

        case 0xD0:
            BRANCH_IF(z == 0);
        case 0xD1:
            BRANCH_IF(z != 0);
        case 0xD2:
            BRANCH_IF(c);
        case 0xD3:
            BRANCH_IF(!c);
        case 0xD4:
            BRANCH_IF((int32_t)n < 0);
        case 0xD5:
            BRANCH_IF((int32_t)n >= 0);
        case 0xD6:
            BRANCH_IF(v);
        case 0xD7:
            BRANCH_IF(!v);
        case 0xD8:
            BRANCH_IF(c && z);
        case 0xD9:
            BRANCH_IF(!c || !z);
        case 0xDA:
            BRANCH_IF(n >> 31 == v);
        case 0xDB:
            BRANCH_IF(n >> 31 != v);
        case 0xDC:
            BRANCH_IF(z && n >> 31 == v);
        case 0xDD:
            BRANCH_IF(!z || n >> 31 != v);

        case 0xE0 ... 0xE7:
            pc += 2 + ((int32_t)((uint32_t)op << 21) >> 20);
            break;

        /* 32 bit */
        case 0xE8 ... 0xE9: {
            h2 = *PTR(const uint16_t, pc);
            pc += 2;
            const uint32_t rn = op & 15;
            if(op & 0x40) {
                if(!(op & 0x120)) { /* neither P nor W */
                    if((op & 0xFFF0) == 0xE8D0 && (h2 & 0xE0) == 0) { /* TBB, TBH */
                        const uint32_t base = rn == 15 ? pc : r[rn];
                        const uint32_t index = r[h2 & 15];
                        const uint32_t offset = h2 & 0x10 ? load16(cpu, base + (index << 1)) :
                                                            load8(cpu, base + index);
                        pc += offset << 1;
                    } else if(!exclusive(cpu, op, h2)) {
                        UNDEFINED;
                    }
                    break;
                }
                /* LDRD, STRD */
                const uint32_t imm = (h2 & 0xFF) << 2;
                const uint32_t base = rn == 15 ? pc & ~3U : r[rn];
                const uint32_t moved = op & 0x80 ? base + imm : base - imm;
                const uint32_t address = op & 0x100 ? moved : base;
                if(op & 0x10) {
                    const uint32_t low = load32(cpu, address);
                    const uint32_t high = load32(cpu, address + 4);
                    if(op & 0x20) r[rn] = moved;
                    r[h2 >> 12] = low;
                    r[h2 >> 8 & 15] = high;
                } else {
                    store32(cpu, address, r[h2 >> 12]);
                    store32(cpu, address + 4, r[h2 >> 8 & 15]);
                    if(op & 0x20) r[rn] = moved;
                }
                break;
            }
            /* LDM, STM */
            const uint32_t mode = op >> 7 & 3;
            if(mode != 1 && mode != 2) UNDEFINED;
            uint32_t list = h2;
            const uint32_t size = 4 * __builtin_popcount(list);
            uint32_t address = mode == 2 ? r[rn] - size : r[rn];
            const uint32_t moved = mode == 2 ? address : address + size;
            if(op & 0x10) {
                if(op & 0x20) r[rn] = moved;
                for(uint32_t i = 0; i < 15 && list; i++, list >>= 1) {
                    if(list & 1) {
                        r[i] = load32(cpu, address);
                        address += 4;
                    }
                }
                if(h2 & 0x8000) {
                    target = load32(cpu, address);
                    goto jump;
                }
            } else {
                for(uint32_t i = 0; list; i++, list >>= 1) {
                    if(list & 1) {
                        store32(cpu, address, r[i]);
                        address += 4;
                    }
                }
                if(op & 0x20) r[rn] = moved;
            }
            break;
        }

        {
            /* Data processing, both kinds of the second operand end at "operate" */
            uint32_t b, carry, opcode;
        case 0xEA ... 0xEB: {
            h2 = *PTR(const uint16_t, pc);
            pc += 2;
            const uint32_t m = r[h2 & 15];
            const uint32_t shift = (h2 >> 10 & 0x1C) | (h2 >> 6 & 3);
            opcode = op >> 5 & 15;
            carry = c;
            switch(h2 >> 4 & 3) {
            case 0:
                b = m << shift;
                if(shift) carry = m >> (32 - shift) & 1;
                break;
            case 1:
                b = shift ? m >> shift : 0;
                carry = m >> ((shift - 1) & 31) & 1;
                break;
            case 2:
                b = (int32_t)m >> (shift ? shift : 31);
                carry = m >> ((shift - 1) & 31) & 1;
                break;
            default:
                if(shift) {
                    b = ror32(m, shift);
                    carry = b >> 31;
                } else { /* RRX */
                    b = c << 31 | m >> 1;
                    carry = m & 1;
                }
                break;
            }
            if(opcode == 6) { /* PKHBT, PKHTB */
                const uint32_t a = r[op & 15];
                r[h2 >> 8 & 15] = h2 & 0x20 ? (a & 0xFFFF0000) | (b & 0xFFFF) :
                                              (b & 0xFFFF0000) | (a & 0xFFFF);
                break;
            }
            goto operate;
        }
        case 0xF0 ... 0xF7: {
            h2 = *PTR(const uint16_t, pc);
            pc += 2;
            if(h2 & 0x8000) { /* branches and system */
                const uint32_t s = op >> 10 & 1;
                const uint32_t j1 = h2 >> 13 & 1, j2 = h2 >> 11 & 1;
                if(h2 & 0x1000) { /* BL, B.W */
                    int32_t offset = (op & 0x3FF) << 12 | (h2 & 0x7FF) << 1;
                    offset |= (j1 == s) << 23 | (j2 == s) << 22;
                    if(s) offset |= 0xFF000000;
                    if(h2 & 0x4000) r[14] = pc | 1;
                    pc += offset;
                } else if(h2 & 0x4000) {
                    UNDEFINED; /* BLX to ARM mode, or UDF.W */
                } else if((op & 0x380) != 0x380) {
                    if(condition(op >> 6 & 15, n, z, c, v)) {
                        int32_t offset = (op & 0x3F) << 12 | (h2 & 0x7FF) << 1 | j1 << 18 |
                                         j2 << 19;
                        if(s) offset |= 0xFFF00000;
                        pc += offset;
                    }
                } else if((op & 0xFFE0) == 0xF3E0) { /* MRS */
                    const uint32_t number = h2 & 0xFF;
                    uint32_t value;
                    if(number <= 3) {
                        value = (n & 0x80000000) | (uint32_t)(z == 0) << 30 | c << 29 | v << 28 |
                                cpu->q << 27;
                        if(number == 1 || number == 3) value |= arm_read_special(5);
                    } else if(number == 8 || number == 9) {
                        value = r[13];
                    } else {
                        value = arm_read_special(number);
                    }
                    r[h2 >> 8 & 15] = value;
                } else if((op & 0xFFE0) == 0xF380) { /* MSR */
                    const uint32_t number = h2 & 0xFF;
                    const uint32_t value = r[op & 15];
                    if(number <= 3) {
                        n = value;
                        z = !(value & 0x40000000);
                        c = value >> 29 & 1;
                        v = value >> 28 & 1;
                        cpu->q = value >> 27 & 1;
                    } else if(number == 16) {
                        arm_interrupts(!(value & 1));
                    } else if(number < 17 || number > 19) {
                        UNDEFINED;
                    }
                } else if((op & 0xFFF0) != 0xF3A0 && (op & 0xFFF0) != 0xF3B0) {
                    UNDEFINED; /* those two are hints and barriers */
                }
                break;
            }

            const uint32_t imm12 = (op & 0x400) << 1 | (h2 >> 4 & 0x700) | (h2 & 0xFF);
            if(op & 0x200) { /* plain immediate */
                const uint32_t rn = op & 15, rd = h2 >> 8 & 15;
                const uint32_t lsb = (h2 >> 10 & 0x1C) | (h2 >> 6 & 3);
                const uint32_t width = h2 & 31;
                switch(op >> 4 & 31) {
                case 0x00:
                    r[rd] = (rn == 15 ? pc & ~3U : r[rn]) + imm12;
                    break;
                case 0x0A:
                    r[rd] = (rn == 15 ? pc & ~3U : r[rn]) - imm12;
                    break;
                case 0x04:
                    r[rd] = rn << 12 | imm12;
                    break;
                case 0x0C:
                    r[rd] = (r[rd] & 0xFFFF) | rn << 28 | imm12 << 16;
                    break;
                case 0x10: /* SSAT */
                case 0x12: {
                    const int32_t x = op & 0x20 && (lsb || !(h2 & 0x20)) ?
                                          (int32_t)r[rn] >> (lsb ? lsb : 31) :
                                          (int32_t)(r[rn] << lsb);
                    if(op & 0x20 && lsb == 0) UNDEFINED; /* SSAT16 */
                    const int32_t limit = (int32_t)((1U << width) - 1);
                    const int32_t result = x > limit ? limit : x < ~limit ? ~limit : x;
                    if(result != x) cpu->q = 1;
                    r[rd] = result;
                    break;
                }
                case 0x18: /* USAT */
                case 0x1A: {
                    if(op & 0x20 && lsb == 0) UNDEFINED; /* USAT16 */
                    const int32_t x = op & 0x20 ? (int32_t)r[rn] >> lsb : (int32_t)(r[rn] << lsb);
                    const int32_t limit = (int32_t)((1U << width) - 1);
                    const int32_t result = x < 0 ? 0 : x > limit ? limit : x;
                    if(result != x) cpu->q = 1;
                    r[rd] = result;
                    break;
                }
                case 0x14: /* SBFX */
                    r[rd] = (int32_t)(r[rn] << (31 - lsb - width)) >> (31 - width);
                    break;
                case 0x1C: /* UBFX */
                    r[rd] = r[rn] << (31 - lsb - width) >> (31 - width);
                    break;
                case 0x16: { /* BFI, BFC */
                    if(width < lsb) UNDEFINED;
                    const uint32_t mask = (2U << (width - lsb)) - 1;
                    const uint32_t value = rn == 15 ? 0 : r[rn];
                    r[rd] = (r[rd] & ~(mask << lsb)) | (value & mask) << lsb;
                    break;
                }
                default:
                    UNDEFINED;
                }
                break;
            }

            /* Modified immediate */
            carry = c;
            if(imm12 < 0x400) {
                const uint32_t byte = imm12 & 0xFF;
                switch(imm12 >> 8) {
                case 0:
                    b = byte;
                    break;
                case 1:
                    b = byte << 16 | byte;
                    break;
                case 2:
                    b = byte << 24 | byte << 8;
                    break;
                default:
                    b = byte * 0x01010101U;
                    break;
                }
            } else {
                b = ror32(0x80 | (imm12 & 0x7F), imm12 >> 7);
                carry = b >> 31;
            }
            opcode = op >> 5 & 15;
        }

        operate: {
            const uint32_t rn = op & 15, rd = h2 >> 8 & 15;
            const uint32_t a = r[rn];
            const bool set = op & 0x10;
            uint32_t result;
            switch(opcode) {
            case 0: /* AND, TST */
                result = a & b;
                break;
            case 1: /* BIC */
                result = a & ~b;
                break;
            case 2: /* ORR, MOV */
                result = rn == 15 ? b : a | b;
                break;
            case 3: /* ORN, MVN */
                result = rn == 15 ? ~b : a | ~b;
                break;
            case 4: /* EOR, TEQ */
                result = a ^ b;
                break;
            case 8: /* ADD, CMN */
                result = a + b;
                if(set) ADD_FLAGS(a, b, result);
                goto arithmetic;
            case 10: { /* ADC */
                const uint64_t sum = (uint64_t)a + b + c;
                result = (uint32_t)sum;
                if(set) {
                    c = sum >> 32;
                    v = (~(a ^ b) & (a ^ result)) >> 31;
                    SET_NZ(result);
                }
                goto arithmetic;
            }
            case 11: { /* SBC */
                const uint64_t sum = (uint64_t)a + (uint32_t)~b + c;
                result = (uint32_t)sum;
                if(set) {
                    c = sum >> 32;
                    v = ((a ^ b) & (a ^ result)) >> 31;
                    SET_NZ(result);
                }
                goto arithmetic;
            }
            case 13: /* SUB, CMP */
                result = a - b;
                if(set) SUB_FLAGS(a, b, result);
                goto arithmetic;
            case 14: /* RSB */
                result = b - a;
                if(set) SUB_FLAGS(b, a, result);
                goto arithmetic;
            default:
                UNDEFINED;
            }
            if(set) {
                c = carry;
                SET_NZ(result);
            }
        arithmetic:
            if(rd != 15) r[rd] = result;
            break;
        }
        }

        case 0xF8 ... 0xF9: {
            h2 = *PTR(const uint16_t, pc);
            pc += 2;
            const uint32_t rn = op & 15, rt = h2 >> 12;
            uint32_t address;
            if(rn == 15) {
                const uint32_t base = pc & ~3U;
                address = op & 0x80 ? base + (h2 & 0xFFF) : base - (h2 & 0xFFF);
            } else if(op & 0x80) {
                address = r[rn] + (h2 & 0xFFF);
            } else if(h2 & 0x800) {
                const uint32_t base = r[rn];
                const uint32_t moved = h2 & 0x200 ? base + (h2 & 0xFF) : base - (h2 & 0xFF);
                address = h2 & 0x400 ? moved : base;
                if(h2 & 0x100) {
                    /* A store of the base register stores its old value */
                    if(!(op & 0x10) && rt == rn) {
                        const uint32_t value = r[rt];
                        r[rn] = moved;
                        if((op & 0x60) == 0x40) {
                            store32(cpu, address, value);
                        } else if(op & 0x20) {
                            store16(cpu, address, value);
                        } else {
                            store8(cpu, address, value);
                        }
                        break;
                    }
                    r[rn] = moved;
                }
            } else {
                if(h2 & 0x7C0) UNDEFINED;
                address = r[rn] + (r[h2 & 15] << (h2 >> 4 & 3));
            }
            switch((op >> 4 & 7) | (op >> 5 & 8)) {
            case 0:
                store8(cpu, address, r[rt]);
                break;
            case 1:
                if(rt != 15) r[rt] = load8(cpu, address); /* else it is a hint */
                break;
            case 2:
                store16(cpu, address, r[rt]);
                break;
            case 3:
                if(rt != 15) r[rt] = load16(cpu, address);
                break;
            case 4:
                store32(cpu, address, r[rt]);
                break;
            case 5:
                if(UNLIKELY(rt == 15)) {
                    target = load32(cpu, address);
                    goto jump;
                }
                r[rt] = load32(cpu, address);
                break;
            case 9:
                if(rt != 15) r[rt] = (int8_t)load8(cpu, address);
                break;
            case 11:
                if(rt != 15) r[rt] = (int16_t)load16(cpu, address);
                break;
            default:
                UNDEFINED;
            }
            break;
        }

        case 0xFA:
            h2 = *PTR(const uint16_t, pc);
            pc += 2;
            if((op & 0x80) || (h2 & 0x80)) {
                if(!extend_and_misc(cpu, op, h2)) UNDEFINED;
            } else {
                const uint32_t a = r[op & 15];
                const uint32_t shift = r[h2 & 15] & 0xFF;
                uint32_t result, carry = c;
                if(h2 & 0x70) UNDEFINED;
                switch(op >> 5 & 3) {
                case 0:
                    result = shift < 32 ? a << shift : 0;
                    if(shift) carry = shift <= 32 ? a >> (32 - shift) & 1 : 0;
                    break;
                case 1:
                    result = shift < 32 ? a >> shift : 0;
                    if(shift) carry = shift <= 32 ? a >> (shift - 1) & 1 : 0;
                    break;
                case 2:
                    result = (int32_t)a >> (shift < 32 ? shift : 31);
                    if(shift) carry = (shift <= 32 ? a >> (shift - 1) : a >> 31) & 1;
                    break;
                default:
                    result = ror32(a, shift);
                    if(shift) carry = result >> 31;
                    break;
                }
                if(op & 0x10) {
                    c = carry;
                    SET_NZ(result);
                }
                r[h2 >> 8 & 15] = result;
            }
            break;

        case 0xFB:
            h2 = *PTR(const uint16_t, pc);
            pc += 2;
            if(!multiply(cpu, op, h2)) UNDEFINED;
            break;

        case 0xEC ... 0xEE: {
            h2 = *PTR(const uint16_t, pc);
            pc += 2;
            if((h2 & 0xE00) != 0xA00) UNDEFINED;
            if(op < 0xEE00 || (h2 & 0x10)) {
                if(!float_move(cpu, op, h2, pc)) UNDEFINED;
                if(op == 0xEEF1 && h2 >> 12 == 15) {
                    n = cpu->n;
                    z = cpu->z;
                    c = cpu->c;
                    v = cpu->v;
                }
            } else if(!float_compute(cpu, op, h2)) {
                UNDEFINED;
            }
            break;
        }

        default:
            UNDEFINED;
        }
        continue;

    jump:
        /* Out of the code there is a function of the firmware, one of our own through a pointer to it,
         * or the end. The function returns to r[14], which may be out of the code as well. */
        while(UNLIKELY(target - arm_code_start >= arm_code_size)) {
            if(target == ARM_EXIT) {
                cpu->n = n;
                cpu->z = z;
                cpu->c = c;
                cpu->v = v;
                return;
            }
            r[15] = pc;
            target = arm_leave(cpu, target);
        }
        pc = target & ~1U;
        continue;

    undefined:
        r[15] = pc;
        arm_fault(cpu, pc - (op >= 0xE800 ? 4 : 2), "Unknown ARM instruction");
    }
}
