# The firmware itself: services, applications and libraries of Momentum, compiled in place

# Requirements are collected before Kconfig is evaluated, so they are unconditional
set(MOMENTUM_REQUIRES furi furi_hal_tembed)

if(CMAKE_BUILD_EARLY_EXPANSION OR NOT CONFIG_TEMBED_APP_FIRMWARE)
    idf_component_register(REQUIRES ${MOMENTUM_REQUIRES} PRIV_REQUIRES mbedtls espcoredump)
    return()
endif()

idf_build_get_property(python PYTHON)
set(GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(SCRIPTS "${MOMENTUM_ROOT}/scripts")
set(ASSETS "${MOMENTUM_ROOT}/assets")
set(LIB "${MOMENTUM_ROOT}/lib")

# Applications

# Requirements are added by the manifests. Infrared, NFC, Sub-GHz and the rest follow with
# their drivers, until then the menus do not show them.
set(MOMENTUM_APPS
    # services
    cli_vcp rpc_start expansion_start bt desktop loader power cli_tembed
    settings_apps
    archive
    momentum_app)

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
    "${LIB}/datetime/*.c"
    "${LIB}/update_util/*.c")
# Cortex-M debug registers, nothing uses it
list(REMOVE_ITEM LIB_SRCS "${LIB}/toolbox/profiler.c")
list(APPEND LIB_SRCS
    "${LIB}/drivers/bq27220.c"
    "${LIB}/drivers/rgb_backlight.c"
    "${MOMENTUM_ROOT}/furi/flipper.c")

# The memory for these FreeRTOS tasks comes from ESP-IDF, which defines the same hooks
set_source_files_properties("${MOMENTUM_ROOT}/furi/flipper.c" PROPERTIES COMPILE_DEFINITIONS
    "vApplicationGetIdleTaskMemory=flipper_unused_idle;vApplicationGetTimerTaskMemory=flipper_unused_timer;configIDLE_TASK_STACK_DEPTH=1")

# Not checked as strictly, they do not follow the rules of this project
file(GLOB VENDOR_SRCS CONFIGURE_DEPENDS
    "${LIB}/u8g2/*.c"
    "${LIB}/print/*.c"
    "${LIB}/heatshrink/heatshrink_*.c")
list(REMOVE_ITEM VENDOR_SRCS "${LIB}/u8g2/u8g2_glue.c")
list(APPEND VENDOR_SRCS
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
        "${GENERATED}/applications.c"
        "src/firmware_api_stub.c"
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
        "${MOMENTUM_ROOT}/targets/f7/fatfs"
    REQUIRES ${MOMENTUM_REQUIRES}
    PRIV_REQUIRES mbedtls espcoredump)

momentum_component(${COMPONENT_LIB})
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    FURI_PORT_STDIO
    FURI_PORT_TEMBED
    FW_CFG_default
    FW_ORIGIN_Momentum
    ${MOMENTUM_APP_DEFINES})

# Generated files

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
add_custom_target(momentum_assets DEPENDS ${ASSET_SRCS} "${GENERATED}/assets_icons.h")
add_dependencies(${COMPONENT_LIB} momentum_version momentum_assets)

# The files for the microSD card, into <build>/resources
file(GLOB_RECURSE RESOURCE_FILES CONFIGURE_DEPENDS
    "${ASSETS}/dolphin/external/*" "${ASSETS}/packs/*")
set(RESOURCES "${CMAKE_BINARY_DIR}/resources")
add_custom_command(
    OUTPUT "${CMAKE_BINARY_DIR}/resources.stamp"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${RESOURCES}"
    COMMAND ${python} "${SCRIPTS}/assets.py" dolphin
        "${ASSETS}/dolphin/external" "${RESOURCES}/dolphin"
    COMMAND ${python} "${SCRIPTS}/assets.py" packs
        "${ASSETS}/packs" "${RESOURCES}/asset_packs"
    COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_BINARY_DIR}/resources.stamp"
    DEPENDS ${RESOURCE_FILES} "${SCRIPTS}/assets.py"
    VERBATIM)
add_custom_target(resources DEPENDS "${CMAKE_BINARY_DIR}/resources.stamp")
