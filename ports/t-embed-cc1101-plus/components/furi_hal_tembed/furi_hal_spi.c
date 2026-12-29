#include <furi_hal_spi.h>
#include <furi_hal_resources.h>
#include <board_pins.h>
#include <furi.h>

#include <driver/spi_master.h>

#include "furi_hal_spi_i.h"

#define TAG "FuriHalSpi"

/* Largest transfer: one band of the display, see furi_hal_display.c */
#define SPI_MAX_TRANSFER (16 * 1024)

struct FuriHalSpiDevice {
    spi_device_handle_t spi;
    FuriMutex* mutex;
};

static FuriHalSpiDevice furi_hal_spi_device_subghz = {};
static FuriHalSpiDevice furi_hal_spi_device_nrf24 = {};

/* 6.5 MHz is the limit of the CC1101 for burst access */
const FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz = {
    .device = &furi_hal_spi_device_subghz,
    .miso = &gpio_spi_miso,
    .mosi = &gpio_spi_mosi,
    .sck = &gpio_spi_sck,
    .cs = &gpio_subghz_cs,
    .clock_hz = 5 * 1000 * 1000,
};

/* The chip select names are not connected: the nRF24 drivers of the external applications
 * toggle them around each transfer, but on this board everything shares one bus. The
 * peripheral selects the pin itself, see furi_hal_spi_bus_handle_init. */
const FuriHalSpiBusHandle furi_hal_spi_bus_handle_external = {
    .device = &furi_hal_spi_device_nrf24,
    .miso = &gpio_spi_miso,
    .mosi = &gpio_spi_mosi,
    .sck = &gpio_spi_sck,
    .cs = &gpio_ext_pc3,
    .clock_hz = 4 * 1000 * 1000,
};

const FuriHalSpiBusHandle furi_hal_spi_bus_handle_external_extra = {
    .device = &furi_hal_spi_device_nrf24,
    .miso = &gpio_spi_miso,
    .mosi = &gpio_spi_mosi,
    .sck = &gpio_spi_sck,
    .cs = &gpio_ext_pa4,
    .clock_hz = 4 * 1000 * 1000,
};

/* The nRF24 drivers keep their handle acquired from init to deinit. On the Flipper the
 * display has a bus of its own, here everything shares one, so for this handle the bus is
 * taken per transfer and the peripheral selects the nRF24 for just that transfer. */
static bool furi_hal_spi_is_external(const FuriHalSpiBusHandle* handle) {
    return handle == &furi_hal_spi_bus_handle_external ||
           handle == &furi_hal_spi_bus_handle_external_extra;
}

void furi_hal_spi_config_init_early(void) {
    const spi_bus_config_t bus = {
        .sclk_io_num = BOARD_PIN_SPI_SCK,
        .mosi_io_num = BOARD_PIN_SPI_MOSI,
        .miso_io_num = BOARD_PIN_SPI_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SPI_MAX_TRANSFER,
    };
    furi_check(spi_bus_initialize(FURI_HAL_SPI_HOST, &bus, SPI_DMA_CH_AUTO) == ESP_OK);
}

void furi_hal_spi_config_deinit_early(void) {
}

void furi_hal_spi_config_init(void) {
    furi_hal_spi_bus_handle_init(&furi_hal_spi_bus_handle_subghz);
    furi_hal_spi_bus_handle_init(&furi_hal_spi_bus_handle_external);
    FURI_LOG_I(TAG, "Init OK");
}

void furi_hal_spi_dma_init(void) {
}

void furi_hal_spi_bus_handle_init(const FuriHalSpiBusHandle* handle) {
    furi_check(handle);
    FuriHalSpiDevice* device = handle->device;
    if(device->spi) return;

    device->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    /* Drivers keep CS low over several transfers, so it is not left to the peripheral.
     * The nRF24 driver does the opposite, one command per transfer, and the pin needs the
     * same lead time as on the Flipper (the diagnostic reads it with 8 clock cycles). */
    const bool external = furi_hal_spi_is_external(handle);
    const spi_device_interface_config_t config = {
        .clock_speed_hz = handle->clock_hz,
        .mode = 0,
        .spics_io_num = external ? BOARD_PIN_NRF24_CS : -1,
        .cs_ena_pretrans = external ? 8 : 0,
        .queue_size = 1,
    };
    furi_check(spi_bus_add_device(FURI_HAL_SPI_HOST, &config, &device->spi) == ESP_OK);
}

void furi_hal_spi_bus_handle_deinit(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
}

void furi_hal_spi_acquire(const FuriHalSpiBusHandle* handle) {
    furi_check(handle);
    furi_check(furi_mutex_acquire(handle->device->mutex, FuriWaitForever) == FuriStatusOk);
    if(furi_hal_spi_is_external(handle)) {
        /* Only one nRF24 session at a time. The peripheral selects the chip for each
         * transfer and the bus itself is taken for each of them, see furi_hal_spi_bus_trx.
         * The first transfers of a session sometimes find the radio not listening, so clock
         * it with NOP commands until it returns a status. NOP changes nothing. */
        uint8_t tx = 0xFF;
        uint8_t rx = 0;
        for(uint8_t attempt = 0; attempt < 4 && rx == 0; attempt++) {
            furi_hal_spi_bus_trx(handle, &tx, &rx, 1, 100);
        }
        return;
    }
    /* Waits for display and card transfers that are under way, and holds back new ones */
    furi_check(spi_device_acquire_bus(handle->device->spi, portMAX_DELAY) == ESP_OK);
    furi_hal_gpio_write(handle->cs, false);
}

void furi_hal_spi_release(const FuriHalSpiBusHandle* handle) {
    furi_check(handle);
    if(!furi_hal_spi_is_external(handle)) {
        furi_hal_gpio_write(handle->cs, true);
        spi_device_release_bus(handle->device->spi);
    }
    furi_check(furi_mutex_release(handle->device->mutex) == FuriStatusOk);
}

bool furi_hal_spi_bus_trx(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* tx_buffer,
    uint8_t* rx_buffer,
    size_t size,
    uint32_t timeout) {
    furi_check(handle);
    furi_check(size);
    /* The transfer cannot hang, its clock comes from here */
    UNUSED(timeout);

    /* The nRF24 holds its handle for the whole session, the bus only for a transfer. The
     * peripheral selects the chip for this transfer alone, so its clocks can not count for
     * the display or the card. */
    const bool external = furi_hal_spi_is_external(handle);
    if(external) {
        furi_check(spi_device_acquire_bus(handle->device->spi, portMAX_DELAY) == ESP_OK);
    }

    bool result = false;
    spi_transaction_t transaction = {.length = size * 8};
    if(size > sizeof(transaction.tx_data)) {
        transaction.tx_buffer = tx_buffer;
        transaction.rx_buffer = rx_buffer;
        result = spi_device_polling_transmit(handle->device->spi, &transaction) == ESP_OK;
    } else {
        /* Access to a register. Small buffers on the stack are not aligned for DMA, the driver
         * would allocate a copy each time. */
        transaction.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA;
        if(tx_buffer) memcpy(transaction.tx_data, tx_buffer, size);
        result = spi_device_polling_transmit(handle->device->spi, &transaction) == ESP_OK;
        if(result && rx_buffer) memcpy(rx_buffer, transaction.rx_data, size);
    }

    if(external) {
        spi_device_release_bus(handle->device->spi);
    }
    return result;
}

bool furi_hal_spi_bus_rx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* buffer,
    size_t size,
    uint32_t timeout) {
    return furi_hal_spi_bus_trx(handle, NULL, buffer, size, timeout);
}

bool furi_hal_spi_bus_tx(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* buffer,
    size_t size,
    uint32_t timeout) {
    return furi_hal_spi_bus_trx(handle, buffer, NULL, size, timeout);
}

bool furi_hal_spi_bus_trx_dma(
    const FuriHalSpiBusHandle* handle,
    uint8_t* tx_buffer,
    uint8_t* rx_buffer,
    size_t size,
    uint32_t timeout_ms) {
    return furi_hal_spi_bus_trx(handle, tx_buffer, rx_buffer, size, timeout_ms);
}
