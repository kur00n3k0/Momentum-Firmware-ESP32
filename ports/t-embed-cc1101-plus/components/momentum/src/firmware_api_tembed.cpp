/**
 * @file firmware_api_tembed.cpp
 * Replaces loader/firmware_api/firmware_api.cpp
 *
 * The table itself is made by gen_api.py from what is really there.
 */
#include <loader/firmware_api/firmware_api.h>
#include <flipper_application/api_hashtable/api_hashtable.h>
#include <furi_hal_info.h>

extern "C" {
extern const sym_entry firmware_api_table[];
extern const sym_entry firmware_api_table_end[];
}

static const HashtableApiInterface firmware_api{
    {
        .api_version_major = FIRMWARE_API_MAJOR,
        .api_version_minor = FIRMWARE_API_MINOR,
        .resolver_callback = &elf_resolve_from_hashtable,
    },
    firmware_api_table,
    firmware_api_table_end,
};
const ElfApiInterface* const firmware_api_interface = &firmware_api;

extern "C" void furi_hal_info_get_api_version(uint16_t* major, uint16_t* minor) {
    *major = FIRMWARE_API_MAJOR;
    *minor = FIRMWARE_API_MINOR;
}

/* Replaces applications/debug/unit_tests/unit_test_api_table.cpp, only used in builds with the
 * unit tests: their plugins are linked in */
extern "C" const ElfApiInterface* const unit_tests_api_interface;
const ElfApiInterface* const unit_tests_api_interface = &firmware_api;
