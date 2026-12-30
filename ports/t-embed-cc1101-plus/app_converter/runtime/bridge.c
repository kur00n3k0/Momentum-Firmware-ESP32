/**
 * @file bridge.c
 * Calls between the code of the application (ARM) and the firmware (Xtensa)
 *
 * Both have 32-bit pointers, the same byte order and the same alignment, so nearly everything can be
 * shared as it is. What is different:
 *
 *  - The registers of arguments. The n-th word of the arguments is the same on both sides, unless there
 *    are floats: those have registers of their own on ARM.
 *  - Structures of more than one word as a result, and va_list.
 *  - Enumerations have one byte on ARM where that is enough, and four here. That moves the fields
 *    behind them.
 *
 * tools/build_data.py finds the functions where this matters and describes them, see bridge.h.
 * All others are called without knowing anything about them.
 *
 * Every pointer to a function that the application can get hold of is one to a stub, never to ARM
 * code. So it does not matter who calls it.
 */
#include "bridge.h"
#include "arm.h"

#include <stddef.h>
#include <string.h>

#define UNUSED(x) (void)(x)

/* Of the firmware. Not with its headers, those need the whole build. */
extern void* furi_thread_get_current_id(void);
extern void* furi_mutex_get_owner(void* mutex);
extern uint32_t furi_port_get_ipsr(void);
extern uint32_t furi_port_get_primask(void);
extern void furi_port_disable_irq(void);
extern void furi_port_enable_irq(void);
extern void* furi_port_malloc(size_t size);
extern void furi_port_free(void* ptr);
extern _Noreturn void __furi_crash_implementation(const void* message);
extern const uint8_t* furi_hal_version_uid(void);
extern bool furi_hal_gpio_read(const void* pin);
extern void furi_hal_gpio_write(const void* pin, bool state);
extern int snprintf(char* buffer, size_t size, const char* format, ...);

/* Filled in by the converter */
BridgeConfig bridge_config = {.code = 1};

typedef struct {
    uint32_t w[4];
} Quad;

/* The stack of ARM code in one thread. The one of the thread itself is for the firmware and for
 * the interpreter. */
typedef struct ArmThread {
    struct ArmThread* next;
    void* id;
    uint8_t* memory;
    uint32_t size;
    uint32_t sp;
    uint32_t depth;
} ArmThread;

#define STACK_CANARY  0xC0DEFACEU
/* Above the first stack pointer: calls copy more words than there are arguments */
#define STACK_MARGIN  128
#define ISR_DEPTH     3
#define ISR_STACK     2048
#define MAX_ARM_WORDS 32

static ArmThread* threads_active;
static ArmThread* threads_unused;
static uint32_t stack_size;

static ArmThread isr_threads[ISR_DEPTH];
static uint32_t isr_stacks[ISR_DEPTH][ISR_STACK / 4] __attribute__((aligned(8)));
static uint32_t isr_depth;

static uint32_t input_events;

static Import import_slots[IMPORT_SLOTS];

static uint32_t lock(void) {
    uint32_t state;
    __asm__ volatile("rsil %0, 3" : "=a"(state) : : "memory");
    return state;
}

static void unlock(uint32_t state) {
    __asm__ volatile("wsr.ps %0\n rsync" : : "a"(state) : "memory");
}

/* Messages */

static _Noreturn void crash(const char* format, uint32_t a, uint32_t b) {
    static char message[96];
    snprintf(message, sizeof(message), format, a, b);
    __furi_crash_implementation(message);
}

_Noreturn void arm_fault(ArmCpu* cpu, uint32_t address, const char* reason) {
    UNUSED(cpu);
    static char format[96];
    snprintf(format, sizeof(format), "Converted app: %s at +%%lx", reason);
    crash(format, address - bridge_config.code, 0);
}

/* Imports */

static uint32_t import_slot(uint32_t address) {
    return (address * 2654435761U) >> 22; /* 10 bits, IMPORT_SLOTS */
}

static const uint8_t* find_import(uint32_t address) {
    uint32_t i = import_slot(address);
    while(import_slots[i].address) {
        if(import_slots[i].address == address) return import_slots[i].description;
        i = (i + 1) % IMPORT_SLOTS;
    }
    return NULL;
}

/* Threads */

static ArmThread* thread_enter(void) {
    if(furi_port_get_ipsr()) {
        /* Another interrupt may come in between, but it ends before this one goes on */
        const uint32_t depth = isr_depth++;
        if(depth >= ISR_DEPTH) crash("Converted app: %lu nested interrupts", depth, 0);
        ArmThread* thread = &isr_threads[depth];
        thread->sp = (uint32_t)isr_stacks[depth] + ISR_STACK - STACK_MARGIN;
        thread->memory = (uint8_t*)isr_stacks[depth];
        *(uint32_t*)thread->memory = STACK_CANARY;
        return thread;
    }

    void* const id = furi_thread_get_current_id();
    uint32_t state = lock();
    ArmThread* thread = threads_active;
    while(thread && thread->id != id) thread = thread->next;
    if(!thread) {
        ArmThread** link = &threads_unused;
        while(*link && (*link)->size < stack_size) link = &(*link)->next;
        thread = *link;
        if(thread) *link = thread->next;
        unlock(state);

        if(!thread) {
            const uint32_t size = stack_size;
            thread = furi_port_malloc(sizeof(ArmThread) + size);
            thread->memory = (uint8_t*)(thread + 1);
            thread->size = size;
            *(uint32_t*)thread->memory = STACK_CANARY;
        }
        thread->id = id;
        thread->depth = 0;
        thread->sp = ((uint32_t)thread->memory + thread->size - STACK_MARGIN) & ~7U;

        state = lock();
        thread->next = threads_active;
        threads_active = thread;
    }
    thread->depth++;
    unlock(state);
    return thread;
}

static void thread_leave(ArmThread* thread) {
    if(*(uint32_t*)thread->memory != STACK_CANARY) {
        crash("Converted app: stack overflow", 0, 0);
    }
    if(thread >= isr_threads && thread < isr_threads + ISR_DEPTH) {
        isr_depth--;
        return;
    }
    if(--thread->depth) return;
    const uint32_t state = lock();
    ArmThread** link = &threads_active;
    while(*link != thread) link = &(*link)->next;
    *link = thread->next;
    thread->next = threads_unused;
    threads_unused = thread;
    unlock(state);
}

/* Structures */

static const Layout* get_layout(uint32_t index) {
    return (const Layout*)((const uint8_t*)bridge_config.layouts + bridge_config.layouts[index]);
}

static void to_native(const Layout* layout, const uint8_t* arm, uint8_t* native) {
    memset(native, 0, layout->native_size);
    for(uint32_t i = 0; i < layout->count; i++) {
        const LayoutField* field = &layout->fields[i];
        memcpy(native + field->native_offset, arm + field->arm_offset, field->arm_size);
    }
}

static void to_arm(const Layout* layout, const uint8_t* native, uint8_t* arm) {
    for(uint32_t i = 0; i < layout->count; i++) {
        const LayoutField* field = &layout->fields[i];
        memcpy(arm + field->arm_offset, native + field->native_offset, field->arm_size);
    }
}

/* The firmware reads four bytes of an enumeration, the application has only written one and there may be
 * anything in the gap. Writes nothing if the gap is clean, the structure may be in the flash. */
static void clean_gap(uint8_t* bytes, uint32_t from, uint32_t to) {
    for(; from < to; from++) {
        if(bytes[from]) bytes[from] = 0;
    }
}

static void clean_gaps(const Layout* layout, uint8_t* arm) {
    for(uint32_t i = 0; i < layout->count; i++) {
        const LayoutField* field = &layout->fields[i];
        clean_gap(arm + field->arm_offset, field->arm_size, field->native_size);
    }
}

static void clean_notifications(uint32_t sequence) {
    enum { LedBlinkStart = 6, LedBlinkColor = 8 }; /* NotificationMessageType */
    uint8_t* const* messages = (uint8_t* const*)sequence;
    if(!messages) return;
    for(; *messages; messages++) {
        clean_gap(*messages, 1, 4);
        /* Its color is an enumeration as well, behind two half words */
        if(**messages == LedBlinkStart || **messages == LedBlinkColor) {
            clean_gap(*messages + 4, 5, 8);
        }
    }
}

static uint32_t function_index(uint32_t address) {
    const uint32_t offset = address - bridge_config.stubs;
    const uint32_t index = offset / STUB_SIZE;
    return index < bridge_config.function_count ? index : UINT32_MAX;
}

static void set_kind(uint32_t callback, uint32_t kind) {
    const uint32_t index = function_index(callback);
    /* Otherwise it is NULL or a function of the firmware */
    if(index != UINT32_MAX) bridge_config.kinds[index] = kind;
}

/* The arguments of a function as ARM code passes them */
typedef struct {
    ArmCpu* cpu;
    uint32_t* stack;
    uint32_t next; /**< word, the first four are registers */
    uint32_t floats; /**< used registers */
} ArmArguments;

static uint32_t* arm_words(ArmArguments* arguments, uint32_t count) {
    if(count == 2) arguments->next = (arguments->next + 1) & ~1U;
    const uint32_t word = arguments->next;
    arguments->next += count;
    return word < 4 ? &arguments->cpu->r[word] : &arguments->stack[word - 4];
}

static uint32_t* arm_float(ArmArguments* arguments, uint32_t count) {
    const uint32_t mask = count == 2 ? 3 : 1;
    for(uint32_t i = 0; i < 16; i += count) {
        if(arguments->floats & mask << i) continue;
        arguments->floats |= mask << i;
        return &arguments->cpu->s[i];
    }
    return arm_words(arguments, count);
}

/* The same for functions of the firmware */
static uint32_t* native_words(uint32_t* words, uint32_t* next, uint32_t count) {
    if(count == 2) *next = (*next + 1) & ~1U;
    uint32_t* result = &words[*next];
    *next += count;
    return result;
}

/* What a call needs while it runs is on the stack of the ARM code, below what is in use there. The
 * stack of the thread is much smaller, above all in threads of the firmware that call back. */
static void* area_take(uint32_t* sp, uint32_t size) {
    *sp = (*sp - size) & ~7U;
    return (void*)*sp;
}

/* From ARM to the firmware */

typedef struct {
    const Layout* layout; /**< NULL for an enumeration */
    uint8_t* arm;
    uint8_t* native;
    uint32_t size;
} Converted;

typedef struct {
    uint32_t words[12];
    Converted results[4];
    ArmArguments arguments;
} LeaveFrame;

#define WORDS_4(w, i) (w)[i], (w)[(i) + 1], (w)[(i) + 2], (w)[(i) + 3]

typedef Quad (*Function12)(
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t,
    uint32_t);

typedef Quad (*FunctionMany)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, ...);

static __attribute__((noinline)) Quad call_many(uint32_t address, const uint32_t* r, uint32_t* s) {
    return ((FunctionMany)address)(
        r[0],
        r[1],
        r[2],
        r[3],
        s[0],
        s[1],
        WORDS_4(s, 2),
        WORDS_4(s, 6),
        WORDS_4(s, 10),
        WORDS_4(s, 14),
        WORDS_4(s, 18),
        WORDS_4(s, 22),
        WORDS_4(s, 26));
}

static __attribute__((noinline)) void
    call_described(ArmCpu* cpu, uint32_t address, const uint8_t* description) {
    uint32_t* const r = cpu->r;
    uint32_t* const stack = (uint32_t*)r[13];
    const uint32_t special = description[1];

    switch(special) {
    case SPECIAL_CRASH:
        __furi_crash_implementation((const void*)r[12]);
    case SPECIAL_VARIADIC: {
        const Quad result = call_many(address, r, stack);
        memcpy(r, &result, sizeof(result));
        return;
    }
    case SPECIAL_THREAD_STACK:
        /* ARM code has its own stack. The rest is about what a small thread of the firmware needs. */
        if(r[1] + 1024 > stack_size) stack_size = (r[1] + 1024 + 7) & ~7U;
        r[1] = r[1] < 2048 ? 2048 : r[1] > 4096 ? 4096 : r[1];
        break;
    /* The release firmware of the Flipper does without the assertions of FreeRTOS, so nobody notices these
     * mistakes there. Here they would be a crash. */
    case SPECIAL_MUTEX_RELEASE:
        if(r[0]) {
            void* const owner = furi_mutex_get_owner((void*)r[0]);
            if(owner && owner != furi_thread_get_current_id()) {
                r[0] = (uint32_t)-3; /* FuriStatusErrorResource */
                return;
            }
        }
        break;
    case SPECIAL_BUFFER_ALLOC:
        if(r[1] > r[0]) r[1] = r[0];
        if(r[0] < 4) r[0] = 4;
        break;
    case SPECIAL_TIMER_START:
        if(r[1] == 0) r[1] = 1;
        break;
    case SPECIAL_FREE:
        /* A second time. The word before a block is its size, bit 0 marks a free one. */
        if(r[0] && !(r[0] & 3) && *(const uint32_t*)(r[0] - 4) & 1) return;
        break;
    case SPECIAL_SUBSCRIBE:
        if(r[0] && r[0] == input_events) set_kind(r[1], bridge_config.input_callback);
        break;
    case SPECIAL_NOTIFICATION:
        clean_notifications(r[1]);
        break;
    case SPECIAL_PROTOCOLS:
        if(r[1] - bridge_config.code < 0x1000000) {
            crash("Converted app: brings its own Sub-GHz protocols", 0, 0);
        }
        break;
    default:
        break;
    }
    const bool is_record = special == SPECIAL_RECORD_OPEN && !strcmp((const char*)r[0], "input_events");
    const bool is_input = special == SPECIAL_PUBLISH && r[0] && r[0] == input_events;

    uint32_t* const area = &((ArmThread*)cpu->thread)->sp;
    LeaveFrame* const frame = area_take(area, sizeof(LeaveFrame));
    memset(frame, 0, sizeof(LeaveFrame));
    uint32_t* const words = frame->words;
    Converted* const results = frame->results;
    uint32_t result_count = 0;
    uint32_t next = 0;
    ArmArguments* const arguments = &frame->arguments;
    arguments->cpu = cpu;
    arguments->stack = stack;

    uint32_t* returned = NULL;
    if(description[0] & RESULT_STRUCT) returned = (uint32_t*)*arm_words(arguments, 1);

    const uint8_t* p = &description[3];
    for(uint32_t i = 0; i < description[2]; i++) {
        const uint32_t kind = *p++;
        if(kind == ARG_FLOAT) {
            *native_words(words, &next, 1) = *arm_float(arguments, 1);
            continue;
        }
        if(kind == ARG_PAIR || kind == ARG_DOUBLE) {
            const uint32_t* from = kind == ARG_PAIR ? arm_words(arguments, 2) :
                                                      arm_float(arguments, 2);
            memcpy(native_words(words, &next, 2), from, 8);
            continue;
        }
        uint32_t value = *arm_words(arguments, 1);
        switch(kind) {
        case ARG_VA_LIST: {
            /* On ARM it is a pointer to the next word, here a structure: the words on the stack, those in
             * registers and the position in bytes. From 32 on the position is one on the stack. It
             * decides about the alignment of 64-bit values. */
            const uint32_t position = 32 + (value & 4);
            uint32_t* list = native_words(words, &next, 1);
            next += 2;
            list[0] = value - position;
            list[1] = 0;
            list[2] = position;
            continue;
        }
        case ARG_CALLBACK:
            set_kind(value, *p++);
            break;
        case ARG_MAP: {
            const uint32_t count = *p++;
            if(value < count) {
                if(p[value] == 0xFF) {
                    crash("Converted app: %lu is not possible for argument %lu", value, i + 1);
                }
                value = p[value];
            }
            p += count;
            break;
        }
        case ARG_GPIO: {
            if(!value) break;
            const uint32_t pin = (value - (uint32_t)bridge_config.pins) / sizeof(GpioPin);
            if(pin >= bridge_config.pin_count) {
                crash("Converted app: needs a pin of the Flipper (%lx)", value, 0);
            }
            value = (uint32_t)bridge_config.pins[pin].native;
            break;
        }
        case ARG_TABLE:
            for(uint32_t count = *p++; count; count--, p += 2) {
                if(value) set_kind(*(uint32_t*)(value + p[0]), p[1]);
            }
            break;
        case ARG_PAD:
            if(value) clean_gaps(get_layout(*p), (uint8_t*)value);
            p++;
            break;
        case ARG_CONVERT: {
            const Layout* layout = get_layout(*p++);
            const uint32_t mode = *p++;
            if(!value) break;
            uint8_t* native = area_take(area, layout->native_size);
            to_native(layout, (const uint8_t*)value, native);
            if(mode & MODE_OUT) {
                results[result_count].layout = layout;
                results[result_count].arm = (uint8_t*)value;
                results[result_count++].native = native;
            }
            value = (uint32_t)native;
            break;
        }
        case ARG_ENUM: {
            const uint32_t size = *p++;
            if(!value) break;
            uint8_t* native = area_take(area, 4);
            memset(native, 0, 4);
            memcpy(native, (const void*)value, size);
            results[result_count].layout = NULL;
            results[result_count].size = size;
            results[result_count].arm = (uint8_t*)value;
            results[result_count++].native = native;
            value = (uint32_t)native;
            break;
        }
        default:
            break;
        }
        *native_words(words, &next, 1) = value;
    }

    if(is_input) {
        const Layout* layout = get_layout(bridge_config.input_layout);
        uint8_t* native = area_take(area, layout->native_size);
        to_native(layout, (const uint8_t*)words[1], native);
        words[1] = (uint32_t)native;
    }

    const Quad result =
        ((Function12)address)(WORDS_4(words, 0), WORDS_4(words, 4), WORDS_4(words, 8));

    if(is_record) input_events = result.w[0];

    while(result_count--) {
        if(results[result_count].layout) {
            to_arm(
                results[result_count].layout,
                results[result_count].native,
                results[result_count].arm);
        } else {
            memcpy(
                results[result_count].arm,
                results[result_count].native,
                results[result_count].size);
        }
    }

    if(returned) {
        memcpy(returned, &result, (description[0] & 15) + 1);
        r[0] = (uint32_t)returned;
    } else if(description[0] == RESULT_FLOAT || description[0] == RESULT_DOUBLE) {
        cpu->s[0] = result.w[0];
        if(description[0] == RESULT_DOUBLE) cpu->s[1] = result.w[1];
    } else {
        memcpy(r, &result, sizeof(result));
    }
}

uint32_t arm_leave(ArmCpu* cpu, uint32_t address) {
    uint32_t* const r = cpu->r;

    const uint32_t index = function_index(address);
    if(index != UINT32_MAX) return bridge_config.functions[index];

    /* The instruction bus of the ESP32-S3 */
    if((address >> 26) != 0x10) {
        crash("Converted app: jump to %lx from +%lx", address, r[15] - bridge_config.code);
    }

    ((ArmThread*)cpu->thread)->sp = r[13] & ~7U;
    const uint8_t* description = find_import(address);
    if(description) {
        call_described(cpu, address, description);
    } else {
        const uint32_t* s = (const uint32_t*)r[13];
        const Quad result =
            ((Function12)address)(WORDS_4(r, 0), WORDS_4(s, 0), WORDS_4(s, 4));
        r[0] = result.w[0];
        r[1] = result.w[1];
        r[2] = result.w[2];
        r[3] = result.w[3];
    }
    return r[14];
}

/* From the firmware to ARM, called by the stubs */

typedef struct {
    ArmCpu cpu;
    uint32_t words[12];
    Converted results[2];
    ArmArguments arguments;
} EnterFrame;

Quad bridge_enter(uint32_t index, uint32_t* registers, uint32_t* stack) {
    ArmThread* const thread = thread_enter();
    const uint32_t thread_sp = thread->sp;

    uint32_t area = thread_sp;
    EnterFrame* const frame = area_take(&area, sizeof(EnterFrame));
    ArmCpu* const cpu = &frame->cpu;
    memset(cpu, 0, sizeof(ArmCpu));
    cpu->thread = thread;

    uint32_t* arm_stack = (uint32_t*)area - 12;
    const uint32_t kind = bridge_config.kinds[index];
    const uint8_t* description = NULL;
    Converted* const results = frame->results;
    uint32_t result_count = 0;
    const uint32_t* returned = NULL;

    if(!kind) {
        cpu->r[0] = registers[0];
        cpu->r[1] = registers[1];
        cpu->r[2] = registers[2];
        cpu->r[3] = registers[3];
        arm_stack[0] = registers[4];
        arm_stack[1] = registers[5];
        for(uint32_t i = 0; i < 6; i++) {
            arm_stack[2 + i] = stack[i];
        }
    } else {
        description =
            (const uint8_t*)bridge_config.callbacks + bridge_config.callbacks[kind - 1];
        uint32_t* const words = frame->words;
        memcpy(words, registers, 24);
        memcpy(words + 6, stack, 24);
        uint32_t next = 0;
        ArmArguments* const arguments = &frame->arguments;
        memset(arguments, 0, sizeof(ArmArguments));
        arguments->cpu = cpu;
        arguments->stack = arm_stack;
        uint8_t* free = (uint8_t*)arm_stack;
        /* Results and structures come below the arguments, so first find out how much that is */
        if(description[0] & RESULT_STRUCT) {
            free -= 64;
            returned = (const uint32_t*)free;
            *arm_words(arguments, 1) = (uint32_t)returned;
        }
        uint8_t* const area = free;
        uint8_t* cursor = area;
        const uint8_t* p = &description[3];
        for(uint32_t i = 0; i < description[2]; i++) {
            const uint32_t argument = *p++;
            if(argument == ARG_FLOAT) {
                *arm_float(arguments, 1) = *native_words(words, &next, 1);
                continue;
            }
            if(argument == ARG_PAIR || argument == ARG_DOUBLE) {
                const uint32_t* from = native_words(words, &next, 2);
                memcpy(
                    argument == ARG_PAIR ? arm_words(arguments, 2) : arm_float(arguments, 2),
                    from,
                    8);
                continue;
            }
            uint32_t value = *native_words(words, &next, 1);
            if(argument == ARG_PAD) { /* reading the lower byte of an enumeration is fine */
                p++;
            } else if(argument == ARG_CONVERT) {
                const Layout* layout = get_layout(*p++);
                const uint32_t mode = *p++;
                if(value) {
                    cursor -= (layout->arm_size + 7) & ~7U;
                    to_arm(layout, (const uint8_t*)value, cursor);
                    if(mode & MODE_OUT) {
                        results[result_count].layout = layout;
                        results[result_count].arm = cursor;
                        results[result_count++].native = (uint8_t*)value;
                    }
                    value = (uint32_t)cursor;
                }
            }
            *arm_words(arguments, 1) = value;
        }
        /* The arguments on the stack have to be where the stack pointer is */
        const uint32_t on_stack = arguments->next > 4 ? arguments->next - 4 : 0;
        cursor -= (on_stack * 4 + 7) & ~7U;
        memcpy(cursor, arm_stack, on_stack * 4);
        arm_stack = (uint32_t*)cursor;
    }

    cpu->r[13] = (uint32_t)arm_stack;
    cpu->r[14] = ARM_EXIT;
    cpu->r[15] = bridge_config.functions[index];
    arm_run(cpu);

    while(result_count--) {
        /* Not to_native(), that would clear what the application does not know about */
        const Layout* layout = results[result_count].layout;
        for(uint32_t i = 0; i < layout->count; i++) {
            const LayoutField* field = &layout->fields[i];
            uint8_t* to = results[result_count].native + field->native_offset;
            memcpy(to, results[result_count].arm + field->arm_offset, field->arm_size);
            if(field->native_size > field->arm_size) {
                memset(to + field->arm_size, 0, field->native_size - field->arm_size);
            }
        }
    }

    Quad result = {{cpu->r[0], cpu->r[1], cpu->r[2], cpu->r[3]}};
    if(returned) {
        memcpy(&result, returned, sizeof(result));
    } else if(description && (description[0] == RESULT_FLOAT || description[0] == RESULT_DOUBLE)) {
        result.w[0] = cpu->s[0];
        result.w[1] = cpu->s[1];
    }

    thread->sp = thread_sp;
    thread_leave(thread);
    return result;
}

/* The hardware of the Cortex-M4 */

#define RTC_MEMORY(address) ((address) - 0x600FE000U < 0x2000U || (address) - 0x50000000U < 0x2000U)
#define CYCLE_COUNTER       0xE0001004U
#define UNIQUE_ID           0x1FFF7580U
#define GPIO_PORTS(address) ((address) - 0x48000000U < 0x2000U)
#define GPIO_IDR            0x10
#define GPIO_ODR            0x14
#define GPIO_BSRR           0x18
#define GPIO_BRR            0x28

static uint32_t gpio_read(uint32_t port) {
    uint32_t value = 0;
    for(uint32_t i = 0; i < bridge_config.pin_count; i++) {
        const GpioPin* pin = &bridge_config.pins[i];
        if(pin->port == port && furi_hal_gpio_read(pin->native)) value |= pin->mask;
    }
    return value;
}

static void gpio_write(uint32_t port, uint32_t set, uint32_t reset) {
    for(uint32_t i = 0; i < bridge_config.pin_count; i++) {
        const GpioPin* pin = &bridge_config.pins[i];
        if(pin->port == port && pin->mask & (set | reset)) {
            furi_hal_gpio_write(pin->native, pin->mask & set);
        }
    }
}

uint32_t arm_slow_load(ArmCpu* cpu, uint32_t address, uint32_t size) {
    if(RTC_MEMORY(address)) {
        return size == 4 ? *(volatile uint32_t*)address :
               size == 2 ? *(volatile uint16_t*)address :
                           *(volatile uint8_t*)address;
    }
    if(address == CYCLE_COUNTER) {
        uint32_t count;
        __asm__ volatile("rsr.ccount %0" : "=a"(count));
        return count;
    }
    if(address - 0xE0000000U < 0x100000U) return 0; /* configuration of the core */
    if(address - UNIQUE_ID < 8) {
        uint32_t value = 0;
        memcpy(&value, furi_hal_version_uid() + (address - UNIQUE_ID), size);
        return value;
    }
    if(GPIO_PORTS(address)) {
        const uint32_t offset = address & 0x3FF;
        if(offset == GPIO_IDR || offset == GPIO_ODR) return gpio_read(address - offset);
    }
    UNUSED(cpu);
    crash("Converted app: needs hardware of the Flipper (%lx)", address, 0);
}

void arm_slow_store(ArmCpu* cpu, uint32_t address, uint32_t size, uint32_t value) {
    if(RTC_MEMORY(address)) {
        if(size == 4) {
            *(volatile uint32_t*)address = value;
        } else if(size == 2) {
            *(volatile uint16_t*)address = value;
        } else {
            *(volatile uint8_t*)address = value;
        }
        return;
    }
    if(address - 0xE0000000U < 0x100000U) {
        /* The cycle counter is switched on there, but SCB->AIRCR is a restart */
        if(address != 0xE000ED0CU) return;
    }
    if(GPIO_PORTS(address)) {
        const uint32_t offset = address & 0x3FF;
        if(offset == GPIO_BSRR) {
            gpio_write(address - offset, value & 0xFFFF, value >> 16);
            return;
        }
        if(offset == GPIO_BRR) {
            gpio_write(address - offset, 0, value & 0xFFFF);
            return;
        }
    }
    UNUSED(cpu);
    crash("Converted app: needs hardware of the Flipper (%lx)", address, 0);
}

uint32_t arm_read_special(uint32_t number) {
    switch(number) {
    case 5: /* IPSR */
        return furi_port_get_ipsr();
    case 16: /* PRIMASK */
        return furi_port_get_primask();
    default:
        return 0;
    }
}

void arm_interrupts(bool enable) {
    if(enable) {
        furi_port_enable_irq();
    } else {
        furi_port_disable_irq();
    }
}

bool arm_store_exclusive(uint32_t address, uint32_t size, uint32_t expected, uint32_t value) {
    const uint32_t state = lock();
    const bool same = !memcmp((const void*)address, &expected, size);
    if(same) memcpy((void*)address, &value, size);
    unlock(state);
    return same;
}

/* Start and end, in .init_array before and in .fini_array after everything of the application */

void bridge_init(void) {
    arm_code_start = bridge_config.code;
    arm_code_size = bridge_config.code_size;
    stack_size = bridge_config.stack_size;
    for(uint32_t i = 0; i < bridge_config.import_count; i++) {
        uint32_t slot = import_slot(bridge_config.imports[i].address);
        while(import_slots[slot].address) slot = (slot + 1) % IMPORT_SLOTS;
        import_slots[slot] = bridge_config.imports[i];
    }
}

void bridge_fini(void) {
    while(threads_unused) {
        ArmThread* next = threads_unused->next;
        furi_port_free(threads_unused);
        threads_unused = next;
    }
}

/* Functions of the Flipper that this firmware does not have, from the library of the compiler */

typedef struct {
    uint64_t quotient, remainder;
} DivisionResult;

DivisionResult bridge_uldivmod(uint64_t a, uint64_t b) {
    return (DivisionResult){b ? a / b : UINT64_MAX, b ? a % b : a};
}

double bridge_f2d(float x) {
    return x;
}

/* On the Flipper the clock of the CPU, 64 MHz. Whoever uses it calculates with timers this board does not
 * have or with the cycle counter, which counts at 240 MHz here. */
uint32_t bridge_system_core_clock = 240000000;
