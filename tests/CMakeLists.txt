cmake_minimum_required(VERSION 3.16)

# Standalone host project: cmake -S tests -B build/tests
project(charlcd_tests LANGUAGES C)

if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(FATAL_ERROR "Configure CharLCD tests as a standalone host project")
endif()
if(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "CharLCD tests require a native host compiler")
endif()

set(CHARLCD_TEST_SANITIZERS "OFF" CACHE STRING "Host sanitizers: OFF, UBSAN or ASAN_UBSAN")
set_property(CACHE CHARLCD_TEST_SANITIZERS PROPERTY STRINGS OFF UBSAN ASAN_UBSAN)

if(CHARLCD_TEST_SANITIZERS STREQUAL "OFF")
    set(charlcd_sanitizer_flags "")
elseif(CHARLCD_TEST_SANITIZERS STREQUAL "UBSAN")
    set(charlcd_sanitizer_flags -fsanitize=undefined -fno-sanitize-recover=all)
elseif(CHARLCD_TEST_SANITIZERS STREQUAL "ASAN_UBSAN")
    set(charlcd_sanitizer_flags -fsanitize=address,undefined -fno-sanitize-recover=all)
else()
    message(FATAL_ERROR "CHARLCD_TEST_SANITIZERS must be OFF, UBSAN or ASAN_UBSAN")
endif()

if(charlcd_sanitizer_flags)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" OR MSVC)
        message(FATAL_ERROR "Selected sanitizers require a supported GCC/Clang host toolchain")
    endif()
endif()

enable_testing()
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/.." "${CMAKE_CURRENT_BINARY_DIR}/library")

# Instrument production code as well as test code, only in this host build.
if(charlcd_sanitizer_flags)
    target_compile_options(charlcd PRIVATE ${charlcd_sanitizer_flags} -fno-omit-frame-pointer)
endif()

foreach(test_name IN ITEMS time parallel core integration)
    set(test_target "test_charlcd_${test_name}")
    add_executable(${test_target} "${test_target}.c")
    set_target_properties(${test_target} PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS NO
    )
    # Inherit the public configuration to keep library and test ABIs identical.
    target_link_libraries(${test_target} PRIVATE charlcd::charlcd)

    if(CHARLCD_STRICT_WARNINGS AND CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        target_compile_options(${test_target} PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror
        )
    endif()
    if(charlcd_sanitizer_flags)
        target_compile_options(${test_target} PRIVATE
            ${charlcd_sanitizer_flags} -fno-omit-frame-pointer
        )
        target_link_options(${test_target} PRIVATE ${charlcd_sanitizer_flags})
    endif()

    add_test(NAME charlcd.${test_name} COMMAND ${test_target})
    set_tests_properties(charlcd.${test_name} PROPERTIES TIMEOUT 30)
    if(test_name STREQUAL "integration")
        set_tests_properties(charlcd.${test_name} PROPERTIES LABELS "integration")
    else()
        set_tests_properties(charlcd.${test_name} PROPERTIES LABELS "unit")
    endif()
endforeach()
