# Using CharLCD

This guide describes the implemented C11 API. See [ARCHITECTURE.md](ARCHITECTURE.md)
for design contracts and [BENCHMARKS.md](BENCHMARKS.md) for measured memory costs.
A board-specific port is required; the library does not supply GPIO or timer
drivers. The examples below are application fragments, not standalone firmware.

## 1. Select the build configuration

The default is blocking, four-bit, write-only, without backlight control or shadow.

From the repository root:

```sh
cmake -S . -B build/minimal -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/minimal
```

A cooperative build with all optional capabilities:

```sh
cmake -S . -B build/full -DCMAKE_BUILD_TYPE=MinSizeRel -DCHARLCD_MODE=NON_BLOCKING -DCHARLCD_PARALLEL_WIDTH=BOTH -DCHARLCD_ENABLE_BUSY_FLAG=ON -DCHARLCD_ENABLE_BACKLIGHT=ON -DCHARLCD_ENABLE_SHADOW_BUFFER=ON
cmake --build build/full
```

For CMake consumers, set the options before adding the library:

```cmake
add_subdirectory(libs/charlcd)
target_link_libraries(application PRIVATE charlcd::charlcd)
```

For manual IDE builds (including Keil), add src/ to the include path and compile
src/charlcd.c and src/charlcd_parallel.c as C11. Apply identical preprocessor
definitions to the library, application and port.

| CMake setting | Manual C definition |
| --- | --- |
| CHARLCD_MODE=BLOCKING / NON_BLOCKING | CHARLCD_MODE=0 / 1 |
| CHARLCD_PARALLEL_WIDTH=4 / 8 / BOTH | CHARLCD_PARALLEL_WIDTH=4 / 8 / 12 |
| CHARLCD_ENABLE_BUSY_FLAG=OFF / ON | CHARLCD_ENABLE_BUSY_FLAG=0 / 1 |
| CHARLCD_ENABLE_BACKLIGHT=OFF / ON | CHARLCD_ENABLE_BACKLIGHT=0 / 1 |
| CHARLCD_ENABLE_SHADOW_BUFFER=OFF / ON | CHARLCD_ENABLE_SHADOW_BUFFER=0 / 1 |

These settings affect public structure layouts. Clean and rebuild all dependent
objects after changing them. Do not mix differently configured archives and
headers. Optimization, LTO, startup code and the linker script belong to the
application/toolchain.

## 2. Connect a 16x2 module

The initial example assumes a single-controller 16x2 module, direct parallel
four-bit wiring and RW tied low. Connect RS, E and DB4..DB7 to application GPIO.
Verify supply, contrast, logic thresholds, grounding and backlight circuitry
against the actual module datasheet. Ensure E and any RW input stay low during
reset and before GPIO initialization. Do not assume a 5 V LCD is electrically
compatible with a 3.3 V MCU.

The following declarations are the functions the application must implement.
They are not supplied by CharLCD.

```c
#include "charlcd.h"
#include "charlcd_parallel.h"

charlcd_time_us_t board_lcd_now(void *context);
charlcd_status_t board_lcd_write(void *context, uint8_t signal, bool level);
charlcd_status_t board_lcd_mode(void *context, uint8_t signal, bool output);

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
charlcd_status_t board_lcd_wait(void *context, charlcd_time_us_t interval_us);
#endif
```

The example uses a stateless port (null callback contexts). A real port may
instead use a persistent context holding its pin mapping and timer state.
GPIO writes must preload the latch even when the signal is an input.
Output activation must not glitch; mode changes and reads must be complete
when the callback returns. The clock must advance coherently in microseconds
modulo 2^32. Blocking waits must enforce minimum real intervals, remain
bounded even if the clock fails, and not globally mask interrupts.

## 3. Allocate and bind the instance

The following common fragment works with either execution model and with a
four-bit or BOTH build. It deliberately leaves RW and backlight unavailable,
even if those features are compiled in.

```c
static charlcd_t lcd;
static charlcd_parallel_t parallel;
static charlcd_bus_t bus;
static charlcd_parallel_config_t parallel_config;
static charlcd_config_t config;

#if CHARLCD_ENABLE_SHADOW_BUFFER
static uint8_t shadow[32];
#endif

static const charlcd_time_t time_service = {
    .now_us = board_lcd_now,
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    .wait_us = board_lcd_wait,
#endif
};

static charlcd_status_t app_lcd_prepare_parallel(void)
{
    parallel_config = (charlcd_parallel_config_t){
        .time = &time_service,
        .write = board_lcd_write,
        .set_mode = board_lcd_mode,
#if CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH
        .width = CHARLCD_BUS_WIDTH_4BIT,
#endif
    };
    charlcd_status_t status =
        charlcd_parallel_timing_set_defaults(&parallel_config.timing);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    return charlcd_parallel_create(&parallel, &parallel_config, &bus);
}

static charlcd_status_t app_lcd_prepare_core(void)
{
    config = (charlcd_config_t){
        .bus = &bus,
        .time = &time_service,
        .font = CHARLCD_FONT_5X8,
        .initial_display_state = CHARLCD_DISPLAY_ON | CHARLCD_DISPLAY_INCREMENT,
#if CHARLCD_ENABLE_SHADOW_BUFFER
        .shadow_buffer = shadow,
        .shadow_capacity = sizeof(shadow),
#endif
    };
    charlcd_status_t status = charlcd_timing_set_defaults(&config.timing);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    status = charlcd_geometry_set_default(&config.geometry, 16U, 2U);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    return charlcd_create(&lcd, &config);
}

static charlcd_status_t app_lcd_prepare(void)
{
    charlcd_status_t status = app_lcd_prepare_parallel();
    return status == CHARLCD_STATUS_OK ? app_lcd_prepare_core() : status;
}
```

Call app_lcd_prepare() once after the platform has established its safe initial
conditions. Do not call it again on a bound instance. The two create functions
do not access hardware. They borrow their configuration objects rather than
copy them. Keep those objects, the time descriptor, the bus, the instances
and any contexts alive and at fixed addresses. Do not edit the configurations
after binding. Set any module-specific timing before the relevant create call.

For an eight-bit-only build, wire DB0..DB7; no runtime width member exists in
that configuration. With BOTH, set width to CHARLCD_BUS_WIDTH_8BIT before
binding if the board is wired for eight-bit operation.

For memory-constrained builds, immutable configurations can instead use static
const initializers with the documented default timing constants. This may place
them in flash rather than writable RAM. See the reference
[benchmark application](../benchmarks/charlcd_benchmark.c) for this pattern.
Its virtual time and GPIO functions are not hardware port implementations.

## 4. Blocking execution

For a blocking build, every successful operation return means completion.
This example runs after platform setup and valid LCD power:

```c
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
charlcd_status_t app_lcd_start(void)
{
    static const uint8_t message[] = "Voltage: 12.5 V";
    charlcd_status_t status = app_lcd_prepare();
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    status = charlcd_init(&lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    return charlcd_write_line(&lcd, message, sizeof(message) - 1U);
}
#endif
```

Initialization clears DDRAM and sets the first logical cell. The line write
pads unused cells with spaces. Check every returned status; do not continue a
sequence after failure. Calls occupy the caller until completion. Longer
platform waits may yield to other tasks, but a blocking API is not suitable
for a hard real-time loop unless its complete latency is acceptable.

## 5. Cooperative non-blocking execution

In a non-blocking build, OK from a request means accepted. It does not mean
the controller has completed the operation. Service charlcd_process() from
the serialized owner and submit subsequent requests only after completion.

The example below starts initialization, then writes one line. The application
calls app_lcd_service() on subsequent scheduler iterations. It must handle
terminal errors and decide whether to recover. The service routine itself does
not wait or loop. The initial start function is called only once.

```c
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
typedef enum {
    APP_LCD_IDLE = 0,
    APP_LCD_INITIALIZING,
    APP_LCD_WRITING,
    APP_LCD_DONE,
    APP_LCD_FAILED
} app_lcd_phase_t;

static app_lcd_phase_t app_phase;
static charlcd_status_t app_result = CHARLCD_STATUS_NO_RESULT;
static const uint8_t message[] = "Voltage: 12.5 V";

charlcd_status_t app_lcd_start(void)
{
    charlcd_status_t status = app_lcd_prepare();
    if (status == CHARLCD_STATUS_OK) {
        status = charlcd_init(&lcd);
    }
    app_result = status;
    app_phase = status == CHARLCD_STATUS_OK ?
        APP_LCD_INITIALIZING : APP_LCD_FAILED;
    return status;
}

charlcd_status_t app_lcd_service(void)
{
    if (app_phase != APP_LCD_INITIALIZING && app_phase != APP_LCD_WRITING) {
        return app_result;
    }

    charlcd_status_t status = charlcd_process(&lcd);
    if (status == CHARLCD_STATUS_BUSY) {
        return status;
    }
    if (status != CHARLCD_STATUS_OK) {
        app_result = status;
        app_phase = APP_LCD_FAILED;
        return status;
    }
    if (app_phase == APP_LCD_INITIALIZING) {
        status = charlcd_write_line(&lcd, message, sizeof(message) - 1U);
        app_phase = status == CHARLCD_STATUS_OK ? APP_LCD_WRITING : APP_LCD_FAILED;
        app_result = status;
        return status == CHARLCD_STATUS_OK ? CHARLCD_STATUS_BUSY : status;
    }
    app_phase = APP_LCD_DONE;
    app_result = CHARLCD_STATUS_OK;
    return app_result;
}
#endif
```

A scheduler must continue servicing the LCD during initialization, transfers
and error cleanup. There is no queue. Do not spin on BUSY inside a foreground
task just to emulate blocking. If a separate task owns the LCD, communicate
with that task using application-owned synchronization.

The message is static because asynchronous buffer writes borrow their source
until terminal completion or acceptance of a preempting abort. A stack-local
buffer that goes out of scope, or a buffer rewritten by DMA or another task
during an accepted operation, violates the contract. CGRAM glyphs are an
exception: the eight row bytes are copied at request acceptance.

Service frequency is a design constraint. The direct backend performs at most
one GPIO callback per process step, and additional core and wait phases require
further calls. A millisecond-period task can be too slow for the default 10 ms
per-byte budget. Measure actual service latency and adjust scheduling and
validated time budgets rather than shortening electrical delays.

## 6. Text and cursor operations

The following are individual requests, not a sequence to submit simultaneously
in a non-blocking build. Wait for successful completion between them.

| API | Meaning |
| --- | --- |
| charlcd_set_cursor(&lcd, row, column) | Zero-based logical position |
| charlcd_write_char(&lcd, value) | One character code, including zero |
| charlcd_write_buffer(&lcd, data, length) | Nonempty bytes within remaining row |
| charlcd_write_line(&lcd, data, length) | Write and pad remainder of row |
| charlcd_write_wrap(&lcd, data, length) | Continue across logical rows, not back to top |
| charlcd_clear(&lcd) | Clear DDRAM, reset address and shift |
| charlcd_home(&lcd) | Reset address and shift without clearing DDRAM |

The length is a byte count. For a uint8_t array initialized with a string
literal, use sizeof(array) - 1U to exclude the trailing terminator.
Do not pass a UTF-8 string and expect Unicode rendering. Character codes
depend on the LCD CGROM variant and custom glyph allocation. A zero byte is
valid LCD data and is not treated as an end-of-string marker.

Buffer, line and wrap requests require increment entry mode with autoscroll
disabled. Oversized requests are rejected, not silently truncated.
Single-character writes may use either increment or decrement mode and
follow the controller address counter. Explicit cursor positioning is useful
when starting a new logical row.

A zero-length line write with a null source pads the remainder of the row
with spaces. Other buffer writes require nonempty data.

## 7. Geometry and display settings

Standard presets: 8x1, 16x1, 8x2, 16x2, 20x2, 40x2, 16x4 and 20x4.
The default 16x1 preset uses internal one-line mode. Some physical 16x1 modules
instead map the first eight characters to 0x00 and the next eight to 0x40.
For such a module use this configuration before charlcd_create():

```c
config.geometry = (charlcd_geometry_t){
    .columns = 16U,
    .rows = 1U,
    .row_offsets = { 0x00U, 0x40U, 0U, 0U },
    .split_column = 8U,
    .line_mode = CHARLCD_LINE_MODE_2,
};
```

The core validates physical DDRAM ranges, overlap and the 80-cell capacity.
It cannot discover a module's actual layout. Verify the datasheet. Typical
dual-controller 40x4 modules are not supported.

Display settings are a complete mask, not a set of independent toggle calls:

```c
charlcd_set_display_state(&lcd, CHARLCD_DISPLAY_ON |
    CHARLCD_DISPLAY_INCREMENT | CHARLCD_DISPLAY_CURSOR);
```

This enables display and cursor, keeps increment mode and disables blink and
autoscroll. Check the returned status in application code. To preserve other
settings, first query charlcd_get_display_state() on a ready idle instance and
then modify the returned mask. Clear forces increment direction; Home does
not clear text. Logical cursor coordinates refer to unshifted DDRAM.

## 8. Custom characters

With 5x8 font, slots 0 through 7 each accept eight rows. Only the low five
bits of each row are used. For example:

```c
static const uint8_t glyph[CHARLCD_CUSTOM_CHAR_BYTES] = {
    0x00U, 0x04U, 0x0EU, 0x1FU, 0x0EU, 0x04U, 0x00U, 0x00U
};
```

First submit charlcd_create_char(&lcd, 0U, glyph), check success and wait for
completion if asynchronous. Then position the cursor as needed and write
charlcd_write_char(&lcd, 0U). CGRAM programming restores the previous DDRAM
address and entry settings. Recovery may require recreating all custom
characters. The 5x10 font requires internal one-line mode and does not
support this custom-character API.

## 9. Optional features

### Busy flag

Compile with CHARLCD_ENABLE_BUSY_FLAG=1. Before binding the parallel instance,
set rw_available=true and provide the read callback. Before binding the core,
set use_busy_flag=true. RW and the bidirectional data path must be electrically
safe in both directions. The read callback has signature:

```c
charlcd_status_t board_lcd_read(void *context, uint8_t signal, bool *level);
```

The backend handles direction and reads one status byte; the core handles
polling. Initialization still uses fixed waits. If RW is grounded or a
readable backend is unavailable, use fixed timing. Never configure a read
path that can cause contention or drive an incompatible voltage into the MCU.

### Backlight

Compile with CHARLCD_ENABLE_BACKLIGHT=1. Before binding, set backlight_available,
backlight_active_high and backlight_initially_enabled for the actual circuit.
Map the logical BL signal in the port. On a ready instance submit
charlcd_set_backlight(&lcd, true) or false and check completion.
The API controls a logical output, not LED current, PWM or contrast.

### Shadow framebuffer

Compile with CHARLCD_ENABLE_SHADOW_BUFFER=1. The binding example allocates
32 bytes for a 16x2 instance. A separate input frame has exactly 32 bytes:

```c
#if CHARLCD_ENABLE_SHADOW_BUFFER
static const uint8_t frame[32] =
    "Voltage: 12.5 V "
    "Current:  2.0 A ";
#endif
```

Submit charlcd_update_frame(&lcd, frame, sizeof(frame)) and check completion.
Each row must contain exactly 16 character codes; the array deliberately
does not contain a trailing NUL. The input and shadow arrays must not overlap.
In asynchronous mode keep the input frame immutable until completion.

A valid cache permits skipping unchanged cells. An invalid cache causes a
full refresh. Success leaves the cursor at the first logical cell. Frame
updates require increment mode, no autoscroll and an unshifted display.
For another geometry allocate exactly rows * columns bytes or more.
An enabled build may omit shadow per instance using a null pointer and zero
capacity. Shadow is not a hardware readback mechanism.

## 10. Status handling and recovery

| Status suffix | Application response |
| --- | --- |
| OK | Completed in blocking; accepted for asynchronous requests |
| BUSY | Service current operation; a rejected request is not queued |
| NULL_POINTER / INVALID_ARGUMENT / INVALID_CONFIG / OUT_OF_RANGE | Correct caller inputs |
| NOT_INITIALIZED | Check binding and initialization lifecycle |
| DISABLED | Explicit recovery before normal work |
| NOT_SUPPORTED | Check compiled and per-instance capabilities |
| TIMEOUT / IO_ERROR | Stop the dependent sequence; inspect state and port |
| RECOVERY_REQUIRED | Re-establish synchronization explicitly |
| CANCELLED | Treat the affected operation as unsuccessful |
| NO_RESULT | No retained terminal result yet |

Status values use the CHARLCD_STATUS_ prefix. An asynchronous idle process
return of OK does not replay the previous terminal result; inspect
charlcd_get_last_status() and charlcd_get_operation_state() as necessary.
A failed accepted operation attempts cleanup before returning its final error.
An explicit abort can replace an active operation; it is not an independent
queued request.

After a terminal failure inspect charlcd_get_state(). If synchronization is
uncertain, investigate the cause, verify power and clock integrity, then
request charlcd_recover() on the idle instance. Service it until completion
in non-blocking mode. Recovery clears DDRAM, reapplies initial settings and
does not replay the interrupted application operation. Recreate custom glyphs
and restore desired contents explicitly. Do not retry endlessly.

If cleanup failed and the state is ERROR, GPIO safe idle is not guaranteed.
The application must resolve the electrical or port failure. A successful
abort or recovery is not proof of correct physical display contents.
If the clock stalls or jumps, restore a valid clock and establish safe idle
before attempting recovery; do not resume stale pending deadlines.

Disable releases normal operation and requires recovery to resume.
Deinit releases the transport; it does not intentionally turn the backlight
off. In ERROR, establish safe idle through a successful abort before deinit.
Neither operation is a power switch. The platform owns actual power control.

## 11. Verification and troubleshooting

Run the host tests independently of the embedded build:

```sh
cmake -S tests -B build/host -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

The --test-dir option requires CMake 3.20 or newer. With older supported
versions, invoke ctest from the build directory.

If text is missing or corrupted, check the module's contrast, supply,
logic levels, RW wiring, pin mapping and nibble order before changing timing.
If asynchronous operations time out, measure scheduler cadence and callback
latency. If only later rows are incorrect, verify actual DDRAM mapping.
Inspect the link map for memory usage rather than assuming that source size
or sizeof(charlcd_t) determines total RAM or flash.

See the [integration tests](../tests/test_charlcd_integration.c) for a virtual
HD44780 GPIO model and [benchmark documentation](BENCHMARKS.md) for the
Cortex-M0 measurements. Those are host/software and link-time results, not
physical LCD qualification. A real port and module remain to be validated.

## References

- [Public API](../src/charlcd.h)
- [Build configuration](../src/charlcd_config.h)
- [Parallel interface](../src/charlcd_parallel.h)
- [Time service](../src/charlcd_time.h)
- [HD44780U datasheet](https://cdn.sparkfun.com/assets/9/5/f/7/b/HD44780.pdf)
- [CMake target compile definitions](https://cmake.org/cmake/help/v3.16/command/target_compile_definitions.html)
