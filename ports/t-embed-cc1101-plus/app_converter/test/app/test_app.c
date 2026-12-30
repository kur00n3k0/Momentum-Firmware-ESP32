/**
 * An application for the Flipper Zero that tests the calls between it and the firmware
 *
 * Uses everything that runtime/bridge.c treats specially: floats, 64-bit values, structures, lists
 * of arguments, callbacks, threads. Shows the result on the display, failures are in the log.
 *
 * Built without the SDK, so the declarations are here. They are those of the Flipper: enumerations have
 * one byte.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FOREVER 0xFFFFFFFFU

typedef struct FuriString FuriString;
typedef struct FuriThread FuriThread;
typedef struct FuriMutex FuriMutex;
typedef struct FuriSemaphore FuriSemaphore;
typedef struct FuriMessageQueue FuriMessageQueue;
typedef struct FuriStreamBuffer FuriStreamBuffer;
typedef struct FuriTimer FuriTimer;
typedef struct FuriPubSub FuriPubSub;
typedef struct FuriPubSubSubscription FuriPubSubSubscription;
typedef struct FuriEventLoop FuriEventLoop;
typedef struct ViewPort ViewPort;
typedef struct Gui Gui;
typedef struct Canvas Canvas;
typedef struct Storage Storage;
typedef struct File File;

typedef enum { LogError = 2, LogInfo = 4 } FuriLogLevel;
typedef enum { ThreadStopped, ThreadStopping, ThreadStarting, ThreadRunning } FuriThreadState;
typedef enum { TimerOnce, TimerPeriodic } FuriTimerType;
typedef enum { KeyUp, KeyDown, KeyRight, KeyLeft, KeyOk, KeyBack } InputKey;
typedef enum { InputPress, InputRelease, InputShort, InputLong, InputRepeat } InputType;
typedef struct {
    uint32_t sequence;
    InputKey key;
    InputType type;
} InputEvent;
_Static_assert(sizeof(InputEvent) == 8, "needs -fshort-enums");
typedef struct {
    uint32_t start, value;
} CortexTimer;
typedef enum { MutexNormal, MutexRecursive } FuriMutexType;
typedef enum { LayerFullscreen = 4 } GuiLayer;

int snprintf(char* buffer, size_t size, const char* format, ...);
int sscanf(const char* text, const char* format, ...);
float strtof(const char* text, char** end);
double strtod(const char* text, char** end);
unsigned long long strtoull(const char* text, char** end, int base);
float powf(float x, float y);
float roundf(float x);
size_t strlen(const char* text);
int strcmp(const char* a, const char* b);
void* memset(void* to, int value, size_t size);
void* malloc(size_t size);
void free(void* block);
void furi_log_print_format(FuriLogLevel level, const char* tag, const char* format, ...);
FuriString* furi_string_alloc(void);
void furi_string_free(FuriString* string);
int furi_string_vprintf(FuriString* string, const char* format, va_list args);
int furi_string_cat_printf(FuriString* string, const char* format, ...);
const char* furi_string_get_cstr(const FuriString* string);
FuriThread* furi_thread_alloc_ex(const char* name, uint32_t stack, int32_t (*callback)(void*), void*);
void furi_thread_set_state_callback(FuriThread*, void (*callback)(FuriThread*, FuriThreadState, void*));
void furi_thread_set_state_context(FuriThread* thread, void* context);
void furi_thread_start(FuriThread* thread);
bool furi_thread_join(FuriThread* thread);
int32_t furi_thread_get_return_code(FuriThread* thread);
void furi_thread_free(FuriThread* thread);
FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* mutex);
int32_t furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout);
int32_t furi_mutex_release(FuriMutex* mutex);
FuriSemaphore* furi_semaphore_alloc(uint32_t max, uint32_t initial);
void furi_semaphore_free(FuriSemaphore* semaphore);
int32_t furi_semaphore_acquire(FuriSemaphore* semaphore, uint32_t timeout);
int32_t furi_semaphore_release(FuriSemaphore* semaphore);
FuriMessageQueue* furi_message_queue_alloc(uint32_t count, uint32_t size);
void furi_message_queue_free(FuriMessageQueue* queue);
int32_t furi_message_queue_put(FuriMessageQueue* queue, const void* message, uint32_t timeout);
int32_t furi_message_queue_get(FuriMessageQueue* queue, void* message, uint32_t timeout);
FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger);
void furi_stream_buffer_free(FuriStreamBuffer* buffer);
FuriTimer* furi_timer_alloc(void (*callback)(void*), FuriTimerType type, void* context);
void furi_timer_free(FuriTimer* timer);
int32_t furi_timer_start(FuriTimer* timer, uint32_t ticks);
int32_t furi_timer_stop(FuriTimer* timer);
FuriPubSub* furi_pubsub_alloc(void);
void furi_pubsub_free(FuriPubSub* pubsub);
FuriPubSubSubscription* furi_pubsub_subscribe(FuriPubSub*, void (*)(const void*, void*), void*);
void furi_pubsub_unsubscribe(FuriPubSub* pubsub, FuriPubSubSubscription* subscription);
void furi_pubsub_publish(FuriPubSub* pubsub, void* message);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);
void furi_delay_ms(uint32_t milliseconds);
uint32_t furi_get_tick(void);
CortexTimer furi_hal_cortex_timer_get(uint32_t microseconds);
bool furi_hal_cortex_timer_is_expired(CortexTimer timer);
FuriEventLoop* furi_event_loop_alloc(void);
void furi_event_loop_free(FuriEventLoop* loop);
void furi_event_loop_run(FuriEventLoop* loop);
void furi_event_loop_stop(FuriEventLoop* loop);
void furi_event_loop_pend_callback(FuriEventLoop* loop, void (*callback)(void*), void* context);
ViewPort* view_port_alloc(void);
void view_port_free(ViewPort* view_port);
void view_port_draw_callback_set(ViewPort*, void (*)(Canvas*, void*), void*);
void view_port_input_callback_set(ViewPort*, void (*)(InputEvent*, void*), void*);
void view_port_update(ViewPort* view_port);
void gui_add_view_port(Gui* gui, ViewPort* view_port, GuiLayer layer);
void gui_remove_view_port(Gui* gui, ViewPort* view_port);
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* text);
File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(File* file, const char* path, uint8_t access, uint8_t mode);
bool storage_file_close(File* file);
size_t storage_file_write(File* file, const void* data, size_t size);
size_t storage_file_read(File* file, void* data, size_t size);
uint64_t storage_file_size(File* file);
int storage_common_remove(Storage* storage, const char* path);
int storage_common_fs_info(Storage* storage, const char* path, uint64_t* total, uint64_t* available);
extern const char _ctype_[];

/* Only what is used here of a port of the STM32 */
typedef struct {
    volatile uint32_t other[4], IDR, ODR, BSRR, LCKR, AFR[2], BRR;
} GpioPort;
typedef struct {
    GpioPort* port;
    uint16_t pin;
} GpioPin;
extern const GpioPin gpio_infrared_tx, gpio_button_ok, gpio_button_back;
void furi_hal_gpio_init(const GpioPin* pin, uint8_t mode, uint8_t pull, uint8_t speed);

static unsigned passed, failed;
static char first_failure[32];

static void check(const char* name, bool ok) {
    if(ok) {
        passed++;
        return;
    }
    if(!failed++) snprintf(first_failure, sizeof(first_failure), "%s", name);
    furi_log_print_format(LogError, "TestApp", "FAILED: %s", name);
}

static bool equal(const char* a, const char* b) {
    const bool ok = !strcmp(a, b);
    if(!ok) furi_log_print_format(LogError, "TestApp", "\"%s\" instead of \"%s\"", a, b);
    return ok;
}

/* The compiler must not calculate it at build time */
static volatile float one_and_half = 1.5f;
static volatile uint64_t large = 0x123456789ABCDEFULL;

static uint64_t bits(double value) {
    union {
        double d;
        uint64_t u;
    } x = {.d = value};
    return x.u;
}

static void test_formats(void) {
    char text[96];
    const double pi = strtod("3.25xyz", NULL);
    check("strtod", bits(pi) == 0x400A000000000000ULL);
    char* end = NULL;
    check("strtof", strtof("-0.75 z", &end) == -0.75f && end && *end == ' ');
    snprintf(text, sizeof(text), "%d %s %.2f %c %llx %u", -5, "abc", pi, 'x', large, 7U);
    check("snprintf", equal(text, "-5 abc 3.25 x 123456789abcdef 7"));
    snprintf(text, sizeof(text), "%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d", 1, 2, 3, 4, 5, 6, 7, 8, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9);
    check("snprintf with 18 arguments", equal(text, "123456789123456789"));
    snprintf(text, sizeof(text), "%.1f %.2f %.3f", pi, pi, pi);
    check("snprintf with doubles only", equal(text, "3.2 3.25 3.250"));
    int a = 0;
    float b = 0;
    char word[8];
    check("sscanf", sscanf("42 2.5 hey", "%d %f %7s", &a, &b, word) == 3 && a == 42 && b == 2.5f && equal(word, "hey"));
    check("strtoull", strtoull("81985529216486895", NULL, 10) == large);
    check("64-bit division", large / 1000003ULL == 81985283260ULL && large % 1000003ULL == 81985529216486895ULL - 81985283260ULL * 1000003ULL);
    check("powf", powf(one_and_half, 2.0f) == 2.25f);
    check("roundf", roundf(one_and_half + 1.1f) == 3.0f);
}

static __attribute__((noinline)) void print_list(FuriString* string, const char* format, ...) {
    va_list args;
    va_start(args, format);
    furi_string_vprintf(string, format, args);
    va_end(args);
}

static void test_va_list(void) {
    FuriString* string = furi_string_alloc();
    const double value = strtod("0.5", NULL);
    /* The position of a 64-bit value depends on what is before it */
    print_list(string, "%d %.1f %d %d %.1f %llu", 1, value, 2, 3, value, 5000000000ULL);
    check("va_list", equal(furi_string_get_cstr(string), "1 0.5 2 3 0.5 5000000000"));
    print_list(string, "%.1f %s %.1f", value, "x", value);
    check("va_list with a double first", equal(furi_string_get_cstr(string), "0.5 x 0.5"));
    print_list(string, "%s %s %.1f %d", "x", "y", value, 9);
    furi_string_cat_printf(string, "|%d", 8);
    check("va_list with a double third", equal(furi_string_get_cstr(string), "x y 0.5 9|8"));
    furi_string_free(string);
}

static void test_structures(void) {
    const CortexTimer timer = furi_hal_cortex_timer_get(20000);
    check("structure as a result", timer.value >= 20000 && timer.value < 2000000);
    check("structure as an argument", !furi_hal_cortex_timer_is_expired(timer));
    furi_delay_ms(30);
    check("structure as an argument, later", furi_hal_cortex_timer_is_expired(timer));
}

typedef struct {
    FuriMutex* mutex;
    FuriSemaphore* semaphore;
    volatile uint32_t counter;
    volatile uint32_t atomic;
    volatile uint32_t states;
    uint32_t depth;
} Shared;

static uint32_t __attribute__((noinline)) recursion(uint32_t depth) {
    volatile uint32_t filler[16];
    for(unsigned i = 0; i < 16; i++) filler[i] = depth;
    return depth ? recursion(depth - 1) + filler[depth % 16] : 0;
}

static int32_t worker(void* context) {
    Shared* shared = context;
    for(unsigned i = 0; i < 200; i++) {
        furi_mutex_acquire(shared->mutex, FOREVER);
        const uint32_t before = shared->counter;
        if(i % 50 == 0) furi_delay_ms(1);
        shared->counter = before + 1;
        furi_mutex_release(shared->mutex);
    }
    for(unsigned i = 0; i < 20000; i++) __atomic_fetch_add(&shared->atomic, 1, __ATOMIC_SEQ_CST);
    if(recursion(20) != 210) return -1;
    return 1234;
}

static void thread_state(FuriThread* thread, FuriThreadState state, void* context) {
    (void)thread;
    Shared* shared = context;
    shared->states |= 1U << state;
}

static int32_t holder(void* context) {
    Shared* shared = context;
    furi_mutex_acquire(shared->mutex, FOREVER);
    furi_semaphore_release(shared->semaphore);
    furi_delay_ms(30);
    furi_mutex_release(shared->mutex);
    return 0;
}

static void test_threads(void) {
    Shared* shared = malloc(sizeof(Shared));
    memset(shared, 0, sizeof(Shared));
    shared->mutex = furi_mutex_alloc(MutexNormal);
    shared->semaphore = furi_semaphore_alloc(1, 0);
    FuriThread* threads[4];
    for(unsigned i = 0; i < 4; i++) {
        threads[i] = furi_thread_alloc_ex("Worker", 512, worker, shared);
        furi_thread_set_state_callback(threads[i], thread_state);
        furi_thread_set_state_context(threads[i], shared);
        furi_thread_start(threads[i]);
    }
    bool codes = true;
    for(unsigned i = 0; i < 4; i++) {
        furi_thread_join(threads[i]);
        codes = codes && furi_thread_get_return_code(threads[i]) == 1234;
        furi_thread_free(threads[i]);
    }
    check("results of threads", codes);
    check("mutex", shared->counter == 800);
    check("atomic", shared->atomic == 80000);
    check("states of threads", shared->states == 0xD || shared->states == 0xF);

    FuriThread* thread = furi_thread_alloc_ex("Holder", 1024, holder, shared);
    furi_thread_start(thread);
    furi_semaphore_acquire(shared->semaphore, FOREVER);
    check("release of the mutex of another thread", furi_mutex_release(shared->mutex) != 0);
    furi_thread_join(thread);
    furi_thread_free(thread);
    furi_semaphore_free(shared->semaphore);
    furi_mutex_free(shared->mutex);
    furi_mutex_free(shared->mutex);
    free(shared);
    furi_stream_buffer_free(furi_stream_buffer_alloc(1, 8));
    check("forgiven mistakes", true);
}

static void on_timer(void* context) {
    (*(volatile uint32_t*)context)++;
}

static void test_timer(void) {
    static volatile uint32_t count;
    FuriTimer* timer = furi_timer_alloc(on_timer, TimerPeriodic, (void*)&count);
    furi_timer_start(timer, 5);
    furi_delay_ms(100);
    furi_timer_stop(timer);
    furi_timer_free(timer);
    check("timer", count > 5 && count < 40);
}

static void on_message(const void* message, void* context) {
    *(uint32_t*)context += *(const uint32_t*)message;
}

static void on_input(const void* message, void* context) {
    const InputEvent* event = message;
    if(event->sequence == 77 && event->key == KeyLeft && event->type == InputRepeat) {
        (*(uint32_t*)context)++;
    }
}

static void test_events(void) {
    uint32_t sum = 0;
    uint32_t value = 21;
    FuriPubSub* pubsub = furi_pubsub_alloc();
    FuriPubSubSubscription* subscription = furi_pubsub_subscribe(pubsub, on_message, &sum);
    furi_pubsub_publish(pubsub, &value);
    furi_pubsub_publish(pubsub, &value);
    furi_pubsub_unsubscribe(pubsub, subscription);
    furi_pubsub_free(pubsub);
    check("publish and subscribe", sum == 42);

    /* Goes through the firmware, where the structure is larger */
    uint32_t inputs = 0;
    FuriPubSub* input = furi_record_open("input_events");
    subscription = furi_pubsub_subscribe(input, on_input, &inputs);
    struct {
        InputEvent event;
        uint32_t garbage;
    } sent = {{77, KeyLeft, InputRepeat}, 0xFFFFFFFF};
    furi_pubsub_publish(input, &sent.event);
    furi_pubsub_unsubscribe(input, subscription);
    furi_record_close("input_events");
    check("input events", inputs == 1);

    FuriMessageQueue* queue = furi_message_queue_alloc(4, sizeof(InputEvent));
    InputEvent event = {1, KeyOk, InputLong}, received;
    memset(&received, 0, sizeof(received));
    furi_message_queue_put(queue, &event, 0);
    check("message queue", !furi_message_queue_get(queue, &received, 0) && received.key == KeyOk && received.type == InputLong);
    check("empty message queue", furi_message_queue_get(queue, &received, 0) == -3);
    furi_message_queue_free(queue);
}

typedef struct {
    FuriEventLoop* loop;
    uint32_t calls;
} LoopContext;

static void on_pending(void* context) {
    LoopContext* loop = context;
    if(++loop->calls < 3) {
        furi_event_loop_pend_callback(loop->loop, on_pending, loop);
    } else {
        furi_event_loop_stop(loop->loop);
    }
}

static void test_event_loop(void) {
    LoopContext context = {furi_event_loop_alloc(), 0};
    furi_event_loop_pend_callback(context.loop, on_pending, &context);
    furi_event_loop_run(context.loop);
    furi_event_loop_free(context.loop);
    check("event loop", context.calls == 3);
}

static void test_storage(void) {
    static const char path[] = "/ext/converter_test.txt";
    Storage* storage = furi_record_open("storage");
    File* file = storage_file_alloc(storage);
    char text[16];
    memset(text, 0, sizeof(text));
    bool ok = storage_file_open(file, path, 2, 16) && storage_file_write(file, "hello", 5) == 5;
    storage_file_close(file);
    check("write a file", ok);
    ok = storage_file_open(file, path, 1, 1) && storage_file_size(file) == 5 && storage_file_read(file, text, 15) == 5;
    storage_file_close(file);
    storage_file_free(file);
    check("read a file", ok && equal(text, "hello"));
    storage_common_remove(storage, path);
    uint64_t total = 0, available = 0;
    check("size of the card", !storage_common_fs_info(storage, "/ext", &total, &available) && total >= available && available);
    furi_record_close("storage");
}

static volatile uint32_t constructed;
static __attribute__((constructor(200))) void construct_later(void) {
    constructed = constructed * 10 + 2;
}
static __attribute__((constructor(150))) void construct_first(void) {
    constructed = constructed * 10 + 1;
}
static __attribute__((destructor)) void destruct(void) {
    furi_log_print_format(LogInfo, "TestApp", "destructor");
}

static bool pin_state(const GpioPin* pin) {
    return pin->port->IDR & pin->pin;
}

static void test_pins(void) {
    check("buttons", pin_state(&gpio_button_ok) && pin_state(&gpio_button_back)); /* low when pressed */

    /* Interrupt on both edges, output. The first one has another number in the firmware. */
    const GpioPin* pin = &gpio_infrared_tx;
    furi_hal_gpio_init(pin, 8, 0, 0);
    furi_hal_gpio_init(pin, 1, 0, 0);
    pin->port->BSRR = pin->pin;
    const bool high = pin_state(pin);
    pin->port->BRR = pin->pin;
    const bool low = !pin_state(pin);
    pin->port->BSRR = pin->pin;
    pin->port->BSRR = (uint32_t)pin->pin << 16;
    check("pin high", high);
    check("pin low", low && !pin_state(pin) && pin_state(&gpio_button_ok));
}

static void test_cycles(void) {
    /* The cycle counter, as in furi_hal_cortex.h */
    volatile uint32_t* const counter = (volatile uint32_t*)0xE0001004;
    const uint32_t start = *counter;
    furi_delay_ms(5);
    check("cycle counter", *counter - start > 100000);
}

typedef struct {
    char line[2][40];
    volatile bool drawn;
    FuriSemaphore* closed;
} Screen;

static void draw(Canvas* canvas, void* context) {
    Screen* screen = context;
    canvas_draw_str(canvas, 2, 12, "Test of the app converter");
    canvas_draw_str(canvas, 2, 30, screen->line[0]);
    canvas_draw_str(canvas, 2, 44, screen->line[1]);
    screen->drawn = true;
}

static void input(InputEvent* event, void* context) {
    Screen* screen = context;
    if(event->key == KeyBack && event->type == InputShort) furi_semaphore_release(screen->closed);
}

int32_t test_app(void* argument) {
    (void)argument;
    const uint32_t start = furi_get_tick();
    test_formats();
    test_va_list();
    test_structures();
    test_threads();
    test_timer();
    test_events();
    test_event_loop();
    test_storage();
    test_pins();
    test_cycles();
    check("order of constructors", constructed == 12);
    check("character table", _ctype_['a' + 1] & 2 && !(_ctype_['1' + 1] & 2));

    Screen screen;
    memset(&screen, 0, sizeof(screen));
    screen.closed = furi_semaphore_alloc(1, 0);
    snprintf(screen.line[0], sizeof(screen.line[0]), "%u passed, %u failed", passed, failed);
    snprintf(screen.line[1], sizeof(screen.line[1]), "%s", first_failure);
    Gui* gui = furi_record_open("gui");
    ViewPort* view_port = view_port_alloc();
    view_port_draw_callback_set(view_port, draw, &screen);
    view_port_input_callback_set(view_port, input, &screen);
    gui_add_view_port(gui, view_port, LayerFullscreen);
    furi_log_print_format(failed ? LogError : LogInfo, "TestApp", "%u passed, %u failed, %lu ms", passed, failed, furi_get_tick() - start);
    furi_semaphore_acquire(screen.closed, FOREVER);
    gui_remove_view_port(gui, view_port);
    view_port_free(view_port);
    furi_record_close("gui");
    furi_semaphore_free(screen.closed);
    return failed;
}
