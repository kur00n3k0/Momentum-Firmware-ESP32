/**
 * @file furi_hal_bt.c
 * Counterpart of targets/f7/furi_hal/furi_hal_bt.c and ble_glue.c
 *
 * The radio is only on while there is something to send: advertising, a connection or the
 * beacon. See ble_nimble.c.
 */
#include <furi_hal_bt.h>
#include <furi_hal_power.h>
#include <services/battery_service.h>

#include "ble_nimble.h"

#include <furi.h>

#define TAG "FuriHalBt"

static FuriMutex* core2_mutex = NULL;
static FuriHalBleProfileBase* current_profile = NULL;
static GapConfig current_config = {0};

void furi_hal_bt_init(void) {
    if(!core2_mutex) core2_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
}

void furi_hal_bt_lock_core2(void) {
    furi_check(core2_mutex);
    furi_check(furi_mutex_acquire(core2_mutex, FuriWaitForever) == FuriStatusOk);
}

void furi_hal_bt_unlock_core2(void) {
    furi_check(core2_mutex);
    furi_check(furi_mutex_release(core2_mutex) == FuriStatusOk);
}

bool furi_hal_bt_start_radio_stack(void) {
    furi_hal_bt_init();
    gap_extra_beacon_init();
    return true;
}

/* "Full" would mean that the test functions at the end of the file work */
FuriHalBtStack furi_hal_bt_get_radio_stack(void) {
    return FuriHalBtStackLight;
}

bool furi_hal_bt_is_gatt_gap_supported(void) {
    return true;
}

bool furi_hal_bt_is_testing_supported(void) {
    return false;
}

bool furi_hal_bt_check_profile_type(
    FuriHalBleProfileBase* profile,
    const FuriHalBleProfileTemplate* profile_template) {
    return profile && profile_template && profile->config == profile_template;
}

FuriHalBleProfileBase* furi_hal_bt_start_app(
    const FuriHalBleProfileTemplate* profile_template,
    FuriHalBleProfileParams params,
    const GapRootSecurityKeys* root_keys,
    GapEventCallback event_cb,
    void* context) {
    furi_check(event_cb);
    furi_check(profile_template);
    furi_check(root_keys);
    furi_check(current_profile == NULL);

    profile_template->get_gap_config(&current_config, params);
    if(gap_init(&current_config, root_keys, event_cb, context)) {
        current_profile = profile_template->start(params);
    } else {
        gap_thread_stop();
        FURI_LOG_E(TAG, "Failed to init GAP");
    }
    return current_profile;
}

/* Without the last user the radio and its memory are not needed */
static void furi_hal_bt_release_radio(void) {
    if(!furi_hal_bt_is_active() && !furi_hal_bt_extra_beacon_is_active()) ble_nimble_stop();
}

void furi_hal_bt_reinit(void) {
    furi_hal_bt_init();
    furi_hal_bt_lock_core2();
    furi_hal_power_insomnia_enter();

    /* The other way round than on the Flipper: the services can only change while the stack is
     * off, and its last events still need them */
    furi_hal_bt_stop_advertising();
    if(furi_hal_bt_extra_beacon_is_active()) furi_hal_bt_extra_beacon_stop();
    ble_nimble_stop();

    if(current_profile) {
        current_profile->config->stop(current_profile);
        current_profile = NULL;
    }
    gap_thread_stop();

    furi_hal_bt_unlock_core2();
    furi_hal_bt_start_radio_stack();
    furi_hal_power_insomnia_exit();
}

FuriHalBleProfileBase* furi_hal_bt_change_app(
    const FuriHalBleProfileTemplate* profile_template,
    FuriHalBleProfileParams profile_params,
    const GapRootSecurityKeys* root_keys,
    GapEventCallback event_cb,
    void* context) {
    furi_hal_bt_reinit();
    return furi_hal_bt_start_app(profile_template, profile_params, root_keys, event_cb, context);
}

bool furi_hal_bt_is_active(void) {
    return gap_get_state() > GapStateIdle;
}

void furi_hal_bt_start_advertising(void) {
    if(gap_get_state() == GapStateIdle) gap_start_advertising();
}

void furi_hal_bt_stop_advertising(void) {
    if(!furi_hal_bt_is_active()) return;
    gap_stop_advertising();
    while(furi_hal_bt_is_active())
        furi_delay_tick(1);
    furi_hal_bt_release_radio();
}

void furi_hal_bt_update_battery_level(uint8_t battery_level) {
    ble_svc_battery_state_update(&battery_level, NULL);
}

void furi_hal_bt_update_power_state(bool charging) {
    ble_svc_battery_state_update(NULL, &charging);
}

void furi_hal_bt_get_key_storage_buff(uint8_t** key_buff_addr, uint16_t* key_buff_size) {
    ble_nimble_keys_get_buffer(key_buff_addr, key_buff_size);
}

void furi_hal_bt_set_key_storage_change_callback(
    BleGlueKeyStorageChangedCallback callback,
    void* context) {
    furi_check(callback);
    ble_nimble_keys_set_callback(callback, context);
}

void furi_hal_bt_nvm_sram_sem_acquire(void) {
    ble_nimble_keys_lock();
}

void furi_hal_bt_nvm_sram_sem_release(void) {
    ble_nimble_keys_unlock();
}

bool furi_hal_bt_clear_white_list(void) {
    ble_nimble_keys_clear();
    return true;
}

void furi_hal_bt_dump_state(FuriString* buffer) {
    furi_check(buffer);
    static const char* const states[] = {
        [GapStateUninitialized] = "not initialized",
        [GapStateIdle] = "idle",
        [GapStateStartingAdv] = "starting",
        [GapStateAdvFast] = "advertising",
        [GapStateAdvLowPower] = "advertising slowly",
        [GapStateConnected] = "connected",
    };
    furi_string_cat_printf(
        buffer,
        "NimBLE, radio %s, %s, beacon %s",
        ble_nimble_is_running() ? "on" : "off",
        states[gap_get_state()],
        furi_hal_bt_extra_beacon_is_active() ? "on" : "off");
}

bool furi_hal_bt_is_alive(void) {
    return core2_mutex;
}

/* Beacon */

bool furi_hal_bt_extra_beacon_set_data(const uint8_t* data, uint8_t len) {
    return gap_extra_beacon_set_data(data, len);
}

uint8_t furi_hal_bt_extra_beacon_get_data(uint8_t* data) {
    return gap_extra_beacon_get_data(data);
}

bool furi_hal_bt_extra_beacon_set_config(const GapExtraBeaconConfig* config) {
    return gap_extra_beacon_set_config(config);
}

const GapExtraBeaconConfig* furi_hal_bt_extra_beacon_get_config(void) {
    return gap_extra_beacon_get_config();
}

bool furi_hal_bt_extra_beacon_start(void) {
    return gap_extra_beacon_start();
}

bool furi_hal_bt_extra_beacon_stop(void) {
    bool stopped = gap_extra_beacon_stop();
    if(stopped) furi_hal_bt_release_radio();
    return stopped;
}

bool furi_hal_bt_extra_beacon_is_active(void) {
    return gap_extra_beacon_get_state() == GapExtraBeaconStateStarted;
}

/* Test signals. Callers have to look at furi_hal_bt_is_testing_supported() first. */

void furi_hal_bt_start_tone_tx(uint8_t channel, uint8_t power) {
    UNUSED(channel);
    UNUSED(power);
}

void furi_hal_bt_stop_tone_tx(void) {
}

void furi_hal_bt_start_packet_tx(uint8_t channel, uint8_t pattern, uint8_t datarate) {
    UNUSED(channel);
    UNUSED(pattern);
    UNUSED(datarate);
}

void furi_hal_bt_start_packet_rx(uint8_t channel, uint8_t datarate) {
    UNUSED(channel);
    UNUSED(datarate);
}

uint16_t furi_hal_bt_stop_packet_test(void) {
    return 0;
}

void furi_hal_bt_start_rx(uint8_t channel) {
    UNUSED(channel);
}

void furi_hal_bt_stop_rx(void) {
}

float furi_hal_bt_get_rssi(void) {
    return 0.0f;
}

uint32_t furi_hal_bt_get_transmitted_packets(void) {
    return 0;
}

/* The second core of the STM32WB. There is no such thing, so it is always ready. */

bool furi_hal_bt_ensure_c2_mode(BleGlueC2Mode mode) {
    return mode == BleGlueC2ModeStack;
}

void ble_glue_init(void) {
}

bool ble_glue_is_alive(void) {
    return furi_hal_bt_is_alive();
}

bool ble_glue_wait_for_c2_start(int32_t timeout_ms) {
    UNUSED(timeout_ms);
    return true;
}

bool ble_glue_is_radio_stack_ready(void) {
    return furi_hal_bt_is_alive();
}

bool ble_glue_reinit_c2(void) {
    return true;
}

BleGlueCommandResult ble_glue_force_c2_mode(BleGlueC2Mode mode) {
    return mode == BleGlueC2ModeStack ? BleGlueCommandResultOK : BleGlueCommandResultError;
}

void ble_glue_set_key_storage_changed_callback(
    BleGlueKeyStorageChangedCallback callback,
    void* context) {
    ble_nimble_keys_set_callback(callback, context);
}

/* Users have to handle an unknown version, there is no number that would fit */
const BleGlueC2Info* ble_glue_get_c2_info(void) {
    return NULL;
}
