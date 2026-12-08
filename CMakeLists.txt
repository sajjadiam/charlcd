cmake_minimum_required(VERSION 3.16)

# The public header is the single source of truth for the release version.
set(charlcd_version_header "${CMAKE_CURRENT_LIST_DIR}/src/charlcd_config.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${charlcd_version_header}")
foreach(component IN ITEMS MAJOR MINOR PATCH)
    set(version_prefix "^[ \t]*#[ \t]*define[ \t]+CHARLCD_VERSION_${component}")
    file(STRINGS "${charlcd_version_header}" version_lines
        REGEX "${version_prefix}([ \t]|$)")
    list(LENGTH version_lines version_count)
    if(NOT version_count EQUAL 1)
        message(FATAL_ERROR "Expected exactly one CHARLCD_VERSION_${component} definition")
    endif()
    if(NOT version_lines MATCHES "${version_prefix}[ \t]+(0|[1-9][0-9]*)[ \t]*$")
        message(FATAL_ERROR "Invalid CHARLCD_VERSION_${component}: use a decimal integer")
    endif()
    set(charlcd_version_${component} "${CMAKE_MATCH_1}")
endforeach()

project(charlcd VERSION "${charlcd_version_MAJOR}.${charlcd_version_MINOR}.${charlcd_version_PATCH}"
    LANGUAGES C)

# Build-wide settings must match charlcd_config.h and every consumer.
set(CHARLCD_MODE "BLOCKING" CACHE STRING "Execution model: BLOCKING or NON_BLOCKING")
set_property(CACHE CHARLCD_MODE PROPERTY STRINGS BLOCKING NON_BLOCKING)
set(CHARLCD_PARALLEL_WIDTH "4" CACHE STRING "Parallel width: 4, 8 or BOTH")
set_property(CACHE CHARLCD_PARALLEL_WIDTH PROPERTY STRINGS 4 8 BOTH)

option(CHARLCD_ENABLE_BUSY_FLAG "Include status-register reads and busy polling" OFF)
option(CHARLCD_ENABLE_BACKLIGHT "Include backlight control" OFF)
option(CHARLCD_ENABLE_SHADOW_BUFFER "Include differential framebuffer updates" OFF)
option(CHARLCD_STRICT_WARNINGS "Enable strict warnings as errors for library sources" ON)

if(CHARLCD_MODE STREQUAL "BLOCKING")
    set(charlcd_mode_value 0)
elseif(CHARLCD_MODE STREQUAL "NON_BLOCKING")
    set(charlcd_mode_value 1)
else()
    message(FATAL_ERROR "CHARLCD_MODE must be BLOCKING or NON_BLOCKING")
endif()

if(CHARLCD_PARALLEL_WIDTH STREQUAL "4")
    set(charlcd_width_value 4)
elseif(CHARLCD_PARALLEL_WIDTH STREQUAL "8")
    set(charlcd_width_value 8)
elseif(CHARLCD_PARALLEL_WIDTH STREQUAL "BOTH")
    set(charlcd_width_value 12)
else()
    message(FATAL_ERROR "CHARLCD_PARALLEL_WIDTH must be 4, 8 or BOTH")
endif()

add_library(charlcd STATIC
    src/charlcd.c
    src/charlcd_parallel.c
)
add_library(charlcd::charlcd ALIAS charlcd)

set_target_properties(charlcd PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
)
target_compile_features(charlcd PUBLIC c_std_11)
target_include_directories(charlcd PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

# PUBLIC is required because these macros affect public declarations and layouts.
target_compile_definitions(charlcd PUBLIC
    CHARLCD_MODE=${charlcd_mode_value}
    CHARLCD_PARALLEL_WIDTH=${charlcd_width_value}
    CHARLCD_ENABLE_BUSY_FLAG=$<BOOL:${CHARLCD_ENABLE_BUSY_FLAG}>
    CHARLCD_ENABLE_BACKLIGHT=$<BOOL:${CHARLCD_ENABLE_BACKLIGHT}>
    CHARLCD_ENABLE_SHADOW_BUFFER=$<BOOL:${CHARLCD_ENABLE_SHADOW_BUFFER}>
)

if(CHARLCD_STRICT_WARNINGS)
    if(CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang|ARMClang)$")
        target_compile_options(charlcd PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
            -Werror
        )
    else()
        message(WARNING "CharLCD strict warning flags are not defined for ${CMAKE_C_COMPILER_ID}")
    endif()
endif()

# Optimization, LTO, linker flags and MCU options belong to the consumer/toolchain.
# No platform port, test executable or external dependency is required to build.
