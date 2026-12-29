/**
 * Placeholder for the expansion module service: the board has no such connector
 */
#include <expansion/expansion.h>
#include <furi.h>

void expansion_stub_on_system_start(void);
void expansion_stub_on_system_start(void) {
    static uint8_t expansion;
    furi_record_create(RECORD_EXPANSION, &expansion);
}

void expansion_enable(Expansion* instance) {
    UNUSED(instance);
}

void expansion_disable(Expansion* instance) {
    UNUSED(instance);
}

bool expansion_is_connected(Expansion* instance) {
    UNUSED(instance);
    return false;
}

void expansion_set_listen_serial(Expansion* instance, FuriHalSerialId serial_id) {
    UNUSED(instance);
    UNUSED(serial_id);
}
