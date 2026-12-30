/**
 * @file ble_nimble.c
 * Bluetooth stack of ESP-IDF, for ble_aci.c
 *
 * The STM32WB runs its stack all the time in a second core. Here it takes internal RAM and
 * power, so it only exists while something is on the air. The table of services is the reason
 * for the copy in this file: NimBLE wants all of them before it starts, the profiles add them
 * one by one, change values at any time, and expect them to survive a restart.
 */
#include "ble_nimble.h"
#include "wifi_marauder_native.h"

#include <furi.h>

#include <esp_bt.h>
#include <esp_mac.h>
#include <host/ble_hs.h>
#include <host/ble_store.h>
#include <host/util/util.h>
#include <nimble/nimble_port.h>
#include <services/gap/ble_svc_gap.h>
#include <services/gatt/ble_svc_gatt.h>

#define TAG "BleNimble"

#define HOST_STACK_SIZE       (2560)
#define CONTROL_STACK_SIZE    (3072)
#define SYNC_TIMEOUT_MS       (3000)
#define LOCK_TIMEOUT_MS       (5000)
#define KEYS_CALLBACK_DELAY   (100)
#define MIN_KEY_SIZE          (10)
#define KEYS_MAGIC            (0x4B424E45UL) /* "ENBK" */
#define KEYS_MAX_CCCDS        (MYNEWT_VAL(BLE_STORE_MAX_CCCDS))
#define KEYS_MAX_BONDS        (MYNEWT_VAL(BLE_STORE_MAX_BONDS))
#define HANDLES_PER_ATTRIBUTE (4)

typedef struct Characteristic Characteristic;
typedef struct Service Service;

struct Characteristic {
    Characteristic* next;
    BleNimbleCharacteristicParams params;
    ble_uuid_any_t uuid;
    uint16_t handle;
    uint8_t* value;
    uint16_t length;

    bool has_descriptor;
    ble_uuid_any_t descriptor_uuid;
    uint8_t descriptor_permissions;
    uint8_t* descriptor_value;
    uint8_t descriptor_length;

    /* While the stack is running */
    struct ble_gatt_dsc_def descriptors[2];
    uint16_t air_handle;
    bool notify;
    bool indicate;
};

struct Service {
    Service* next;
    ble_uuid_any_t uuid;
    uint16_t handle;
    Characteristic* characteristics;
    struct ble_gatt_chr_def* definitions;
};

/* This is what ends up in the file, so a change needs another magic number */
typedef struct {
    uint32_t magic;
    uint16_t size;
    uint8_t our_count;
    uint8_t peer_count;
    uint8_t cccd_count;
    uint16_t bond_counter;
    struct ble_store_value_sec our[KEYS_MAX_BONDS];
    struct ble_store_value_sec peer[KEYS_MAX_BONDS];
    struct ble_store_value_cccd cccd[KEYS_MAX_CCCDS];
} Keys;

typedef struct {
    uint8_t data[BLE_NIMBLE_ADV_DATA_MAX];
    uint8_t size;
} AdvData;

static struct {
    FuriMutex* start_mutex; /**< Start and stop */
    FuriMutex* table_mutex; /**< Services, values and the connection */
    FuriMutex* keys_mutex;
    FuriThread* thread;
    FuriEventFlag* synced;
    volatile bool running;

    BleNimbleConfig config;
    Service* services;
    struct ble_gatt_svc_def* definitions;
    uint16_t next_handle;
    uint16_t connection;

    AdvData adv_data[BleNimbleAdvCount];
    AdvData scan_response;

    Keys keys;
    struct ble_npl_callout keys_callout;
    bool keys_changed;
    BleNimbleKeysCallback keys_callback;
    void* keys_context;
} ble;

/* The first call comes from the thread of the Bluetooth service, before there are others */
static void ble_nimble_init(void) {
    if(ble.start_mutex) return;
    ble.table_mutex = furi_mutex_alloc(FuriMutexTypeRecursive);
    ble.keys_mutex = furi_mutex_alloc(FuriMutexTypeRecursive);
    ble.synced = furi_event_flag_alloc();
    ble.connection = BLE_HS_CONN_HANDLE_NONE;
    ble.next_handle = HANDLES_PER_ATTRIBUTE;
    ble.start_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
}

static void table_lock(void) {
    ble_nimble_init();
    furi_check(furi_mutex_acquire(ble.table_mutex, FuriWaitForever) == FuriStatusOk);
}

static void table_unlock(void) {
    furi_check(furi_mutex_release(ble.table_mutex) == FuriStatusOk);
}

BleNimbleConfig* ble_nimble_get_config(void) {
    return &ble.config;
}

/* Keys */

void ble_nimble_keys_lock(void) {
    ble_nimble_init();
    furi_check(furi_mutex_acquire(ble.keys_mutex, FuriWaitForever) == FuriStatusOk);
}

void ble_nimble_keys_unlock(void) {
    furi_check(furi_mutex_release(ble.keys_mutex) == FuriStatusOk);
}

void ble_nimble_keys_get_buffer(uint8_t** data, uint16_t* size) {
    *data = (uint8_t*)&ble.keys;
    *size = sizeof(ble.keys);
}

void ble_nimble_keys_set_callback(BleNimbleKeysCallback callback, void* context) {
    ble_nimble_keys_lock();
    ble.keys_callback = callback;
    ble.keys_context = context;
    ble_nimble_keys_unlock();
}

void ble_nimble_keys_clear(void) {
    ble_nimble_keys_lock();
    memset(&ble.keys, 0, sizeof(ble.keys));
    ble.keys_changed = false;
    ble_nimble_keys_unlock();
}

/* Whatever was loaded from the file may be damaged, or written by another version */
static void keys_validate(void) {
    Keys* keys = &ble.keys;
    if(keys->magic != KEYS_MAGIC || keys->size != sizeof(Keys) ||
       keys->our_count > KEYS_MAX_BONDS || keys->peer_count > KEYS_MAX_BONDS ||
       keys->cccd_count > KEYS_MAX_CCCDS) {
        memset(keys, 0, sizeof(Keys));
        keys->magic = KEYS_MAGIC;
        keys->size = sizeof(Keys);
    }
}

static void keys_report(void) {
    ble_nimble_keys_lock();
    BleNimbleKeysCallback callback = ble.keys_changed ? ble.keys_callback : NULL;
    void* context = ble.keys_context;
    ble.keys_changed = false;
    ble_nimble_keys_unlock();
    if(callback) callback((uint8_t*)&ble.keys, sizeof(ble.keys), context);
}

static void keys_callout(struct ble_npl_event* event) {
    UNUSED(event);
    keys_report();
}

/* A pairing changes several of them, and each one would write the file */
static void keys_touch(void) {
    ble.keys_changed = true;
    ble_npl_callout_reset(&ble.keys_callout, ble_npl_time_ms_to_ticks32(KEYS_CALLBACK_DELAY));
}

static int keys_find_sec(
    const struct ble_store_value_sec* items,
    size_t count,
    const struct ble_store_key_sec* key) {
    const bool any = ble_addr_cmp(&key->peer_addr, BLE_ADDR_ANY) == 0;
    uint8_t skip = key->idx;
    for(size_t i = 0; i < count; i++) {
        if(!any && ble_addr_cmp(&items[i].peer_addr, &key->peer_addr) != 0) continue;
        if(skip-- == 0) return i;
    }
    return -1;
}

static int keys_find_cccd(const struct ble_store_key_cccd* key) {
    const bool any = ble_addr_cmp(&key->peer_addr, BLE_ADDR_ANY) == 0;
    uint8_t skip = key->idx;
    for(size_t i = 0; i < ble.keys.cccd_count; i++) {
        const struct ble_store_value_cccd* item = &ble.keys.cccd[i];
        if(!any && ble_addr_cmp(&item->peer_addr, &key->peer_addr) != 0) continue;
        if(key->chr_val_handle && item->chr_val_handle != key->chr_val_handle) continue;
        if(skip-- == 0) return i;
    }
    return -1;
}

static struct ble_store_value_sec* keys_sec_list(int type, uint8_t** count) {
    if(type == BLE_STORE_OBJ_TYPE_OUR_SEC) {
        *count = &ble.keys.our_count;
        return ble.keys.our;
    } else if(type == BLE_STORE_OBJ_TYPE_PEER_SEC) {
        *count = &ble.keys.peer_count;
        return ble.keys.peer;
    }
    return NULL;
}

static int keys_read(int type, const union ble_store_key* key, union ble_store_value* value) {
    int rc = BLE_HS_ENOENT;
    uint8_t* count;
    ble_nimble_keys_lock();
    struct ble_store_value_sec* list = keys_sec_list(type, &count);
    if(list) {
        int index = keys_find_sec(list, *count, &key->sec);
        if(index >= 0) {
            value->sec = list[index];
            rc = 0;
        }
    } else if(type == BLE_STORE_OBJ_TYPE_CCCD) {
        int index = keys_find_cccd(&key->cccd);
        if(index >= 0) {
            value->cccd = ble.keys.cccd[index];
            rc = 0;
        }
    }
    ble_nimble_keys_unlock();
    return rc;
}

static int keys_write(int type, const union ble_store_value* value) {
    int rc = 0;
    uint8_t* count;
    union ble_store_key key;
    ble_nimble_keys_lock();
    struct ble_store_value_sec* list = keys_sec_list(type, &count);
    if(list) {
        ble_store_key_from_value_sec(&key.sec, &value->sec);
        int index = keys_find_sec(list, *count, &key.sec);
        if(index < 0 && *count == KEYS_MAX_BONDS) {
            rc = BLE_HS_ESTORE_CAP;
        } else {
            /* Kept in the order of use, the stack drops the first one when there is no space */
            if(index >= 0) {
                memmove(&list[index], &list[index + 1], (*count - index - 1) * sizeof(*list));
                (*count)--;
            }
            list[*count] = value->sec;
            list[*count].bond_count = ++ble.keys.bond_counter;
            (*count)++;
        }
    } else if(type == BLE_STORE_OBJ_TYPE_CCCD) {
        ble_store_key_from_value_cccd(&key.cccd, &value->cccd);
        int index = keys_find_cccd(&key.cccd);
        if(index < 0 && ble.keys.cccd_count == KEYS_MAX_CCCDS) {
            rc = BLE_HS_ESTORE_CAP;
        } else {
            if(index < 0) index = ble.keys.cccd_count++;
            ble.keys.cccd[index] = value->cccd;
        }
    } else {
        rc = BLE_HS_ENOTSUP;
    }
    if(rc == 0) keys_touch();
    ble_nimble_keys_unlock();
    return rc;
}

static int keys_delete(int type, const union ble_store_key* key) {
    int rc = BLE_HS_ENOENT;
    uint8_t* count;
    ble_nimble_keys_lock();
    struct ble_store_value_sec* list = keys_sec_list(type, &count);
    if(list) {
        int index = keys_find_sec(list, *count, &key->sec);
        if(index >= 0) {
            (*count)--;
            memmove(&list[index], &list[index + 1], (*count - index) * sizeof(*list));
            rc = 0;
        }
    } else if(type == BLE_STORE_OBJ_TYPE_CCCD) {
        int index = keys_find_cccd(&key->cccd);
        if(index >= 0) {
            struct ble_store_value_cccd* cccd = ble.keys.cccd;
            ble.keys.cccd_count--;
            memmove(&cccd[index], &cccd[index + 1], (ble.keys.cccd_count - index) * sizeof(*cccd));
            rc = 0;
        }
    }
    if(rc == 0) keys_touch();
    ble_nimble_keys_unlock();
    return rc;
}

/* The identity comes from the file with the keys, the others are random */
static int keys_generate(uint8_t type, struct ble_store_gen_key* key, uint16_t connection) {
    UNUSED(connection);
    if(type != BLE_STORE_GEN_KEY_IRK) return BLE_HS_ENOTSUP;
    memcpy(key->irk, ble.config.irk, sizeof(key->irk));
    return 0;
}

/* Services */

static bool uuid_convert(ble_uuid_any_t* out, const BleNimbleUuid* uuid) {
    return ble_uuid_init_from_buf(out, uuid->data, uuid->size) == 0;
}

static uint16_t allocate_handle(void) {
    uint16_t handle = ble.next_handle;
    ble.next_handle += HANDLES_PER_ATTRIBUTE;
    return handle;
}

static Service* find_service(uint16_t handle) {
    Service* service = ble.services;
    while(service && service->handle != handle)
        service = service->next;
    return service;
}

/* The link that points to it, to be able to remove it */
static Characteristic** find_characteristic(uint16_t handle) {
    for(Service* service = ble.services; service; service = service->next) {
        for(Characteristic** link = &service->characteristics; *link; link = &(*link)->next) {
            if((*link)->handle == handle) return link;
        }
    }
    return NULL;
}

uint16_t ble_nimble_service_add(const BleNimbleUuid* uuid) {
    ble_uuid_any_t converted;
    if(ble.running || !uuid_convert(&converted, uuid)) return 0;

    Service* service = malloc(sizeof(Service));
    service->uuid = converted;
    table_lock();
    service->handle = allocate_handle();
    Service** link = &ble.services;
    while(*link)
        link = &(*link)->next;
    *link = service;
    table_unlock();
    return service->handle;
}

bool ble_nimble_service_remove(uint16_t handle) {
    if(ble.running) return false;
    bool found = false;
    table_lock();
    for(Service** link = &ble.services; *link; link = &(*link)->next) {
        Service* service = *link;
        if(service->handle != handle) continue;
        while(service->characteristics) {
            ble_nimble_characteristic_remove(service->characteristics->handle);
        }
        *link = service->next;
        free(service);
        found = true;
        break;
    }
    if(!ble.services) ble.next_handle = HANDLES_PER_ATTRIBUTE;
    table_unlock();
    return found;
}

uint16_t ble_nimble_characteristic_add(
    uint16_t service_handle,
    const BleNimbleCharacteristicParams* params) {
    ble_uuid_any_t uuid;
    if(ble.running || !params->max_length || !uuid_convert(&uuid, &params->uuid)) return 0;

    uint16_t handle = 0;
    table_lock();
    Service* service = find_service(service_handle);
    if(service) {
        Characteristic* characteristic = malloc(sizeof(Characteristic));
        characteristic->params = *params;
        characteristic->uuid = uuid;
        characteristic->value = malloc(params->max_length);
        characteristic->length = params->variable_length ? 0 : params->max_length;
        characteristic->handle = handle = allocate_handle();
        Characteristic** link = &service->characteristics;
        while(*link)
            link = &(*link)->next;
        *link = characteristic;
    }
    table_unlock();
    return handle;
}

bool ble_nimble_characteristic_remove(uint16_t handle) {
    if(ble.running) return false;
    table_lock();
    Characteristic** link = find_characteristic(handle);
    if(link) {
        Characteristic* characteristic = *link;
        *link = characteristic->next;
        if(characteristic->descriptor_value) free(characteristic->descriptor_value);
        free(characteristic->value);
        free(characteristic);
    }
    table_unlock();
    return link;
}

uint16_t ble_nimble_descriptor_add(
    uint16_t characteristic_handle,
    const BleNimbleUuid* uuid,
    uint8_t permissions,
    const uint8_t* value,
    uint8_t length) {
    ble_uuid_any_t converted;
    if(ble.running || !uuid_convert(&converted, uuid)) return 0;

    uint16_t handle = 0;
    table_lock();
    Characteristic** link = find_characteristic(characteristic_handle);
    if(link && !(*link)->has_descriptor) {
        Characteristic* characteristic = *link;
        characteristic->has_descriptor = true;
        characteristic->descriptor_uuid = converted;
        characteristic->descriptor_permissions = permissions;
        if(length) {
            characteristic->descriptor_value = malloc(length);
            memcpy(characteristic->descriptor_value, value, length);
        }
        characteristic->descriptor_length = length;
        handle = characteristic_handle + 3;
    }
    table_unlock();
    return handle;
}

BleNimbleStatus ble_nimble_characteristic_set(
    uint16_t handle,
    uint16_t length,
    uint16_t offset,
    const uint8_t* data,
    uint16_t size,
    bool send) {
    BleNimbleStatus status = BleNimbleStatusError;
    table_lock();
    Characteristic** link = find_characteristic(handle);
    if(link && length <= (*link)->params.max_length && offset + size <= length) {
        Characteristic* characteristic = *link;
        if(size) memcpy(characteristic->value + offset, data, size);
        characteristic->length = length;
        status = BleNimbleStatusOk;

        /* The connection is only valid while the stack is running */
        if(send && ble.connection != BLE_HS_CONN_HANDLE_NONE &&
           (characteristic->notify || characteristic->indicate)) {
            struct os_mbuf* buffer = ble_hs_mbuf_from_flat(characteristic->value, length);
            int rc = BLE_HS_ENOMEM;
            if(buffer) {
                rc = characteristic->indicate ?
                         ble_gatts_indicate_custom(
                             ble.connection, characteristic->air_handle, buffer) :
                         ble_gatts_notify_custom(
                             ble.connection, characteristic->air_handle, buffer);
            }
            if(rc == BLE_HS_ENOMEM) {
                status = BleNimbleStatusNoMemory;
            } else if(rc != 0 && rc != BLE_HS_ENOTCONN) {
                FURI_LOG_W(TAG, "Send failed: %d", rc);
                status = BleNimbleStatusError;
            }
        }
    }
    table_unlock();
    return status;
}

static int access_value(
    uint16_t connection,
    uint16_t air_handle,
    struct ble_gatt_access_ctxt* access,
    void* context) {
    UNUSED(air_handle);
    Characteristic* characteristic = context;

    if(access->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        table_lock();
        int rc = os_mbuf_append(access->om, characteristic->value, characteristic->length);
        table_unlock();
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;

    } else if(access->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        const uint16_t size = OS_MBUF_PKTLEN(access->om);
        if(size > characteristic->params.max_length) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        /* A copy, because the value can change while the receiver looks at it. One byte more
         * for an empty write. */
        uint8_t* data = malloc(size + 1);
        ble_hs_mbuf_to_flat(access->om, data, size, NULL);
        ble_nimble_characteristic_set(characteristic->handle, size, 0, data, size, false);
        if(characteristic->params.report_writes) {
            const BleNimbleEvent event = {
                .type = BleNimbleEventTypeWritten,
                .connection = connection,
                .written = {.handle = characteristic->handle + 1, .data = data, .size = size},
            };
            ble_nimble_on_event(&event);
        }
        free(data);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int access_descriptor(
    uint16_t connection,
    uint16_t air_handle,
    struct ble_gatt_access_ctxt* access,
    void* context) {
    UNUSED(connection);
    UNUSED(air_handle);
    const Characteristic* characteristic = context;
    if(access->op != BLE_GATT_ACCESS_OP_READ_DSC) return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    int rc = os_mbuf_append(
        access->om, characteristic->descriptor_value, characteristic->descriptor_length);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static ble_gatt_chr_flags characteristic_flags(const BleNimbleCharacteristicParams* params) {
    /* The first six bits are the ones on the air */
    ble_gatt_chr_flags flags = params->properties & 0x3F;
    if(params->permissions & BleNimblePermissionReadEncrypted) flags |= BLE_GATT_CHR_F_READ_ENC;
    if(params->permissions & BleNimblePermissionReadAuthenticated) {
        flags |= BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN;
    }
    if(params->permissions & BleNimblePermissionWriteEncrypted) {
        flags |= BLE_GATT_CHR_F_WRITE_ENC;
    }
    if(params->permissions & BleNimblePermissionWriteAuthenticated) {
        flags |= BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN;
    }
    return flags;
}

static void free_definitions(void) {
    for(Service* service = ble.services; service; service = service->next) {
        if(service->definitions) free(service->definitions);
        service->definitions = NULL;
    }
    if(ble.definitions) free(ble.definitions);
    ble.definitions = NULL;
}

static bool register_services(void) {
    size_t count = 0;
    for(Service* service = ble.services; service; service = service->next)
        count++;
    if(!count) return true;

    ble.definitions = malloc((count + 1) * sizeof(struct ble_gatt_svc_def));
    struct ble_gatt_svc_def* service_def = ble.definitions;
    for(Service* service = ble.services; service; service = service->next, service_def++) {
        count = 0;
        for(Characteristic* item = service->characteristics; item; item = item->next)
            count++;
        service->definitions = malloc((count + 1) * sizeof(struct ble_gatt_chr_def));
        service_def->type = BLE_GATT_SVC_TYPE_PRIMARY;
        service_def->uuid = &service->uuid.u;
        service_def->characteristics = service->definitions;

        struct ble_gatt_chr_def* def = service->definitions;
        for(Characteristic* item = service->characteristics; item; item = item->next, def++) {
            item->notify = item->indicate = false;
            def->uuid = &item->uuid.u;
            def->access_cb = access_value;
            def->arg = item;
            def->flags = characteristic_flags(&item->params);
            def->min_key_size = item->params.permissions ? MIN_KEY_SIZE : 0;
            def->val_handle = &item->air_handle;
            if(item->has_descriptor) {
                struct ble_gatt_dsc_def* descriptor = item->descriptors;
                memset(item->descriptors, 0, sizeof(item->descriptors));
                descriptor->uuid = &item->descriptor_uuid.u;
                descriptor->att_flags = BLE_ATT_F_READ;
                if(item->descriptor_permissions & BleNimblePermissionReadEncrypted) {
                    descriptor->att_flags |= BLE_ATT_F_READ_ENC;
                }
                if(item->descriptor_permissions & BleNimblePermissionReadAuthenticated) {
                    descriptor->att_flags |= BLE_ATT_F_READ_ENC | BLE_ATT_F_READ_AUTHEN;
                }
                descriptor->access_cb = access_descriptor;
                descriptor->arg = item;
                def->descriptors = descriptor;
            }
        }
    }

    int rc = ble_gatts_count_cfg(ble.definitions);
    if(rc == 0) rc = ble_gatts_add_svcs(ble.definitions);
    if(rc != 0) FURI_LOG_E(TAG, "Services rejected: %d", rc);
    return rc == 0;
}

/* Events */

static void set_connection(uint16_t connection) {
    table_lock();
    ble.connection = connection;
    for(Service* service = ble.services; service; service = service->next) {
        for(Characteristic* item = service->characteristics; item; item = item->next) {
            item->notify = item->indicate = false;
        }
    }
    table_unlock();
}

static void set_subscription(uint16_t air_handle, bool notify, bool indicate) {
    table_lock();
    for(Service* service = ble.services; service; service = service->next) {
        for(Characteristic* item = service->characteristics; item; item = item->next) {
            if(item->air_handle != air_handle) continue;
            item->notify = notify;
            item->indicate = indicate;
        }
    }
    table_unlock();
}

static void report_params(BleNimbleEventType type, uint16_t connection) {
    struct ble_gap_conn_desc description;
    if(ble_gap_conn_find(connection, &description) != 0) return;
    const BleNimbleEvent event = {
        .type = type,
        .connection = connection,
        .params =
            {
                .interval = description.conn_itvl,
                .latency = description.conn_latency,
                .timeout = description.supervision_timeout,
            },
    };
    ble_nimble_on_event(&event);
}

static void report_encryption(uint16_t connection, int status) {
    struct ble_gap_conn_desc description;
    if(ble_gap_conn_find(connection, &description) != 0) return;
    BleNimbleEvent event = {.type = BleNimbleEventTypePaired, .connection = connection};
    if(status != 0) {
        FURI_LOG_W(TAG, "Pairing failed: %d", status);
        event.type = BleNimbleEventTypePairingFailed;
    } else if(ble.config.mitm && !description.sec_state.authenticated) {
        /* NimBLE accepts a device without screen and keys, the STM32WB does not */
        FURI_LOG_W(TAG, "Pairing is not authenticated");
        ble_gap_unpair(&description.peer_id_addr);
        event.type = BleNimbleEventTypePairingFailed;
    }
    ble_nimble_on_event(&event);
}

static int on_gap_event(struct ble_gap_event* gap, void* context) {
    UNUSED(context);
    BleNimbleEvent event = {0};

    switch(gap->type) {
    case BLE_GAP_EVENT_CONNECT:
        if(gap->connect.status == 0) {
            set_connection(gap->connect.conn_handle);
            report_params(BleNimbleEventTypeConnected, gap->connect.conn_handle);
        } else {
            /* Advertising has stopped anyway */
            event.type = BleNimbleEventTypeDisconnected;
            event.connection = gap->connect.conn_handle;
            event.reason = gap->connect.status & 0xFF;
            ble_nimble_on_event(&event);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        set_connection(BLE_HS_CONN_HANDLE_NONE);
        event.type = BleNimbleEventTypeDisconnected;
        event.connection = gap->disconnect.conn.conn_handle;
        event.reason = gap->disconnect.reason & 0xFF;
        ble_nimble_on_event(&event);
        break;
    case BLE_GAP_EVENT_CONN_UPDATE:
        report_params(BleNimbleEventTypeConnectionUpdated, gap->conn_update.conn_handle);
        break;
    case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
        event.type = BleNimbleEventTypePhyUpdated;
        event.connection = gap->phy_updated.conn_handle;
        event.phy.status = gap->phy_updated.status & 0xFF;
        event.phy.tx = gap->phy_updated.tx_phy;
        event.phy.rx = gap->phy_updated.rx_phy;
        ble_nimble_on_event(&event);
        break;
    case BLE_GAP_EVENT_MTU:
        event.type = BleNimbleEventTypeMtu;
        event.connection = gap->mtu.conn_handle;
        event.mtu = gap->mtu.value;
        ble_nimble_on_event(&event);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        report_encryption(gap->enc_change.conn_handle, gap->enc_change.status);
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        event.connection = gap->passkey.conn_handle;
        if(gap->passkey.params.action == BLE_SM_IOACT_DISP) {
            event.type = BleNimbleEventTypePasskey;
            ble_nimble_on_event(&event);
        } else if(gap->passkey.params.action == BLE_SM_IOACT_NUMCMP) {
            event.type = BleNimbleEventTypeComparison;
            event.number = gap->passkey.params.numcmp;
            ble_nimble_on_event(&event);
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        /* The other device has forgotten this one */
        struct ble_gap_conn_desc description;
        if(ble_gap_conn_find(gap->repeat_pairing.conn_handle, &description) == 0) {
            ble_store_util_delete_peer(&description.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        set_subscription(
            gap->subscribe.attr_handle, gap->subscribe.cur_notify, gap->subscribe.cur_indicate);
        break;
    case BLE_GAP_EVENT_NOTIFY_TX:
        if(gap->notify_tx.indication && gap->notify_tx.status == BLE_HS_EDONE) {
            event.type = BleNimbleEventTypeIndicationConfirmed;
            event.connection = gap->notify_tx.conn_handle;
            ble_nimble_on_event(&event);
        }
        break;
    default:
        break;
    }
    return 0;
}

/* Start and stop */

static void on_sync(void) {
    furi_event_flag_set(ble.synced, 1);
}

static void on_reset(int reason) {
    FURI_LOG_E(TAG, "Controller reset: %d", reason);
}

static int32_t host_thread(void* context) {
    UNUSED(context);
    nimble_port_run();
    return 0;
}

static void set_address(void) {
    uint8_t address[6];
    for(size_t i = 0; i < sizeof(address); i++)
        address[i] = ble.config.address[5 - i];
    address[0] &= ~1; /* Would be a group address */
    if(esp_iface_mac_addr_set(address, ESP_MAC_BT) != ESP_OK) FURI_LOG_W(TAG, "Address rejected");
}

static void stop_host(void) {
    nimble_port_stop();
    furi_thread_join(ble.thread);
    furi_thread_free(ble.thread);
    ble.thread = NULL;
}

static int32_t start_thread(void* context) {
    UNUSED(context);
    set_address();
    esp_err_t err = nimble_port_init();
    if(err != ESP_OK) {
        FURI_LOG_E(TAG, "Start failed: %s", esp_err_to_name(err));
        return 1;
    }

    ble_nimble_keys_lock();
    keys_validate();
    ble_nimble_keys_unlock();
    ble_npl_callout_init(&ble.keys_callout, nimble_port_get_dflt_eventq(), keys_callout, NULL);

    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_read_cb = keys_read;
    ble_hs_cfg.store_write_cb = keys_write;
    ble_hs_cfg.store_delete_cb = keys_delete;
    ble_hs_cfg.store_gen_key_cb = keys_generate;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = ble.config.io_capability;
    ble_hs_cfg.sm_bonding = ble.config.bonding;
    ble_hs_cfg.sm_mitm = ble.config.mitm;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set(ble.config.name);
    ble_svc_gap_device_appearance_set(ble.config.appearance);

    furi_event_flag_clear(ble.synced, 1);
    bool ready = register_services();
    if(ready) {
        ble.thread = furi_thread_alloc_ex("BleHost", HOST_STACK_SIZE, host_thread, NULL);
        furi_thread_set_priority(ble.thread, FuriThreadPriorityHigh);
        furi_thread_start(ble.thread);
        ready = furi_event_flag_wait(ble.synced, 1, FuriFlagWaitAny, SYNC_TIMEOUT_MS) == 1;
        if(!ready) {
            FURI_LOG_E(TAG, "No answer from the controller");
            stop_host();
        }
    }
    if(!ready) {
        ble_npl_callout_deinit(&ble.keys_callout);
        nimble_port_deinit();
        free_definitions();
        return 1;
    }
    ble_gap_set_prefered_default_le_phy(BLE_GAP_LE_PHY_ANY_MASK, BLE_GAP_LE_PHY_ANY_MASK);
    return 0;
}

static int32_t stop_thread(void* context) {
    UNUSED(context);
    /* Also ends a connection, with the usual events */
    stop_host();
    set_connection(BLE_HS_CONN_HANDLE_NONE);
    ble_npl_callout_stop(&ble.keys_callout);
    ble_npl_callout_deinit(&ble.keys_callout);
    esp_err_t err = nimble_port_deinit();
    if(err != ESP_OK) FURI_LOG_E(TAG, "Stop failed: %s", esp_err_to_name(err));
    free_definitions();
    return 0;
}

/* Starting the radio takes about 5 KB of stack. The callers do not have that: any app can turn
 * on the beacon, and the thread of the GAP has 1 KB on the Flipper. */
static bool run_in_thread(FuriThreadCallback callback) {
    FuriThread* thread = furi_thread_alloc_ex("BleControl", CONTROL_STACK_SIZE, callback, NULL);
    furi_thread_start(thread);
    furi_thread_join(thread);
    const bool success = furi_thread_get_return_code(thread) == 0;
    furi_thread_free(thread);
    return success;
}

bool ble_nimble_start(void) {
    ble_nimble_init();
    /* The radio is shared: while the Wi-Fi Marauder backend runs, Bluetooth has to wait.
     * Coexistence is off (decision 3), so both at once is not an option. */
    if(furi_hal_serial_backend_active()) {
        FURI_LOG_W(TAG, "Wi-Fi backend is active, refusing to start BLE");
        return false;
    }
    /* Not forever: ble_nimble_stop() waits for the thread of the stack, which could be waiting
     * for the caller of this function */
    if(furi_mutex_acquire(ble.start_mutex, LOCK_TIMEOUT_MS) != FuriStatusOk) return false;
    if(!ble.running) {
        const size_t before = memmgr_pool_get_free();
        ble.running = run_in_thread(start_thread);
        FURI_LOG_I(
            TAG,
            "%s, internal RAM %zu -> %zu",
            ble.running ? "Started" : "Failed",
            before,
            memmgr_pool_get_free());
    }
    bool running = ble.running;
    furi_check(furi_mutex_release(ble.start_mutex) == FuriStatusOk);
    return running;
}

void ble_nimble_stop(void) {
    ble_nimble_init();
    furi_check(furi_mutex_acquire(ble.start_mutex, FuriWaitForever) == FuriStatusOk);
    if(ble.running) {
        run_in_thread(stop_thread);
        ble.running = false;
        FURI_LOG_I(TAG, "Stopped, internal RAM %zu", memmgr_pool_get_free());
        keys_report();
    }
    furi_check(furi_mutex_release(ble.start_mutex) == FuriStatusOk);
}

bool ble_nimble_is_running(void) {
    return ble.running;
}

/* Advertising */

static bool apply_adv_data(uint8_t instance, const AdvData* data, bool scan_response) {
    struct os_mbuf* buffer = os_msys_get_pkthdr(data->size, 0);
    if(!buffer) return false;
    int rc = os_mbuf_append(buffer, data->data, data->size);
    if(rc != 0) {
        os_mbuf_free_chain(buffer);
        return false;
    }
    rc = scan_response ? ble_gap_ext_adv_rsp_set_data(instance, buffer) :
                         ble_gap_ext_adv_set_data(instance, buffer);
    if(rc != 0) FURI_LOG_E(TAG, "Advertising data rejected: %d", rc);
    return rc == 0;
}

bool ble_nimble_adv_set_data(BleNimbleAdv adv, const uint8_t* data, uint8_t size) {
    furi_check(adv < BleNimbleAdvCount);
    if(size > BLE_NIMBLE_ADV_DATA_MAX) return false;
    if(size) memcpy(ble.adv_data[adv].data, data, size);
    ble.adv_data[adv].size = size;
    if(!ble.running || !ble_gap_ext_adv_active(adv)) return true;
    return apply_adv_data(adv, &ble.adv_data[adv], false);
}

bool ble_nimble_adv_set_scan_response(const uint8_t* data, uint8_t size) {
    if(size > BLE_NIMBLE_ADV_DATA_MAX) return false;
    if(size) memcpy(ble.scan_response.data, data, size);
    ble.scan_response.size = size;
    return true;
}

bool ble_nimble_adv_start(BleNimbleAdv adv, const BleNimbleAdvParams* params) {
    furi_check(adv < BleNimbleAdvCount);
    if(!ble_nimble_start()) return false;
    ble_nimble_adv_stop(adv);

    struct ble_gap_ext_adv_params config = {
        .legacy_pdu = 1,
        .itvl_min = params->interval_min,
        .itvl_max = params->interval_max,
        .channel_map = params->channel_map,
        .own_addr_type = BLE_OWN_ADDR_PUBLIC,
        .primary_phy = BLE_HCI_LE_PHY_1M,
        .secondary_phy = BLE_HCI_LE_PHY_1M,
        .tx_power = params->tx_power,
        .sid = adv,
    };
    if(adv == BleNimbleAdvMain) {
        config.connectable = 1;
        config.scannable = 1;
    } else {
        config.own_addr_type = BLE_OWN_ADDR_RANDOM;
    }

    int rc = ble_gap_ext_adv_configure(adv, &config, NULL, on_gap_event, NULL);
    if(rc == 0 && adv == BleNimbleAdvBeacon) {
        ble_addr_t address = {.type = BLE_ADDR_RANDOM};
        memcpy(address.val, params->address, sizeof(address.val));
        rc = ble_gap_ext_adv_set_addr(adv, &address);
    }
    if(rc == 0 && !apply_adv_data(adv, &ble.adv_data[adv], false)) rc = BLE_HS_ENOMEM;
    if(rc == 0 && adv == BleNimbleAdvMain && ble.scan_response.size) {
        if(!apply_adv_data(adv, &ble.scan_response, true)) rc = BLE_HS_ENOMEM;
    }
    if(rc == 0) rc = ble_gap_ext_adv_start(adv, 0, 0);
    if(rc != 0) FURI_LOG_E(TAG, "Advertising %d failed: %d", adv, rc);
    return rc == 0;
}

bool ble_nimble_adv_stop(BleNimbleAdv adv) {
    if(!ble.running || !ble_gap_ext_adv_active(adv)) return true;
    return ble_gap_ext_adv_stop(adv) == 0;
}

/* Connection */

bool ble_nimble_disconnect(uint16_t connection, uint8_t reason) {
    return ble.running && ble_gap_terminate(connection, reason) == 0;
}

bool ble_nimble_update_connection(
    uint16_t connection,
    uint16_t interval_min,
    uint16_t interval_max,
    uint16_t latency,
    uint16_t timeout) {
    const struct ble_gap_upd_params params = {
        .itvl_min = interval_min,
        .itvl_max = interval_max,
        .latency = latency,
        .supervision_timeout = timeout,
    };
    return ble.running && ble_gap_update_params(connection, &params) == 0;
}

bool ble_nimble_get_phy(uint16_t connection, uint8_t* tx, uint8_t* rx) {
    return ble.running && ble_gap_read_le_phy(connection, tx, rx) == 0;
}

bool ble_nimble_request_security(uint16_t connection) {
    return ble.running && ble_gap_security_initiate(connection) == 0;
}

bool ble_nimble_reply_passkey(uint16_t connection, uint32_t passkey) {
    struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = passkey};
    return ble.running && ble_sm_inject_io(connection, &io) == 0;
}

bool ble_nimble_reply_comparison(uint16_t connection, bool equal) {
    struct ble_sm_io io = {.action = BLE_SM_IOACT_NUMCMP, .numcmp_accept = equal};
    return ble.running && ble_sm_inject_io(connection, &io) == 0;
}
