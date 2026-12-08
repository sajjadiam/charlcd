/* Linked-size reference workload; virtual port, not a board firmware. */
#include "charlcd.h"
#include "charlcd_parallel.h"

#define CHARLCD_BENCH_PROCESS_LIMIT (200000U)

/* The volatile virtual port prevents elimination of externally visible I/O. */
typedef struct {
    volatile uint32_t now;
    volatile uint16_t levels;
    volatile uint16_t outputs;
} charlcd_bench_port_t;

static charlcd_bench_port_t port;
static charlcd_parallel_t parallel;
static charlcd_bus_t bus;
static charlcd_t lcd;
#if CHARLCD_ENABLE_SHADOW_BUFFER
static uint8_t shadow[32];
#endif

/* Simulate an advancing microsecond clock without real delays. */
static charlcd_time_us_t charlcd_bench_now(void *context)
{
    charlcd_bench_port_t *p = context;
    p->now += 10U;
    return p->now;
}

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/* Simulate a successful bounded wait. */
static charlcd_status_t charlcd_bench_wait(void *context, charlcd_time_us_t us)
{
    charlcd_bench_port_t *p = context;
    p->now += us;
    return CHARLCD_STATUS_OK;
}
#endif

/* Drive the simulated GPIO latch. */
static charlcd_status_t charlcd_bench_write(void *context, uint8_t signal, bool level)
{
    charlcd_bench_port_t *p = context;
    uint16_t mask = (uint16_t)(1U << signal);
    p->levels = level ? (uint16_t)(p->levels | mask) : (uint16_t)(p->levels & ~mask);
    return CHARLCD_STATUS_OK;
}

/* Change the simulated GPIO direction. */
static charlcd_status_t charlcd_bench_mode(void *context, uint8_t signal, bool output)
{
    charlcd_bench_port_t *p = context;
    uint16_t mask = (uint16_t)(1U << signal);
    p->outputs = output ? (uint16_t)(p->outputs | mask) : (uint16_t)(p->outputs & ~mask);
    return CHARLCD_STATUS_OK;
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* A ready controller returns zero status; no physical readback is modeled. */
static charlcd_status_t charlcd_bench_read(void *context, uint8_t signal, bool *level)
{
    charlcd_bench_port_t *p = context;
    *level = (p->levels & p->outputs & (uint16_t)(1U << signal)) != 0U;
    return CHARLCD_STATUS_OK;
}
#endif

static const charlcd_time_t time_service = {
    .now_us = charlcd_bench_now, .context = &port,
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    .wait_us = charlcd_bench_wait,
#endif
};

static const charlcd_parallel_config_t parallel_config = {
    .time = &time_service, .gpio_context = &port,
    .write = charlcd_bench_write, .set_mode = charlcd_bench_mode,
#if CHARLCD_ENABLE_BUSY_FLAG
    .read = charlcd_bench_read, .rw_available = true,
#endif
#if CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH
    .width = CHARLCD_BUS_WIDTH_4BIT,
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    .backlight_available = true, .backlight_active_high = true,
    .backlight_initially_enabled = false,
#endif
    .timing = {
        .setup_us = CHARLCD_PARALLEL_DEFAULT_SETUP_US,
        .enable_high_us = CHARLCD_PARALLEL_DEFAULT_ENABLE_HIGH_US,
        .hold_us = CHARLCD_PARALLEL_DEFAULT_HOLD_US,
        .bootstrap_long_us = CHARLCD_PARALLEL_DEFAULT_BOOTSTRAP_LONG_US,
        .bootstrap_short_us = CHARLCD_PARALLEL_DEFAULT_BOOTSTRAP_SHORT_US,
#if CHARLCD_ENABLE_BUSY_FLAG
        .turnaround_us = CHARLCD_PARALLEL_DEFAULT_TURNAROUND_US,
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
        .clock_guard_us = CHARLCD_PARALLEL_DEFAULT_CLOCK_GUARD_US,
#endif
    }
};

static const charlcd_config_t config = {
    .bus = &bus, .time = &time_service,
    .geometry = { .columns = 16U, .rows = 2U, .row_offsets = { 0U, 0x40U, 0U, 0U },
        .line_mode = CHARLCD_LINE_MODE_2 },
    .font = CHARLCD_FONT_5X8,
    .initial_display_state = CHARLCD_DISPLAY_ON | CHARLCD_DISPLAY_INCREMENT,
    .timing = {
        .power_on_us = CHARLCD_DEFAULT_POWER_ON_US,
        .command_exec_us = CHARLCD_DEFAULT_COMMAND_EXEC_US,
        .clear_home_us = CHARLCD_DEFAULT_CLEAR_HOME_US,
        .byte_timeout_us = CHARLCD_DEFAULT_BYTE_TIMEOUT_US,
        .operation_timeout_us = CHARLCD_DEFAULT_OPERATION_TIMEOUT_US,
        .init_timeout_us = CHARLCD_DEFAULT_INIT_TIMEOUT_US,
#if CHARLCD_ENABLE_BUSY_FLAG
        .busy_poll_us = CHARLCD_DEFAULT_BUSY_POLL_US,
        .address_update_us = CHARLCD_DEFAULT_ADDRESS_UPDATE_US,
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
        .cleanup_timeout_us = CHARLCD_DEFAULT_CLEANUP_TIMEOUT_US,
        .clock_guard_us = CHARLCD_DEFAULT_CLOCK_GUARD_US,
#endif
    },
#if CHARLCD_ENABLE_BUSY_FLAG
    .use_busy_flag = true,
#endif
#if CHARLCD_ENABLE_SHADOW_BUFFER
    .shadow_buffer = shadow, .shadow_capacity = sizeof(shadow),
#endif
};

/* Finish one accepted request with an explicit finite host/service limit. */
static charlcd_status_t charlcd_bench_complete(charlcd_status_t status)
{
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    for (uint32_t i = 0U; i < CHARLCD_BENCH_PROCESS_LIMIT; ++i) {
        status = charlcd_process(&lcd);
        if (status != CHARLCD_STATUS_BUSY) {
            return status;
        }
    }
    return CHARLCD_STATUS_TIMEOUT;
#else
    return status;
#endif
}

#define CHARLCD_BENCH_RUN(expr) do { \
    if (charlcd_bench_complete(expr) != CHARLCD_STATUS_OK) { \
        return 1; \
    } \
} while (0)

/* Fixed workload across all configurations; optional features are exercised. */
int main(void)
{
    static const uint8_t text[] = "Voltage: 12.5 V ";
    static const uint8_t glyph[8] = { 0U, 4U, 14U, 31U, 14U, 4U, 0U, 0U };
    if (charlcd_parallel_create(&parallel, &parallel_config, &bus) != CHARLCD_STATUS_OK ||
        charlcd_create(&lcd, &config) != CHARLCD_STATUS_OK) {
        return 1;
    }
    CHARLCD_BENCH_RUN(charlcd_init(&lcd));
    CHARLCD_BENCH_RUN(charlcd_clear(&lcd));
    CHARLCD_BENCH_RUN(charlcd_set_cursor(&lcd, 0U, 0U));
    CHARLCD_BENCH_RUN(charlcd_write_line(&lcd, text, sizeof(text) - 1U));
    CHARLCD_BENCH_RUN(charlcd_set_cursor(&lcd, 1U, 0U));
    CHARLCD_BENCH_RUN(charlcd_write_buffer(&lcd, text, 7U));
    CHARLCD_BENCH_RUN(charlcd_write_char(&lcd, 0U));
    CHARLCD_BENCH_RUN(charlcd_create_char(&lcd, 0U, glyph));
    CHARLCD_BENCH_RUN(charlcd_home(&lcd));
    CHARLCD_BENCH_RUN(charlcd_set_display_state(&lcd,
        CHARLCD_DISPLAY_ON | CHARLCD_DISPLAY_INCREMENT | CHARLCD_DISPLAY_CURSOR));
#if CHARLCD_ENABLE_BACKLIGHT
    CHARLCD_BENCH_RUN(charlcd_set_backlight(&lcd, true));
#endif
#if CHARLCD_ENABLE_SHADOW_BUFFER
    static const uint8_t frame[32] = "Voltage: 12.5 V Current:  2.0 A ";
    CHARLCD_BENCH_RUN(charlcd_update_frame(&lcd, frame, sizeof(frame)));
#endif
    CHARLCD_BENCH_RUN(charlcd_deinit(&lcd));
    return 0;
}

#if defined(CHARLCD_BENCH_LOCAL_RUNTIME) && CHARLCD_BENCH_LOCAL_RUNTIME
/* Optional link-only fallback for ARM toolchains without compiler runtime.
 * These ABI symbols are not part of CharLCD. Do not enable with a real runtime.
 * Volatile byte stores prevent the compiler from replacing the loop recursively.
 */
__attribute__((used)) void __aeabi_memclr(void *destination, size_t count)
{
    volatile uint8_t *bytes = destination;
    for (size_t i = 0U; i < count; ++i) {
        bytes[i] = 0U;
    }
}

/* The aligned ABI variant has identical semantics. */
__attribute__((used)) void __aeabi_memclr4(void *destination, size_t count)
{
    __aeabi_memclr(destination, count);
}
#endif
