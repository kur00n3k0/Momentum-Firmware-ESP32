/**
 * @file furi_hal_serial.c
 * Virtual serial channels for the T-Embed
 *
 * The board has no free external UART: the default UART0 pins 43/44 are the nRF24 CE and CS
 * (docs/decisions.md 7). So a "serial channel" here is not a wire but a loopback to an
 * in-firmware backend. The only such backend today is the native Wi-Fi Marauder
 * (docs/decisions.md 28): acquiring a channel and starting its receive callback while the
 * Marauder app is the calling app brings up `esp_wifi`, the app's @ref furi_hal_serial_tx becomes
 * a command, and the backend's answers are handed to the receive callback exactly as a real UART
 * receive interrupt would.
 *
 * Two rules keep the other apps that use a serial port (Evil Portal, the CO2 logger, the serial
 * bridges) working instead of silently starting the radio:
 *
 *  - The backend is only started for the Marauder app, identified by its appid. Any other
 *    receive callback gets nothing and its transmit goes nowhere, like a wire that is not there.
 *  - Within a Data event, furi_hal_serial_async_rx_available() reports the bytes still queued,
 *    so the usual "while(available()) read()" callback reads all of them.
 *
 * The rest of the @ref furi_hal_serial API is implemented as harmless no-ops so that
 * applications that only touch framing or direction still link and run.
 */
#include <furi.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>

#include "wifi_marauder_native.h"
#include "wifi_marauder_protocol.h"

#define RX_RING_SIZE  4096
#define RX_PUMP_STACK (1536)

/** Thread flag of the receive pump, below the notification bits (0..27 are usable) */
#define PUMP_FLAG_DATA 0x02U

struct FuriHalSerialHandle {
    FuriHalSerialId id;
    bool acquired;
    bool rx_running;
    bool backend; /**< the callback wants the Marauder backend */
    FuriHalSerialAsyncRxCallback rx_cb;
    void* rx_ctx;
    /* Bytes queued while the pump thread delivers a batch */
    uint8_t rx_buffer[RX_RING_SIZE];
    MarauderSerialRing rx;
    volatile bool tx_pending;
};

static FuriHalSerialHandle furi_hal_serial_handles[FuriHalSerialIdMax];
static FuriMutex* furi_hal_serial_mutex = NULL;
static FuriHalSerialHandle* furi_hal_serial_backend_owner = NULL;
static FuriThread* furi_hal_serial_pump = NULL;


/* ---- delivery ---- */

/** True while a receive callback is being called for this handle */
static bool in_rx_callback(const FuriHalSerialHandle* handle) {
    return handle->tx_pending;
}

/** A receive event: available() and get() act on the queue only inside of this */
static void begin_delivery(FuriHalSerialHandle* handle) {
    handle->tx_pending = true;
    handle->rx.delivering = true;
}

static void end_delivery(FuriHalSerialHandle* handle) {
    handle->rx.delivering = false;
    handle->tx_pending = false;
}

static void invoke_rx(FuriHalSerialHandle* handle) {
    if(!handle->rx_cb || in_rx_callback(handle)) return;
    begin_delivery(handle);
    handle->rx_cb(handle, FuriHalSerialRxEventData, handle->rx_ctx);
    end_delivery(handle);
}

/**
 * The pump turns a batch from the backend into Data events on this thread instead of the Wi-Fi
 * task, which cannot afford the callback's work per received frame on this chip.
 *
 * A callback that reads while available() is true drains the whole batch in one event. A callback
 * that reads one byte per event, as the Marauder app's parser does, gets as many events as it
 * takes: the loop keeps invoking it until the queue is empty or it stops making progress. Nothing
 * is thrown away, so a capture of long frames arrives whole.
 */
static int32_t rx_pump_thread(void* context) {
    UNUSED(context);
    while(1) {
        /* Waiting for 0xFFFFFFFF would be rejected, bits 31..28 are invalid */
        const uint32_t flags = furi_thread_flags_wait(
            PUMP_FLAG_DATA, FuriFlagWaitAny, FuriWaitForever);
        if(flags & FuriFlagError) continue;

        FuriHalSerialHandle* handle = furi_hal_serial_backend_owner;
        if(!handle) continue;
        if(!handle->rx_cb) {
            marauder_ring_clear(&handle->rx); /* the receiver went away */
            continue;
        }

        while(marauder_ring_queued(&handle->rx) && handle->rx_cb) {
            const size_t before = handle->rx.tail;
            invoke_rx(handle);
            if(handle->rx.tail == before) break; /* the callback reads nothing, wait for more */
        }
    }
    return 0;
}

/** Called from the Wi-Fi task or the backend worker, never blocks */
static void furi_hal_serial_backend_output(const uint8_t* data, size_t len, void* context) {
    FuriHalSerialHandle* handle = context;
    if(!handle || !handle->rx_cb) return; /* the receiver went away, drop it */

    marauder_ring_put(&handle->rx, data, len);
    furi_thread_flags_set(furi_thread_get_id(furi_hal_serial_pump), PUMP_FLAG_DATA);
}

/** The Wi-Fi Marauder backend holds the radio, Bluetooth has to wait (decision 28) */
bool furi_hal_serial_backend_active(void) {
    return furi_hal_serial_backend_owner != NULL;
}

/* ---- control ---- */

void furi_hal_serial_control_init(void) {
    if(!furi_hal_serial_mutex) {
        furi_hal_serial_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    }
    for(size_t i = 0; i < FuriHalSerialIdMax; i++) {
        furi_hal_serial_handles[i] = (FuriHalSerialHandle){.id = (FuriHalSerialId)i};
    }
    furi_hal_serial_backend_owner = NULL;
    if(!furi_hal_serial_pump) {
        furi_hal_serial_pump =
            furi_thread_alloc_ex("SerialRxPump", RX_PUMP_STACK, rx_pump_thread, NULL);
        furi_thread_start(furi_hal_serial_pump);
    }
}

void furi_hal_serial_control_deinit(void) {
}

void furi_hal_serial_control_suspend(void) {
}

void furi_hal_serial_control_resume(void) {
}

FuriHalSerialHandle* furi_hal_serial_control_acquire(FuriHalSerialId serial_id) {
    furi_check(serial_id < FuriHalSerialIdMax);
    furi_check(furi_hal_serial_mutex);

    furi_mutex_acquire(furi_hal_serial_mutex, FuriWaitForever);
    FuriHalSerialHandle* handle = NULL;
    if(!furi_hal_serial_handles[serial_id].acquired) {
        handle = &furi_hal_serial_handles[serial_id];
        handle->acquired = true;
        handle->rx_running = false;
        handle->backend = false;
        handle->rx_cb = NULL;
        handle->rx_ctx = NULL;
        marauder_ring_init(&handle->rx, handle->rx_buffer, RX_RING_SIZE);
        handle->tx_pending = false;
    }
    furi_mutex_release(furi_hal_serial_mutex);
    return handle;
}

void furi_hal_serial_control_release(FuriHalSerialHandle* handle) {
    furi_check(handle);
    furi_hal_serial_async_rx_stop(handle);
    furi_mutex_acquire(furi_hal_serial_mutex, FuriWaitForever);
    handle->acquired = false;
    furi_mutex_release(furi_hal_serial_mutex);
}

bool furi_hal_serial_control_is_busy(FuriHalSerialId serial_id) {
    furi_check(serial_id < FuriHalSerialIdMax);
    return furi_hal_serial_handles[serial_id].acquired;
}

void furi_hal_serial_control_set_logging_config(FuriHalSerialId serial_id, uint32_t baud_rate) {
    UNUSED(serial_id);
    UNUSED(baud_rate);
}

void furi_hal_serial_control_set_expansion_callback(
    FuriHalSerialId serial_id,
    FuriHalSerialControlExpansionCallback callback,
    void* context) {
    UNUSED(serial_id);
    UNUSED(callback);
    UNUSED(context);
}

void furi_hal_serial_init(FuriHalSerialHandle* handle, uint32_t baud) {
    furi_check(handle);
    UNUSED(baud);
}

void furi_hal_serial_deinit(FuriHalSerialHandle* handle) {
    furi_check(handle);
    furi_hal_serial_async_rx_stop(handle);
}

void furi_hal_serial_suspend(FuriHalSerialHandle* handle) {
    UNUSED(handle);
}

void furi_hal_serial_resume(FuriHalSerialHandle* handle) {
    UNUSED(handle);
}

bool furi_hal_serial_is_baud_rate_supported(FuriHalSerialHandle* handle, uint32_t baud) {
    UNUSED(handle);
    UNUSED(baud);
    return true;
}

void furi_hal_serial_set_br(FuriHalSerialHandle* handle, uint32_t baud) {
    UNUSED(handle);
    UNUSED(baud);
}

void furi_hal_serial_configure_framing(
    FuriHalSerialHandle* handle,
    FuriHalSerialDataBits data_bits,
    FuriHalSerialParity parity,
    FuriHalSerialStopBits stop_bits) {
    UNUSED(handle);
    UNUSED(data_bits);
    UNUSED(parity);
    UNUSED(stop_bits);
}

void furi_hal_serial_tx(FuriHalSerialHandle* handle, const uint8_t* buffer, size_t buffer_size) {
    furi_check(handle);
    /* Only the Marauder app drives the backend; any other app has no wire here */
    if(handle != furi_hal_serial_backend_owner) return;
    if(wifi_marauder_native_is_running()) wifi_marauder_native_feed(buffer, buffer_size);
}

void furi_hal_serial_tx_wait_complete(FuriHalSerialHandle* handle) {
    UNUSED(handle);
}

void furi_hal_serial_async_rx_start(
    FuriHalSerialHandle* handle,
    FuriHalSerialAsyncRxCallback callback,
    void* context,
    bool report_errors) {
    furi_check(handle);
    UNUSED(report_errors);

    /* The receiver has to be known before the backend may produce its first byte. */
    handle->rx_cb = callback;
    handle->rx_ctx = context;
    marauder_ring_init(&handle->rx, handle->rx_buffer, RX_RING_SIZE);

    if(handle->rx_running) return;
    handle->rx_running = true;

    const bool wants_backend = marauder_serial_is_owner(
        furi_thread_get_appid(furi_thread_get_current_id()), callback != NULL);
    handle->backend = wants_backend;
    if(!wants_backend) {
        FURI_LOG_I(
            "SerialVirtual",
            "Channel %d is virtual, no backend for app '%s'",
            (int)handle->id,
            furi_thread_get_appid(furi_thread_get_current_id()));
        return;
    }

    if(furi_hal_serial_backend_owner == NULL && !wifi_marauder_native_is_running()) {
        if(wifi_marauder_native_start(furi_hal_serial_backend_output, handle)) {
            furi_hal_serial_backend_owner = handle;
        } else {
            static const char busy[] =
                "Wi-Fi radio is busy (turn Bluetooth off and reopen)\n";
            furi_hal_serial_backend_output((const uint8_t*)busy, sizeof(busy) - 1, handle);
        }
    }
}

void furi_hal_serial_async_rx_stop(FuriHalSerialHandle* handle) {
    furi_check(handle);
    if(handle == furi_hal_serial_backend_owner) {
        wifi_marauder_native_stop();
        furi_hal_serial_backend_owner = NULL;
    }
    handle->rx_running = false;
    handle->backend = false;
    handle->rx_cb = NULL;
    handle->rx_ctx = NULL;
    marauder_ring_clear(&handle->rx);
}

bool furi_hal_serial_async_rx_available(FuriHalSerialHandle* handle) {
    furi_check(handle);
    return marauder_ring_available(&handle->rx) > 0;
}

uint8_t furi_hal_serial_async_rx(FuriHalSerialHandle* handle) {
    furi_check(handle);
    return marauder_ring_get(&handle->rx);
}

void furi_hal_serial_enable_direction(
    FuriHalSerialHandle* handle,
    FuriHalSerialDirection direction) {
    UNUSED(handle);
    UNUSED(direction);
}

void furi_hal_serial_disable_direction(
    FuriHalSerialHandle* handle,
    FuriHalSerialDirection direction) {
    UNUSED(handle);
    UNUSED(direction);
}

const GpioPin*
    furi_hal_serial_get_gpio_pin(FuriHalSerialHandle* handle, FuriHalSerialDirection direction) {
    UNUSED(handle);
    UNUSED(direction);
    return NULL;
}

void furi_hal_serial_dma_rx_start(
    FuriHalSerialHandle* handle,
    FuriHalSerialDmaRxCallback callback,
    void* context,
    bool report_errors) {
    UNUSED(handle);
    UNUSED(callback);
    UNUSED(context);
    UNUSED(report_errors);
}

void furi_hal_serial_dma_rx_stop(FuriHalSerialHandle* handle) {
    UNUSED(handle);
}

size_t furi_hal_serial_dma_rx(FuriHalSerialHandle* handle, uint8_t* data, size_t len) {
    UNUSED(handle);
    UNUSED(data);
    UNUSED(len);
    return 0;
}
