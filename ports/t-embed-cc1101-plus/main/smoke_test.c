/**
 * @file smoke_test.c
 * Exercises every Furi core primitive on the ESP-IDF kernel, then repeats for as long as
 * CONFIG_TEMBED_SMOKE_SOAK_SECONDS asks while watching the heap.
 *
 * Prints "SMOKE PASS" or "SMOKE FAIL" as the last line, tools/qemu_run.py looks for it.
 */
#include <furi.h>
#include <furi_hal.h>

#include <esp_heap_caps.h>
#include <esp_intr_alloc.h>
#include <esp_memory_utils.h>
#include <soc/interrupts.h>
#include <soc/soc.h>
#include <soc/system_reg.h>

#include "app.h"

#define TAG "Smoke"

static uint32_t smoke_failed = 0;
static uint32_t smoke_checked = 0;

#define CHECK(expr)                                                  \
    do {                                                             \
        smoke_checked++;                                             \
        if(!(expr)) {                                                \
            smoke_failed++;                                          \
            FURI_LOG_E(TAG, "%s:%d: %s", __func__, __LINE__, #expr); \
        }                                                            \
    } while(0)

/* Memory */

static void test_memory(void) {
    for(size_t size = 1; size <= 64 * 1024; size = size * 3 + 1) {
        uint8_t* data = malloc(size);
        bool zeroed = true;
        for(size_t i = 0; i < size; i++) {
            zeroed &= (data[i] == 0);
        }
        CHECK(zeroed);
        memset(data, 0xA5, size);
        free(data);
    }

    uint8_t* grown = malloc(16);
    memset(grown, 0x5A, 16);
    grown = realloc(grown, 8192);
    CHECK(grown[0] == 0x5A && grown[15] == 0x5A);
    CHECK(realloc(grown, 0) == NULL);

    void* aligned = aligned_malloc(100, 64);
    CHECK(((uint32_t)aligned & 63) == 0);
    aligned_free(aligned);

    char* copy = strdup("momentum");
    CHECK(strcmp(copy, "momentum") == 0);
    free(copy);

    CHECK(esp_ptr_internal(furi_thread_get_current()));
    CHECK(memmgr_get_free_heap() <= memmgr_get_total_heap());
}

static void test_string(void) {
    FuriString* string = furi_string_alloc_printf("%s %d %.2f", "furi", 42, (double)1.5f);
    CHECK(furi_string_equal(string, "furi 42 1.50"));
    furi_string_replace(string, "42", "forty-two and then some more to leave the inline buffer");
    CHECK(furi_string_start_with(string, "furi forty-two"));
    furi_string_set(string, "trimmed  ");
    furi_string_trim(string);
    CHECK(furi_string_size(string) == 7);
    furi_string_free(string);
}

/* Threads */

typedef struct {
    FuriThread* parent;
    uint32_t states;
} ThreadTest;

static void thread_state_callback(FuriThread* thread, FuriThreadState state, void* context) {
    UNUSED(thread);
    ThreadTest* test = context;
    test->states |= 1 << state;
}

static int32_t thread_body(void* context) {
    ThreadTest* test = context;
    /* Eat some stack to prove that it is really there */
    volatile uint8_t stack[1024];
    memset((void*)stack, 0xAA, sizeof(stack));

    const uint32_t flags = furi_thread_flags_wait(0x3, FuriFlagWaitAll, 1000);
    furi_thread_flags_set(furi_thread_get_id(test->parent), 0x10);
    return (flags == 0x3 && furi_thread_get_current() != test->parent) ? stack[7] : -1;
}

static void test_thread(void) {
    ThreadTest test = {.parent = furi_thread_get_current()};

    FuriThread* thread = furi_thread_alloc_ex("SmokeWorker", 1024, thread_body, &test);
    furi_thread_set_appid(thread, "smoke");
    furi_thread_set_state_callback(thread, thread_state_callback);
    furi_thread_set_state_context(thread, &test);
    furi_thread_start(thread);
    furi_delay_ms(2);

    const FuriThreadId id = furi_thread_get_id(thread);
    CHECK(strcmp(furi_thread_get_name(id), "SmokeWorker") == 0);
    CHECK(strcmp(furi_thread_get_appid(id), "smoke") == 0);
    CHECK(furi_thread_get_priority(thread) == FuriThreadPriorityNormal);

    furi_thread_flags_set(id, 0x1);
    furi_thread_flags_set(id, 0x2);
    CHECK(furi_thread_flags_wait(0x10, FuriFlagWaitAny, 1000) == 0x10);

    furi_thread_join(thread);
    CHECK(furi_thread_get_return_code(thread) == 0xAA);
    CHECK(test.states == 0xF);
    furi_thread_free(thread);

    CHECK(furi_thread_flags_wait(0x20, FuriFlagWaitAny, 5) == (uint32_t)FuriFlagErrorTimeout);
}

static int32_t thread_leak_body(void* context) {
    free(malloc(100));
    *(void**)context = malloc(1000);
    return 0;
}

static void test_heap_trace(void) {
    void* leaked = NULL;
    FuriThread* thread = furi_thread_alloc_ex("SmokeLeak", 1024, thread_leak_body, &leaked);
    furi_thread_enable_heap_trace(thread);
    furi_log_set_level(FuriLogLevelNone); /* the leak report is expected */
    furi_thread_start(thread);
    furi_thread_join(thread);
    furi_log_set_level(FuriLogLevelDefault);
    const size_t heap_size = furi_thread_get_heap_size(thread);
    CHECK(heap_size >= 1000 && heap_size < 1100);
    furi_thread_free(thread);
    free(leaked);
}

static void test_thread_list(void) {
    FuriThreadList* list = furi_thread_list_alloc();
    CHECK(furi_thread_enumerate(list));

    bool found_self = false, found_timers = false, stacks_ok = true;
    for(size_t i = 0; i < furi_thread_list_size(list); i++) {
        const FuriThreadListItem* item = furi_thread_list_get_at(list, i);
        /* Catches a wrong guess about the kernel's TCB layout */
        stacks_ok &= item->stack_size >= 512 && item->stack_size <= 64 * 1024;
        stacks_ok &= item->stack_min_free > 0 && item->stack_min_free < item->stack_size;
        stacks_ok &= esp_ptr_internal((void*)item->stack_address);
        if(item->thread == furi_thread_get_current()) {
            found_self = strcmp(item->name, "App") == 0;
        }
        if(strcmp(item->name, "TimersSrv") == 0) {
            found_timers = strcmp(item->app_id, "system") == 0;
        }
    }
    CHECK(stacks_ok);
    CHECK(found_self);
    CHECK(found_timers);
    furi_thread_list_free(list);
}

/* Synchronization */

typedef struct {
    FuriMutex* mutex;
    volatile uint32_t counter;
} MutexTest;

static int32_t mutex_body(void* context) {
    MutexTest* test = context;
    for(size_t i = 0; i < 200; i++) {
        furi_check(furi_mutex_acquire(test->mutex, FuriWaitForever) == FuriStatusOk);
        const uint32_t value = test->counter;
        if(i % 20 == 0) furi_delay_tick(1);
        furi_thread_yield();
        test->counter = value + 1;
        furi_mutex_release(test->mutex);
    }
    return 0;
}

static void test_mutex(void) {
    MutexTest test = {.mutex = furi_mutex_alloc(FuriMutexTypeNormal)};
    FuriThread* threads[3];
    for(size_t i = 0; i < COUNT_OF(threads); i++) {
        threads[i] = furi_thread_alloc_ex("SmokeMutex", 1024, mutex_body, &test);
        furi_thread_start(threads[i]);
    }
    for(size_t i = 0; i < COUNT_OF(threads); i++) {
        furi_thread_join(threads[i]);
        furi_thread_free(threads[i]);
    }
    CHECK(test.counter == 200 * COUNT_OF(threads));
    CHECK(furi_mutex_acquire(test.mutex, 0) == FuriStatusOk);
    CHECK(furi_mutex_get_owner(test.mutex) == furi_thread_get_current_id());
    CHECK(furi_mutex_acquire(test.mutex, 2) == FuriStatusErrorTimeout);
    furi_mutex_release(test.mutex);
    furi_mutex_free(test.mutex);

    FuriMutex* recursive = furi_mutex_alloc(FuriMutexTypeRecursive);
    CHECK(furi_mutex_acquire(recursive, 0) == FuriStatusOk);
    CHECK(furi_mutex_acquire(recursive, 0) == FuriStatusOk);
    furi_mutex_release(recursive);
    furi_mutex_release(recursive);
    furi_mutex_free(recursive);
}

static void test_semaphore(void) {
    FuriSemaphore* semaphore = furi_semaphore_alloc(2, 1);
    CHECK(furi_semaphore_get_count(semaphore) == 1);
    CHECK(furi_semaphore_acquire(semaphore, 0) == FuriStatusOk);
    CHECK(furi_semaphore_acquire(semaphore, 2) == FuriStatusErrorTimeout);
    CHECK(furi_semaphore_release(semaphore) == FuriStatusOk);
    CHECK(furi_semaphore_release(semaphore) == FuriStatusOk);
    CHECK(furi_semaphore_release(semaphore) != FuriStatusOk);
    furi_semaphore_free(semaphore);
}

static void test_event_flag(void) {
    FuriEventFlag* flag = furi_event_flag_alloc();
    furi_event_flag_set(flag, 0x5);
    CHECK(furi_event_flag_wait(flag, 0x1, FuriFlagWaitAny | FuriFlagNoClear, 0) == 0x5);
    CHECK(furi_event_flag_wait(flag, 0x5, FuriFlagWaitAll, 0) == 0x5);
    CHECK(furi_event_flag_get(flag) == 0);
    CHECK(furi_event_flag_wait(flag, 0x1, FuriFlagWaitAny, 2) == (uint32_t)FuriFlagErrorTimeout);
    furi_event_flag_free(flag);
}

static int32_t queue_body(void* context) {
    FuriMessageQueue* queue = context;
    for(uint32_t i = 0; i < 100; i++) {
        furi_check(furi_message_queue_put(queue, &i, FuriWaitForever) == FuriStatusOk);
    }
    return 0;
}

static void test_message_queue(void) {
    FuriMessageQueue* queue = furi_message_queue_alloc(4, sizeof(uint32_t));
    FuriThread* thread = furi_thread_alloc_ex("SmokeQueue", 1024, queue_body, queue);
    furi_thread_start(thread);
    bool ordered = true;
    for(uint32_t i = 0; i < 100; i++) {
        uint32_t value = UINT32_MAX;
        ordered &= furi_message_queue_get(queue, &value, 1000) == FuriStatusOk && value == i;
    }
    CHECK(ordered);
    furi_thread_join(thread);
    furi_thread_free(thread);

    uint32_t value = 1;
    CHECK(furi_message_queue_get_capacity(queue) == 4);
    CHECK(furi_message_queue_get_message_size(queue) == sizeof(uint32_t));
    CHECK(furi_message_queue_get(queue, &value, 2) == FuriStatusErrorTimeout);
    for(size_t i = 0; i < 4; i++) {
        furi_message_queue_put(queue, &value, 0);
    }
    CHECK(furi_message_queue_put(queue, &value, 0) == FuriStatusErrorResource);
    CHECK(furi_message_queue_get_space(queue) == 0);
    furi_message_queue_free(queue);
}

static void test_stream_buffer(void) {
    FuriStreamBuffer* stream = furi_stream_buffer_alloc(32, 8);
    CHECK(furi_stream_get_trigger_level(stream) == 8);
    CHECK(furi_stream_buffer_send(stream, "0123456789", 10, 0) == 10);
    CHECK(furi_stream_buffer_spaces_available(stream) == 22);
    char data[11] = {0};
    CHECK(furi_stream_buffer_receive(stream, data, 10, 0) == 10);
    CHECK(strcmp(data, "0123456789") == 0);
    CHECK(furi_stream_buffer_is_empty(stream));
    furi_stream_buffer_free(stream);
}

/* Time */

static void timer_callback(void* context) {
    volatile uint32_t* counter = context;
    (*counter)++;
}

static void test_timer(void) {
    volatile uint32_t periodic_count = 0, once_count = 0;
    FuriTimer* periodic =
        furi_timer_alloc(timer_callback, FuriTimerTypePeriodic, (void*)&periodic_count);
    FuriTimer* once = furi_timer_alloc(timer_callback, FuriTimerTypeOnce, (void*)&once_count);
    furi_timer_start(periodic, 5);
    furi_timer_start(once, 5);
    furi_delay_ms(60);
    CHECK(furi_timer_is_running(periodic));
    CHECK(!furi_timer_is_running(once));
    furi_timer_stop(periodic);
    furi_timer_free(periodic);
    furi_timer_free(once);
    CHECK(periodic_count >= 9 && periodic_count <= 13);
    CHECK(once_count == 1);
}

static void test_kernel(void) {
    const uint32_t start = furi_get_tick();
    furi_delay_ms(20);
    const uint32_t elapsed = furi_get_tick() - start;
    CHECK(elapsed >= 20 && elapsed <= 25);
    CHECK(furi_delay_until_tick(furi_get_tick() + 5) == FuriStatusOk);

    CHECK(furi_kernel_is_running());
    const int32_t lock = furi_kernel_lock();
    CHECK(!furi_kernel_is_running());
    furi_kernel_restore_lock(lock);
    CHECK(furi_kernel_is_running());

    /* Same as on Cortex-M: a critical section does not count as "interrupts masked",
     * and the task-context API keeps working inside of it. */
    FuriMessageQueue* queue = furi_message_queue_alloc(1, sizeof(uint32_t));
    uint32_t value = 7;
    bool masked, nested_put;
    {
        FURI_CRITICAL_ENTER();
        {
            FURI_CRITICAL_ENTER();
            masked = furi_kernel_is_irq_or_masked();
            FURI_CRITICAL_EXIT();
        }
        nested_put = furi_message_queue_put(queue, &value, 0) == FuriStatusOk;
        FURI_CRITICAL_EXIT();
    }
    CHECK(!masked);
    CHECK(nested_put);
    furi_message_queue_free(queue);

    __disable_irq();
    masked = furi_kernel_is_irq_or_masked();
    __enable_irq();
    CHECK(masked);
    CHECK(!furi_kernel_is_irq_or_masked());
}

/* Records and pubsub */

static int32_t record_body(void* context) {
    UNUSED(context);
    const uint32_t* value = furi_record_open("smoke");
    const int32_t ret = *value;
    furi_record_close("smoke");
    return ret;
}

static void test_record(void) {
    static uint32_t value = 1234;
    /* Opening has to block until somebody creates the record */
    FuriThread* thread = furi_thread_alloc_ex("SmokeRecord", 1024, record_body, NULL);
    furi_thread_start(thread);
    furi_delay_ms(5);
    CHECK(furi_thread_get_state(thread) == FuriThreadStateRunning);
    furi_record_create("smoke", &value);
    furi_thread_join(thread);
    CHECK(furi_thread_get_return_code(thread) == 1234);
    furi_thread_free(thread);
    CHECK(furi_record_exists("smoke"));
    CHECK(furi_record_destroy("smoke"));
    CHECK(!furi_record_exists("smoke"));
}

static void pubsub_callback(const void* message, void* context) {
    *(uint32_t*)context += *(const uint32_t*)message;
}

static void test_pubsub(void) {
    uint32_t first = 0, second = 0, message = 3;
    FuriPubSub* pubsub = furi_pubsub_alloc();
    FuriPubSubSubscription* a = furi_pubsub_subscribe(pubsub, pubsub_callback, &first);
    FuriPubSubSubscription* b = furi_pubsub_subscribe(pubsub, pubsub_callback, &second);
    furi_pubsub_publish(pubsub, &message);
    furi_pubsub_unsubscribe(pubsub, a);
    furi_pubsub_publish(pubsub, &message);
    furi_pubsub_unsubscribe(pubsub, b);
    CHECK(first == 3 && second == 6);
    furi_pubsub_free(pubsub);
}

/* Event loop */

typedef struct {
    FuriThreadId thread_id;
    FuriEventLoop* loop;
    FuriMessageQueue* queue;
    uint32_t messages, ticks, timers, pending, flags;
} LoopTest;

static void loop_queue_callback(FuriEventLoopObject* object, void* context) {
    LoopTest* test = context;
    uint32_t value;
    furi_check(furi_message_queue_get(object, &value, 0) == FuriStatusOk);
    test->messages++;
    if(value == 99) furi_event_loop_stop(test->loop);
}

static void loop_tick_callback(void* context) {
    ((LoopTest*)context)->ticks++;
}

static void loop_timer_callback(void* context) {
    ((LoopTest*)context)->timers++;
}

static void loop_pending_callback(void* context) {
    ((LoopTest*)context)->pending++;
}

static void loop_flags_callback(void* context) {
    furi_thread_flags_wait(0x40, FuriFlagWaitAny, 0);
    ((LoopTest*)context)->flags++;
}

static int32_t loop_producer_body(void* context) {
    LoopTest* test = context;
    furi_delay_ms(10);
    /* Not earlier: FuriEventLoop drops a thread flag that is raised together with a
     * pending callback, on every target */
    furi_thread_flags_set(test->thread_id, 0x40);
    furi_delay_ms(20);
    furi_check(furi_message_queue_get_space(test->queue) == 4);
    for(uint32_t i = 0; i < 100; i++) {
        furi_check(furi_message_queue_put(test->queue, &i, FuriWaitForever) == FuriStatusOk);
    }
    return 0;
}

static void test_event_loop(void) {
    LoopTest test = {
        .thread_id = furi_thread_get_current_id(),
        .loop = furi_event_loop_alloc(),
        .queue = furi_message_queue_alloc(4, sizeof(uint32_t)),
    };
    furi_event_loop_subscribe_message_queue(
        test.loop, test.queue, FuriEventLoopEventIn, loop_queue_callback, &test);
    furi_event_loop_subscribe_thread_flags(test.loop, loop_flags_callback, &test);
    furi_event_loop_tick_set(test.loop, 7, loop_tick_callback, &test);
    FuriEventLoopTimer* timer = furi_event_loop_timer_alloc(
        test.loop, loop_timer_callback, FuriEventLoopTimerTypePeriodic, &test);
    furi_event_loop_timer_start(timer, 5);
    furi_event_loop_pend_callback(test.loop, loop_pending_callback, &test);

    FuriThread* thread = furi_thread_alloc_ex("SmokeLoop", 1024, loop_producer_body, &test);
    furi_thread_start(thread);
    furi_event_loop_run(test.loop);
    furi_thread_join(thread);
    furi_thread_free(thread);

    CHECK(test.messages == 100);
    CHECK(test.timers >= 4);
    CHECK(test.ticks >= 1);
    CHECK(test.pending == 1);
    CHECK(test.flags == 1);

    furi_event_loop_timer_free(timer);
    furi_event_loop_unsubscribe_thread_flags(test.loop);
    furi_event_loop_unsubscribe(test.loop, test.queue);
    furi_message_queue_free(test.queue);
    furi_event_loop_free(test.loop);
}

/* Interrupt context */

typedef struct {
    FuriThreadId thread_id;
    FuriMessageQueue* queue;
    FuriSemaphore* semaphore;
    FuriEventFlag* event_flag;
    FuriStreamBuffer* stream;
    volatile bool context_ok;
} IsrTest;

static void isr_handler(void* context) {
    IsrTest* test = context;
    WRITE_PERI_REG(SYSTEM_CPU_INTR_FROM_CPU_2_REG, 0);

    const uint32_t value = 55;
    test->context_ok = FURI_IS_IRQ_MODE() && FURI_IS_ISR() && furi_kernel_is_irq_or_masked();
    furi_message_queue_put(test->queue, &value, 0);
    furi_semaphore_release(test->semaphore);
    furi_event_flag_set(test->event_flag, 0x2);
    furi_stream_buffer_send(test->stream, &value, sizeof(value), 0);
    furi_thread_flags_set(test->thread_id, 0x80);
}

static void test_isr(void) {
    IsrTest test = {
        .thread_id = furi_thread_get_current_id(),
        .queue = furi_message_queue_alloc(1, sizeof(uint32_t)),
        .semaphore = furi_semaphore_alloc(1, 0),
        .event_flag = furi_event_flag_alloc(),
        .stream = furi_stream_buffer_alloc(16, 1),
    };

    /* A software interrupt, unused by ESP-IDF in single core builds */
    intr_handle_t handle;
    furi_check(
        esp_intr_alloc(ETS_FROM_CPU_INTR2_SOURCE, 0, isr_handler, &test, &handle) == ESP_OK);
    WRITE_PERI_REG(SYSTEM_CPU_INTR_FROM_CPU_2_REG, SYSTEM_CPU_INTR_FROM_CPU_2);

    CHECK(furi_thread_flags_wait(0x80, FuriFlagWaitAny, 100) == 0x80);
    CHECK(test.context_ok);
    uint32_t value = 0;
    CHECK(furi_message_queue_get(test.queue, &value, 100) == FuriStatusOk && value == 55);
    CHECK(furi_semaphore_acquire(test.semaphore, 100) == FuriStatusOk);
    CHECK(furi_event_flag_wait(test.event_flag, 0x2, FuriFlagWaitAny, 100) == 0x2);
    value = 0;
    CHECK(furi_stream_buffer_receive(test.stream, &value, sizeof(value), 100) == sizeof(value));
    CHECK(value == 55);
    CHECK(!FURI_IS_ISR());

    esp_intr_free(handle);
    furi_message_queue_free(test.queue);
    furi_semaphore_free(test.semaphore);
    furi_event_flag_free(test.event_flag);
    furi_stream_buffer_free(test.stream);
}

static const struct {
    const char* name;
    void (*run)(void);
} smoke_tests[] = {
    {"memory", test_memory},
    {"string", test_string},
    {"thread", test_thread},
    {"heap_trace", test_heap_trace},
    {"thread_list", test_thread_list},
    {"mutex", test_mutex},
    {"semaphore", test_semaphore},
    {"event_flag", test_event_flag},
    {"message_queue", test_message_queue},
    {"stream_buffer", test_stream_buffer},
    {"timer", test_timer},
    {"kernel", test_kernel},
    {"record", test_record},
    {"pubsub", test_pubsub},
    {"event_loop", test_event_loop},
    {"isr", test_isr},
};

int32_t tembed_app(void* context) {
    UNUSED(context);

    for(size_t i = 0; i < COUNT_OF(smoke_tests); i++) {
        const uint32_t failed_before = smoke_failed;
        smoke_tests[i].run();
        FURI_LOG_I(
            TAG, "%-14s %s", smoke_tests[i].name, smoke_failed == failed_before ? "ok" : "FAILED");
    }

    /* Lazy one-time allocations are done by now, from here on the heap has to be stable */
    const uint32_t start = furi_get_tick();
    const uint32_t duration = CONFIG_TEMBED_SMOKE_SOAK_SECONDS * 1000u;
    const size_t heap_start = memmgr_get_free_heap();
    uint32_t rounds = 1, next_report = 60 * 1000;

    while(smoke_failed == 0 && furi_get_tick() - start < duration) {
        for(size_t i = 0; i < COUNT_OF(smoke_tests); i++) {
            smoke_tests[i].run();
        }
        rounds++;
        if(furi_get_tick() - start >= next_report) {
            FURI_LOG_I(
                TAG,
                "soak: %lu s, %lu rounds, heap free %zu, stack free %lu",
                (furi_get_tick() - start) / 1000,
                rounds,
                memmgr_get_free_heap(),
                furi_thread_get_stack_space(furi_thread_get_current_id()));
            next_report += 60 * 1000;
        }
    }

    const int32_t leaked = (int32_t)heap_start - (int32_t)memmgr_get_free_heap();
    /* Allow for allocator noise, but not for something growing with every round */
    CHECK(leaked < 512);

    FURI_LOG_I(
        TAG,
        "%lu checks, %lu failed, %lu rounds, %lu s, heap delta %ld, internal heap min %zu",
        smoke_checked,
        smoke_failed,
        rounds,
        (furi_get_tick() - start) / 1000,
        -leaked,
        heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    FURI_LOG_I(TAG, smoke_failed ? "SMOKE FAIL" : "SMOKE PASS");
    return 0;
}
