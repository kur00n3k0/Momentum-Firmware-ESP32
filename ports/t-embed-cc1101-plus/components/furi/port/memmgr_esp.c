/**
 * @file memmgr_esp.c
 * Replaces furi/core/memmgr.c and furi/core/memmgr_heap.c on ESP-IDF
 *
 * Same contract as upstream, on top of the ESP-IDF heap: allocations are zeroed,
 * running out of memory crashes, allocating from an interrupt crashes.
 */
#include <core/memmgr.h>
#include <core/memmgr_heap.h>
#include <core/check.h>
#include <core/common_defines.h>
#include <furi_esp.h>

#include <FreeRTOS.h>
#include <task.h>

#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <soc/soc.h>

#include <m-dict.h>

/* This file implements the wrappers, so it needs the real thing. As a side effect the
 * tracing dictionaries below live outside of the books they keep. */
#undef malloc
#undef calloc
#undef realloc
#undef free
#undef strdup

#define MEMMGR_CAPS_DEFAULT  (MALLOC_CAP_DEFAULT | MALLOC_CAP_8BIT)
#define MEMMGR_CAPS_INTERNAL (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

/* Allocation tracing */

DICT_DEF2(MemmgrHeapAllocDict, uint32_t, uint32_t)

DICT_DEF2(
    MemmgrHeapThreadDict,
    uint32_t,
    M_DEFAULT_OPLIST,
    MemmgrHeapAllocDict_t,
    DICT_OPLIST(MemmgrHeapAllocDict))

static MemmgrHeapThreadDict_t memmgr_heap_thread_dict;
static bool memmgr_heap_trace_ready = false;
static volatile uint32_t memmgr_heap_trace_threads = 0;

void memmgr_heap_enable_thread_trace(FuriThreadId thread_id) {
    vTaskSuspendAll();
    if(!memmgr_heap_trace_ready) {
        MemmgrHeapThreadDict_init(memmgr_heap_thread_dict);
        memmgr_heap_trace_ready = true;
    }
    furi_check(MemmgrHeapThreadDict_get(memmgr_heap_thread_dict, (uint32_t)thread_id) == NULL);
    MemmgrHeapAllocDict_t alloc_dict;
    MemmgrHeapAllocDict_init(alloc_dict);
    MemmgrHeapThreadDict_set_at(memmgr_heap_thread_dict, (uint32_t)thread_id, alloc_dict);
    MemmgrHeapAllocDict_clear(alloc_dict);
    memmgr_heap_trace_threads++;
    (void)xTaskResumeAll();
}

void memmgr_heap_disable_thread_trace(FuriThreadId thread_id) {
    vTaskSuspendAll();
    furi_check(memmgr_heap_trace_ready);
    furi_check(MemmgrHeapThreadDict_erase(memmgr_heap_thread_dict, (uint32_t)thread_id));
    memmgr_heap_trace_threads--;
    (void)xTaskResumeAll();
}

size_t memmgr_heap_get_thread_memory(FuriThreadId thread_id) {
    size_t leftovers = MEMMGR_HEAP_UNKNOWN;
    vTaskSuspendAll();
    if(memmgr_heap_trace_ready) {
        MemmgrHeapAllocDict_t* alloc_dict =
            MemmgrHeapThreadDict_get(memmgr_heap_thread_dict, (uint32_t)thread_id);
        if(alloc_dict) {
            leftovers = 0;
            MemmgrHeapAllocDict_it_t it;
            for(MemmgrHeapAllocDict_it(it, *alloc_dict); !MemmgrHeapAllocDict_end_p(it);
                MemmgrHeapAllocDict_next(it)) {
                leftovers += MemmgrHeapAllocDict_cref(it)->value;
            }
        }
    }
    (void)xTaskResumeAll();
    return leftovers;
}

static void memmgr_trace_malloc(void* ptr) {
    if(!ptr || memmgr_heap_trace_threads == 0) return;

    vTaskSuspendAll();
    MemmgrHeapAllocDict_t* alloc_dict =
        MemmgrHeapThreadDict_get(memmgr_heap_thread_dict, (uint32_t)furi_thread_get_current_id());
    if(alloc_dict) {
        MemmgrHeapAllocDict_set_at(
            *alloc_dict, (uint32_t)ptr, (uint32_t)heap_caps_get_allocated_size(ptr));
    }
    (void)xTaskResumeAll();
}

static void memmgr_trace_free(void* ptr) {
    if(!ptr || memmgr_heap_trace_threads == 0) return;

    vTaskSuspendAll();
    /* The block may be released by another thread than the one that got it. Upstream
     * notices by inspecting the block header, here it is dropped from every book. */
    MemmgrHeapThreadDict_it_t it;
    for(MemmgrHeapThreadDict_it(it, memmgr_heap_thread_dict); !MemmgrHeapThreadDict_end_p(it);
        MemmgrHeapThreadDict_next(it)) {
        (void)MemmgrHeapAllocDict_erase(MemmgrHeapThreadDict_ref(it)->value, (uint32_t)ptr);
    }
    (void)xTaskResumeAll();
}

static void* memmgr_alloc(size_t size, uint32_t caps) {
    furi_check(!FURI_IS_IRQ_MODE(), "memmgt in ISR");
    furi_check(size, "malloc(0)");

    void* ptr;
    if(caps == MEMMGR_CAPS_DEFAULT) {
        /* Goes through the size-based internal RAM/PSRAM policy from sdkconfig */
        ptr = malloc(size);
    } else {
        ptr = heap_caps_malloc(size, caps);
    }
    furi_check(ptr, "out of memory");
    memset(ptr, 0, size);

    memmgr_trace_malloc(ptr);
    return ptr;
}

void* furi_port_malloc(size_t size) {
    return memmgr_alloc(size, MEMMGR_CAPS_DEFAULT);
}

void* furi_port_malloc_internal(size_t size) {
    return memmgr_alloc(size, MEMMGR_CAPS_INTERNAL);
}

void* furi_port_calloc(size_t count, size_t size) {
    size_t total;
    furi_check(!__builtin_mul_overflow(count, size, &total), "calloc overflow");
    return furi_port_malloc(total);
}

void furi_port_free(void* ptr) {
    furi_check(!FURI_IS_IRQ_MODE(), "memmgt in ISR");
    memmgr_trace_free(ptr);
    heap_caps_free(ptr);
}

void* furi_port_realloc(void* ptr, size_t size) {
    if(size == 0) {
        furi_port_free(ptr);
        return NULL;
    }
    if(ptr == NULL) return furi_port_malloc(size);

    furi_check(!FURI_IS_IRQ_MODE(), "memmgt in ISR");
    memmgr_trace_free(ptr);
    void* new_ptr = realloc(ptr, size);
    furi_check(new_ptr, "out of memory");
    memmgr_trace_malloc(new_ptr);
    return new_ptr;
}

char* furi_port_strdup(const char* str) {
    furi_check(str);
    const size_t size = strlen(str) + 1;
    char* copy = furi_port_malloc(size);
    memcpy(copy, str, size);
    return copy;
}

size_t memmgr_get_free_heap(void) {
    return heap_caps_get_free_size(MEMMGR_CAPS_DEFAULT);
}

size_t memmgr_get_total_heap(void) {
    return heap_caps_get_total_size(MEMMGR_CAPS_DEFAULT);
}

size_t memmgr_get_minimum_free_heap(void) {
    return heap_caps_get_minimum_free_size(MEMMGR_CAPS_DEFAULT);
}

size_t memmgr_heap_get_max_free_block(void) {
    return heap_caps_get_largest_free_block(MEMMGR_CAPS_DEFAULT);
}

void memmgr_heap_printf_free_blocks(void) {
    heap_caps_print_heap_info(MEMMGR_CAPS_DEFAULT);
}

/* On the Flipper the pool is spare SRAM2 used for service threads. The equivalent
 * scarce-but-required memory here is internal RAM. */
void* memmgr_alloc_from_pool(size_t size) {
    return furi_port_malloc_internal(size);
}

size_t memmgr_pool_get_free(void) {
    return heap_caps_get_free_size(MEMMGR_CAPS_INTERNAL);
}

size_t memmgr_pool_get_max_block(void) {
    return heap_caps_get_largest_free_block(MEMMGR_CAPS_INTERNAL);
}

void* aligned_malloc(size_t size, size_t alignment) {
    const size_t offset = alignment - 1 + sizeof(void*);
    void* block = furi_port_malloc(size + offset);
    void** aligned = (void**)(((size_t)block + offset) & ~(alignment - 1));
    aligned[-1] = block;
    return aligned;
}

void aligned_free(void* p) {
    if(p) furi_port_free(((void**)p)[-1]);
}

/* Executable memory
 *
 * Memory protection keeps the internal heap from being executed, so code goes to PSRAM. On
 * the ESP32-S3 both buses share the page table of the cache: whatever is mapped at an address
 * of the data bus is also there for the instruction bus, at a fixed distance. */

#define CODE_LINE_SIZE  (64U) /* the largest one of both caches */
#define CODE_BUS_OFFSET (SOC_IROM_LOW - SOC_DROM_LOW)

void* furi_port_code_alloc(size_t size) {
    /* Whole lines, and room for the header that aligned_free() expects */
    const size_t total = ROUND_UP_TO(size, CODE_LINE_SIZE) * CODE_LINE_SIZE;
    void* block = memmgr_alloc(total + 2 * CODE_LINE_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    void** aligned =
        (void**)(((size_t)block + 2 * CODE_LINE_SIZE - 1) & ~(size_t)(CODE_LINE_SIZE - 1));
    aligned[-1] = block;
    return aligned;
}

void* furi_port_code_address(void* ptr) {
    furi_check((uint32_t)ptr >= SOC_DROM_LOW && (uint32_t)ptr < SOC_DROM_HIGH);
    return (uint8_t*)ptr + CODE_BUS_OFFSET;
}

void furi_port_code_sync(void* ptr, size_t size) {
    if(!ptr || !size) return;
    const size_t total = ROUND_UP_TO(size, CODE_LINE_SIZE) * CODE_LINE_SIZE;
    ESP_ERROR_CHECK(esp_cache_msync(ptr, total, ESP_CACHE_MSYNC_FLAG_DIR_C2M));
    ESP_ERROR_CHECK(esp_cache_msync(
        furi_port_code_address(ptr),
        total,
        ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST));
}
