/**
 * Placeholder for the RPC service: no protobuf connection to a phone or qFlipper
 */
#include <rpc/rpc.h>

void rpc_stub_on_system_start(void);
void rpc_stub_on_system_start(void) {
    /* Not used for anything, but a record must not be empty */
    static uint8_t rpc;
    furi_record_create(RECORD_RPC, &rpc);
}

size_t rpc_get_sessions_count(Rpc* rpc) {
    UNUSED(rpc);
    return 0;
}
