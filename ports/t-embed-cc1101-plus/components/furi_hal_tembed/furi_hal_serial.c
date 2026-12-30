/**
 * @file furi_hal_serial.c
 * Virtual serial channels for the T-Embed
 *
 * The board has no free external UART: the default UART0 pins 43/44 are the nRF24 CE and CS
 * (docs/decisions.md 7). So a "serial channel" here is not a wire but a loopback to an
 * in-firmware backend. The only such backend today is the native Wi-Fi Marauder
 * (docs/decisions.md 28): acquiring a channel and starting its receive callback brings up
 * `esp_wifi`, the app's @ref furi_hal_serial_tx becomes a command, and the backend's answers
 * are handed to the receive callback one byte at a time, exactly as a real UART ISR would.
 *
 * The rest of the @ref furi_hal_serial API is implemented as harmless no-ops so that
 * applications that only touch framing, direction or DMA still link and run.
 */
#include <furi.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>

#include "wifi_marauder_native.h"

struct FuriHalSerialHandle {
    FuriHalSerialId id;
    bool acquired;
    bool rx_running;
    FuriHalSerialAsyncRxCallback rx_cb;
    void* rx_ctx;
    uint8_t rx_byte;
};

static FuriHalSerialHandle furi_hal_serial_handles[FuriHalSerialIdMax];
static FuriMutex* furi_hal_serial_mutex = NULL;
static FuriHalSerialHandle* furi_hal_serial_backend_owner = NULL;

/** Deliver backend output to the receiver, one byte per event like a UART receive ISR. */
static void furi_hal_serial_backend_output(const uint8_t* data, size_t len, void* context) {
    FuriHalSerialHandle* handle = context;
    for(size_t i = 0; i < len; i++) {
        FuriHalSerialAsyncRxCallback cb = handle->rx_cb;
        if(!cb) break; /* the receiver went away, drop the rest */
        handle->rx_byte = data[i];
        cb(handle, FuriHalSerialRxEventData, handle->rx_ctx);
    }
}

void furi_hal_serial_control_init(void) {
    if(!furi_hal_serial_mutex) {
        furi_hal_serial_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    }
    for(size_t i = 0; i < FuriHalSerialIdMax; i++) {
        furi_hal_serial_handles[i] = (FuriHalSerialHandle){.id = (FuriHalSerialId)i};
    }
    furi_hal_serial_backend_owner = NULL;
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
        handle->rx_cb = NULL;
        handle->rx_ctx = NULL;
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
    if(handle == furi_hal_serial_backend_owner && wifi_marauder_native_is_running()) {
        wifi_marauder_native_feed(buffer, buffer_size);
    }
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

    if(!handle->rx_running) {
        handle->rx_running = true;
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
}

void furi_hal_serial_async_rx_stop(FuriHalSerialHandle* handle) {
    furi_check(handle);
    if(handle == furi_hal_serial_backend_owner) {
        wifi_marauder_native_stop();
        furi_hal_serial_backend_owner = NULL;
    }
    handle->rx_running = false;
    handle->rx_cb = NULL;
    handle->rx_ctx = NULL;
}

bool furi_hal_serial_async_rx_available(FuriHalSerialHandle* handle) {
    UNUSED(handle);
    /* Bytes are delivered one per callback and read right away, nothing stays pending. */
    return false;
}

uint8_t furi_hal_serial_async_rx(FuriHalSerialHandle* handle) {
    furi_check(handle);
    return handle->rx_byte;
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
