# CharLCD C11 Coding and Documentation Guidelines

**Scope:** Mandatory rules for portable source files, tests, ports and future contributions. Adapted from [DRV8701_lib coding guidelines](https://github.com/sajjadiam/DRV8701_lib/blob/main/docs/CODING_GUIDELINES.md) (source blob `004592df02aa16ec9c6d84924c13e0c6cdda05c8`).

## 1. Language, portability and quality

- Use ISO C11 (`-std=c11`); no compiler extensions in the portable core.
- Build with `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`; treat warnings as errors in CI. Document narrowly scoped exceptions.
- Use `<stdint.h>`, `<stdbool.h>` and `<stddef.h>` as needed. Use explicitly sized types for controller bytes, addresses and time representations; use `size_t` for object sizes and buffer lengths.
- No heap allocation, recursion, mandatory formatted I/O or logging in the core.
- No hidden global singleton. Mutable device state belongs to an explicit instance. Immutable shared constants are permitted.
- Keep hardware registers, MCU-specific types, HAL, SDK and RTOS dependencies outside the core.
- Avoid undefined behavior, implementation-dependent bitfield layout, unchecked narrowing, implicit signedness changes and unvalidated arithmetic.
- Keep module boundaries practical; do not add speculative abstractions, unused switches or dummy success-returning APIs.

## 2. Naming conventions

| Kind | Convention | Example |
| --- | --- | --- |
| Public functions | `charlcd_` + snake_case | `charlcd_set_cursor()` |
| Private functions | `static` + `charlcd_` + snake_case | `charlcd_map_address()` |
| Types | `charlcd_..._t` | `charlcd_config_t` |
| Enumeration values | `CHARLCD_...` | `CHARLCD_OK` |
| Macros | `CHARLCD_...` | `CHARLCD_MODE` |
| Local variables and fields | snake_case | `row_offset` |
| Header guards | `CHARLCD_<FILE>_H` | `CHARLCD_BUS_H` |

Use names that express the actual operation and state. Distinguish accepted, pending and completed operations; requested, transmitted and known display state. Include units in names, for example `timeout_us` and `length_bytes`. Use rows and columns consistently and document index bases.

## 3. Function formatting

Prefer single-line signatures within 100 columns. If a signature exceeds the limit, use one parameter per line:

```c
charlcd_status_t charlcd_set_cursor(
    charlcd_t *lcd,
    uint8_t row,
    uint8_t column
);
```

Examples in this document illustrate formatting, not a finalized API contract.

- Maximum four parameters per function, including static helpers and port callbacks; prefer one to three.
- Use a cohesive structure for related inputs when necessary; do not conceal unrelated arguments in a catch-all structure.
- Put the opening function brace on a new line. Control-flow opening braces stay on the same line as the statement.
- Use four spaces, no tabs, a final newline and no trailing whitespace.
- Prefer at most 100 columns; justify unavoidable exceptions.
- Use `const` for read-only access and `static` for file-local functions.
- One responsibility per function; target fewer than 40 logical executable lines. Review any function above 60 lines. Do not split cohesive code solely to satisfy a metric.
- Prefer early returns and nesting of at most three levels. Avoid multiple side effects in one expression and clever conditional macros.

## 4. Doxygen in headers

Document every public function, callback typedef, structure, enum and non-obvious macro in its declaring header. Describe purpose, inputs, outputs, return values, preconditions, state changes, side effects, timing, ownership, context restrictions and limitations as applicable.

```c
/** @brief Returns the configured number of display rows. */
uint8_t charlcd_get_rows(const charlcd_t *lcd);
```

- Place Doxygen immediately above declarations in `.h`; do not duplicate it above implementations.
- Use concise one-line comments where adequate, otherwise use multiline blocks with `@brief`, `@param[in]`, `@param[out]`, `@param[in,out]`, `@return` and `@retval`.
- Use `@note`, `@warning`, `@pre` and `@post` when they communicate a meaningful contract.
- Document accepted ranges, time units, indexing, timeout meaning, invalid-state behavior, buffer lifetime and whether success means acceptance or completion.
- Document behavior in each supported execution model and permitted calling contexts. Never imply ISR safety or thread safety without evidence.
- Give every public enum constant a clear meaning; inline `/**< ... */` comments are acceptable.

## 5. Static helpers and C source organization

Each file-local static function in a C source file must have a short purpose comment, normally one line. Explain non-obvious rationale rather than repeating the name. Use concise datasheet section or table references for hardware timing and command encoding.

Follow the source organization convention inherited from DRV8701 and its [AS608 structural reference](https://github.com/sajjadiam/AS608_lib/blob/main/src/as608.c):

- Begin with a short file description and the owning header, then standard-library includes, private constants/types and shared helpers.
- Separate each public API with a numbered section matching its position in the corresponding public header.

```c
/* =========================================================================
 * API 01: charlcd_init
 * ========================================================================= */
```

- Keep API-specific static helpers immediately before their public function, within its section. Place shared helpers before their first use. Avoid unnecessary forward declarations.
- Keep the non-blocking process entry point physically last in its implementation file where practical, after the handlers it uses. Preserve its assigned API number.
- Keep implementations and declarations readable under feature selection. Do not use preprocessor branches to obscure control flow.
- No unimplemented stubs that silently return success.

## 6. Execution models and timing

### 6.1 Shared rules

- Select blocking or cooperative non-blocking execution at compile time. Reject invalid or incompatible configurations at compile time.
- Use common controller command, geometry and validation logic where it does not compromise measured footprint or timing. Avoid forcing the minimal blocking build to retain non-blocking state-machine storage.
- Preserve the documented controller electrical setup, enable pulse, hold and instruction-completion times. Use module-specific timing requirements where stricter.
- Every wait, retry, operation and buffer traversal must have a documented bound or validated length. No indefinite hardware polling.
- Use a coherent monotonic time source. With a 32-bit modular microsecond counter, limit relative intervals to at most half the counter range minus one and document the maximum service gap and clock assumptions.
- Timeout handling must account for arithmetic overflow and stalled or invalid clock behavior. Do not claim a wall-clock bound if a port can violate the clock or callback contract.
- Port callbacks must have documented execution bounds. Keep GPIO and transport timing separate from controller instruction timing.
- A single instance is owned by a serialized application context unless a stronger concurrency contract is explicitly implemented and tested. Volatile alone is not synchronization.
- The display is not a safety function; display activity must not be required for protection or safe shutdown.

### 6.2 Blocking model

- A blocking call completes or returns an error within its documented timing and port assumptions.
- Do not globally disable interrupts for an LCD transaction or delay.
- Do not use MCU-specific delay calls in portable code. Short electrical waits may use a bounded port timing primitive; longer waits may use an application-provided wait/yield mechanism where supported.
- Busy-flag polling must have a finite timeout and a bounded retry policy; no tight indefinite spin. Fixed instruction timing is supported for write-only hardware.
- Validate maximum transfer lengths and use checked timeout arithmetic. Document the worst-case calling-context occupancy, including initialization and clear/home.
- Blocking is not ISR-safe by default and does not guarantee that the main loop continues while a call is active.

### 6.3 Non-blocking model

- No delay loops, sleep, busy waits, blocking transport transactions or hidden waits in start/process paths.
- A successful start accepts work; completion or failure is reported separately. Permit one active public operation per instance unless the architecture is explicitly revised.
- Process performs bounded work; a late service call must never cause an unbounded catch-up loop or violate minimum electrical timing.
- Use deadlines and an application-owned scheduler. No internal FIFO, dispatcher, timer manager, background thread or mandatory RTOS.
- Document the maximum recommended service interval, operation timeout, callback timing assumptions and buffer ownership.
- Any future ISR notification path must be bounded and must not invoke application callbacks or wait for the owner context. Callbacks, if introduced, execute only in their documented context.

## 7. Controller, geometry and error handling

- Validate configuration and arguments at API boundaries, including controller capability, row/column ranges, buffer lengths and bus width. Avoid redundant internal validation unless justified.
- Dimensions alone do not define DDRAM mapping. Validate row mappings, address arithmetic and controller limits. Do not silently accept unsupported dual-controller layouts.
- Distinguish write-only operation from readable transport capabilities. Never attempt busy-flag reads on a write-only port.
- Do not discard errors from hardware operations or convert unsupported features into silent success.
- Use checked arithmetic for lengths, offsets, deadlines and time conversions. No floating-point dependency for integer controller operations.
- Define safe electrical idle and controller synchronization requirements after a partial transfer, timeout or abort. Inhibit normal operations when synchronization is uncertain until explicit recovery succeeds.
- Maintain the distinction between software-requested, successfully transmitted and physically verified display state. Write-only hardware cannot confirm actual visible contents.
- Optional shadow framebuffer state must be updated only for successfully completed operations. Invalidate affected cached state after uncertain writes, abort, reset, recovery or any unsupported out-of-band modification. Do not claim that a cache verifies physical display contents.
- Document invalid inputs, busy state, unsupported capabilities, timeout and recovery behavior in the API contract.

## 8. Memory and performance

- Treat Flash, static RAM, per-instance RAM, stack and execution time as measurable engineering constraints.
- Compile out unused execution models, transports and optional features. Disabled optional features must not retain feature-specific instance storage or executable code in supported linked builds.
- Keep shadow framebuffer disabled by default; no mandatory full-screen copy or internal operation queue. Document buffer ownership and lifetime, especially for asynchronous zero-copy operations.
- Prefer the smallest correct representation with explicit ranges. Measure structure padding and alignment before changing layouts. Do not force packed structs or unaligned accesses without a justified target contract.
- Avoid unnecessary indirection, repeated calculations, duplicated logic and heavyweight library dependencies. Evaluate inlining, lookup tables and function-pointer overhead using measurements; do not assume any is always beneficial.
- Measure a linked representative application, not the size of source files or static archives. Record toolchain version, target, flags, linker script, feature configuration and size methodology.
- Compare size-oriented compiler options, section garbage collection and LTO where supported. Do not impose compiler-specific optimization flags on library consumers.
- Record baseline and candidate Flash, RAM, stack and timing results for meaningful optimization changes. Separate host measurements from target measurements and estimates from verified WCET.
- Never sacrifice controller timing, defined behavior, error visibility or portability merely to reduce bytes. Numerical footprint budgets are not yet established.

## 9. Files and include discipline

- Colocate all portable core C and header files in flat `src/`; no separate `include/` tree.
- Keep test sources, mocks, fixtures and test-specific build files under `tests/`. Include actual production headers rather than duplicating them.
- Optional platform integration belongs under `ports/<platform>/`; examples under `examples/`. Neither is a mandatory core dependency.
- Keep design documents under `docs/` and the project README at repository root.
- Public headers must be self-contained and compile when included alone under supported configurations.
- Use include guards, deterministic initialization and designated initializers where clear.
- Keep private implementation details in C files where possible. Any public instance storage needed for static allocation must be documented and configuration-consistent across translation units.
- Avoid macros that evaluate arguments more than once. Use small typed inline helpers only when justified.

## 10. Verification and review

Every behavioral change requires a matching test. The minimum planned host coverage includes:

- Both execution models, 4-bit and 8-bit transport, read-capable and write-only configurations.
- Initialization, command sequencing, nibble order, GPIO timing and read-direction changes.
- Geometry mappings, invalid dimensions, row boundaries and address arithmetic.
- Busy polling, fixed instruction waits, timeouts, counter wraparound, delayed servicing and port failures.
- Operation lifetime, abort, recovery, synchronization and multi-instance isolation.
- Shadow framebuffer enabled/disabled, unchanged and changed contents, partial writes and cache invalidation.
- Configuration compile matrix, rejected invalid combinations and standalone public header compilation.
- GCC/Clang strict warnings and host sanitizers where supported.
- Representative linked size reports and regression checks for minimal and non-blocking builds.

Use fake clocks, GPIO and controller models for deterministic host tests. Host tests do not establish physical electrical behavior or target WCET. Physical testing is independent of software development: the application owner supplies a direct-interface 16x2 port and records results when available. Do not claim standalone hardware validation until evidence is recorded.

## 11. Pull request checklist

- [ ] ISO C11; strict warnings pass.
- [ ] No function or callback has more than four parameters.
- [ ] Source/header placement, API separators and formatting follow this document.
- [ ] Public declarations have appropriate Doxygen; static helpers have purpose comments.
- [ ] No heap allocation, recursion, unbounded waits or hidden blocking in non-blocking paths.
- [ ] Blocking waits, service work and port assumptions are bounded and documented.
- [ ] Instance ownership, buffer lifetime and configuration consistency are explicit.
- [ ] Hardware errors, timeout and synchronization loss remain observable.
- [ ] Controller geometry and timing follow the applicable datasheet.
- [ ] Disabled features are removed from supported linked builds.
- [ ] Relevant host tests pass; footprint/timing changes are measured where applicable.
- [ ] Hardware validation status and unsupported capabilities are stated accurately.

## References

- [DRV8701_lib coding guidelines](https://github.com/sajjadiam/DRV8701_lib/blob/main/docs/CODING_GUIDELINES.md), source blob `004592df02aa16ec9c6d84924c13e0c6cdda05c8`.
- [ISO C11 public committee draft N1570](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf).
- [Doxygen documentation blocks](https://www.doxygen.nl/manual/docblocks.html).
- Hitachi HD44780U (LCD-II) controller datasheet and applicable module/controller datasheets; cite exact sections in implementation and timing documentation.
- [GCC optimization options](https://gcc.gnu.org/onlinedocs/gcc/Optimize-Options.html).
