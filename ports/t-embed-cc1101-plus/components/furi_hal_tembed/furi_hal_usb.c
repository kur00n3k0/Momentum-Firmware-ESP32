/**
 * @file furi_hal_usb.c
 * USB modes, and the serial port over the USB Serial/JTAG controller
 *
 * There are two controllers for one connector:
 *
 *  - USB Serial/JTAG has a fixed function: one serial port, no control over the descriptors,
 *    no line state. That is enough for the CLI, and it is also the port for flashing.
 *  - USB OTG can be anything. It runs the interfaces of the Flipper on top of libusb_stm32,
 *    see usbd_esp32s3_otgfs.c. While one of them is active there is no serial port.
 */
#include <furi_hal_usb.h>
#include <furi_hal_usb_cdc.h>
#include <furi_hal_usb_hid.h>
#include <furi_hal_usb_i.h>
#include <furi_esp.h>
#include <furi.h>

#include "usbd_esp32s3_otgfs.h"

#include <driver/usb_serial_jtag.h>
#include <driver/usb_serial_jtag_vfs.h>
#include <esp_intr_alloc.h>
#include <hal/usb_serial_jtag_ll.h>
#include <soc/interrupts.h>

#define TAG "FuriHalUsb"

#define USB_POLL_MS       (100)
#define USB_TX_TIMEOUT_MS (100)
#define USB_HOST_GONE_MS  (300)

/* For the host to see that the device was gone */
#define USB_RECONNECT_DELAY_MS (500)

FuriHalUsbInterface usb_cdc_single = {};
FuriHalUsbInterface usb_cdc_dual = {};
FuriHalUsbInterface usb_hid_u2f = {};
FuriHalUsbInterface usb_ccid = {};

typedef struct {
    FuriMutex* mutex;
    FuriHalUsbInterface* interface;
    void* interface_context;
    bool locked;
    FuriHalUsbStateCallback callback;
    void* callback_context;

    /* Only for the interfaces on the OTG controller */
    usbd_device device;
    uint32_t control_buffer[32];
    intr_handle_t interrupt;
    bool enabled;
    volatile bool connected;
} FuriHalUsbMode;

static FuriHalUsbMode furi_hal_usb_mode;

typedef struct {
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

/* The driver looks for the packets that the host sends every millisecond, and reports it gone
 * for a moment after a few late ticks. Only believe that when it stays gone. */
static bool furi_hal_cdc_host_present(void) {
    static bool missing = false;
    static uint32_t missing_since;

    if(usb_serial_jtag_is_connected()) {
        missing = false;
        return true;
    }
    if(!missing) {
        missing = true;
        missing_since = furi_get_tick();
    }
    return furi_get_tick() - missing_since < furi_ms_to_ticks(USB_HOST_GONE_MS);
}

static int32_t furi_hal_cdc_rx_thread(void* context) {
    UNUSED(context);

    while(true) {
        /* Only the host going away can be seen, not a program opening the port. The first
         * byte received takes its place. */
        if(furi_hal_usb.connected && !furi_hal_cdc_host_present()) {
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
            while(furi_hal_usb.rx_size && furi_hal_usb.callbacks && furi_hal_cdc_host_present()) {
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
    furi_hal_usb_mode.mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    /* A restart does not reset the switch between the controllers */
    usbd_esp32s3_otgfs_release_port();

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

/* Modes */

static bool furi_hal_usb_is_otg(const FuriHalUsbInterface* interface) {
    return interface && interface->init;
}

static usbd_respond
    furi_hal_usb_get_descriptor(usbd_ctlreq* request, void** address, uint16_t* length) {
    static const struct usb_string_descriptor languages = USB_ARRAY_DESC(USB_LANGID_ENG_US);
    const FuriHalUsbInterface* interface = furi_hal_usb_mode.interface;
    const uint8_t index = request->wValue & 0xFF;
    const void* descriptor = NULL;

    switch(request->wValue >> 8) {
    case USB_DTYPE_DEVICE:
        if(furi_hal_usb_mode.callback) {
            furi_hal_usb_mode.callback(
                FuriHalUsbStateEventDescriptorRequest, furi_hal_usb_mode.callback_context);
        }
        descriptor = interface->dev_descr;
        break;
    case USB_DTYPE_CONFIGURATION:
        *address = interface->cfg_descr;
        *length = ((struct usb_config_descriptor*)interface->cfg_descr)->wTotalLength;
        return usbd_ack;
    case USB_DTYPE_STRING:
        if(index == UsbDevLang) {
            descriptor = &languages;
        } else if(index == UsbDevManuf) {
            descriptor = interface->str_manuf_descr;
        } else if(index == UsbDevProduct) {
            descriptor = interface->str_prod_descr;
        } else if(index == UsbDevSerial) {
            descriptor = interface->str_serial_descr;
        }
        break;
    default:
        break;
    }

    if(!descriptor) return usbd_fail;
    *address = (void*)descriptor;
    *length = ((const struct usb_header_descriptor*)descriptor)->bLength;
    return usbd_ack;
}

static void furi_hal_usb_on_reset(usbd_device* device, uint8_t event, uint8_t ep) {
    UNUSED(device);
    UNUSED(event);
    UNUSED(ep);
    if(furi_hal_usb_mode.callback) {
        furi_hal_usb_mode.callback(FuriHalUsbStateEventReset, furi_hal_usb_mode.callback_context);
    }
}

static void furi_hal_usb_on_suspend(usbd_device* device, uint8_t event, uint8_t ep) {
    UNUSED(event);
    UNUSED(ep);
    if(furi_hal_usb_mode.connected) {
        furi_hal_usb_mode.connected = false;
        furi_hal_usb_mode.interface->suspend(device);
    }
    if(furi_hal_usb_mode.callback) {
        furi_hal_usb_mode.callback(
            FuriHalUsbStateEventSuspend, furi_hal_usb_mode.callback_context);
    }
}

static void furi_hal_usb_on_wakeup(usbd_device* device, uint8_t event, uint8_t ep) {
    UNUSED(event);
    UNUSED(ep);
    if(!furi_hal_usb_mode.connected) {
        furi_hal_usb_mode.connected = true;
        furi_hal_usb_mode.interface->wakeup(device);
    }
    if(furi_hal_usb_mode.callback) {
        furi_hal_usb_mode.callback(FuriHalUsbStateEventWakeup, furi_hal_usb_mode.callback_context);
    }
}

static void furi_hal_usb_isr(void* context) {
    UNUSED(context);
    usbd_poll(&furi_hal_usb_mode.device);
}

/** Leave the bus, and wait until the host has noticed */
static void furi_hal_usb_otg_disconnect(void) {
    if(!furi_hal_usb_mode.enabled) return;
    usbd_device* device = &furi_hal_usb_mode.device;
    furi_check(esp_intr_disable(furi_hal_usb_mode.interrupt) == ESP_OK);
    furi_hal_usb_on_suspend(device, usbd_evt_susp, 0);
    usbd_connect(device, false);
    furi_hal_usb_mode.enabled = false;
    furi_delay_ms(USB_RECONNECT_DELAY_MS);
}

static void furi_hal_usb_otg_start(FuriHalUsbInterface* interface, void* context) {
    usbd_device* device = &furi_hal_usb_mode.device;

    memset(device, 0, sizeof(usbd_device));
    usbd_init(
        device,
        &usbd_esp32s3_otgfs,
        USB_EP0_SIZE,
        furi_hal_usb_mode.control_buffer,
        sizeof(furi_hal_usb_mode.control_buffer));
    /* This also disconnects the serial port */
    usbd_enable(device, true);
    furi_delay_ms(USB_RECONNECT_DELAY_MS);

    usbd_reg_descr(device, furi_hal_usb_get_descriptor);
    usbd_reg_event(device, usbd_evt_reset, furi_hal_usb_on_reset);
    usbd_reg_event(device, usbd_evt_susp, furi_hal_usb_on_suspend);
    usbd_reg_event(device, usbd_evt_wkup, furi_hal_usb_on_wakeup);
    furi_check(
        esp_intr_alloc(
            ETS_USB_INTR_SOURCE,
            ESP_INTR_FLAG_LOWMED,
            furi_hal_usb_isr,
            NULL,
            &furi_hal_usb_mode.interrupt) == ESP_OK);

    /* The interface connects at the end of this */
    interface->init(device, interface, context);
    furi_hal_usb_mode.enabled = true;
}

static void furi_hal_usb_otg_stop(void) {
    usbd_device* device = &furi_hal_usb_mode.device;
    furi_hal_usb_otg_disconnect();
    furi_check(esp_intr_free(furi_hal_usb_mode.interrupt) == ESP_OK);
    furi_hal_usb_mode.interface->deinit(device);
    usbd_enable(device, false);
}

bool furi_hal_usb_set_config(FuriHalUsbInterface* new_if, void* ctx) {
    furi_check(furi_mutex_acquire(furi_hal_usb_mode.mutex, FuriWaitForever) == FuriStatusOk);
    bool success = false;
    if(furi_hal_usb_mode.locked) {
        /* somebody else needs the current mode */
    } else if(new_if && new_if != &usb_cdc_single && !furi_hal_usb_is_otg(new_if)) {
        FURI_LOG_E(TAG, "Interface is not supported");
    } else {
        success = true;
        if(new_if != furi_hal_usb_mode.interface || ctx != furi_hal_usb_mode.interface_context) {
            if(furi_hal_usb_is_otg(furi_hal_usb_mode.interface)) furi_hal_usb_otg_stop();
            furi_hal_usb_mode.interface = new_if;
            furi_hal_usb_mode.interface_context = ctx;
            if(furi_hal_usb_is_otg(new_if)) furi_hal_usb_otg_start(new_if, ctx);
        }
    }
    furi_mutex_release(furi_hal_usb_mode.mutex);
    return success;
}

FuriHalUsbInterface* furi_hal_usb_get_config(void) {
    return furi_hal_usb_mode.interface;
}

void furi_hal_usb_lock(void) {
    furi_hal_usb_mode.locked = true;
}

void furi_hal_usb_unlock(void) {
    furi_hal_usb_mode.locked = false;
}

bool furi_hal_usb_is_locked(void) {
    return furi_hal_usb_mode.locked;
}

/* The serial port always stays, it is the way to flash the board */

void furi_hal_usb_disable(void) {
    furi_check(furi_mutex_acquire(furi_hal_usb_mode.mutex, FuriWaitForever) == FuriStatusOk);
    if(furi_hal_usb_is_otg(furi_hal_usb_mode.interface)) furi_hal_usb_otg_disconnect();
    furi_mutex_release(furi_hal_usb_mode.mutex);
}

void furi_hal_usb_enable(void) {
    furi_check(furi_mutex_acquire(furi_hal_usb_mode.mutex, FuriWaitForever) == FuriStatusOk);
    if(furi_hal_usb_is_otg(furi_hal_usb_mode.interface) && !furi_hal_usb_mode.enabled) {
        usbd_connect(&furi_hal_usb_mode.device, true);
        furi_check(esp_intr_enable(furi_hal_usb_mode.interrupt) == ESP_OK);
        furi_hal_usb_mode.enabled = true;
    }
    furi_mutex_release(furi_hal_usb_mode.mutex);
}

void furi_hal_usb_reinit(void) {
    furi_check(furi_mutex_acquire(furi_hal_usb_mode.mutex, FuriWaitForever) == FuriStatusOk);
    if(furi_hal_usb_is_otg(furi_hal_usb_mode.interface)) {
        furi_hal_usb_otg_stop();
        furi_hal_usb_otg_start(furi_hal_usb_mode.interface, furi_hal_usb_mode.interface_context);
    }
    furi_mutex_release(furi_hal_usb_mode.mutex);
}

void furi_hal_usb_set_state_callback(FuriHalUsbStateCallback cb, void* ctx) {
    FURI_CRITICAL_ENTER();
    furi_hal_usb_mode.callback = cb;
    furi_hal_usb_mode.callback_context = ctx;
    FURI_CRITICAL_EXIT();
}

/* Serial port */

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
