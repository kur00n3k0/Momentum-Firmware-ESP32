/**
 * @file ble_aci.c
 * The functions of the STM32WB coprocessor that gap.c, gatt.c, extra_beacon.c and the services
 * call, on top of ble_nimble.c. Its events are made up here as well. With this the Bluetooth
 * code of the Flipper is compiled as it is.
 */
#include "ble_nimble.h"

#include <app_common.h>
#include <ble/ble.h>
#include <furi_ble/event_dispatcher.h>

#include <furi.h>

#define TAG "BleAci"

/* Steps of aci_hal_set_tx_power_level() in dBm, see GapAdvPowerLevelInd */
static const int8_t tx_power_levels[] = {
    -40, -21, -20, -19, -18, -17, -15, -14, -13, -12, -11, -10, -9, -8, -7, -6,
    -5,  -4,  -3,  -2,  -2,  -1,  -1,  -1,  0,   0,   1,   2,   3,  4,  5,  6,
};

static uint8_t tx_power_level = CFG_TX_POWER;

static int8_t tx_power(uint8_t level) {
    return tx_power_levels[MIN(level, COUNT_OF(tx_power_levels) - 1)];
}

static tBleStatus status_of(bool success) {
    return success ? BLE_STATUS_SUCCESS : BLE_STATUS_FAILED;
}

/* Settings */

tBleStatus aci_hal_write_config_data(uint8_t offset, uint8_t length, const uint8_t* value) {
    BleNimbleConfig* config = ble_nimble_get_config();
    /* The others are the random address, not used, and the key for the ones that NimBLE takes
     * from the random number generator */
    if(offset == CONFIG_DATA_PUBADDR_OFFSET && length == sizeof(config->address)) {
        memcpy(config->address, value, length);
    } else if(offset == CONFIG_DATA_IR_OFFSET && length == sizeof(config->irk)) {
        memcpy(config->irk, value, length);
    }
    return BLE_STATUS_SUCCESS;
}

tBleStatus aci_hal_set_tx_power_level(uint8_t high_power, uint8_t level) {
    UNUSED(high_power);
    tx_power_level = level;
    return BLE_STATUS_SUCCESS;
}

/* The services with the name and the appearance belong to the stack. These handles are not in
 * use by others, see ble_nimble.h. */
enum {
    HandleGapService = 1,
    HandleGapName,
    HandleGapAppearance,
};

tBleStatus aci_gatt_init(void) {
    return BLE_STATUS_SUCCESS;
}

tBleStatus aci_gap_init(
    uint8_t role,
    uint8_t privacy_enabled,
    uint8_t name_length,
    uint16_t* service_handle,
    uint16_t* name_handle,
    uint16_t* appearance_handle) {
    UNUSED(role);
    UNUSED(privacy_enabled);
    UNUSED(name_length);
    *service_handle = HandleGapService;
    *name_handle = HandleGapName;
    *appearance_handle = HandleGapAppearance;
    return BLE_STATUS_SUCCESS;
}

static tBleStatus set_gap_value(uint16_t handle, const uint8_t* value, uint8_t length) {
    BleNimbleConfig* config = ble_nimble_get_config();
    if(handle == HandleGapName) {
        length = MIN(length, sizeof(config->name) - 1);
        memcpy(config->name, value, length);
        config->name[length] = '\0';
    } else {
        config->appearance = value[0] | (value[1] << 8);
    }
    return BLE_STATUS_SUCCESS;
}

tBleStatus aci_gap_set_io_capability(uint8_t io_capability) {
    ble_nimble_get_config()->io_capability = io_capability;
    return BLE_STATUS_SUCCESS;
}

tBleStatus aci_gap_set_authentication_requirement(
    uint8_t bonding_mode,
    uint8_t mitm_mode,
    uint8_t sc_support,
    uint8_t keypress_support,
    uint8_t min_key_size,
    uint8_t max_key_size,
    uint8_t use_fixed_pin,
    uint32_t fixed_pin,
    uint8_t address_type) {
    UNUSED(sc_support);
    UNUSED(keypress_support);
    UNUSED(min_key_size);
    UNUSED(max_key_size);
    UNUSED(use_fixed_pin);
    UNUSED(fixed_pin);
    UNUSED(address_type);
    BleNimbleConfig* config = ble_nimble_get_config();
    config->bonding = bonding_mode;
    config->mitm = mitm_mode == MITM_PROTECTION_REQUIRED;
    return BLE_STATUS_SUCCESS;
}

/* Bonded devices are not filtered on the Flipper either */
tBleStatus aci_gap_configure_filter_accept_list(void) {
    return BLE_STATUS_SUCCESS;
}

/* The stack asks for the fast ones by itself */
tBleStatus hci_le_set_default_phy(uint8_t all_phys, uint8_t tx_phys, uint8_t rx_phys) {
    UNUSED(all_phys);
    UNUSED(tx_phys);
    UNUSED(rx_phys);
    return BLE_STATUS_SUCCESS;
}

/* Advertising */

static uint8_t* put_adv_field(uint8_t* out, const uint8_t* field, uint8_t length) {
    *out++ = length;
    memcpy(out, field, length);
    return out + length;
}

tBleStatus aci_gap_set_discoverable(
    uint8_t type,
    uint16_t interval_min,
    uint16_t interval_max,
    uint8_t address_type,
    uint8_t filter_policy,
    uint8_t name_length,
    const uint8_t* name,
    uint8_t uuid_length,
    const uint8_t* uuids,
    uint16_t connection_interval_min,
    uint16_t connection_interval_max) {
    UNUSED(type);
    UNUSED(address_type);
    UNUSED(filter_policy);
    UNUSED(connection_interval_min);
    UNUSED(connection_interval_max);

    /* Name and UUIDs come with the type of the field in front, but without the length */
    static const uint8_t flags[] = {
        AD_TYPE_FLAGS, FLAG_BIT_LE_GENERAL_DISCOVERABLE_MODE | FLAG_BIT_BR_EDR_NOT_SUPPORTED};
    uint8_t data[BLE_NIMBLE_ADV_DATA_MAX];
    uint8_t* end = put_adv_field(data, flags, sizeof(flags));
    if(uuid_length > 1) end = put_adv_field(end, uuids, uuid_length);
    /* A long UUID may not leave enough space for the name */
    const size_t space = data + sizeof(data) - end;
    if(name_length > 1 && space > 2) {
        uint8_t field[BLE_NIMBLE_ADV_DATA_MAX];
        uint8_t length = MIN(name_length, space - 1);
        memcpy(field, name, length);
        if(length < name_length) field[0] = AD_TYPE_SHORTENED_LOCAL_NAME;
        end = put_adv_field(end, field, length);
    }

    const BleNimbleAdvParams params = {
        .interval_min = interval_min,
        .interval_max = interval_max,
        .channel_map = 0x07,
        .tx_power = tx_power(tx_power_level),
    };
    return status_of(
        ble_nimble_adv_set_data(BleNimbleAdvMain, data, end - data) &&
        ble_nimble_adv_start(BleNimbleAdvMain, &params));
}

tBleStatus aci_gap_set_non_discoverable(void) {
    return status_of(ble_nimble_adv_stop(BleNimbleAdvMain));
}

tBleStatus hci_le_set_scan_response_data(uint8_t length, const uint8_t* data) {
    return status_of(ble_nimble_adv_set_scan_response(data, length));
}

tBleStatus aci_gap_additional_beacon_set_data(uint8_t length, const uint8_t* data) {
    return status_of(ble_nimble_adv_set_data(BleNimbleAdvBeacon, data, length));
}

tBleStatus aci_gap_additional_beacon_start(
    uint16_t interval_min,
    uint16_t interval_max,
    uint8_t channel_map,
    uint8_t address_type,
    const uint8_t* address,
    uint8_t level) {
    /* The controller has a single public address. One bit in the packet says which kind it is,
     * and the two highest bits of a random one have a meaning. */
    if(address_type == GAP_PUBLIC_ADDR) FURI_LOG_D(TAG, "Beacon with a random address");
    BleNimbleAdvParams params = {
        .interval_min = interval_min,
        .interval_max = interval_max,
        .channel_map = channel_map,
        .tx_power = tx_power(level),
    };
    memcpy(params.address, address, sizeof(params.address));
    if((params.address[5] >> 6) == 0x02) params.address[5] |= 0xC0;
    return status_of(ble_nimble_adv_start(BleNimbleAdvBeacon, &params));
}

tBleStatus aci_gap_additional_beacon_stop(void) {
    return status_of(ble_nimble_adv_stop(BleNimbleAdvBeacon));
}

/* Connection */

tBleStatus aci_gap_terminate(uint16_t connection, uint8_t reason) {
    return status_of(ble_nimble_disconnect(connection, reason));
}

tBleStatus aci_l2cap_connection_parameter_update_req(
    uint16_t connection,
    uint16_t interval_min,
    uint16_t interval_max,
    uint16_t latency,
    uint16_t timeout) {
    return status_of(
        ble_nimble_update_connection(connection, interval_min, interval_max, latency, timeout));
}

tBleStatus hci_le_read_phy(uint16_t connection, uint8_t* tx, uint8_t* rx) {
    return status_of(ble_nimble_get_phy(connection, tx, rx));
}

tBleStatus aci_gap_peripheral_security_req(uint16_t connection) {
    return status_of(ble_nimble_request_security(connection));
}

tBleStatus aci_gap_pass_key_resp(uint16_t connection, uint32_t passkey) {
    return status_of(ble_nimble_reply_passkey(connection, passkey));
}

tBleStatus aci_gap_numeric_comparison_value_confirm_yesno(uint16_t connection, uint8_t confirm) {
    return status_of(ble_nimble_reply_comparison(connection, confirm));
}

/* Done before the event would be sent */
tBleStatus aci_gap_allow_rebond(uint16_t connection) {
    UNUSED(connection);
    return BLE_STATUS_SUCCESS;
}

/* Services */

static BleNimbleUuid convert_uuid(uint8_t type, const void* uuid) {
    BleNimbleUuid converted = {.size = type == UUID_TYPE_16 ? 2 : 16};
    memcpy(converted.data, uuid, converted.size);
    return converted;
}

static uint8_t convert_permissions(uint8_t permissions) {
    uint8_t converted = 0;
    if(permissions & ATTR_PERMISSION_ENCRY_READ) converted |= BleNimblePermissionReadEncrypted;
    if(permissions & ATTR_PERMISSION_AUTHEN_READ) {
        converted |= BleNimblePermissionReadAuthenticated;
    }
    if(permissions & ATTR_PERMISSION_ENCRY_WRITE) converted |= BleNimblePermissionWriteEncrypted;
    if(permissions & ATTR_PERMISSION_AUTHEN_WRITE) {
        converted |= BleNimblePermissionWriteAuthenticated;
    }
    return converted;
}

tBleStatus aci_gatt_add_service(
    uint8_t uuid_type,
    const Service_UUID_t* uuid,
    uint8_t service_type,
    uint8_t max_records,
    uint16_t* handle) {
    UNUSED(service_type);
    UNUSED(max_records);
    const BleNimbleUuid converted = convert_uuid(uuid_type, uuid);
    *handle = ble_nimble_service_add(&converted);
    return *handle ? BLE_STATUS_SUCCESS : BLE_STATUS_OUT_OF_HANDLE;
}

tBleStatus aci_gatt_del_service(uint16_t handle) {
    return status_of(ble_nimble_service_remove(handle));
}

tBleStatus aci_gatt_add_char(
    uint16_t service_handle,
    uint8_t uuid_type,
    const Char_UUID_t* uuid,
    uint16_t length,
    uint8_t properties,
    uint8_t permissions,
    uint8_t event_mask,
    uint8_t key_size,
    uint8_t is_variable,
    uint16_t* handle) {
    UNUSED(key_size);
    const BleNimbleCharacteristicParams params = {
        .uuid = convert_uuid(uuid_type, uuid),
        .properties = properties,
        .permissions = convert_permissions(permissions),
        .max_length = length,
        .variable_length = is_variable,
        .report_writes = event_mask & GATT_NOTIFY_ATTRIBUTE_WRITE,
    };
    *handle = ble_nimble_characteristic_add(service_handle, &params);
    return *handle ? BLE_STATUS_SUCCESS : BLE_STATUS_OUT_OF_HANDLE;
}

tBleStatus aci_gatt_del_char(uint16_t service_handle, uint16_t handle) {
    UNUSED(service_handle);
    return status_of(ble_nimble_characteristic_remove(handle));
}

tBleStatus aci_gatt_add_char_desc(
    uint16_t service_handle,
    uint16_t char_handle,
    uint8_t uuid_type,
    const Char_Desc_Uuid_t* uuid,
    uint8_t max_length,
    uint8_t length,
    const uint8_t* value,
    uint8_t permissions,
    uint8_t access,
    uint8_t event_mask,
    uint8_t key_size,
    uint8_t is_variable,
    uint16_t* handle) {
    UNUSED(service_handle);
    UNUSED(max_length);
    UNUSED(access);
    UNUSED(event_mask);
    UNUSED(key_size);
    UNUSED(is_variable);
    const BleNimbleUuid converted = convert_uuid(uuid_type, uuid);
    *handle = ble_nimble_descriptor_add(
        char_handle, &converted, convert_permissions(permissions), value, length);
    return *handle ? BLE_STATUS_SUCCESS : BLE_STATUS_OUT_OF_HANDLE;
}

static tBleStatus set_value(
    uint16_t handle,
    uint16_t length,
    uint16_t offset,
    const uint8_t* data,
    uint16_t size,
    bool send) {
    switch(ble_nimble_characteristic_set(handle, length, offset, data, size, send)) {
    case BleNimbleStatusOk:
        return BLE_STATUS_SUCCESS;
    case BleNimbleStatusNoMemory:
        return BLE_STATUS_INSUFFICIENT_RESOURCES;
    default:
        return BLE_STATUS_FAILED;
    }
}

tBleStatus aci_gatt_update_char_value(
    uint16_t service_handle,
    uint16_t handle,
    uint8_t offset,
    uint8_t length,
    const uint8_t* value) {
    if(service_handle == HandleGapService) return set_gap_value(handle, value, length);
    return set_value(handle, offset + length, offset, value, length, true);
}

tBleStatus aci_gatt_update_char_value_ext(
    uint16_t connection,
    uint16_t service_handle,
    uint16_t handle,
    uint8_t update_type,
    uint16_t length,
    uint16_t offset,
    uint8_t size,
    const uint8_t* value) {
    UNUSED(connection);
    UNUSED(service_handle);
    return set_value(handle, length, offset, value, size, update_type != 0);
}

/* Events, as packets like the ones of the coprocessor */

typedef PACKED_STRUCT {
    uint8_t type;
    uint8_t code;
    uint8_t length; /**< Too small for a long write, but nobody reads it */
    uint8_t data[];
}
Packet;

static_assert(
    offsetof(Packet, data) == offsetof(hci_uart_pckt, data) + offsetof(hci_event_pckt, data));

static void* packet_alloc(uint8_t code, size_t size) {
    Packet* packet = malloc(sizeof(Packet) + size);
    packet->type = TL_BLEEVT_PKT_TYPE;
    packet->code = code;
    packet->length = MIN(size, UINT8_MAX);
    return packet->data;
}

static void packet_send(void* data) {
    Packet* packet = (Packet*)((uint8_t*)data - offsetof(Packet, data));
    ble_event_dispatcher_process_event(packet);
    free(packet);
}

/* The two kinds with a second code. Both return the space for the parameters. */

static void* meta_alloc(evt_le_meta_event** event, uint8_t code, size_t size) {
    *event = packet_alloc(HCI_LE_META_EVT_CODE, offsetof(evt_le_meta_event, data) + size);
    (*event)->subevent = code;
    return (*event)->data;
}

static void* vendor_alloc(evt_blecore_aci** event, uint16_t code, size_t size) {
    *event =
        packet_alloc(HCI_VENDOR_SPECIFIC_DEBUG_EVT_CODE, offsetof(evt_blecore_aci, data) + size);
    (*event)->ecode = code;
    return (*event)->data;
}

static void on_connected(const BleNimbleEvent* event) {
    evt_le_meta_event* meta;
    hci_le_connection_complete_event_rp0* params =
        meta_alloc(&meta, HCI_LE_CONNECTION_COMPLETE_SUBEVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    params->Role = 1; /* Peripheral */
    params->Conn_Interval = event->params.interval;
    params->Conn_Latency = event->params.latency;
    params->Supervision_Timeout = event->params.timeout;
    packet_send(meta);
}

static void on_connection_updated(const BleNimbleEvent* event) {
    evt_le_meta_event* meta;
    hci_le_connection_update_complete_event_rp0* params =
        meta_alloc(&meta, HCI_LE_CONNECTION_UPDATE_COMPLETE_SUBEVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    params->Conn_Interval = event->params.interval;
    params->Conn_Latency = event->params.latency;
    params->Supervision_Timeout = event->params.timeout;
    packet_send(meta);
}

static void on_phy_updated(const BleNimbleEvent* event) {
    evt_le_meta_event* meta;
    hci_le_phy_update_complete_event_rp0* params =
        meta_alloc(&meta, HCI_LE_PHY_UPDATE_COMPLETE_SUBEVT_CODE, sizeof(*params));
    params->Status = event->phy.status;
    params->Connection_Handle = event->connection;
    params->TX_PHY = event->phy.tx;
    params->RX_PHY = event->phy.rx;
    packet_send(meta);
}

static void on_disconnected(const BleNimbleEvent* event) {
    hci_disconnection_complete_event_rp0* params =
        packet_alloc(HCI_DISCONNECTION_COMPLETE_EVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    params->Reason = event->reason;
    packet_send(params);
}

static void on_mtu(const BleNimbleEvent* event) {
    evt_blecore_aci* vendor;
    aci_att_exchange_mtu_resp_event_rp0* params =
        vendor_alloc(&vendor, ACI_ATT_EXCHANGE_MTU_RESP_VSEVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    params->Server_RX_MTU = event->mtu;
    packet_send(vendor);
}

static void on_passkey(const BleNimbleEvent* event) {
    evt_blecore_aci* vendor;
    aci_gap_pass_key_req_event_rp0* params =
        vendor_alloc(&vendor, ACI_GAP_PASS_KEY_REQ_VSEVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    packet_send(vendor);
}

static void on_comparison(const BleNimbleEvent* event) {
    evt_blecore_aci* vendor;
    aci_gap_numeric_comparison_value_event_rp0* params =
        vendor_alloc(&vendor, ACI_GAP_NUMERIC_COMPARISON_VALUE_VSEVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    params->Numeric_Value = event->number;
    packet_send(vendor);
}

static void on_pairing(const BleNimbleEvent* event) {
    evt_blecore_aci* vendor;
    aci_gap_pairing_complete_event_rp0* params =
        vendor_alloc(&vendor, ACI_GAP_PAIRING_COMPLETE_VSEVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    params->Status = event->type == BleNimbleEventTypePaired ? SMP_PAIRING_STATUS_SUCCESS :
                                                               SMP_PAIRING_STATUS_PAIRING_FAILED;
    packet_send(vendor);
}

static void on_written(const BleNimbleEvent* event) {
    evt_blecore_aci* vendor;
    const size_t header_size = offsetof(aci_gatt_attribute_modified_event_rp0, Attr_Data);
    aci_gatt_attribute_modified_event_rp0* params = vendor_alloc(
        &vendor, ACI_GATT_ATTRIBUTE_MODIFIED_VSEVT_CODE, header_size + event->written.size);
    params->Connection_Handle = event->connection;
    params->Attr_Handle = event->written.handle;
    params->Attr_Data_Length = event->written.size;
    memcpy((uint8_t*)params + header_size, event->written.data, event->written.size);
    packet_send(vendor);
}

static void on_confirmed(const BleNimbleEvent* event) {
    evt_blecore_aci* vendor;
    aci_gatt_server_confirmation_event_rp0* params =
        vendor_alloc(&vendor, ACI_GATT_SERVER_CONFIRMATION_VSEVT_CODE, sizeof(*params));
    params->Connection_Handle = event->connection;
    packet_send(vendor);
}

void ble_nimble_on_event(const BleNimbleEvent* event) {
    static void (*const handlers[])(const BleNimbleEvent*) = {
        [BleNimbleEventTypeConnected] = on_connected,
        [BleNimbleEventTypeDisconnected] = on_disconnected,
        [BleNimbleEventTypeConnectionUpdated] = on_connection_updated,
        [BleNimbleEventTypePhyUpdated] = on_phy_updated,
        [BleNimbleEventTypeMtu] = on_mtu,
        [BleNimbleEventTypePasskey] = on_passkey,
        [BleNimbleEventTypeComparison] = on_comparison,
        [BleNimbleEventTypePaired] = on_pairing,
        [BleNimbleEventTypePairingFailed] = on_pairing,
        [BleNimbleEventTypeWritten] = on_written,
        [BleNimbleEventTypeIndicationConfirmed] = on_confirmed,
    };
    handlers[event->type](event);
}
