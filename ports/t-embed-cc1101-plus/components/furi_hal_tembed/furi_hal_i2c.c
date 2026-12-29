#include <furi_hal_i2c.h>
#include <board_pins.h>
#include <furi.h>

#include <driver/i2c_master.h>

#define TAG "FuriHalI2c"

/* The gauge and unknown modules on the Qwiic port get the slow clock. Every NFC frame takes
 * several transfers, so that is as fast as the PN532 can. */
#define I2C_CLOCK_HZ       (100 * 1000)
#define I2C_CLOCK_PN532_HZ (400 * 1000)

/* The PN532 stretches the clock while it is busy with a card, in microseconds */
#define I2C_CLOCK_STRETCH_MAX (10000)

/* PN532, gauge, charger and a few modules on the Qwiic port */
#define I2C_MAX_DEVICES (8)

struct FuriHalI2cBus {
    i2c_master_bus_handle_t bus;
    FuriMutex* mutex;
    struct {
        uint16_t address;
        i2c_master_dev_handle_t device;
    } devices[I2C_MAX_DEVICES];
    size_t next; /**< slot to reuse when all are taken */
};

static FuriHalI2cBus furi_hal_i2c_bus = {};

const FuriHalI2cBusHandle furi_hal_i2c_handle_power = {.bus = &furi_hal_i2c_bus};
const FuriHalI2cBusHandle furi_hal_i2c_handle_external = {.bus = &furi_hal_i2c_bus};

void furi_hal_i2c_init_early(void) {
    furi_hal_i2c_bus.mutex = furi_mutex_alloc(FuriMutexTypeNormal);

    const i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_PIN_I2C_SDA,
        .scl_io_num = BOARD_PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    furi_check(i2c_new_master_bus(&config, &furi_hal_i2c_bus.bus) == ESP_OK);
}

void furi_hal_i2c_deinit_early(void) {
}

void furi_hal_i2c_init(void) {
    FURI_LOG_I(TAG, "Init OK");
}

void furi_hal_i2c_acquire(const FuriHalI2cBusHandle* handle) {
    furi_check(handle);
    furi_check(furi_mutex_acquire(handle->bus->mutex, FuriWaitForever) == FuriStatusOk);
}

void furi_hal_i2c_release(const FuriHalI2cBusHandle* handle) {
    furi_check(handle);
    furi_check(furi_mutex_release(handle->bus->mutex) == FuriStatusOk);
}

/* ESP-IDF wants a device object for every address. Addresses are 8-bit, as on STM32. */
static i2c_master_dev_handle_t furi_hal_i2c_device(FuriHalI2cBus* bus, uint8_t address) {
    /* Catches transfers without furi_hal_i2c_acquire() */
    furi_check(furi_mutex_get_owner(bus->mutex) == furi_thread_get_current_id());

    for(size_t i = 0; i < I2C_MAX_DEVICES; i++) {
        if(bus->devices[i].device && bus->devices[i].address == address) {
            return bus->devices[i].device;
        }
    }

    const size_t slot = bus->next;
    bus->next = (bus->next + 1) % I2C_MAX_DEVICES;
    if(bus->devices[slot].device) {
        i2c_master_bus_rm_device(bus->devices[slot].device);
        bus->devices[slot].device = NULL;
    }

    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address >> 1,
        .scl_speed_hz = (address >> 1) == BOARD_I2C_ADDR_PN532 ? I2C_CLOCK_PN532_HZ :
                                                                I2C_CLOCK_HZ,
        .scl_wait_us = I2C_CLOCK_STRETCH_MAX,
    };
    if(i2c_master_bus_add_device(bus->bus, &config, &bus->devices[slot].device) != ESP_OK) {
        bus->devices[slot].device = NULL;
        return NULL;
    }
    bus->devices[slot].address = address;
    return bus->devices[slot].device;
}

bool furi_hal_i2c_tx(
    const FuriHalI2cBusHandle* handle,
    uint8_t address,
    const uint8_t* data,
    size_t size,
    uint32_t timeout) {
    furi_check(handle);
    furi_check(timeout > 0);

    i2c_master_dev_handle_t device = furi_hal_i2c_device(handle->bus, address);
    return device && i2c_master_transmit(device, data, size, timeout) == ESP_OK;
}

bool furi_hal_i2c_rx(
    const FuriHalI2cBusHandle* handle,
    uint8_t address,
    uint8_t* data,
    size_t size,
    uint32_t timeout) {
    furi_check(handle);
    furi_check(timeout > 0);

    i2c_master_dev_handle_t device = furi_hal_i2c_device(handle->bus, address);
    return device && i2c_master_receive(device, data, size, timeout) == ESP_OK;
}

bool furi_hal_i2c_trx(
    const FuriHalI2cBusHandle* handle,
    uint8_t address,
    const uint8_t* tx_data,
    size_t tx_size,
    uint8_t* rx_data,
    size_t rx_size,
    uint32_t timeout) {
    furi_check(handle);
    furi_check(timeout > 0);

    i2c_master_dev_handle_t device = furi_hal_i2c_device(handle->bus, address);
    return device &&
           i2c_master_transmit_receive(device, tx_data, tx_size, rx_data, rx_size, timeout) ==
               ESP_OK;
}

bool furi_hal_i2c_is_device_ready(
    const FuriHalI2cBusHandle* handle,
    uint8_t i2c_addr,
    uint32_t timeout) {
    furi_check(handle);
    furi_check(timeout > 0);

    return i2c_master_probe(handle->bus->bus, i2c_addr >> 1, timeout) == ESP_OK;
}

bool furi_hal_i2c_read_mem(
    const FuriHalI2cBusHandle* handle,
    uint8_t i2c_addr,
    uint8_t mem_addr,
    uint8_t* data,
    size_t len,
    uint32_t timeout) {
    return furi_hal_i2c_trx(handle, i2c_addr, &mem_addr, 1, data, len, timeout);
}

bool furi_hal_i2c_read_reg_8(
    const FuriHalI2cBusHandle* handle,
    uint8_t i2c_addr,
    uint8_t reg_addr,
    uint8_t* data,
    uint32_t timeout) {
    return furi_hal_i2c_trx(handle, i2c_addr, &reg_addr, 1, data, 1, timeout);
}

bool furi_hal_i2c_read_reg_16(
    const FuriHalI2cBusHandle* handle,
    uint8_t i2c_addr,
    uint8_t reg_addr,
    uint16_t* data,
    uint32_t timeout) {
    uint8_t buffer[2];
    const bool ret = furi_hal_i2c_trx(handle, i2c_addr, &reg_addr, 1, buffer, 2, timeout);
    *data = (buffer[0] << 8) | buffer[1];
    return ret;
}

bool furi_hal_i2c_write_mem(
    const FuriHalI2cBusHandle* handle,
    uint8_t i2c_addr,
    uint8_t mem_addr,
    const uint8_t* data,
    size_t len,
    uint32_t timeout) {
    furi_check(handle);
    furi_check(timeout > 0);

    i2c_master_transmit_multi_buffer_info_t parts[] = {
        {.write_buffer = &mem_addr, .buffer_size = 1},
        {.write_buffer = (uint8_t*)data, .buffer_size = len},
    };
    i2c_master_dev_handle_t device = furi_hal_i2c_device(handle->bus, i2c_addr);
    return device &&
           i2c_master_multi_buffer_transmit(device, parts, COUNT_OF(parts), timeout) == ESP_OK;
}

bool furi_hal_i2c_write_reg_8(
    const FuriHalI2cBusHandle* handle,
    uint8_t i2c_addr,
    uint8_t reg_addr,
    uint8_t data,
    uint32_t timeout) {
    return furi_hal_i2c_write_mem(handle, i2c_addr, reg_addr, &data, 1, timeout);
}

bool furi_hal_i2c_write_reg_16(
    const FuriHalI2cBusHandle* handle,
    uint8_t i2c_addr,
    uint8_t reg_addr,
    uint16_t data,
    uint32_t timeout) {
    const uint8_t buffer[] = {data >> 8, data & 0xFF};
    return furi_hal_i2c_write_mem(handle, i2c_addr, reg_addr, buffer, 2, timeout);
}
