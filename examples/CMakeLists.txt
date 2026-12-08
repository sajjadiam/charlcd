cmake_minimum_required(VERSION 3.16)

# Standalone host project: cmake -S examples -B build/examples
project(charlcd_examples LANGUAGES C)

if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(FATAL_ERROR "Configure CharLCD examples as a standalone host project")
endif()
if(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "CharLCD virtual-port examples require a native host compiler")
endif()

# The library owns configuration validation and propagates ABI settings.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/.." "${CMAKE_CURRENT_BINARY_DIR}/library")

if(CHARLCD_MODE STREQUAL "BLOCKING")
    set(example_source blocking_example.c)
elseif(CHARLCD_MODE STREQUAL "NON_BLOCKING")
    set(example_source nonblocking_example.c)
else()
    message(FATAL_ERROR "Unsupported CharLCD execution mode")
endif()

add_executable(charlcd_example "${example_source}")
set_target_properties(charlcd_example PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
)
target_link_libraries(charlcd_example PRIVATE charlcd::charlcd)

# Library warning flags are private, so apply the same policy to this example.
if(CHARLCD_STRICT_WARNINGS AND CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    target_compile_options(charlcd_example PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror
    )
endif()

# Optional host smoke execution via CTest; no effect on the library root build.
enable_testing()
add_test(NAME charlcd.example COMMAND charlcd_example)
set_tests_properties(charlcd.example PROPERTIES TIMEOUT 30 LABELS "example")
