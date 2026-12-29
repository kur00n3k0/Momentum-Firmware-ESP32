/**
 * @file ble_nimble.h
 * Bluetooth stack of ESP-IDF, for ble_aci.c
 *
 * Headers of NimBLE and headers of the STM32WB coprocessor cannot be included together, so
 * this interface uses neither. Numbers are the ones of the Bluetooth specification.
 *
 * Settings, services and characteristics are only collected until ble_nimble_start(), which
 * takes the radio and its memory. They stay after ble_nimble_stop().
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLE_NIMBLE_ADV_DATA_MAX (31)

/* Settings, in effect from the next start */

typedef struct {
    uint8_t address[6]; /**< Public address, lowest byte first */
    uint8_t irk[16];
    char name[32];
    uint16_t appearance;
    uint8_t io_capability;
    bool bonding;
    bool mitm; /**< Disconnect devices that cannot do an authenticated pairing */
} BleNimbleConfig;

BleNimbleConfig* ble_nimble_get_config(void);

bool ble_nimble_start(void);

void ble_nimble_stop(void);

bool ble_nimble_is_running(void);

/* Services
 *
 * Handles are not those on the air, because these are not known before the start. A
 * characteristic has the handles of the STM32WB: value +1, client configuration +2,
 * descriptor +3. */

typedef struct {
    uint8_t size; /**< 2 or 16 */
    uint8_t data[16]; /**< Lowest byte first */
} BleNimbleUuid;

typedef enum {
    BleNimblePermissionReadEncrypted = (1 << 0),
    BleNimblePermissionReadAuthenticated = (1 << 1),
    BleNimblePermissionWriteEncrypted = (1 << 2),
    BleNimblePermissionWriteAuthenticated = (1 << 3),
} BleNimblePermission;

typedef struct {
    BleNimbleUuid uuid;
    uint8_t properties; /**< The bits of the characteristic declaration */
    uint8_t permissions; /**< BleNimblePermission */
    uint16_t max_length;
    bool variable_length;
    bool report_writes; /**< Send BleNimbleEventTypeWritten */
} BleNimbleCharacteristicParams;

typedef enum {
    BleNimbleStatusOk,
    BleNimbleStatusNoMemory, /**< Too much in the queue, try again later */
    BleNimbleStatusError,
} BleNimbleStatus;

/** 0 on failure, like the functions below that return a handle */
uint16_t ble_nimble_service_add(const BleNimbleUuid* uuid);

bool ble_nimble_service_remove(uint16_t handle);

uint16_t ble_nimble_characteristic_add(
    uint16_t service_handle,
    const BleNimbleCharacteristicParams* params);

bool ble_nimble_characteristic_remove(uint16_t handle);

/** One per characteristic, read only */
uint16_t ble_nimble_descriptor_add(
    uint16_t characteristic_handle,
    const BleNimbleUuid* uuid,
    uint8_t permissions,
    const uint8_t* value,
    uint8_t length);

/** Change a part of the value
 *
 * @param      length  New length of the whole value
 * @param      send    Tell the client, if it has subscribed
 */
BleNimbleStatus ble_nimble_characteristic_set(
    uint16_t handle,
    uint16_t length,
    uint16_t offset,
    const uint8_t* data,
    uint16_t size,
    bool send);

/* Advertising. Starts the stack when necessary. */

typedef enum {
    BleNimbleAdvMain, /**< Connectable, from the public address */
    BleNimbleAdvBeacon, /**< Runs next to the other one and to a connection */
    BleNimbleAdvCount,
} BleNimbleAdv;

typedef struct {
    uint16_t interval_min; /**< In units of 0.625 ms */
    uint16_t interval_max;
    uint8_t channel_map;
    int8_t tx_power; /**< In dBm */
    uint8_t address[6]; /**< Random address of the beacon, lowest byte first */
} BleNimbleAdvParams;

/** Can be called at any time, also while advertising */
bool ble_nimble_adv_set_data(BleNimbleAdv adv, const uint8_t* data, uint8_t size);

bool ble_nimble_adv_set_scan_response(const uint8_t* data, uint8_t size);

bool ble_nimble_adv_start(BleNimbleAdv adv, const BleNimbleAdvParams* params);

bool ble_nimble_adv_stop(BleNimbleAdv adv);

/* Connection */

bool ble_nimble_disconnect(uint16_t connection, uint8_t reason);

bool ble_nimble_update_connection(
    uint16_t connection,
    uint16_t interval_min,
    uint16_t interval_max,
    uint16_t latency,
    uint16_t timeout);

bool ble_nimble_get_phy(uint16_t connection, uint8_t* tx, uint8_t* rx);

bool ble_nimble_request_security(uint16_t connection);

bool ble_nimble_reply_passkey(uint16_t connection, uint32_t passkey);

bool ble_nimble_reply_comparison(uint16_t connection, bool equal);

/* Events, in the thread of the stack */

typedef enum {
    BleNimbleEventTypeConnected,
    BleNimbleEventTypeDisconnected,
    BleNimbleEventTypeConnectionUpdated,
    BleNimbleEventTypePhyUpdated,
    BleNimbleEventTypeMtu,
    BleNimbleEventTypePasskey, /**< Answer with ble_nimble_reply_passkey */
    BleNimbleEventTypeComparison, /**< Answer with ble_nimble_reply_comparison */
    BleNimbleEventTypePaired, /**< Also after a bonded device has returned */
    BleNimbleEventTypePairingFailed,
    BleNimbleEventTypeWritten,
    BleNimbleEventTypeIndicationConfirmed,
} BleNimbleEventType;

typedef struct {
    BleNimbleEventType type;
    uint16_t connection;
    union {
        struct {
            uint16_t interval;
            uint16_t latency;
            uint16_t timeout;
        } params;
        struct {
            uint8_t status;
            uint8_t tx;
            uint8_t rx;
        } phy;
        struct {
            uint16_t handle;
            const uint8_t* data;
            uint16_t size;
        } written;
        uint8_t reason;
        uint16_t mtu;
        uint32_t number;
    };
} BleNimbleEvent;

/** Implemented by the user of the stack */
void ble_nimble_on_event(const BleNimbleEvent* event);

/* Keys of bonded devices. They are kept in a buffer that others save to a file and load from
 * it. The lock is for the content of the buffer. */

typedef void (*BleNimbleKeysCallback)(uint8_t* data, uint16_t size, void* context);

void ble_nimble_keys_get_buffer(uint8_t** data, uint16_t* size);

void ble_nimble_keys_lock(void);

void ble_nimble_keys_unlock(void);

void ble_nimble_keys_clear(void);

/** Called some time after a change, from the thread of the stack or of ble_nimble_stop() */
void ble_nimble_keys_set_callback(BleNimbleKeysCallback callback, void* context);
