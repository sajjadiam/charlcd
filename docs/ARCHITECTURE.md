# CharLCD architecture

This document describes the implemented single-controller architecture, not a
proposal for future features. The production baseline is
[13b2acf](https://github.com/sajjadiam/charlcd/commit/13b2acfa5fcfbc399c2cc042b012177a6ee34f59).
Public declarations and their contracts in the headers take precedence over
this architectural overview.

## 1. Scope and design constraints

CharLCD is a portable ISO C11 library for HD44780-compatible character LCDs.
It supports direct four-bit and eight-bit parallel transport, configurable
single-controller DDRAM geometry, and two mutually exclusive execution models.
Busy-flag polling, backlight control and differential framebuffer updates are
optional build features. There is no heap, internal request queue, mandatory
HAL, RTOS, logging service or mutable global singleton in production code.

The library does not implement a safety function. An application must not
depend on display availability for equipment protection or safe shutdown.

## 2. Layer boundaries

```text
Application / serialized owner
             |
       charlcd.h
             |
       charlcd.c
   validation / command planner
   controller execution policy
             |
       charlcd_bus.h
   immutable operations table
             |
   charlcd_parallel.h / .c
   electrical action planner
   selected transfer executor
             |
    Application GPIO port
             |
        LCD controller

charlcd_time.h: shared monotonic time service used by core and backend
charlcd_config.h: build-wide feature selection
charlcd_types.h: compact public types and geometry
```

| Layer | Owns | Does not own |
| --- | --- | --- |
| Application | Storage, serialization, clock, service cadence, physical resources | Internal FSM fields |
| Core | Commands, geometry, address tracking, controller waits, operation budgets, recovery and shadow | Pin mapping or electrical GPIO sequencing |
| Bus | Transfer interface, callback/result semantics and transport capabilities | Controller instruction policy |
| Parallel | GPIO sequencing, raw bootstrap, setup/high/hold timing, bus direction and safe-idle attempts | Busy polling policy or logical display layout |
| Port | Pin mapping, voltage compatibility, hardware clocks, immediate GPIO access and bounded waits | DDRAM/CGRAM interpretation |

The core and parallel backend each have a shared action planner and distinct
blocking/non-blocking executors. The core planner returns a small three-byte
action record. The parallel planner returns a private 32-bit action word.
These representations are implementation details, not serialized formats or
public ABI guarantees.

## 3. Build configuration and ABI

| Definition | Values | Default |
| --- | --- | --- |
| CHARLCD_MODE | 0 blocking, 1 non-blocking | 0 |
| CHARLCD_PARALLEL_WIDTH | 4, 8, 12 (both) | 4 |
| CHARLCD_ENABLE_BUSY_FLAG | 0 or 1 | 0 |
| CHARLCD_ENABLE_BACKLIGHT | 0 or 1 | 0 |
| CHARLCD_ENABLE_SHADOW_BUFFER | 0 or 1 | 0 |

All translation units, including the application and any independently compiled
port, must agree on these definitions. They affect declarations, callback
tables and instance layouts. CMake propagates them through PUBLIC compile
definitions when linking to the charlcd::charlcd target. Manual builds must
enforce the same agreement themselves.

The CMake mode values are BLOCKING and NON_BLOCKING; the width values are
4, 8 and BOTH. Optional CMake features use ON/OFF. Runtime configuration does
not change execution model. A build with BOTH permits per-instance selection
of controller width.

Compiling a feature in does not require every instance to use it. Busy reads
require backend read capability and core use_busy_flag; otherwise the core
uses fixed waits. Backlight availability and polarity belong to the backend.
A shadow-enabled build can omit the shadow array for individual instances.

## 4. Storage, ownership and concurrency

The application allocates the time descriptor, parallel configuration, parallel
instance, bus descriptor, controller configuration and controller instance.
Configurations are borrowed through const pointers rather than copied.
The application may place immutable descriptors and operation tables in
read-only memory when its toolchain and linker permit.

Creation order:

1. Prepare GPIO/time callbacks and their contexts.
2. Populate parallel configuration and call charlcd_parallel_create().
3. Populate controller configuration with the resulting bus and shared time.
4. Call charlcd_create(), then request charlcd_init().
5. In non-blocking mode, service the accepted initialization until terminal.

Both creation functions validate configuration without touching hardware.
Invalid configuration leaves their output objects unchanged. Creation is not
a way to reset or replace an already bound active instance.

All referenced objects must remain valid, unmoved and unchanged (except
application-owned mutable contexts and shadow data managed by the library)
while in use. Storage must not overlap. The application must enforce resource
uniqueness, valid lifetimes, actual physical pin mapping and a common time
domain; creation cannot prove these properties.

Each instance has one serialized owner. Independent instances are supported
with independent mutable state and properly arbitrated physical resources.
There is no internal mutex, atomic synchronization or ISR-safe API.
Do not access a live instance or its shadow storage concurrently, including
from interrupts, nor re-enter the library from a callback.

Blocking requests use caller-owned temporary request storage. Non-blocking
requests retain progress in charlcd_t and transfer state in charlcd_parallel_t.
Text and frame buffers are borrowed until a terminal result or acceptance of
a preempting abort; their contents must remain unchanged. Eight-byte custom
glyphs are copied before an asynchronous request returns. Scalar arguments are
copied by value. Data is byte-oriented and length-bounded, not Unicode text
and not implicitly NUL-terminated.

## 5. Execution models

### Blocking

A successful operation return means completion. The core executes a bounded
planner loop (256 iterations maximum), and the parallel backend executes
finite electrical sequences (128 action slots maximum per sequence).
Busy polling is limited to 4096 iterations in addition to the time budgets.

The port provides wait_us, which must either guarantee the requested real
minimum interval or report a terminal failure. A stalled clock must not trap
the port in an unbounded wait. Longer waits may yield or sleep if appropriate,
but the calling context is occupied until completion. The library does not
globally mask interrupts. The configured budgets do not preempt callbacks;
wall-clock latency depends on the port's own bounds and cleanup cost.

### Non-blocking

A successful request return means acceptance, not completion. Creation,
configuration helpers and queries remain synchronous. The owner calls
charlcd_process() regularly until it stops returning BUSY. A new normal
request while an operation is active is rejected with BUSY; there is no queue.
The explicit abort request may preempt active work and replaces the retained
operation identity. Do not expect a separate completion event for the old
request.

The following diagram groups the actual core phases:

```mermaid
flowchart TD
    P[PLAN] -->|Lifecycle action| CS[CONTROL_START]
    CS --> CP[CONTROL_PROCESS]
    CP -->|Complete| P
    P -->|Power wait| PW[POWER_WAIT]
    PW -->|Elapsed| P
    P -->|Byte| WS[WRITE_START]
    WS --> WP[WRITE_PROCESS]
    WP -->|Fixed timing| FW[FIXED_WAIT]
    WP -->|Busy polling enabled| BS[BF_START]
    BS --> BP[BF_PROCESS]
    BP --> BR[BF_RESULT]
    BR -->|Busy| BW[BF_WAIT]
    BW -->|Elapsed| BS
    BR -->|Ready| PA[POST_BF]
    FW -->|Byte complete| P
    PA -->|Byte complete| P
    P -->|Done| OK[Terminal success]
```

BUSY phases remain pending as necessary; the diagram omits self-transitions.
An error or timeout enters a separate cleanup path described below.
The parallel backend advances at most one action or wait transition per
process call, with at most one GPIO callback. The core invokes at most one
bus operation callback in a service call; planning and cache bookkeeping can
also run in that call. Work is bounded by the implementation's small finite
geometry and sequence limits, not by an established target cycle count.
No catch-up loop or intentional delay is used in non-blocking process calls.

Use charlcd_is_busy(), charlcd_get_operation(), charlcd_get_operation_state()
and charlcd_get_last_status() to observe retained progress/results. An idle
process call returns OK; it is not a replay of a prior failure.

## 6. Transport and electrical sequencing

The immutable charlcd_bus_ops_t table and mutable context bind the selected
backend to the core. Mandatory operations cover initialization, abort,
deinitialization, raw bootstrap and byte writes. Non-blocking builds also
require process. Optional read callbacks must be paired in asynchronous
builds; backlight is independent.

A transport byte completion includes electrical hold, not execution of the
instruction inside the LCD. The core supplies the subsequent fixed wait or
busy polling. A successful asynchronous start must be followed by process
even if a backend can finish immediately. BUSY from start means not accepted;
BUSY from process means pending. Read result access does not initiate I/O.

For direct GPIO, RS selects command/data. Four-bit transfers use D4..D7 and
send the high nibble first; eight-bit transfers use D0..D7. Each transfer
establishes data and control, waits setup, raises E, waits high time, lowers E
and observes hold. Status reads release data drivers before raising RW and
sample while E is high; in four-bit mode both nibbles are read. RW is lowered
and the turnaround interval is observed before driving data outputs again.

The GPIO port's write callback must preload an input latch without enabling
its driver. set_mode must enable a preloaded output without glitches or
release a driver before returning success. Successful writes must reflect
completed physical output changes. Callbacks must be immediate and bounded.

If RW is unavailable, the board must hold it low externally. Board design
must ensure E and any RW input are held low before GPIO initialization.
The port must verify logic thresholds, level shifting, contention avoidance,
rise/fall times and propagation delay. Backlight drive circuitry is external
to the library; logical polarity is configurable.

## 7. Timing and clock model

All time values are microseconds. The clock is a coherent, monotonic uint32_t
counter modulo 2^32. Maximum unambiguous deadline interval is 0x7fffffff us.
The clock wraps after approximately 71.58 minutes; half-range is approximately
35.79 minutes. Service pending work within the documented half-range.
A stopped or discontinuous clock cannot prove a real-time timeout; the owner
must invalidate/recover rather than resume stale timing state.

Minimum-delay deadlines use a fresh timestamp after the relevant physical
event, not a stale process-entry sample. Non-blocking minimum waits include
the configured clock_guard_us. The port must validate this margin against
clock quantization, fast-clock error, resolution and propagation delays;
the default 2 us is not a universal bound. Timeout budgets do not receive
this minimum-delay margin.

| Controller policy | Default (us) |
| --- | ---: |
| Power-on before raw bootstrap | 50000 |
| Normal instruction/data execution | 70 |
| Clear/Home | 2500 |
| Busy poll spacing | 50 |
| Post-BF address update | 10 |
| Per-byte budget | 10000 |
| Normal operation budget | 1000000 |
| Initialization/recovery budget | 500000 |
| Non-blocking cleanup budget | 100000 |

| Parallel policy | Default (us) |
| --- | ---: |
| Setup | 1 |
| Enable high | 1 |
| Hold | 1 |
| First bootstrap wait | 5000 |
| Later bootstrap wait | 150 |
| Read-to-write turnaround | 1 |

The timing policy is based on the HD44780U instruction table, address-counter
update and electrical specifications. The normal and Clear/Home waits account
for the assumed 190 kHz minimum internal oscillator under specified datasheet
conditions, instead of using the 270 kHz table values directly. Other module
controllers, external oscillator rates and electrical paths can require
longer waits. Check the actual module datasheet.

The entire initialization sequence uses fixed waits, even when busy polling
is enabled. After initialization, a readable backend may supply one status
byte per poll; the core checks bit 7 and adds an address-update delay after
the busy flag clears. The address counter is tracked in software, not
reconciled against the status register.

In non-blocking mode the service period, GPIO callback count, scheduler jitter
and time-source overhead all contribute to latency. A configuration that
passes numeric validation can still time out if the owner services it too
slowly. Do not interpret one microsecond of requested delay as one process
call or use the byte budget as a measured WCET.

## 8. Initialization, lifecycle and recovery

Initialization sequence:

1. Establish transport safe idle.
2. Wait for power-on settling (power must already be valid).
3. Raw bootstrap: 0x3, 0x3, 0x3, 0x2 nibbles for four-bit operation;
   0x30, 0x30, 0x30 bytes for eight-bit operation.
4. Function Set for configured width, internal line mode and font.
5. Display off, Clear, configured Entry Mode, configured Display Control.
6. Set DDRAM address to the first logical cell and publish READY.

Controller state is separate from asynchronous operation state.

| Controller state | Meaning |
| --- | --- |
| UNCONFIGURED | Zero-initialized, not created |
| UNINITIALIZED | Bound, not synchronized |
| READY | Synchronized and eligible for normal requests when idle |
| DISABLED | Normal work intentionally disabled |
| RECOVERY_REQUIRED | Controller synchronization no longer trusted |
| DEINITIALIZED | Transport released |
| ERROR | Cleanup failed or safe idle could not be established |

```mermaid
flowchart TD
    U[UNINITIALIZED] -->|Successful init| R[READY]
    D[DEINITIALIZED] -->|Successful init| R
    R -->|Disable| X[DISABLED]
    R -->|Deinit| D
    R -->|Abort or failed operation with successful cleanup| Q[RECOVERY_REQUIRED]
    R -->|Cleanup failure| E[ERROR]
    X -->|Successful recovery| R
    Q -->|Successful recovery| R
    E -->|Successful recovery| R
```

This is a representative lifecycle, not an exhaustive transition table.
Recovery is explicit and allowed on a created idle instance. It first aborts
the transport, then repeats full initialization. It clears DDRAM and reapplies
initial display settings; custom glyph retention is not guaranteed. Parallel
initialization also reapplies the configured initial backlight state.

On an accepted-operation failure, the core invalidates software cache flags
and attempts safe idle. Blocking performs a bounded abort callback; the
non-blocking path has CLEAN_START and CLEAN_PROCESS with a separate deadline.
Successful cleanup preserves the original terminal error and leaves
RECOVERY_REQUIRED. Failed cleanup reports IO_ERROR and leaves ERROR.
A preempting abort also requires recovery before normal work can resume.

The direct backend lowers E/RW where available and releases data/RS outputs
on abort/deinit, with required hold/turnaround waits. It does not intentionally
change backlight during these operations. Safe idle is an attempted electrical
condition, not evidence that the controller's nibble or address state is
synchronized. A failed port callback can prevent safe idle; software cannot
guarantee the physical pin state in that case.

## 9. Geometry, address tracking and custom characters

One controller is limited to 80 visible cells, up to 40 columns and four
logical rows. Internal line mode is independent of the visible row count.
N=0 permits one unsplit row in [0x00, 0x50); N=1 uses banks
[0x00, 0x28) and [0x40, 0x68). Each active segment must fit inside one bank,
and active ranges may not overlap. Unused offsets must be zero.

| Preset | Internal mode | Row starts (hex) |
| --- | --- | --- |
| 8x1, 16x1 | N=0 | 00 |
| 8x2, 16x2, 20x2, 40x2 | N=1 | 00, 40 |
| 16x4 | N=1 | 00, 40, 10, 50 |
| 20x4 | N=1 | 00, 40, 14, 54 |

A split 16x1 module may instead require N=1, split_column=8 and
row_offsets={0x00, 0x40, 0, 0}. This is an explicit geometry, not the
16x1 default preset. Module-specific mapping takes precedence.

The core translates row-major cells into physical DDRAM addresses and
inserts address commands when sequential addressing would leave the
logical range. Single-byte writes follow the hardware increment/decrement
counter; buffer/line/wrap writes require increment and no autoscroll.
A line write pads the remaining logical row; wrap continues to subsequent
logical rows without wrapping to the top. Coordinates refer to unshifted
DDRAM, not the shifted visible window. Clear resets address/shift and sets
increment direction; Home resets address/shift without clearing DDRAM.

CGRAM programming supports eight 5x8 glyph slots, eight row bytes per slot
(low five bits used). The planner temporarily selects increment/no-shift,
writes the glyph, then restores DDRAM address and entry settings.
The 5x10 font is limited to internal one-line mode; custom glyph programming
is not exposed for that font.

## 10. Shadow cache

Shadow is compiled out by default. In an enabled build the application may
provide rows * columns writable bytes of separate storage; a null buffer
with zero capacity disables the feature for that instance.

Completed DDRAM writes update their mapped shadow cells. Clear establishes
known spaces; an uncertain transfer, abort, disable or deinit invalidates
the cache. A differential update compares logical cells and skips equal
bytes only when the full cache is valid. An invalid cache forces a complete
refresh. Success returns the cursor to the first logical cell.

Frame updates require increment, no autoscroll and an unshifted display.
The source must not overlap the shadow array, even partially; the current
API rejects identical start pointers but does not detect every overlapping
range. The application must enforce non-aliasing. Do not modify shadow
storage directly or issue out-of-band LCD commands: those can invalidate
software assumptions. Use explicit recovery after loss of synchronization.

Shadow records software-confirmed writes and is not physical DDRAM readback.
The write-only interface cannot detect a disconnected LCD that still appears
to accept GPIO transitions. Busy polling is not a complete hardware integrity
check either.

## 11. Extension points and current limitations

Future I2C/PCF8574 and SPI backends can implement the existing bus contract
while leaving controller policy in the core. They must provide bounded
transport primitives, truthful electrical completion, an explicit safe-idle
attempt, appropriate timing and capabilities. A synchronous I2C transaction
hidden inside a non-blocking callback would violate the execution contract.
The width field describes the LCD-side interface, not the MCU-side serial
transport. Backend-specific timing and pin mapping remain outside the core.

Dual-controller modules such as typical 40x4 displays require a separate
architectural extension (controller selection, per-controller synchronization
and mapping). They cannot be supported just by adding a geometry preset.
No I2C/SPI backend, board-specific port, direct DDRAM readback, internal
operation queue or dual-controller support is implemented in this revision.

The host time, parallel, core and integration tests and CI provide software
verification. See [BENCHMARKS.md](BENCHMARKS.md) for measured linked sizes,
individual compiler stack frames and reproduction instructions. Physical
LCD validation, target WCET and complete worst-case stack bounds remain open.

## References

- [Public controller API](../src/charlcd.h)
- [Bus contract](../src/charlcd_bus.h)
- [Parallel port contract](../src/charlcd_parallel.h)
- [Time contract](../src/charlcd_time.h)
- [Build configuration](../src/charlcd_config.h)
- [Coding guidelines](CODING_GUIDELINES.md)
- [Hitachi HD44780U, ADE-207-272(Z), Rev. 0.0](https://cdn.sparkfun.com/assets/9/5/f/7/b/HD44780.pdf):
  DDRAM mapping, Table 6, Figure 10, Figures 23/24 and bus AC characteristics.
- [ISO C11 committee draft N1570](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf)
