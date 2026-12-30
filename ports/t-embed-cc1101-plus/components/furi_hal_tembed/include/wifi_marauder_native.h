/**
 * @file wifi_marauder_native.h
 * Native Wi-Fi Marauder backend for the T-Embed's own ESP32-S3 radio
 *
 * On the Flipper the Wi-Fi Marauder app talks to an external ESP32 that runs the
 * esp32_marauder firmware over a UART. This board is an ESP32-S3 itself, so instead of a
 * second chip a backend here speaks the same text protocol on top of `esp_wifi`. The
 * virtual serial channel in `furi_hal_serial.c` wires the app to it: the app's transmit
 * becomes @ref wifi_marauder_native_feed, and the backend's replies come back through the
 * output callback as if they had arrived on the wire.
 *
 * Only one caller at a time (the serial channel). Wi-Fi and Bluetooth do not run together
 * on this port, see docs/decisions.md 28: the backend refuses to start while the BLE radio
 * is active.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Sink for bytes the backend sends back to the host (the app).
 *
 * May be called from the Wi-Fi task (packet capture) or the backend worker thread. Must be
 * quick and must not block for long.
 *
 * @param data    bytes to deliver
 * @param len     number of bytes
 * @param context context passed to @ref wifi_marauder_native_start
 */
typedef void (*WifiMarauderNativeOutput)(const uint8_t* data, size_t len, void* context);

/**
 * @brief Bring up `esp_wifi` and start the command worker.
 *
 * @param out_cb      output sink, required
 * @param out_context context for the sink
 * @return true if the backend started, false if it cannot run now (BLE radio active, or out
 *         of memory). On false nothing is left running.
 */
bool wifi_marauder_native_start(WifiMarauderNativeOutput out_cb, void* out_context);

/** Stop any attack or capture, tear down `esp_wifi` and the worker. Safe to call twice. */
void wifi_marauder_native_stop(void);

/**
 * @brief Feed command bytes received from the host.
 *
 * Bytes are buffered until a newline, then the line is queued for the worker. Safe to call
 * from any thread.
 */
void wifi_marauder_native_feed(const uint8_t* data, size_t len);

/** @return true while the backend is running. */
bool wifi_marauder_native_is_running(void);

/** @return true while the backend that owns the virtual serial channel is up. */
bool furi_hal_serial_backend_active(void);

#ifdef __cplusplus
}
#endif
