/**
 * @file firmware_api_stub.c
 * Replaces loader/firmware_api/firmware_api.cpp
 *
 * FAPs are ARM code for the Flipper. The loader stays complete, so that it can reject them
 * with a proper message, but there is nothing to link them against.
 */
#include <loader/firmware_api/firmware_api.h>
#include <core/common_defines.h>

static bool firmware_api_resolve(
    const struct ElfApiInterface* interface,
    uint32_t hash,
    Elf32_Addr* address) {
    UNUSED(interface);
    UNUSED(hash);
    UNUSED(address);
    return false;
}

static const ElfApiInterface firmware_api_empty = {
    .api_version_major = 0,
    .api_version_minor = 0,
    .resolver_callback = firmware_api_resolve,
};

const ElfApiInterface* const firmware_api_interface = &firmware_api_empty;

/* Replaces applications/debug/unit_tests/unit_test_api_table.cpp, only used in builds with the
 * unit tests */
extern const ElfApiInterface* const unit_tests_api_interface;
const ElfApiInterface* const unit_tests_api_interface = &firmware_api_empty;
