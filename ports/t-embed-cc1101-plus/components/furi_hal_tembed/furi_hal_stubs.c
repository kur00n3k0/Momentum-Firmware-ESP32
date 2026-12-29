/**
 * @file furi_hal_stubs.c
 * Hardware the board does not have, or that later phases will add
 *
 * Only what the applications built into the firmware refer to. Everything fails in the way
 * callers have to handle anyway.
 */
#include <furi_hal.h>
#include <furi_hal_memory.h>
#include <ble_glue.h>

/* There is no vibration motor */

void furi_hal_vibro_init(void) {
}

void furi_hal_vibro_on(bool value) {
    UNUSED(value);
}

/* Debugging over the USB port does not need anything from the firmware */

void furi_hal_debug_enable(void) {
}

void furi_hal_debug_disable(void) {
}

bool furi_hal_debug_is_gdb_session_active(void) {
    return false;
}

/* No second RAM bank, the pool is the internal RAM. See memmgr_esp.c. */

void furi_hal_memory_init(void) {
}

void* furi_hal_memory_alloc(size_t size) {
    UNUSED(size);
    return NULL;
}

size_t furi_hal_memory_get_free(void) {
    return 0;
}

size_t furi_hal_memory_max_pool_block(void) {
    return 0;
}

/* The external serial port shares its pins with the nRF24 */

void furi_hal_serial_control_init(void) {
}

void furi_hal_serial_control_set_logging_config(FuriHalSerialId serial_id, uint32_t baud_rate) {
    UNUSED(serial_id);
    UNUSED(baud_rate);
}

/* Bluetooth: not ported yet */

void furi_hal_bt_start_advertising(void) {
}

void furi_hal_bt_stop_advertising(void) {
}

bool furi_hal_bt_is_alive(void) {
    return false;
}

bool furi_hal_bt_is_active(void) {
    return false;
}

const BleGlueC2Info* ble_glue_get_c2_info(void) {
    return NULL;
}

/* There is no key store. An enclave without keys is a valid one, the desktop shows an
 * error otherwise. */

bool furi_hal_crypto_enclave_verify(uint8_t* keys_nb, uint8_t* valid_keys_nb) {
    *keys_nb = 0;
    *valid_keys_nb = 0;
    return true;
}

bool furi_hal_crypto_enclave_load_key(uint8_t slot, const uint8_t* iv) {
    UNUSED(slot);
    UNUSED(iv);
    return false;
}

bool furi_hal_crypto_enclave_unload_key(uint8_t slot) {
    UNUSED(slot);
    return false;
}

bool furi_hal_crypto_encrypt(const uint8_t* input, uint8_t* output, size_t size) {
    UNUSED(input);
    UNUSED(output);
    UNUSED(size);
    return false;
}

bool furi_hal_crypto_decrypt(const uint8_t* input, uint8_t* output, size_t size) {
    UNUSED(input);
    UNUSED(output);
    UNUSED(size);
    return false;
}
