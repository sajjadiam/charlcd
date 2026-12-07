# charlcd

A lightweight, modular, hardware-independent C11 library for HD44780-compatible character LCDs in embedded systems.

> **Status:** Initial design and repository setup. The features below are development targets, not implemented or validated capabilities. No release is available yet.

## Project goals

- Minimize linked Flash footprint, static RAM, per-instance RAM and stack usage.
- Provide compile-time selectable blocking and cooperative non-blocking execution models.
- Support different display geometries through configurable dimensions and DDRAM address mapping.
- Keep the portable core independent of any MCU, HAL, SDK or RTOS.
- Support independent LCD instances without dynamic memory allocation.
- Provide explicit error handling, bounded waits and recoverable operation.
- Keep optional features removable at build time.

## Planned feature scope

| Feature | Target |
| --- | --- |
| HD44780 and compatible controllers | v1 |
| Direct parallel 4-bit and 8-bit interfaces | v1 |
| Write-only operation (RW tied low) | v1 |
| Optional busy-flag polling | v1 |
| Configurable display geometry and DDRAM row mapping | v1 |
| Blocking / non-blocking selection | v1 |
| Optional shadow framebuffer (disabled by default) | v1 |
| Custom characters, cursor and display control | v1 |
| PCF8574 I2C expander backend | Future |
| SPI adapter backend | Future |
| Dual-controller modules (e.g. 40x4) | Future |

Initial single-controller geometry targets include 8x1, 8x2, 16x1, 16x2, 16x4, 20x2, 20x4 and 40x2, subject to the actual module's DDRAM mapping and controller limits. Dimensions alone do not identify the memory layout.

## Execution models

**Blocking:** intended for small, resource-constrained applications. Operations finish or return an error within documented bounds. No indefinite polling, global interrupt masking or mandatory platform-specific delay API. A platform wait hook may yield the CPU when appropriate. Blocking calls still occupy the calling context until completion.

**Non-blocking:** intended for cooperative bare-metal and RTOS integration. The application services a bounded state machine using a monotonic time source. No busy waits, internal operation queue or required scheduler dependency. Accepted operations and completed operations are distinct.

Only the selected execution model is built. Shared controller logic should be reused where doing so does not undermine the memory or timing objectives.

## Architecture

```text
Application
    |
CharLCD public API
    |
HD44780 core / selected execution model
    |
Generic bus contract
    |
Parallel backend (4-bit / 8-bit)
    |
Application-provided GPIO and timing port
```

Future transport backends must preserve the timing and error contracts of the selected execution model. The core owns controller commands and display geometry; the backend owns electrical transfer sequencing.

An optional shadow framebuffer keeps track of successfully written characters and permits differential updates instead of rewriting the full display. Its memory and code are excluded when disabled. Loss of synchronization must invalidate the shadow state.

## Memory and performance

Optimization is measurement-driven. The existing character LCD implementation is the baseline for comparison.

- No heap allocation, recursion or mandatory formatted I/O or logging in the core.
- Compile out unused execution models, transports and optional features.
- Evaluate size-oriented optimization and link-time optimization on representative embedded builds.
- Measure linked Flash size, static and per-instance RAM, stack usage, blocking latency, non-blocking service cost and display update time.
- Preserve datasheet timing margins, error handling and portability when optimizing.

No numerical memory or performance targets have been established yet.

## Planned repository layout

```text
src/          Portable C source and headers
ports/        Optional platform adapters
examples/     Integration examples
tests/        Host tests, mocks and fixtures
docs/         Coding guidelines, architecture and roadmap
.github/      CI workflows
README.md     Project overview
```

Source and header files will be colocated in the flat `src/` directory. The layout follows the [DRV8701_lib coding guidelines](https://github.com/sajjadiam/DRV8701_lib/blob/main/docs/CODING_GUIDELINES.md), adapted for character LCDs. The implementation is derived from the author's existing induction-furnace firmware LCD module.

## Verification

Host tests will cover both execution models, geometry and DDRAM mapping, parallel transport, timing, counter wraparound, invalid inputs, timeouts, recovery, multiple instances and optional feature combinations. GCC and Clang builds with strict warnings and sanitizers are planned.

Physical validation is independent of development. The initial hardware target is a 16x2 LCD with a direct parallel interface. The application owner will provide the MCU-specific port and record hardware test results when available. Hardware validation of this standalone library has not been performed.

This library is not a safety function. An application must not depend on LCD availability for protection or safe shutdown.

## References

- Hitachi HD44780U (LCD-II) controller datasheet; module-specific datasheets take precedence where applicable.
- [ISO C11 public committee draft (N1570)](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf).
- [Doxygen documentation conventions](https://www.doxygen.nl/manual/docblocks.html).
- [DRV8701_lib coding guidelines](https://github.com/sajjadiam/DRV8701_lib/blob/main/docs/CODING_GUIDELINES.md).

## License

Not yet specified.
