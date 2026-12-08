/* Host-only cooperative usage example; the virtual port is not a hardware driver.
 * From the repository root, using GCC or Clang:
 * cc -std=c11 -DCHARLCD_MODE=1 -Isrc examples/nonblocking_example.c src/charlcd.c \
 *    src/charlcd_parallel.c -o nonblocking_example
 */
#include "charlcd.h"
#include "charlcd_parallel.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#if CHARLCD_MODE != CHARLCD_MODE_NON_BLOCKING
#error "This example requires CHARLCD_MODE_NON_BLOCKING"
#endif

#define CHARLCD_EXAMPLE_TICK_US (10U)
#define CHARLCD_EXAMPLE_NORMAL_TICKS (100000U)
#define CHARLCD_EXAMPLE_CLEANUP_TICKS (20000U)

typedef struct {
    charlcd_time_us_t now;
    bool latch[CHARLCD_PARALLEL_E + 1U];
    bool output[CHARLCD_PARALLEL_E + 1U];
    uint32_t enable_falls;
    uint32_t task_ticks;
} charlcd_example_port_t;

static charlcd_example_port_t port;
static charlcd_parallel_t parallel;
static charlcd_bus_t bus;
static charlcd_t lcd;
static charlcd_parallel_config_t parallel_config;
static charlcd_config_t config;

/* Return virtual time; no wall-clock measurement is implied. */
static charlcd_time_us_t charlcd_example_now(void *context)
{
    const charlcd_example_port_t *p = context;
    return p->now;
}

/* Preload or drive a virtual pin, counting completed falling E edges. */
static charlcd_status_t charlcd_example_write(void *context, uint8_t signal, bool level)
{
    charlcd_example_port_t *p = context;
    if (signal > CHARLCD_PARALLEL_E) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    if (signal == CHARLCD_PARALLEL_E && p->output[signal] && p->latch[signal] && !level) {
        ++p->enable_falls;
    }
    p->latch[signal] = level;
    return CHARLCD_STATUS_OK;
}

/* Select direction without modifying the preloaded latch. */
static charlcd_status_t charlcd_example_mode(void *context, uint8_t signal, bool output)
{
    charlcd_example_port_t *p = context;
    if (signal > CHARLCD_PARALLEL_E) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    p->output[signal] = output;
    return CHARLCD_STATUS_OK;
}

static const charlcd_time_t time_service = {
    .now_us = charlcd_example_now,
    .context = &port,
};

/* Stop at the first failure and retain its operation name in host output. */
#define CHARLCD_EXAMPLE_CHECK(expr) do { \
    charlcd_status_t status_ = (expr); \
    if (status_ != CHARLCD_STATUS_OK) { \
        fprintf(stderr, "%s failed: %u\n", #expr, (unsigned int)status_); \
        return status_; \
    } \
} while (0)

/* Bind persistent configuration and instance storage without accessing GPIO. */
static charlcd_status_t charlcd_example_prepare(void)
{
    parallel_config = (charlcd_parallel_config_t){
        .time = &time_service,
        .gpio_context = &port,
        .write = charlcd_example_write,
        .set_mode = charlcd_example_mode,
#if CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH
        .width = CHARLCD_BUS_WIDTH_4BIT,
#endif
    };
    CHARLCD_EXAMPLE_CHECK(charlcd_parallel_timing_set_defaults(&parallel_config.timing));
    CHARLCD_EXAMPLE_CHECK(charlcd_parallel_create(&parallel, &parallel_config, &bus));
    config = (charlcd_config_t){
        .bus = &bus,
        .time = &time_service,
        .font = CHARLCD_FONT_5X8,
        .initial_display_state = CHARLCD_DISPLAY_ON | CHARLCD_DISPLAY_INCREMENT,
    };
    CHARLCD_EXAMPLE_CHECK(charlcd_timing_set_defaults(&config.timing));
    CHARLCD_EXAMPLE_CHECK(charlcd_geometry_set_default(&config.geometry, 16U, 2U));
    return charlcd_create(&lcd, &config);
}

/* Application-owned phases, independent of the library's internal FSM. */
typedef enum {
    APP_LCD_INIT,
    APP_LCD_GLYPH,
    APP_LCD_CURSOR_FIRST,
    APP_LCD_LINE_FIRST,
    APP_LCD_CURSOR_SECOND,
    APP_LCD_LINE_SECOND,
    APP_LCD_CURSOR_GLYPH,
    APP_LCD_WRITE_GLYPH,
    APP_LCD_DEINIT,
    APP_LCD_ABORT,
    APP_LCD_CLEAN_DEINIT,
    APP_LCD_DONE,
    APP_LCD_FAILED
} app_lcd_phase_t;

static app_lcd_phase_t phase = APP_LCD_INIT;
static const uint8_t first[] = "Voltage: 12.5 V";
static const uint8_t second[] = "Current: 2.0 A";
static const uint8_t glyph[CHARLCD_CUSTOM_CHAR_BYTES] = {
    0U, 4U, 14U, 31U, 14U, 4U, 0U, 0U
};

/* Submit at most one next request after the previous operation completes. */
static charlcd_status_t charlcd_example_next(void)
{
    switch (phase) {
        case APP_LCD_INIT:
            phase = APP_LCD_GLYPH;
            return charlcd_create_char(&lcd, 0U, glyph);
        case APP_LCD_GLYPH:
            phase = APP_LCD_CURSOR_FIRST;
            return charlcd_set_cursor(&lcd, 0U, 0U);
        case APP_LCD_CURSOR_FIRST:
            phase = APP_LCD_LINE_FIRST;
            return charlcd_write_line(&lcd, first, sizeof(first) - 1U);
        case APP_LCD_LINE_FIRST:
            phase = APP_LCD_CURSOR_SECOND;
            return charlcd_set_cursor(&lcd, 1U, 0U);
        case APP_LCD_CURSOR_SECOND:
            phase = APP_LCD_LINE_SECOND;
            return charlcd_write_line(&lcd, second, sizeof(second) - 1U);
        case APP_LCD_LINE_SECOND:
            phase = APP_LCD_CURSOR_GLYPH;
            return charlcd_set_cursor(&lcd, 1U, 15U);
        case APP_LCD_CURSOR_GLYPH:
            phase = APP_LCD_WRITE_GLYPH;
            return charlcd_write_char(&lcd, 0U);
        case APP_LCD_WRITE_GLYPH:
            phase = APP_LCD_DEINIT;
            return charlcd_deinit(&lcd);
        case APP_LCD_DEINIT:
            phase = APP_LCD_DONE;
            return CHARLCD_STATUS_OK;
        case APP_LCD_ABORT:
            phase = APP_LCD_CLEAN_DEINIT;
            return charlcd_deinit(&lcd);
        case APP_LCD_CLEAN_DEINIT:
            phase = APP_LCD_FAILED;
            return CHARLCD_STATUS_OK;
        default:
            return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
}

/* Attempt abort once; a cleanup failure is terminal, never an endless retry. */
static void charlcd_example_fail(charlcd_status_t status)
{
    fprintf(stderr, "LCD phase %u failed: %u\n", (unsigned int)phase, (unsigned int)status);
    if (phase == APP_LCD_ABORT || phase == APP_LCD_CLEAN_DEINIT) {
        phase = APP_LCD_FAILED;
        return;
    }
    phase = APP_LCD_ABORT;
    status = charlcd_abort(&lcd);
    if (status != CHARLCD_STATUS_OK) {
        fprintf(stderr, "Abort rejected: %u\n", (unsigned int)status);
        phase = APP_LCD_FAILED;
    }
}

/* One service call per scheduler tick; no polling loop or delay here. */
static void charlcd_example_service(void)
{
    charlcd_status_t status = charlcd_process(&lcd);
    if (status == CHARLCD_STATUS_BUSY) {
        return;
    }
    if (status == CHARLCD_STATUS_OK) {
        status = charlcd_example_next();
    }
    if (status != CHARLCD_STATUS_OK) {
        charlcd_example_fail(status);
    }
}

/* Represent independent application work and a periodic scheduler clock. */
static void charlcd_example_other_task(void)
{
    ++port.task_ticks;
    port.now += CHARLCD_EXAMPLE_TICK_US;
}

int main(void)
{
    charlcd_status_t status = charlcd_example_prepare();
    if (status != CHARLCD_STATUS_OK) {
        fprintf(stderr, "Binding failed: %u\n", (unsigned int)status);
        return EXIT_FAILURE;
    }
    status = charlcd_init(&lcd);
    if (status != CHARLCD_STATUS_OK) {
        charlcd_example_fail(status);
    }
    /* Finite host scheduler, not a blocking wait around each LCD request. */
    for (uint32_t tick = 0U; tick < CHARLCD_EXAMPLE_NORMAL_TICKS +
        CHARLCD_EXAMPLE_CLEANUP_TICKS && phase != APP_LCD_DONE && phase != APP_LCD_FAILED;
        ++tick) {
        if (tick == CHARLCD_EXAMPLE_NORMAL_TICKS && phase < APP_LCD_ABORT) {
            charlcd_example_fail(CHARLCD_STATUS_TIMEOUT);
        }
        charlcd_example_other_task();
        if (phase != APP_LCD_FAILED) {
            charlcd_example_service();
        }
    }
    if (phase != APP_LCD_DONE) {
        if (phase != APP_LCD_FAILED) {
            fprintf(stderr, "Host scheduler limit reached; safe idle not confirmed\n");
        }
        return EXIT_FAILURE;
    }
    printf("Non-blocking example completed: virtual time=%" PRIu32
        " us, E falling edges=%" PRIu32 ", other-task ticks=%" PRIu32 "\n",
        port.now, port.enable_falls, port.task_ticks);
    return EXIT_SUCCESS;
}
