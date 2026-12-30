cmake_minimum_required(VERSION 3.27)

get_filename_component(MOMENTUM_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# Compile settings for components built from Momentum sources. ESP-IDF components must
# not get them: furi_port_prefix.h changes what malloc() means.
function(momentum_component target)
    target_compile_options(${target} PRIVATE
        "SHELL:-include ${CMAKE_SOURCE_DIR}/components/furi/port/furi_port_prefix.h"
        $<$<COMPILE_LANGUAGE:C>:-std=gnu2x>
        $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes>
        $<$<COMPILE_LANGUAGE:CXX>:-std=c++20>
        -Wall
        -Wextra
        -Werror
        -Wdouble-promotion
        -Wno-address-of-packed-member
        -fsingle-precision-constant
        -fno-math-errno)
    target_compile_definitions(${target} PRIVATE
        _GNU_SOURCE
        $<IF:$<BOOL:${CONFIG_FURI_DEBUG}>,FURI_DEBUG,FURI_NDEBUG>)
endfunction()

# Only link what the firmware uses, the full ESP-IDF component list is slow to build
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(momentum_tembed)

# The functions for external applications. Only known once all libraries are built, so the table
# is a source of the executable.
if(CONFIG_TEMBED_APP_FIRMWARE)
    idf_build_get_property(python PYTHON)
    set(API_DIR "${CMAKE_CURRENT_LIST_DIR}/components/momentum")
    foreach(library c m gcc stdc++)
        execute_process(
            COMMAND ${CMAKE_C_COMPILER} -print-file-name=lib${library}.a
            OUTPUT_VARIABLE path OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        list(APPEND API_TOOLCHAIN_LIBS "${path}")
    endforeach()
    set(API_FIRMWARE_LIBS __idf_momentum __idf_furi __idf_furi_hal_tembed)
    add_custom_command(
        OUTPUT "${CMAKE_BINARY_DIR}/firmware_api_table.S"
        BYPRODUCTS "${CMAKE_BINARY_DIR}/firmware_api_names.txt"
        COMMAND ${python} "${API_DIR}/gen_api.py" --nm ${CMAKE_NM}
            --output "${CMAKE_BINARY_DIR}/firmware_api_table.S"
            --names "${CMAKE_BINARY_DIR}/firmware_api_names.txt"
            --extra "${API_DIR}/api_port.txt"
            --firmware $<TARGET_FILE:__idf_momentum> $<TARGET_FILE:__idf_furi>
                $<TARGET_FILE:__idf_furi_hal_tembed>
            --toolchain ${API_TOOLCHAIN_LIBS}
        DEPENDS ${API_FIRMWARE_LIBS} "${API_DIR}/gen_api.py" "${API_DIR}/api_port.txt"
            "${MOMENTUM_ROOT}/targets/f7/api_symbols.csv"
        VERBATIM)
    target_sources(${CMAKE_PROJECT_NAME}.elf PRIVATE "${CMAKE_BINARY_DIR}/firmware_api_table.S")

    # wifi_marauder_native.c overrides ieee80211_raw_frame_sanity_check from libnet80211.a so
    # that raw deauthentication frames are accepted (docs/decisions.md 28). The library's copy
    # is a strong symbol in the same object file as the 802.11 transmit path that esp_wifi
    # needs, which cannot be dropped with --gc-sections (tried), so the two definitions have to
    # coexist. --wrap does not help either: the call inside esp_wifi_80211_tx is intra-object
    # and never becomes an undefined reference (tried). Same workaround as esp32_marauder.
    # Keeping our copy first in link order makes the linker pick it for every call site.
    # The cost: this flag would also hide an unrelated duplicate. The one duplicate it is meant
    # to permit is listed by `grep multiple_definition` over the link map below, so keep that
    # output in mind when adding libraries.
    target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE "-Wl,--allow-multiple-definition")
endif()
