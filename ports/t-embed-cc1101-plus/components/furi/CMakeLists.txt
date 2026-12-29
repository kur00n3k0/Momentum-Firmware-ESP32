set(FURI_DIR "${MOMENTUM_ROOT}/furi")

# furi.c, check.c, critical.c, memmgr.c and memmgr_heap.c are tied to Cortex-M and to a
# scheduler that is not running yet. port/ has their replacements, the rest is shared.
set(FURI_CORE_SRCS
    event_flag
    event_loop
    event_loop_tick
    event_loop_timer
    kernel
    log
    message_queue
    mutex
    pubsub
    record
    semaphore
    stream_buffer
    string
    thread
    thread_list
    timer)
list(TRANSFORM FURI_CORE_SRCS PREPEND "${FURI_DIR}/core/")
list(TRANSFORM FURI_CORE_SRCS APPEND ".c")

idf_component_register(
    SRCS
        ${FURI_CORE_SRCS}
        "port/check_esp.c"
        "port/furi_esp.c"
        "port/memmgr_esp.c"
    INCLUDE_DIRS
        "compat"
        "port"
        "${FURI_DIR}"
        "${MOMENTUM_ROOT}/lib"
    REQUIRES freertos furi_hal_tembed
    PRIV_REQUIRES heap esp_mm esp_rom esp_system)

# SYSTEM: with its contracts disabled mlib has unused variables
target_include_directories(${COMPONENT_LIB} SYSTEM PUBLIC "${MOMENTUM_ROOT}/lib/mlib")

momentum_component(${COMPONENT_LIB})
