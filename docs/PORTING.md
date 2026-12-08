# Porting CharLCD to a microcontroller

This guide defines the application-owned direct GPIO and time port. No MCU
driver, register mapping or board-specific delay implementation is supplied.
The public contracts in [charlcd_parallel.h](../src/charlcd_parallel.h) and
[charlcd_time.h](../src/charlcd_time.h) are authoritative. See
[USAGE.md](USAGE.md) for binding and application examples.

## 1. Select the electrical interface

Start with a single-controller 16x2 module, four-bit parallel and RW tied
low. Use the module's actual datasheet for connector pin numbers, supply,
contrast, logic thresholds, current ratings, DDRAM geometry and timing.
The HD44780U controller datasheet is not a connector specification for
every compatible module.

| Logical signal | ID | Four-bit | Eight-bit | Direction |
| --- | ---: | --- | --- | --- |
| CHARLCD_PARALLEL_D0..D3 | 0..3 | Unused | Required | Output or bidirectional |
| CHARLCD_PARALLEL_D4..D7 | 4..7 | Required | Required | Output or bidirectional |
| CHARLCD_PARALLEL_RS | 8 | Required | Required | Output |
| CHARLCD_PARALLEL_E | 9 | Required | Required | Output |
| CHARLCD_PARALLEL_RW | 10 | Optional | Optional | Output |
| CHARLCD_PARALLEL_BL | 11 | Optional | Optional | Output |

IDs are logical indexes, not physical GPIO numbers or bit masks.
Use unique physical pin assignments. Unused data pins follow the module
manufacturer's wiring instructions. With RW unavailable, tie the module RW
input low externally; do not leave it floating. Enable and RW must be held
low before MCU GPIO configuration and during resets. Use suitable external
biasing where required, taking account of leakage, internal pulls, power
sequencing and driver load.

Check both directions of logic compatibility. For MCU-to-LCD signals, the
guaranteed MCU VOH/VOL must satisfy LCD VIH/VIL over supply, load and
temperature with margin. For LCD-to-MCU reads, check MCU input thresholds,
absolute maximum voltage, injection-current limits and whether the specific
pin is voltage tolerant in its actual mode and power state. Do not infer
compatibility from nominal 3.3 V and 5 V supply values alone.

If necessary, add appropriate level translation and control its direction,
output enable and power-off behavior within the port contract. Do not use
an open-drain or automatic bidirectional translator without checking the
push-pull bus behavior and timing. Ensure there is no back-powering through
I/O when either device is unpowered. Check ground reference, decoupling,
contrast voltage and backlight current separately. The BL signal controls
an external circuit; it is not an LED current source.

## 2. Required port interface

The following declarations are application functions to implement, not
library-provided symbols:

```c
#include "charlcd_parallel.h"
#include "charlcd_time.h"

charlcd_time_us_t board_lcd_now(void *context);
charlcd_status_t board_lcd_write(
    void *context,
    charlcd_parallel_signal_t signal,
    bool level
);
charlcd_status_t board_lcd_mode(
    void *context,
    charlcd_parallel_signal_t signal,
    bool output
);

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
charlcd_status_t board_lcd_wait(void *context, charlcd_time_us_t interval_us);
#endif

#if CHARLCD_ENABLE_BUSY_FLAG
charlcd_status_t board_lcd_read(
    void *context,
    charlcd_parallel_signal_t signal,
    bool *level
);
#endif
```

The time and GPIO contexts may be different, or null for stateless callbacks.
They must stay valid for the bound instance lifetime. The read callback is
required only when the instance advertises RW availability. In a write-only
instance the backend never accesses RW or calls read.

The application owns the pin map, clocks, peripheral initialization and
resource arbitration. The library owns nibble ordering, Enable strobes,
direction-change sequencing and controller policy. Do not duplicate those
sequences inside callbacks. Each GPIO callback performs one bounded action
on the selected signal; no hidden delays, polling loops, asynchronous
completion or re-entry into CharLCD.

### Write / preload

- Set or clear the requested electrical output latch, even if the GPIO is
  currently an input. Do not enable its driver in write().
- Prefer atomic peripheral set/reset registers where available to avoid
  corrupting other outputs on the same GPIO port.
- Return OK only when the requested action has completed. Account for
  peripheral write buffering and external translation propagation; verify
  the particular MCU's ordering/completion requirements.
- No generic memory barrier alone guarantees that an external pin has
  reached a valid voltage. Measure or bound the physical propagation.

### Direction change

- output=true enables the already preloaded latch without an unwanted pulse.
- output=false releases the MCU driver before returning OK.
- Disable inappropriate pulls when releasing a bidirectional data pin.
  Configure output type, slew, drive strength and mux according to the board.
- Protect shared direction-register read/modify/write operations against
  other owners. Atomic output latch updates do not make mode-register
  updates atomic. Prefer exclusive ownership; do not mask interrupts for
  an entire LCD transaction or delay.

### Read and errors

Read the physical input register, not the output latch. Write the sampled
level to *level only on success. A read may occur on each of the active data
pins while E is high. The backend assembles the status byte itself.

Return CHARLCD_STATUS_OK, CHARLCD_STATUS_TIMEOUT or CHARLCD_STATUS_IO_ERROR
as applicable. GPIO callbacks are immediate, so BUSY is not a valid success
or pending result. The backend normalizes unsupported callback statuses to
IO_ERROR. Do not return OK after a failed or incomplete action. A direct
register write without physical feedback cannot prove the LCD is connected.

### STM32 implementation note (illustrative, not a supplied port)

For STM32 families that implement the conventional GPIO registers, GPIOx_BSRR
allows bitwise set/reset of the output latch without a read/modify/write of
ODR; IDR supplies input state. Preload the latch before changing MODER to an
output. Check the exact family reference manual and datasheet for register
layout, clock enable ordering, electrical limits and shared-register access.
Older families can have different GPIO configuration registers. See ST AN4899.
No STM32 pin map, timer selection or HAL dependency is imposed by CharLCD.

## 3. Microsecond clock

Both core and backend must use the same coherent monotonic uint32_t clock
domain. Its unit is one nominal microsecond and it wraps modulo 2^32.
A 32-bit timer running at 1 MHz with maximum auto-reload is a convenient
implementation when available. Derive the timer input clock from the actual
clock tree, including bus prescalers and timer multipliers; do not substitute
the CPU frequency blindly.

For a timer with a conventional PSC divider, an exact nominal 1 MHz tick
requires f_timer / (PSC + 1) = 1000000. If that division is not integral, use
a correctly scaled extended counter with bounded rounding, or another
timebase. Do not truncate a short wrapping raw timer to a microsecond value
without extending its epoch first.

On a narrower timer, ensure a coherent extended read across rollover and
account for overflow flags that may be pending before their interrupt is
serviced. The design must not lose wraps when interrupts are delayed.
For example, a 16-bit 1 MHz timer wraps every 65.536 ms. Prove the overflow
accounting and maximum service latency for that design. A 64-bit software
counter must not be read torn on a narrower MCU.

Do not reset, pause or reconfigure the clock during accepted work. Check
sleep modes, debugger halts, clock switching and timer ownership. If the
clock is discontinuous, restore a valid clock and establish safe idle
through abort/recovery; do not resume stale pending deadlines. A stopped
clock cannot prove elapsed wall time. The owner needs a separate fault
detection policy if clock loss matters to its application.

The library's maximum unambiguous deadline interval is 2147483647 us.
Retire pending deadlines within their half-range contract. A full 32-bit
wrap is about 71.58 minutes; half-range is about 35.79 minutes. This is a
mathematical ordering limit, not a recommended process service period.

## 4. Derive a conservative clock guard

The non-blocking core and parallel configuration each have clock_guard_us.
Minimum waits use the requested interval plus this guard. The default 2 us
is a starting value, not a universal bound.

For an engineering bound, assume:

- T: required minimum real delay in microseconds.
- p: maximum additional physical propagation/settling after the reference
  timestamp, in real microseconds, not already included in T.
- epsilon: maximum fractional fast-clock error, e.g. 100 ppm = 0.0001.
- q: maximum positive error in the measured timestamp difference caused by
  quantization, conversion and sampling uncertainty, in nominal microseconds.

Then a sufficient condition for the scheduled nominal interval is

    T + guard >= (1 + epsilon) * (T + p) + q

or

    guard >= ceil(epsilon * T + (1 + epsilon) * p + q).

This follows from the upper bound on reported elapsed time
(1 + epsilon) * real_elapsed + q. Use bounds from the actual hardware;
do not apply the formula with unjustified oscillator or propagation values.
Do not double-count margins already included in the requested interval.

Example only: for T=50000 us, epsilon=100 ppm, q=1 us and p=0.5 us,
the calculated guard is ceil(6.50005)=7 us. The same assumptions for
a 5000 us bootstrap delay give ceil(2.00005)=3 us. A single guard in each
layer must cover the longest relevant minimum wait and its worst errors.
The default 2 us is insufficient to guarantee the first example's full
configured interval under those assumptions.

A validated guard must fit its uint16_t field, be nonzero, and keep each
combined deadline interval within the half-range. Timeout budgets need
separate latency/error margins; the library does not add the guard to
those budgets. Increasing a minimum wait may require increasing budgets.
The blocking wait callback must incorporate its own timing margin.

## 5. Bounded blocking wait

In blocking mode wait_us must return success only after at least the
requested real interval has elapsed. It must return a terminal failure
if it cannot ensure that minimum or if the timing service fails.
For zero delay, immediate success is valid.

Use a hardware timer/compare event, or an appropriately bounded polling
implementation. An RTOS sleep may handle long waits if its earliest
possible return is accounted for; verify the remaining time or use a
conservative tick rounding policy. A millisecond delay primitive is not
a suitable sole implementation for short microsecond phases.

A loop that only checks elapsed ticks is not bounded if the clock stalls.
Use an independent timeout source or a finite iteration budget with a
documented upper execution-time bound under the actual scheduling and
CPU assumptions. Never return OK merely because that budget expired.
If interrupted scheduling has no finite bound, do not claim a hard
wall-clock guarantee for the callback. Keep interrupts enabled during
waits and avoid globally blocking unrelated tasks.

Document minimum delay error, maximum wait overshoot, timeout mechanism,
clock failure behavior, whether longer waits yield, and scheduling/interrupt
assumptions. The core cannot preempt a synchronous callback or protect
the application from a defective port. A blocking call occupies its caller
until completion; use non-blocking mode for a cooperative fast control loop.

## 6. Electrical timing qualification

The following original-controller timing limits are from HD44780U Rev. 0.0,
pp. 49 and 52, at the specified supply/temperature conditions. Values are
in nanoseconds. Compatible modules may impose different limits.

| Parameter | 2.7-4.5 V | 4.5-5.5 V |
| --- | ---: | ---: |
| E cycle min | 1000 | 500 |
| E high min | 450 | 230 |
| RS/RW setup min | 60 | 40 |
| RS/RW hold min | 20 | 10 |
| Write data setup min | 195 | 80 |
| Write data hold min | 10 | 10 |
| Read data valid delay max | 360 | 160 |
| Read data hold min | 5 | 5 |
| E rise/fall max | 25 | 20 |

The parallel defaults request 1 us each for setup, E high and hold,
5 ms for the first bootstrap gap, 150 us for subsequent bootstrap gaps,
and 1 us for RW-low turnaround (if enabled). The core defaults request
50 ms power-on, 70 us normal execution and 2500 us Clear/Home.
Check actual module timing and oscillator conditions before use.
The 1 us turnaround is a library margin, not a specified universal maximum
LCD driver release time. Verify translator and controller release behavior.

Four-bit writes use high nibble then low nibble, with RS and RW stable.
Data must be valid before E falls and remain stable during hold. The
backend establishes data before E rises as an additional margin.
For reads, release all active MCU data drivers before RW rises; then
sample after the required E-to-data-valid interval and while E is high.
Read both nibbles of a four-bit status byte. Lower E, observe hold,
lower RW, observe turnaround and only then enable MCU data drivers.

Use an oscilloscope for voltage levels, overshoot, ringing and rise/fall
measurements; a logic analyzer alone does not qualify analog signal
integrity or contention. Choose probe loading and acquisition bandwidth
appropriate for the nanosecond edges. Measure at the LCD connector or
controller-side interface, not just at an MCU register or test GPIO.
Use a logic analyzer for protocol, ordering and longer timing intervals.
An instrument's resolution and accuracy must be small relative to the
margin being verified.

## 7. Non-blocking service cadence

One parallel process call invokes at most one GPIO callback, and wait
transitions and core phases require additional service calls. The service
interval affects the byte timeout even when each GPIO callback is fast.
Do not assume one call transfers a byte or a nibble.

Measure, for each enabled operation and actual scheduler, the number of
service calls N, their maximum inter-start interval P (including jitter),
and start-to-terminal latency. A conservative scheduling contribution can
be estimated as N * P for a proven upper bound on N and P. Add any
independent minimum waits or asynchronous completion latency not already
included in that bound, plus relevant start/finish overhead. Avoid
double-counting waits already covered by N and P. N itself depends on
cadence and wait-phase behavior; do not treat an observed mean as a bound.

Select a service cadence and validate the per-byte, whole-operation,
initialization and cleanup budgets under worst intended load. The default
10 ms per-byte budget may fail with a slow periodic task. Do not solve that
problem by reducing electrical minimum delays. A numeric configuration
check is not evidence that the actual scheduler meets its deadlines.

## 8. Bring-up and failure handling

1. Confirm power, contrast, level compatibility and initial E/RW low.
2. Initialize the GPIO/timer resources and ensure the pin map is unique.
3. Build the minimal four-bit write-only profile. Configure default timing,
   then increase it if the actual module or clock demands it.
4. Bind the parallel and controller instances. Call init; service it to
   completion in non-blocking mode.
5. Write known distinct strings at (0,0) and (1,0) on a 16x2 module.
6. Verify clear, home, cursor positioning and an asymmetric 5x8 glyph.
7. Test non-blocking with realistic scheduler load and counter rollover.
8. Enable RW, backlight or shadow individually only if needed. Rebuild all
   dependent units with matching compile-time configuration.

On a failed operation, inspect the terminal status and controller state.
Safe idle cleanup attempts to lower E/RW and release RS/data. A failed
callback can prevent that state; hardware must not assume successful
electrical release when IO_ERROR is returned. If necessary isolate the
bus or establish board-level safe idle before retrying. Backlight is not
a power or safety indicator.

A disconnected write-only LCD may still produce successful statuses because
GPIO callbacks can succeed. Use independent observation or diagnostic
feedback when physical display operation matters. Do not inject a fault by
shorting GPIO outputs, exceeding absolute maximum voltage, or deliberately
creating bus contention. Simulate callback failures or use a controlled
fault fixture with safe electrical limits.

Recovery is explicit, clears DDRAM and reapplies configured settings. Custom
characters and application content may need restoring. Do not automatically
retry indefinitely. This display library is not a machine protection mechanism.

## 9. Target verification record

The following checklist is for the board owner. Items are not marked passed
until tested on the actual hardware.

| Check | Evidence / result |
| --- | --- |
| Power-on and reset pin states | Scope trace; E/RW low |
| Logic voltage margins and power sequencing | Datasheet calculation and measurement |
| GPIO preload and direction change | No unwanted E pulse or driven-bus overlap |
| 4-bit bootstrap | 3, 3, 3, 2 nibble sequence and required gaps |
| 8-bit bootstrap (if used) | 30, 30, 30 hex bytes and required gaps |
| Bus timing | Minimum setup, high, hold and cycle; maximum edge times |
| Read path (if used) | Both status nibbles; release and turnaround |
| Clock | Resolution, accuracy, rollover and discontinuity handling |
| Blocking wait | Minimum actual delay, overshoot and bounded failure |
| Non-blocking | Maximum service gap, byte/init/cleanup latency under load |
| Display behavior | Row mapping, clear/home, text and glyphs |
| Shadow (if used) | Actual displayed changes and recovery/full refresh |
| Backlight (if used) | Polarity and external current limits |
| Fault handling | Timeout, abort, cleanup failure, explicit recovery |
| Resource usage | Linked ELF/map, stack analysis and observed execution time |

Record the exact Git revision, module part/controller, MCU and board revision,
pin map and schematic revision, supply and logic levels, clock source and
frequency, compiler/version/flags, execution model, all feature selections,
timing values and guard derivation, instrument settings, test conditions
and trace filenames. State which cases were not tested. Host tests and
linked-size benchmarks are not substitutes for this record.

## References

- [Hitachi HD44780U, ADE-207-272(Z), Rev. 0.0](https://cdn.sparkfun.com/assets/9/5/f/7/b/HD44780.pdf),
  initialization by instruction and AC timing pp. 49, 52.
- [ST AN4899: STM32 GPIO hardware settings](https://www.st.com/resource/en/application_note/dm00315319-stm32-gpio-configuration-for-hardware-settings-and-lowpower-consumption-stmicroelectronics.pdf).
  Use the actual MCU reference manual/datasheet for register and electrical details.
- [Architecture](ARCHITECTURE.md)
- [Usage](USAGE.md)
- [Benchmark method and limitations](BENCHMARKS.md)
- [Virtual GPIO integration tests](../tests/test_charlcd_integration.c)
