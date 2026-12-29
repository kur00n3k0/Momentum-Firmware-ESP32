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
