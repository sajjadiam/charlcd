# CharLCD

[![CharLCD CI](https://github.com/sajjadiam/charlcd/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/sajjadiam/charlcd/actions/workflows/ci.yml)
[![Documentation](https://github.com/sajjadiam/charlcd/actions/workflows/docs.yml/badge.svg?branch=main)](https://sajjadiam.github.io/charlcd/)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

A lightweight, modular, hardware-independent C11 library for HD44780-compatible
character LCDs, with configurable blocking and cooperative non-blocking
execution optimized for embedded systems.

**Version:** 0.1.0 (initial development; software-tested and scoped hardware-tested).
See [CHANGELOG.md](CHANGELOG.md) for changes and the
[Releases page](https://github.com/sajjadiam/charlcd/releases) for published versions.
Public API compatibility is not guaranteed during 0.x development.
**Hardware validation:** isolated functional HIL passed on STM32G0B1 with a
16x2 display, non-blocking four-bit write-only transport and shadow buffer
(2026-12-08). See the [hardware validation report](docs/HARDWARE_VALIDATION.md).
This is one tested configuration, not production qualification.

## Features

- Direct 4-bit and 8-bit parallel interfaces, with compile-time width selection.
- Blocking or cooperative non-blocking execution, selected at build time.
- Write-only operation with RW grounded; optional busy-flag polling.
- Configurable single-controller geometry, including split-row DDRAM mapping.
- Cursor positioning, character and buffer writes, line padding and row wrapping.
- Display, cursor, blink and entry-mode control, plus eight 5x8 custom glyphs.
- Optional backlight control and differential shadow framebuffer.
- Explicit error reporting, bounded internal loops, abort and recovery.
- Caller-owned storage and independent instances; no heap or internal queue.
- No mandatory MCU, HAL, SDK, RTOS or formatted-I/O dependency in production code.
- CMake builds, deterministic host tests, virtual-port examples and linked-size benchmarks.

Standard geometry presets are 8x1, 16x1, 8x2, 16x2, 16x4, 20x2, 20x4 and 40x2.
The actual module's DDRAM mapping takes precedence over a preset. A split
16x1 module requires explicit mapping. One controller supports at most
80 visible cells. Typical dual-controller 40x4 modules are not supported.

## Quick start

Requirements: a C11 compiler and CMake 3.16 or newer for CMake builds.
The example and test commands below use the CTest `--test-dir` option,
which requires CMake 3.20 or newer. With older versions, run CTest from the
corresponding build directory.

Clone the repository:

```sh
git clone https://github.com/sajjadiam/charlcd.git
cd charlcd
```

Build the default minimal static library:

```sh
cmake -S . -B build/minimal -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/minimal --config MinSizeRel
```

Build the full non-blocking configuration:

```sh
cmake -S . -B build/full -DCMAKE_BUILD_TYPE=MinSizeRel -DCHARLCD_MODE=NON_BLOCKING -DCHARLCD_PARALLEL_WIDTH=BOTH -DCHARLCD_ENABLE_BUSY_FLAG=ON -DCHARLCD_ENABLE_BACKLIGHT=ON -DCHARLCD_ENABLE_SHADOW_BUFFER=ON
cmake --build build/full --config MinSizeRel
```

For integration into an existing CMake project:

```cmake
add_subdirectory(libs/charlcd)
target_link_libraries(application PRIVATE charlcd::charlcd)
```

For manual IDE builds (including Keil), add `src/` to the include path and
compile `src/charlcd.c` and `src/charlcd_parallel.c` as C11. Apply identical
configuration macros to every translation unit, including the application
and port. No platform-specific source is required by the library itself.

### PlatformIO integration

PlatformIO Core 6.2.0 packaging and native C11 integration are checked by
[PlatformIO CI](https://github.com/sajjadiam/charlcd/actions/workflows/platformio.yml).
Until Registry publication is confirmed, use the tested Git revision in your
existing project's `platformio.ini` environment:

```ini
lib_deps =
    https://github.com/sajjadiam/charlcd.git#5439fdca78718e9395852b2812cad7979517ab77

build_flags =
    -DCHARLCD_MODE=1
    -DCHARLCD_PARALLEL_WIDTH=4
    -DCHARLCD_ENABLE_BUSY_FLAG=0
    -DCHARLCD_ENABLE_BACKLIGHT=0
    -DCHARLCD_ENABLE_SHADOW_BUFFER=1
```

Select a C11-capable toolchain and compile CharLCD consumers as C, not C++.
For an all-C Native environment, add `-std=c11` to the build flags. For
mixed-language environments, configure the C language standard separately.
The library does not provide direct C++ header compatibility in version 0.1.0.
Framework-specific and physical-target PlatformIO integration remain unverified.
All library and application translation units must use the same configuration
macros. The example above selects cooperative non-blocking operation with a
four-bit bus and optional shadow-buffer support.

The package CI checks exported file contents and runs four independent native
C consumers using the generated archive (both execution modes, minimal and full
feature profiles). This is package and software validation, not target validation.

### Build configuration

| Option | CMake values | Manual C values | Default |
| --- | --- | --- | --- |
| `CHARLCD_MODE` | BLOCKING / NON_BLOCKING | 0 / 1 | BLOCKING (0) |
| `CHARLCD_PARALLEL_WIDTH` | 4 / 8 / BOTH | 4 / 8 / 12 | 4 |
| `CHARLCD_ENABLE_BUSY_FLAG` | OFF / ON | 0 / 1 | OFF (0) |
| `CHARLCD_ENABLE_BACKLIGHT` | OFF / ON | 0 / 1 | OFF (0) |
| `CHARLCD_ENABLE_SHADOW_BUFFER` | OFF / ON | 0 / 1 | OFF (0) |
| `CHARLCD_STRICT_WARNINGS` | OFF / ON | Toolchain flags | ON |

The first five settings affect public declarations and memory layouts.
CMake propagates them to consumers through the library target. Clean and
rebuild dependent objects when changing configuration; do not mix
incompatible archives and headers. Compiled-in optional capabilities may
also be disabled for individual instances where applicable.

### Version information

The public configuration header defines the semantic version at compile time:

```c
#include "charlcd.h"

#define APP_CHARLCD_VERSION CHARLCD_VERSION_STRING

#if CHARLCD_VERSION_MAJOR == 0 && CHARLCD_VERSION_MINOR == 1
/* Application code for the 0.1 API. */
#endif
```

`CHARLCD_VERSION_MAJOR`, `CHARLCD_VERSION_MINOR`, and `CHARLCD_VERSION_PATCH`
are integer macros. `CHARLCD_VERSION_STRING` expands to the corresponding
string literal (currently `"0.1.0"`). No runtime storage or function is required
unless the application uses the version string. CMake reads the same numeric
macros from `src/charlcd_config.h` for its project version; do not override them
as application configuration options. Version numbers follow
[Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html).

### Run the host examples

The examples use a virtual GPIO port and clock; no LCD or board is required.

```sh
cmake -S examples -B build/example-blocking -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/example-blocking --config MinSizeRel
ctest --test-dir build/example-blocking -C MinSizeRel -V
```

```sh
cmake -S examples -B build/example-nonblocking -DCMAKE_BUILD_TYPE=MinSizeRel -DCHARLCD_MODE=NON_BLOCKING
cmake --build build/example-nonblocking --config MinSizeRel
ctest --test-dir build/example-nonblocking -C MinSizeRel -V
```

See [blocking_example.c](examples/blocking_example.c) and
[nonblocking_example.c](examples/nonblocking_example.c). The non-blocking
example uses an application-owned state machine and services the LCD once
per simulated scheduler tick. Neither example is a hardware port.

## Architecture and execution

```text
Application / serialized owner
             |
       charlcd.h
             |
   HD44780 controller core
             |
       charlcd_bus.h
             |
   Parallel backend (4 / 8 bit)
             |
 Application GPIO / time port
             |
            LCD
```

The core owns controller commands, logical geometry, timing policy, cache
and recovery. The parallel backend owns electrical transfer sequencing.
The application supplies GPIO and monotonic microsecond timing callbacks,
physical resource ownership and storage for the instances and descriptors.

| Property | Blocking | Non-blocking |
| --- | --- | --- |
| OK from an operation request | Completed | Accepted |
| Progress | Inside the call | Application calls charlcd_process() |
| Port wait callback | Required | Not compiled |
| Pending operation | Synchronous local state | One retained operation |
| Internal queue | None | None |

Blocking calls occupy their caller until completion. Internal loops are
finite, but elapsed-time bounds depend on valid clocks and bounded port
callbacks. Non-blocking calls do not intentionally wait; the application
must provide adequate service cadence and handle terminal results.

Binding configuration does not access hardware. Descriptors are borrowed
and must remain valid, immutable and at fixed addresses. Asynchronous text
and frame sources must remain valid and unchanged until the terminal result
or acceptance of a preempting abort. Each instance has one serialized owner;
the library is not inherently thread-safe or ISR-safe.

The optional shadow cache uses caller-provided storage of one byte per
visible cell (32 bytes for 16x2). It skips known unchanged cells and is
invalidated when synchronization is lost. It is not physical readback.
Recovery clears DDRAM and reapplies initialization settings; the application
must restore desired text and custom characters.

For actual hardware integration, follow the
[usage guide](docs/USAGE.md) and [porting guide](docs/PORTING.md).

## Measured memory footprint

Reference measurements use Cortex-M0, Clang/LLD 17, `-Oz`, section garbage
collection and a fixed 16x2 virtual-port application. Values are in bytes.

| Profile | Flash, no LTO | Flash, LTO | Static RAM, no LTO | Static RAM, LTO |
| --- | ---: | ---: | ---: | ---: |
| Blocking Minimal | 3836 | 2868 | 36 | 44 |
| Blocking Full | 5310 | 3820 | 68 | 76 |
| Non-blocking Minimal | 4434 | 3802 | 80 | 80 |
| Non-blocking Full | 5886 | 4920 | 112 | 112 |

Minimal: four-bit, all optional features disabled. Full: both widths
compiled, busy flag, backlight and shadow enabled; the benchmark instance
uses four-bit transport.

These are linked reference workload estimates (text + data for flash,
data + bss for static RAM), not library-only sizes or guaranteed MCU memory
requirements. The workload and virtual port are included; MCU startup,
vector table, actual hardware port and stack are excluded. Full profiles
include a 32-byte shadow array. Static RAM with LTO is not necessarily
smaller than without LTO.

See [BENCHMARKS.md](docs/BENCHMARKS.md) for the measured revision, compiler
stack frames, optimization history, limitations and reproduction commands.

## Hardware validation

The unmodified v0.1.0 library passed an isolated functional test on a
physical STM32G0B1 board. The 16x2 LCD operated concurrently with rotary
encoder, key and buzzer services in a cooperative HMI test application.
Busy-flag reads and backlight control were disabled; the shadow buffer
used 32 caller-owned bytes.

| Observed target diagnostic | Result |
| --- | ---: |
| Completed frame operations (including unchanged frames) | 851 |
| Process calls | 56,274 |
| Failed operations at live snapshot | 0 |
| Invalid port callbacks at live snapshot | 0 |
| Maximum observed process-service duration | 53 us |
| Maximum observed service gap | 92 us |
| Cumulative software-counted data nibbles | 222 |

For this workload, 851 full 32-character frame rewrites would require
54,464 data nibbles. The observed cumulative count was approximately 99.59%
lower than that hypothetical data-only reference. This is not a measured
shadow-disabled control run, a CPU savings estimate or a universal result.

Initialization, visible text, unchanged-frame updates, clear/home, custom
characters and explicit recovery passed the scoped functional session.
The results combine debugger diagnostics and owner-confirmed observations;
nominal timer measurements are not independent electrical measurements or
WCET guarantees. The motor was disconnected and the power stage was not
active. Other configurations and integrated product qualification remain open.
See [HARDWARE_VALIDATION.md](docs/HARDWARE_VALIDATION.md) for provenance,
configuration, individual test evidence and remaining qualification gates.

## Verification

The CI workflow runs the four host tests across all 48 configurations with
GCC and Clang plus UBSan, two representative Clang ASan+UBSan configurations,
and 48 Cortex-M0 static-archive cross builds. The workflow also runs both
virtual-port examples with GCC and Clang, all three parallel width selections,
and optional features collectively off or on.

| CI coverage | Builds | CTest executions |
| --- | ---: | ---: |
| GCC and Clang with UBSan | 96 | 384 |
| Clang with ASan+UBSan | 2 | 8 |
| Host example smoke tests | 24 | 24 |
| Cortex-M0 static archives | 48 | 0 |
| Total | 170 | 416 |

All 16 jobs completed successfully in the
[version-synchronized CI run](https://github.com/sajjadiam/charlcd/actions/runs/48017725798).
The badge above reports the current workflow status, not hardware validation.

Run the host tests independently of the embedded build:

```sh
cmake -S tests -B build/host -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/host --config MinSizeRel
ctest --test-dir build/host -C MinSizeRel --output-on-failure
```

For supported GCC/Clang host toolchains, configure
`-DCHARLCD_TEST_SANITIZERS=UBSAN` or
`-DCHARLCD_TEST_SANITIZERS=ASAN_UBSAN` to instrument both library and tests.

Test coverage includes modular time arithmetic, GPIO timing and sequencing,
fault injection, DDRAM/CGRAM behavior, geometry, cache updates, timeout,
abort and recovery, and end-to-end integration through a virtual HD44780
GPIO model. Example smoke tests check build and execution of the sample
applications; they do not replace the unit and integration test matrix.

Software simulation, cross compilation and reference ELF linking do not
establish physical LCD behavior, target WCET or complete worst-case stack
usage. The application owner must validate the hardware port and module.
This library is not a safety function; equipment protection and safe
shutdown must not depend on display availability.

## Repository layout

```text
src/          Portable core, parallel backend and public headers
tests/        Host unit and integration tests; standalone CMake project
examples/     Runnable virtual-port examples; standalone CMake project
benchmarks/   Reference workload and Python measurement runner
docs/         Architecture, usage, porting and engineering documentation
.github/      Firmware CI and documentation deployment workflows
Doxyfile      Non-blocking documentation configuration
Doxyfile.blocking
build_docs.py
check_doxygen_api.py
.gitignore    Generated artifact exclusions
CMakeLists.txt
CHANGELOG.md
LICENSE
README.md
```

## Documentation

The [online documentation](https://sajjadiam.github.io/charlcd/) includes
separate API references for each build-time execution mode:
[Blocking](https://sajjadiam.github.io/charlcd/blocking/) and
[Non-blocking](https://sajjadiam.github.io/charlcd/nonblocking/).
Both profiles document both parallel widths and all optional features;
only the declarations enabled by your actual build configuration are available.
GitHub Actions builds and audits both references before publishing.

To regenerate and audit the themed references locally, install Doxygen 1.18.0
and Python 3.10 or newer, then run `python build_docs.py` from the repository
root. The first run downloads the pinned theme; subsequent runs reuse verified
assets. The output is under `build/doxygen-themed/`.

| Document | Purpose |
| --- | --- |
| [Architecture](docs/ARCHITECTURE.md) | Layer contracts, timing, lifecycle and ownership |
| [Usage](docs/USAGE.md) | Setup, public API examples and recovery |
| [Porting](docs/PORTING.md) | GPIO, clock, electrical interface and commissioning |
| [Benchmarks](docs/BENCHMARKS.md) | Linked memory measurements and optimization history |
| [Hardware validation](docs/HARDWARE_VALIDATION.md) | Scoped STM32G0B1 functional HIL evidence and limitations |
| [Coding guidelines](docs/CODING_GUIDELINES.md) | C11 conventions and development requirements |
| [Changelog](CHANGELOG.md) | Version history and verification notes |
| [Public controller API](src/charlcd.h) | Authoritative function declarations and contracts |
| [Parallel interface](src/charlcd_parallel.h) | GPIO backend configuration and callback contracts |

## Future development

Not implemented: I2C (PCF8574) and SPI backends, dual-controller displays,
and bundled board-specific hardware ports. These are possible extensions,
not promises of availability or a release schedule. Isolated functional
validation of the non-blocking four-bit write-only 16x2 profile is complete;
electrical timing, additional profiles and integrated product validation
remain open.

## References

- [Hitachi HD44780U datasheet](https://cdn.sparkfun.com/assets/9/5/f/7/b/HD44780.pdf).
  Module-specific datasheets take precedence where applicable.
- [ISO C11 committee draft N1570](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf).
- [Doxygen documentation conventions](https://www.doxygen.nl/manual/docblocks.html).
- [DRV8701_lib coding guidelines](https://github.com/sajjadiam/DRV8701_lib/blob/main/docs/CODING_GUIDELINES.md),
  adapted for CharLCD.

The implementation is derived from the author's existing character LCD
module in the induction-furnace firmware project.

## License

CharLCD is licensed under the [MIT License](LICENSE).

Copyright (c) 2026 sajjadiam.
