/**
 * Placeholder for the Bluetooth service. The desktop reads its settings directly.
 */
#include <bt/bt_service/bt_i.h>

void bt_stub_on_system_start(void);
void bt_stub_on_system_start(void) {
    Bt* bt = malloc(sizeof(Bt));
    bt->status = BtStatusUnavailable;
    furi_record_create(RECORD_BT, bt);
}

void bt_settings_load(BtSettings* bt_settings) {
    bt_settings->enabled = false;
}

void bt_settings_save(const BtSettings* bt_settings) {
    UNUSED(bt_settings);
}

void bt_open_rpc_connection(Bt* bt) {
    UNUSED(bt);
}

void bt_close_rpc_connection(Bt* bt) {
    UNUSED(bt);
}

bool bt_profile_restore_default(Bt* bt) {
    UNUSED(bt);
    return false;
}
