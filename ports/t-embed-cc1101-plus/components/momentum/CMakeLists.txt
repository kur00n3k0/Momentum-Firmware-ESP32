# The firmware itself: services, applications and libraries of Momentum, compiled in place

# Requirements are collected before Kconfig is evaluated, so they are unconditional
set(MOMENTUM_REQUIRES furi furi_hal_tembed)

if(CMAKE_BUILD_EARLY_EXPANSION OR NOT CONFIG_TEMBED_APP_FIRMWARE)
    idf_component_register(REQUIRES ${MOMENTUM_REQUIRES} PRIV_REQUIRES mbedtls espcoredump esp_driver_rmt)
    return()
endif()

idf_build_get_property(python PYTHON)
set(GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(SCRIPTS "${MOMENTUM_ROOT}/scripts")
set(ASSETS "${MOMENTUM_ROOT}/assets")
set(LIB "${MOMENTUM_ROOT}/lib")

# Applications

# Requirements are added by the manifests. A name with "/plugins" stands for all plugins of that
# application.
set(MOMENTUM_APPS
    # services
    cli_vcp rpc_start expansion_start bt bt_settings cli_bt desktop loader power cli_tembed
    settings_apps
    archive
    momentum_app
    subghz subghz_add_manually subghz_load_extended_settings cli_subghz region_tembed
    infrared cli_ir bad_kb
    nfc nfc/plugins cli_nfc)

if(CONFIG_TEMBED_UNIT_TESTS)
    list(APPEND MOMENTUM_APPS
        unit_tests
        test_args test_bit_lib test_compress test_datetime test_dialogs_file_browser_options
        test_dirwalk test_flipper_format test_flipper_format_string test_float_tools test_furi
        test_furi_string test_infrared test_manifest test_notification test_pipe test_protocol_dict test_rpc
        test_storage test_stream test_strint test_subghz test_varint
        # of the port
        test_loopback test_loopback_ir test_nfc test_usb)
endif()

execute_process(
    COMMAND ${python} "${CMAKE_CURRENT_LIST_DIR}/gen_apps.py"
        --port-apps "${CMAKE_CURRENT_LIST_DIR}/apps" --output "${GENERATED}" ${MOMENTUM_APPS}
    COMMAND_ERROR_IS_FATAL ANY)
include("${GENERATED}/apps.cmake")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/gen_apps.py" ${MOMENTUM_APP_MANIFESTS})

# Libraries

file(GLOB_RECURSE LIB_SRCS CONFIGURE_DEPENDS
    "${LIB}/toolbox/*.c"
    "${LIB}/flipper_format/*.c"
    "${LIB}/flipper_application/*.c"
    "${LIB}/flipper_application/*.cpp"
    "${LIB}/momentum/*.c"
    "${LIB}/subghz/*.c"
    "${LIB}/infrared/*.c"
    "${LIB}/bit_lib/*.c"
    "${LIB}/nfc/*.c"
    "${LIB}/datetime/*.c"
    "${LIB}/update_util/*.c")
# Cortex-M debug registers, nothing uses it
list(REMOVE_ITEM LIB_SRCS "${LIB}/toolbox/profiler.c")
# For another chip, and without one for tests. See src/nfc_pn532.c.
list(REMOVE_ITEM LIB_SRCS "${LIB}/nfc/nfc.c" "${LIB}/nfc/nfc_mock.c")
list(APPEND LIB_SRCS
    "${LIB}/drivers/bq27220.c"
    "${LIB}/drivers/rgb_backlight.c"
    "${MOMENTUM_ROOT}/furi/flipper.c")

# The memory for these FreeRTOS tasks comes from ESP-IDF, which defines the same hooks. The
# functions for the infrared settings are in a header, the application has its own copy.
set_source_files_properties("${MOMENTUM_ROOT}/furi/flipper.c" PROPERTIES COMPILE_DEFINITIONS
    "vApplicationGetIdleTaskMemory=flipper_unused_idle;vApplicationGetTimerTaskMemory=flipper_unused_timer;configIDLE_TASK_STACK_DEPTH=1;infrared_settings_load=flipper_infrared_settings_load;infrared_settings_save=flipper_infrared_settings_save")

# The only file of a built-in application that expects its folder in the include path
set_source_files_properties("${MOMENTUM_ROOT}/applications/main/nfc/scenes/nfc_scene_emulate.c"
    PROPERTIES INCLUDE_DIRECTORIES "${MOMENTUM_ROOT}/applications/main/nfc")

# Not checked as strictly, they do not follow the rules of this project
file(GLOB VENDOR_SRCS CONFIGURE_DEPENDS
    "${LIB}/u8g2/*.c"
    "${LIB}/print/*.c"
    "${LIB}/heatshrink/heatshrink_*.c"
    "${LIB}/nanopb/pb_*.c")
list(REMOVE_ITEM VENDOR_SRCS "${LIB}/u8g2/u8g2_glue.c")
# Only for the JavaScript runner, which is an external application
file(GLOB_RECURSE MJS_SRCS CONFIGURE_DEPENDS "${LIB}/mjs/*.c")
set_source_files_properties(${MJS_SRCS} PROPERTIES INCLUDE_DIRECTORIES "${LIB}/mjs")
list(APPEND VENDOR_SRCS
    ${MJS_SRCS}
    "${LIB}/fatfs/diskio.c"
    "${LIB}/fatfs/ff.c"
    "${LIB}/fatfs/ff_gen_drv.c"
    "${LIB}/fatfs/option/unicode.c"
    "${LIB}/microtar/src/microtar.c"
    "${LIB}/uzlib/src/adler32.c"
    "${LIB}/uzlib/src/crc32.c"
    "${LIB}/uzlib/src/tinfgzip.c"
    "${LIB}/uzlib/src/tinflate.c")
set_source_files_properties(${VENDOR_SRCS} PROPERTIES COMPILE_OPTIONS
    "-w;-DMICROTAR_DISABLE_API_CHECKS")

# Parts of the f7 HAL that do not touch the hardware
set(F7_SRCS
    "${MOMENTUM_ROOT}/targets/f7/fatfs/fatfs.c"
    "${MOMENTUM_ROOT}/targets/f7/fatfs/sector_cache.c"
    "${MOMENTUM_ROOT}/targets/f7/fatfs/user_diskio.c"
    "${MOMENTUM_ROOT}/targets/f7/furi_hal/furi_hal_info.c"
    "${MOMENTUM_ROOT}/targets/f7/furi_hal/furi_hal_region.c")

# Protobuf messages. The generator of nanopb needs a newer protobuf package than the
# constraints of ESP-IDF allow, so it has a Python environment of its own.
set(PROTO_ENV "${CMAKE_BINARY_DIR}/../proto-env")
set(PROTO_PYTHON "${PROTO_ENV}/bin/python")
if(NOT EXISTS "${PROTO_ENV}/ready")
    message(STATUS "Installing the protobuf compiler")
    execute_process(
        COMMAND ${python} -m venv --clear "${PROTO_ENV}"
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(
        COMMAND "${PROTO_PYTHON}" -m pip install --quiet --disable-pip-version-check
            grpcio-tools==1.76.0 "setuptools<80"
        COMMAND_ERROR_IS_FATAL ANY)
    file(TOUCH "${PROTO_ENV}/ready")
endif()

# fbt asks git for the tag of the submodule, the first entry of the change log is the same
file(STRINGS "${ASSETS}/protobuf/Changelog" PROTO_VERSION REGEX "^## \\[[0-9.]+\\]" LIMIT_COUNT 1)
string(REGEX REPLACE "^## \\[([0-9]+)\\.([0-9]+)\\]" "\\1;\\2" PROTO_VERSION "${PROTO_VERSION}")
list(GET PROTO_VERSION 0 PROTO_MAJOR)
list(GET PROTO_VERSION 1 PROTO_MINOR)
file(CONFIGURE OUTPUT "${GENERATED}/protobuf_version.h" CONTENT
"#pragma once
#define PROTOBUF_MAJOR_VERSION @PROTO_MAJOR@
#define PROTOBUF_MINOR_VERSION @PROTO_MINOR@
" @ONLY)

file(GLOB PROTO_FILES CONFIGURE_DEPENDS "${ASSETS}/protobuf/*.proto")
file(GLOB PROTO_OPTIONS CONFIGURE_DEPENDS "${ASSETS}/protobuf/*.options")
set(PROTO_OUT "${GENERATED}/proto")
file(MAKE_DIRECTORY "${PROTO_OUT}")
foreach(file ${PROTO_FILES})
    get_filename_component(name "${file}" NAME_WE)
    list(APPEND PROTO_SRCS "${PROTO_OUT}/${name}.pb.c")
    list(APPEND PROTO_HEADERS "${PROTO_OUT}/${name}.pb.h")
endforeach()
set_source_files_properties(${PROTO_SRCS} PROPERTIES COMPILE_OPTIONS "-w")

set(ASSET_SRCS
    "${GENERATED}/assets_icons.c"
    "${GENERATED}/assets_dolphin_internal.c"
    "${GENERATED}/assets_dolphin_blocking.c")

idf_component_register(
    SRCS
        ${MOMENTUM_APP_SRCS}
        ${LIB_SRCS}
        ${VENDOR_SRCS}
        ${F7_SRCS}
        ${ASSET_SRCS}
        ${PROTO_SRCS}
        "${GENERATED}/applications.c"
        "src/firmware_api_tembed.cpp"
        "src/nfc_pn532.c"
        "src/rpc_gpio_tembed.c"
    INCLUDE_DIRS
        "${LIB}/toolbox"
        "${LIB}/datetime"
        "${LIB}/drivers"
        "${LIB}/u8g2"
        "${MOMENTUM_ROOT}/applications/services"
        "${MOMENTUM_ROOT}"
        "${GENERATED}"
    PRIV_INCLUDE_DIRS
        "compat"
        "${MOMENTUM_ROOT}/applications/main"
        "${LIB}/flipper_format"
        "${LIB}/flipper_application"
        "${LIB}/heatshrink"
        "${LIB}/microtar/src"
        "${LIB}/uzlib/src"
        "${LIB}/fatfs"
        "${LIB}/nanopb"
        "${LIB}/subghz"
        "${LIB}/nfc"
        "${LIB}/bit_lib"
        "${LIB}/infrared/encoder_decoder"
        "${LIB}/infrared/worker"
        "${LIB}/infrared/signal"
        "${PROTO_OUT}"
        "${MOMENTUM_ROOT}/targets/f7/fatfs"
    REQUIRES ${MOMENTUM_REQUIRES}
    # esp_driver_rmt only for a test
    PRIV_REQUIRES mbedtls espcoredump esp_driver_rmt)

momentum_component(${COMPONENT_LIB})
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    FURI_PORT_STDIO
    FURI_PORT_TEMBED
    PB_ENABLE_MALLOC
    FW_CFG_default
    FW_ORIGIN_Momentum
    ${MOMENTUM_APP_DEFINES})

# External applications are built for the API of this version, see gen_api.py
file(STRINGS "${MOMENTUM_ROOT}/targets/f7/api_symbols.csv" API_VERSION REGEX "^Version,")
string(REGEX REPLACE "^Version,[^,]*,([0-9]+)\\.([0-9]+),.*" "\\1;\\2" API_VERSION "${API_VERSION}")
list(GET API_VERSION 0 API_MAJOR)
list(GET API_VERSION 1 API_MINOR)
set_source_files_properties("src/firmware_api_tembed.cpp" PROPERTIES COMPILE_DEFINITIONS
    "FIRMWARE_API_MAJOR=${API_MAJOR};FIRMWARE_API_MINOR=${API_MINOR}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${MOMENTUM_ROOT}/targets/f7/api_symbols.csv")

# Applications and plugins with hidden symbols, see gen_apps.py

add_custom_target(momentum_generated)
get_target_property(app_includes ${COMPONENT_LIB} INCLUDE_DIRECTORIES)
get_target_property(app_options ${COMPONENT_LIB} COMPILE_OPTIONS)
get_target_property(app_definitions ${COMPONENT_LIB} COMPILE_DEFINITIONS)
foreach(app ${MOMENTUM_ISOLATED})
    set(target "isolated_${app}")
    set(object "${CMAKE_CURRENT_BINARY_DIR}/${target}.o")
    add_library(${target} OBJECT EXCLUDE_FROM_ALL ${${app}_SRCS})
    target_include_directories(${target} PRIVATE ${app_includes} "${${app}_DIR}")
    target_compile_options(${target} PRIVATE ${app_options})
    target_compile_definitions(${target} PRIVATE ${app_definitions} ${${app}_DEFINES})
    # Include paths of the requirements, without waiting for them: they depend on this library
    target_link_libraries(${target} PRIVATE $<COMPILE_ONLY:${COMPONENT_LIB}>
        $<COMPILE_ONLY:idf::esp_driver_rmt> $<COMPILE_ONLY:idf::mbedtls>)
    add_dependencies(${target} momentum_generated)
    add_custom_command(
        OUTPUT "${object}"
        COMMAND ${CMAKE_C_COMPILER} -nostdlib -r -o "${object}.tmp" $<TARGET_OBJECTS:${target}>
        COMMAND ${CMAKE_OBJCOPY} --keep-global-symbol=${${app}_SYMBOL}
            --redefine-sym ${${app}_ENTRY}=${${app}_SYMBOL} "${object}.tmp" "${object}"
        DEPENDS $<TARGET_OBJECTS:${target}>
        COMMAND_EXPAND_LISTS
        VERBATIM)
    set_source_files_properties("${object}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    target_sources(${COMPONENT_LIB} PRIVATE "${object}")
endforeach()

# Generated files

add_custom_command(
    OUTPUT ${PROTO_SRCS} ${PROTO_HEADERS}
    COMMAND ${CMAKE_COMMAND} -E env "NANOPB_PB2_TEMP_DIR=${PROTO_OUT}" PYTHONDONTWRITEBYTECODE=1
        "${PROTO_PYTHON}" "${LIB}/nanopb/generator/nanopb_generator.py" -q
        "-I${ASSETS}/protobuf" "-D${PROTO_OUT}" ${PROTO_FILES}
    DEPENDS ${PROTO_FILES} ${PROTO_OPTIONS}
    VERBATIM)

file(GLOB_RECURSE ICON_FILES CONFIGURE_DEPENDS "${ASSETS}/icons/*")
add_custom_command(
    OUTPUT "${GENERATED}/assets_icons.c" "${GENERATED}/assets_icons.h"
    COMMAND ${python} "${SCRIPTS}/assets.py" icons "${ASSETS}/icons" "${GENERATED}"
        --filename assets_icons --fw-bundle 1
    DEPENDS ${ICON_FILES} "${SCRIPTS}/assets.py"
    VERBATIM)

foreach(kind internal blocking)
    file(GLOB_RECURSE DOLPHIN_FILES CONFIGURE_DEPENDS "${ASSETS}/dolphin/${kind}/*")
    add_custom_command(
        OUTPUT
            "${GENERATED}/assets_dolphin_${kind}.c"
            "${GENERATED}/assets_dolphin_${kind}.h"
        COMMAND ${python} "${SCRIPTS}/assets.py" dolphin -s dolphin_${kind}
            "${ASSETS}/dolphin/${kind}" "${GENERATED}"
        DEPENDS ${DOLPHIN_FILES} "${SCRIPTS}/assets.py"
        VERBATIM)
endforeach()

# Always runs, but only touches the header when something has changed
add_custom_target(momentum_version
    COMMAND ${python} "${SCRIPTS}/version.py" generate -t 83 --fw-origin Momentum
        -o "${GENERATED}" --dir "${MOMENTUM_ROOT}"
    BYPRODUCTS "${GENERATED}/version.inc.h"
    VERBATIM)
add_custom_target(momentum_assets
    DEPENDS ${ASSET_SRCS} "${GENERATED}/assets_icons.h" ${PROTO_HEADERS})
add_dependencies(momentum_generated momentum_version momentum_assets)
add_dependencies(${COMPONENT_LIB} momentum_generated)

# The files for the microSD card, into <build>/resources
set(APP_RESOURCES
    "${GENERATED}/resources"
    "${MOMENTUM_ROOT}/applications/main/bad_usb/resources"
    "${MOMENTUM_ROOT}/applications/main/infrared/resources"
    "${MOMENTUM_ROOT}/applications/main/nfc/resources"
    "${MOMENTUM_ROOT}/applications/main/subghz/resources")
if(CONFIG_TEMBED_UNIT_TESTS)
    list(APPEND APP_RESOURCES "${MOMENTUM_ROOT}/applications/debug/unit_tests/resources")
endif()
list(TRANSFORM APP_RESOURCES APPEND "/*" OUTPUT_VARIABLE APP_RESOURCE_GLOBS)
file(GLOB_RECURSE RESOURCE_FILES CONFIGURE_DEPENDS
    "${ASSETS}/dolphin/external/*" "${ASSETS}/packs/*" ${APP_RESOURCE_GLOBS})
set(RESOURCES "${CMAKE_BINARY_DIR}/resources")
add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/resources.stamp"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${RESOURCES}"
    COMMAND ${python} "${SCRIPTS}/assets.py" dolphin
        "${ASSETS}/dolphin/external" "${RESOURCES}/dolphin"
    COMMAND ${python} "${SCRIPTS}/assets.py" packs
        "${ASSETS}/packs" "${RESOURCES}/asset_packs"
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${APP_RESOURCES} "${RESOURCES}"
    # Last, it lists the files above. Without it the desktop says "No databases found on SD card"
    COMMAND ${python} "${SCRIPTS}/assets.py" manifest "${RESOURCES}"
    COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_BINARY_DIR}/resources.stamp"
    DEPENDS ${RESOURCE_FILES} "${SCRIPTS}/assets.py"
    VERBATIM)
add_custom_target(resources DEPENDS "${CMAKE_BINARY_DIR}/resources.stamp")
