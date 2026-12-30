/**
 * @file bridge.h
 * Data that the converter (web/converter.js) and tools/build_data.py fill in, see bridge.c
 */
#pragma once

#include <stdint.h>

/* A description of a function, for those where copying the words of the arguments is not enough.
 * Bytes: result, special treatment, number of arguments, the arguments.
 * Used for functions of the firmware and, the other way around, for callbacks. */

/* Results. From 0x10: a structure of (value & 15) + 1 bytes, returned in registers on the ESP32 */
#define RESULT_WORDS  0
#define RESULT_FLOAT  1
#define RESULT_DOUBLE 2
#define RESULT_STRUCT 0x10

/* Arguments, some with parameters */
#define ARG_WORD     0
#define ARG_PAIR     1 /**< 64 bit */
#define ARG_FLOAT    2
#define ARG_DOUBLE   3
#define ARG_VA_LIST  4
#define ARG_CALLBACK 5 /**< description of the callback */
#define ARG_CONVERT  6 /**< layout, mode: pointer to a structure with other offsets */
#define ARG_ENUM     7 /**< size on ARM: pointer to an enumeration */
#define ARG_PAD      8 /**< layout: pointer to a structure, only enumerations are wider */
#define ARG_TABLE    9 /**< count, (offset, description)...: pointer to a structure of callbacks */
#define ARG_MAP      10 /**< count, values: enumeration with other numbers here, 255: not here */
#define ARG_GPIO     11 /**< pointer to a pin, see GpioPin */

#define MODE_IN  1 /**< the callee reads it */
#define MODE_OUT 2 /**< the callee writes to it */

/* Special treatment */
enum {
    SPECIAL_NONE,
    SPECIAL_CRASH, /**< the message is in r12 */
    SPECIAL_THREAD_STACK, /**< the second argument is the size of a stack */
    SPECIAL_RECORD_OPEN,
    SPECIAL_SUBSCRIBE,
    SPECIAL_PUBLISH,
    SPECIAL_VARIADIC, /**< may have many arguments */
    SPECIAL_NOTIFICATION, /**< the second argument is a list of messages */
    SPECIAL_PROTOCOLS, /**< the second argument has to be from the firmware */
    SPECIAL_MUTEX_RELEASE,
    SPECIAL_BUFFER_ALLOC,
    SPECIAL_TIMER_START,
    SPECIAL_FREE,
};

/* A field of a structure on ARM and here */
typedef struct {
    uint16_t arm_offset;
    uint16_t native_offset;
    uint16_t arm_size;
    uint16_t native_size;
} LayoutField;

typedef struct {
    uint16_t arm_size;
    uint16_t native_size;
    uint16_t count;
    uint16_t reserved;
    LayoutField fields[];
} Layout;

typedef struct {
    uint32_t address;
    const uint8_t* description;
} Import;

/* Applications access pins without calling a function. For them it is a structure of a port and a mask,
 * the first two fields. The ports are in the address range of the Flipper, where no memory is. */
typedef struct {
    uint32_t port;
    uint32_t mask;
    const void* native;
} GpioPin;

typedef struct {
    uint32_t code; /**< the application, its code is at the start */
    uint32_t code_size;
    uint32_t stubs; /**< STUB_SIZE bytes for each function */
    uint32_t function_count;
    const uint32_t* functions; /**< addresses in the code */
    uint8_t* kinds; /**< for each function its description as a callback, 0 for none */
    const Import* imports; /**< only those with a description */
    uint32_t import_count;
    const uint16_t* layouts; /**< offsets of the layouts from here */
    const uint16_t* callbacks; /**< offsets of the descriptions from here, the first is for 1 */
    uint32_t stack_size;
    uint32_t input_callback; /**< description for events of the record "input_events" */
    uint32_t input_layout;
    const GpioPin* pins;
    uint32_t pin_count;
} BridgeConfig;

/* entry a1, 64; movi a8, index & 255; addmi a8, a8, index >> 8; j stub_common */
#define STUB_SIZE 12

/* Has to be a power of two, and larger than the number of functions with a description */
#define IMPORT_SLOTS 1024
