/**
 * @file furi_hal_usb.c
 * Serial port over the USB Serial/JTAG controller
 *
 * This controller has a fixed function: one serial port, no control over the descriptors,
 * no line state. That is enough for the CLI. HID, U2F and CCID need the USB OTG controller,
 * which shares the connector and would replace the port used for flashing.
 */
#include <furi_hal_usb.h>
#include <furi_hal_usb_cdc.h>
#include <furi_esp.h>
#include <furi.h>

#include <driver/usb_serial_jtag.h>
#include <driver/usb_serial_jtag_vfs.h>
#include <hal/usb_serial_jtag_ll.h>

#define TAG "FuriHalUsb"

#define USB_POLL_MS       (100)
#define USB_TX_TIMEOUT_MS (100)

FuriHalUsbInterface usb_cdc_single = {};
FuriHalUsbInterface usb_cdc_dual = {};
FuriHalUsbInterface usb_hid = {};
FuriHalUsbInterface usb_hid_u2f = {};
FuriHalUsbInterface usb_ccid = {};

typedef struct {
    FuriHalUsbInterface* interface;
    bool locked;

    FuriMutex* callbacks_mutex;
    CdcCallbacks* callbacks;
    void* callbacks_context;

    volatile bool connected; /**< reported to the callbacks */
    struct usb_cdc_line_coding line_coding;

    uint8_t rx_data[CDC_DATA_SZ];
    volatile size_t rx_size;
    FuriSemaphore* rx_consumed;

    uint8_t tx_data[CDC_DATA_SZ];
    size_t tx_size;
    FuriSemaphore* tx_request;
} FuriHalUsb;

static FuriHalUsb furi_hal_usb = {
    .line_coding = {.dwDTERate = 230400, .bDataBits = 8},
};

typedef enum {
    CdcEventLine,
    CdcEventRx,
    CdcEventTx,
} CdcEvent;

static bool furi_hal_cdc_event(CdcEvent event) {
    furi_check(furi_mutex_acquire(furi_hal_usb.callbacks_mutex, FuriWaitForever) == FuriStatusOk);
    CdcCallbacks* callbacks = furi_hal_usb.callbacks;
    void* context = furi_hal_usb.callbacks_context;
    if(callbacks) {
        if(event == CdcEventLine && callbacks->ctrl_line_callback) {
            callbacks->ctrl_line_callback(
                context, furi_hal_usb.connected ? CdcCtrlLineDTR | CdcCtrlLineRTS : 0);
        } else if(event == CdcEventRx && callbacks->rx_ep_callback) {
            callbacks->rx_ep_callback(context);
        } else if(event == CdcEventTx && callbacks->tx_ep_callback) {
            callbacks->tx_ep_callback(context);
        }
    }
    furi_mutex_release(furi_hal_usb.callbacks_mutex);
    return callbacks != NULL;
}

static void furi_hal_cdc_set_connected(bool connected) {
    furi_hal_usb.connected = connected;
    /* Log lines in between would make the CLI unusable, it has the "log" command for that */
    furi_port_log_set_console(!connected);
    furi_hal_cdc_event(CdcEventLine);
}

/* The interrupt of the driver drops what does not fit into its buffer. While it is off, data
 * stays in the controller and the host has to wait. */
static void furi_hal_cdc_rx_enable(bool enable) {
    FURI_CRITICAL_ENTER();
    if(enable) {
        usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
    } else {
        usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
    }
    FURI_CRITICAL_EXIT();
}

static int32_t furi_hal_cdc_rx_thread(void* context) {
    UNUSED(context);

    while(true) {
        /* Only the host going away can be seen, not a program opening the port. The first
         * byte received takes its place. */
        if(furi_hal_usb.connected && !usb_serial_jtag_is_connected()) {
            furi_hal_cdc_set_connected(false);
        }

        int size =
            usb_serial_jtag_read_bytes(furi_hal_usb.rx_data, sizeof(furi_hal_usb.rx_data), 0);
        if(size <= 0) {
            /* Everything has been delivered. The driver changes the same register without a
             * lock when it sends, the next round repairs it if this gets lost. */
            furi_hal_cdc_rx_enable(true);
            size = usb_serial_jtag_read_bytes(
                furi_hal_usb.rx_data, sizeof(furi_hal_usb.rx_data), furi_ms_to_ticks(USB_POLL_MS));
            if(size <= 0) continue;
            furi_hal_cdc_rx_enable(false);
        }

        if(!furi_hal_usb.connected) furi_hal_cdc_set_connected(true);

        furi_hal_usb.rx_size = size;
        if(furi_hal_cdc_event(CdcEventRx)) {
            /* The receiver may take its time, but not forever if it has stopped */
            while(furi_hal_usb.rx_size && furi_hal_usb.callbacks &&
                  usb_serial_jtag_is_connected()) {
                furi_semaphore_acquire(furi_hal_usb.rx_consumed, furi_ms_to_ticks(USB_POLL_MS));
            }
        }
        furi_hal_usb.rx_size = 0;
    }

    return 0;
}

static int32_t furi_hal_cdc_tx_thread(void* context) {
    UNUSED(context);

    while(true) {
        furi_semaphore_acquire(furi_hal_usb.tx_request, FuriWaitForever);
        /* Nobody may be reading on the other side, then the data is lost */
        if(furi_hal_usb.tx_size) {
            usb_serial_jtag_write_bytes(
                furi_hal_usb.tx_data, furi_hal_usb.tx_size, furi_ms_to_ticks(USB_TX_TIMEOUT_MS));
        }
        furi_hal_cdc_event(CdcEventTx);
    }

    return 0;
}

void furi_hal_usb_init(void) {
    furi_hal_usb.callbacks_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    furi_hal_usb.rx_consumed = furi_semaphore_alloc(1, 0);
    furi_hal_usb.tx_request = furi_semaphore_alloc(1, 0);

    usb_serial_jtag_driver_config_t config = {.tx_buffer_size = 4096, .rx_buffer_size = 4096};
    furi_check(usb_serial_jtag_driver_install(&config) == ESP_OK);
#ifdef CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    /* stdout shares the port, both have to go through the driver */
    usb_serial_jtag_vfs_use_driver();
#endif

    furi_thread_start(furi_thread_alloc_service("UsbRx", 1024, furi_hal_cdc_rx_thread, NULL));
    furi_thread_start(furi_thread_alloc_service("UsbTx", 1024, furi_hal_cdc_tx_thread, NULL));

    FURI_LOG_I(TAG, "Init OK");
}

bool furi_hal_usb_set_config(FuriHalUsbInterface* new_if, void* ctx) {
    UNUSED(ctx);
    if(furi_hal_usb.locked) return false;
    if(new_if && new_if != &usb_cdc_single) {
        FURI_LOG_E(TAG, "Only the serial port is supported");
        return false;
    }
    furi_hal_usb.interface = new_if;
    return true;
}

FuriHalUsbInterface* furi_hal_usb_get_config(void) {
    return furi_hal_usb.interface;
}

void furi_hal_usb_lock(void) {
    furi_hal_usb.locked = true;
}

void furi_hal_usb_unlock(void) {
    furi_hal_usb.locked = false;
}

bool furi_hal_usb_is_locked(void) {
    return furi_hal_usb.locked;
}

void furi_hal_usb_disable(void) {
}

void furi_hal_usb_enable(void) {
}

void furi_hal_usb_reinit(void) {
}

void furi_hal_usb_set_state_callback(FuriHalUsbStateCallback cb, void* ctx) {
    UNUSED(cb);
    UNUSED(ctx);
}

void furi_hal_cdc_set_callbacks(uint8_t if_num, CdcCallbacks* cb, void* context) {
    furi_check(if_num == 0);
    furi_check(furi_mutex_acquire(furi_hal_usb.callbacks_mutex, FuriWaitForever) == FuriStatusOk);
    furi_hal_usb.callbacks = cb;
    furi_hal_usb.callbacks_context = context;
    furi_mutex_release(furi_hal_usb.callbacks_mutex);

    if(cb && furi_hal_usb.connected) furi_hal_cdc_event(CdcEventLine);
}

struct usb_cdc_line_coding* furi_hal_cdc_get_port_settings(uint8_t if_num) {
    furi_check(if_num == 0);
    return &furi_hal_usb.line_coding;
}

uint8_t furi_hal_cdc_get_ctrl_line_state(uint8_t if_num) {
    furi_check(if_num == 0);
    return furi_hal_usb.connected ? CdcCtrlLineDTR | CdcCtrlLineRTS : 0;
}

void furi_hal_cdc_send(uint8_t if_num, uint8_t* buf, uint16_t len) {
    furi_check(if_num == 0);
    furi_check(len <= CDC_DATA_SZ);
    /* The caller waits for tx_ep_callback before the next call */
    memcpy(furi_hal_usb.tx_data, buf, len);
    furi_hal_usb.tx_size = len;
    furi_semaphore_release(furi_hal_usb.tx_request);
}

int32_t furi_hal_cdc_receive(uint8_t if_num, uint8_t* buf, uint16_t max_len) {
    furi_check(if_num == 0);
    const size_t size = furi_hal_usb.rx_size;
    if(size == 0) return 0;
    furi_check(size <= max_len);
    memcpy(buf, furi_hal_usb.rx_data, size);
    furi_hal_usb.rx_size = 0;
    furi_semaphore_release(furi_hal_usb.rx_consumed);
    return size;
}
