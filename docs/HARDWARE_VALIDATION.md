# Hardware validation — STM32G0B1

## Status and scope

**PASS — isolated functional hardware-in-the-loop (HIL), 2026-12-08.**

CharLCD v0.1.0 was exercised on a physical STM32G0B1 board with a 16x2
HD44780-compatible display in a standalone human-machine interface (HMI)
test firmware. The motor was physically disconnected; the motor-control
and communication runtimes were inactive. This is functional evidence for
one configuration, not integrated product qualification.

Tested library revision:
[v0.1.0](https://github.com/sajjadiam/charlcd/tree/v0.1.0),
[039ef8dda5976802e5f9687a2e93fb2577b94872](https://github.com/sajjadiam/charlcd/commit/039ef8dda5976802e5f9687a2e93fb2577b94872).
All eight vendored source/header files and the LICENSE in the tested firmware
revision were compared against this upstream commit by Git blob SHA and
matched. The board port and test application were separate from the library.

Evidence provenance: the board owner recorded debugger Watch snapshots
and confirmed physical display behavior and the final command sequence.
The application acceptance record is retained privately. The figures below
are an owner-approved public summary; raw snapshots, private firmware,
board pin mapping and product details are not published. No independent
reproduction, complete target build log or electrical trace is supplied here.

## Configuration

| Item | Tested configuration |
| --- | --- |
| MCU | STM32G0B1 |
| Display | HD44780-compatible, 16 columns x 2 rows, 5x8 font |
| Execution mode | Non-blocking |
| Parallel width | 4 bits |
| Busy flag | Disabled; write-only |
| Backlight control | Disabled |
| Shadow buffer | Enabled; 32 caller-owned bytes |
| In-flight frame | Separate 32-byte application buffer, immutable while borrowed |
| Timebase | TIM6, nominal 1 MHz; 16-bit counter with software overflow extension |
| Live update target | 5 Hz, only when idle; no catch-up |
| Hardware interface | Board-specific GPIO and timer callbacks |
| Owner context | Cooperative main loop; one process step per service iteration |

Build-wide definitions:

```text
CHARLCD_MODE=1
CHARLCD_PARALLEL_WIDTH=4
CHARLCD_ENABLE_BUSY_FLAG=0
CHARLCD_ENABLE_BACKLIGHT=0
CHARLCD_ENABLE_SHADOW_BUFFER=1
```

The application keeps R/W low and performs no LCD reads. The test port used
provisional clock guards of 1600 us (core) and 160 us (parallel); other
timing values used library defaults. The guards assume at most 3% fast clock
error, 1 us quantization and 1 us propagation. These assumptions were not
independently measured. The timebase requires overflow service within one
counter wrap (65.536 ms nominal); debugger halts or prolonged interrupt
masking can invalidate that assumption.

## Functional results

| Scenario | Evidence | Result |
| --- | --- | --- |
| Initialization and two-row pattern | Watch snapshot and owner-confirmed display | PASS |
| Full 32-character frame | 64 data nibbles, 68 E rises; owner-confirmed text | PASS |
| Repeat unchanged frame | Owner confirmed expected zero data nibbles and correct text; no separate snapshot | PASS (owner report) |
| Live updates concurrent with rotary, key and buzzer | Watch snapshots and owner-confirmed behavior | PASS |
| Clear, pattern rewrite and home | Owner confirmed final command sequence | PASS (owner report) |
| Custom CGRAM glyph and display | Owner confirmed final command sequence | PASS (owner report) |
| Explicit recovery and pattern rewrite | Owner confirmed final command sequence | PASS (owner report) |
| Invalid application mailbox request | Owner confirmed final command sequence | PASS (owner report) |

The invalid request is a test-application mailbox operation, not an
exhaustive public API error test. Explicit recovery was exercised manually;
this is not evidence of recovery from all possible injected faults.

## Observed target diagnostics

| Diagnostic | Value | Context |
| --- | ---: | --- |
| Initialization elapsed | 87,215 us | Startup snapshot |
| Full-frame elapsed | 122,288 us | Startup snapshot |
| Completed operations | 852 | Live snapshot |
| Completed frame operations | 851 | Live snapshot; includes unchanged frames |
| Process calls | 56,274 | Live snapshot |
| Failed operations | 0 | Live snapshot |
| Invalid port callbacks | 0 | Live snapshot |
| Maximum observed process-service duration | 53 us | Live snapshot |
| Maximum observed service gap | 92 us | Live snapshot |
| Last frame operation elapsed | 1,081 us | Live snapshot; zero data nibbles and E rises |

Elapsed times are derived from the nominal MCU timer, not an independent
calibrated measurement. They describe this test workload and instrumentation,
not worst-case execution time (WCET), guaranteed latency or a benchmark
against another LCD driver. The application and LCD Watch snapshots need
not represent exactly the same sampling instant.

## Shadow-buffer workload observation

The live snapshot recorded 851 completed frame operations and a cumulative
222 software-counted data nibbles. As a reference, if every completed frame
operation transferred all 32 visible character bytes in four-bit mode, its
data-only transfer count would be:

```text
851 x 32 x 2 = 54,464 data nibbles
1 - 222 / 54,464 = approximately 99.59% fewer data nibbles
```

This is a workload-specific comparison with a hypothetical full-frame
rewrite, not an independently executed shadow-disabled control run.
The numerator is a cumulative port counter, not a separately isolated
per-frame measurement; the denominator is a calculated reference. Command
nibbles, enable transitions, service calls and CPU utilization are not
represented by this ratio. The write-only shadow reflects the driver's
software state, not physical display readback.

## Remaining qualification gates

- Electrical verification: actual module input thresholds, power/reset
  behavior, R/W and E bias, signal levels, pulse widths and setup/hold times.
- Independent timer calibration, interrupt service latency, worst-case
  service gap and stack high-water measurements.
- Complete target build log and linked-resource report for this firmware.
- Integrated motor-control and communication workload, resource ownership,
  active power-stage EMI and supply disturbance tests.
- Physical transfer-fault injection and recovery coverage.
- Other display geometries, eight-bit mode, blocking mode, busy-flag
  reads and backlight control have no physical evidence from this session.

This report does not qualify CharLCD as a safety function or a
production-ready motor-control component. Keep protection and precision
control independent of the display. See [PORTING](PORTING.md) and
[USAGE](USAGE.md) for the integration contracts and
[BENCHMARKS](BENCHMARKS.md) for the separate linked-size reference results.
