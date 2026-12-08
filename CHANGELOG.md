# Changelog

All notable changes to CharLCD will be documented in this file.

The format is based on [Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/).
This project follows [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html).
During initial 0.y.z development, the public API is not guaranteed stable.

## [Unreleased]

## [0.1.0] - 2026-12-08

Initial release preparation. The date above is the planned release date;
publication requires the corresponding Git tag and GitHub Release.

### Added

- Portable ISO C11 core for single-controller HD44780-compatible character
  LCDs, with caller-owned storage and no mandatory HAL or RTOS dependency.
- Compile-time selection of blocking or cooperative non-blocking execution,
  four-bit or eight-bit parallel transport, and optional features.
- Configurable DDRAM geometry, including eight standard display presets and
  explicit split-row mapping for compatible 16x1 modules.
- Initialization, cursor positioning, character and buffer writes, line
  padding, row wrapping, display and entry-mode control, and 5x8 custom glyphs.
- Optional busy-flag polling, backlight control and differential shadow
  framebuffer updates using application-provided memory.
- Modular microsecond time service, bounded internal loops, explicit timeout
  reporting, abort, transport cleanup and recovery.
- Static library CMake build with public configuration propagation and strict
  compiler warnings.
- Deterministic host unit tests for time, parallel transport and controller
  behavior, plus end-to-end integration tests through virtual HD44780 GPIO.
- Standalone CTest build with optional UBSan and ASan+UBSan instrumentation.
- GitHub Actions workflow covering all 48 feature configurations with GCC and
  Clang, representative address-sanitized builds and Cortex-M0 archive builds.
- Runnable blocking and non-blocking virtual-port examples with a standalone
  CMake build and smoke test.
- Cortex-M0 linked-size reference workload and Python benchmark runner,
  producing CSV measurements, ELF files, linker maps and input provenance.
- Architecture, usage, porting, coding guidelines and benchmark documentation.
- MIT licensing for the project, with license notice and README badge.
- Compile-time semantic version macros and a derived version string in
  `src/charlcd_config.h`; CMake derives its project version from the same header.
- Repository ignore rules for generated build and benchmark artifacts.
- CI smoke tests for both example programs with GCC and Clang, all three
  parallel width selections, and optional features collectively off or on.

### Changed

- Reduced blocking request stack overhead by borrowing caller-owned temporary
  request storage ([3a4bce6](https://github.com/sajjadiam/charlcd/commit/3a4bce65515b9d101260d0b1bf936ef9c134dde9)).
- Encoded private parallel actions as 32-bit scalar values to reduce aggregate
  return overhead ([17715ad](https://github.com/sajjadiam/charlcd/commit/17715ad6c42ee1cd91d1b4f3bf8547b9a4bda062)).
- Simplified positive-length DDRAM range validation using exclusive bank
  boundaries ([13b2acf](https://github.com/sajjadiam/charlcd/commit/13b2acfa5fcfbc399c2cc042b012177a6ee34f59)).
- Updated the README to distinguish implemented capabilities from future
  extensions and document reproducible builds and measured memory usage.

### Verification notes

- The linked Cortex-M0 reference workload with Clang 17, -Oz and LTO measures
  2868 bytes for blocking minimal and 3802 bytes for non-blocking minimal.
  Full profiles measure 3820 and 4920 bytes, respectively. These include the
  reference application and virtual port, not a complete target firmware.
- All four reference profiles improved relative to the initial linked baseline.
  Some secondary configurations exhibited flash or stack-frame regressions
  after the parallel action optimization; see [BENCHMARKS.md](docs/BENCHMARKS.md).
- Host tests, sanitizer runs and cross compilation provide software
  verification. Physical LCD validation, target WCET and complete worst-case
  stack bounds remain outstanding.
- The [CI run for the version-synchronized build](https://github.com/sajjadiam/charlcd/actions/runs/48017725798)
  completed all 16 jobs successfully: 98 host unit/integration builds (392 CTest
  executions), 24 example builds and smoke tests, and 48 Cortex-M0 archive
  builds. The 24 example tests bring the CTest total to 416.
- Version macros introduce no mandatory runtime storage. CMake configuration
  rejects missing, duplicate or invalid numeric version definitions.
- I2C/PCF8574, SPI, dual-controller displays and board-specific ports are not
  implemented. Software test results do not imply hardware qualification.

[Commit history on main](https://github.com/sajjadiam/charlcd/commits/main/)
