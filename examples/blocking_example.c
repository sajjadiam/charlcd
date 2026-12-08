/* Host-only blocking usage example; the virtual port is not a hardware driver.
 * From the repository root, using GCC or Clang:
 * cc -std=c11 -Isrc examples/blocking_example.c src/charlcd.c \
 *    src/charlcd_parallel.c -o blocking_example
 */
#include "charlcd.h"
#include "charlcd_parallel.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#if CHARLCD_MODE != CHARLCD_MODE_BLOCKING
#error "This example requires CHARLCD_MODE_BLOCKING"
#endif

typedef struct {
    charlcd_time_us_t now;
    bool latch[CHARLCD_PARALLEL_E + 1U];
    bool output[CHARLCD_PARALLEL_E + 1U];
    uint32_t enable_falls;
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

/* Advance the simulation instead of performing a real hardware delay. */
static charlcd_status_t charlcd_example_wait(void *context, charlcd_time_us_t interval_us)
{
    charlcd_example_port_t *p = context;
    if (!charlcd_time_interval_is_valid(interval_us)) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    p->now = (charlcd_time_us_t)((unsigned long)p->now + (unsigned long)interval_us);
    return CHARLCD_STATUS_OK;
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
    .wait_us = charlcd_example_wait,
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

/* Run a simple synchronous display sequence; zero is a valid glyph code. */
static charlcd_status_t charlcd_example_display(void)
{
    static const uint8_t first[] = "Voltage: 12.5 V";
    static const uint8_t second[] = "Current: 2.0 A";
    static const uint8_t glyph[CHARLCD_CUSTOM_CHAR_BYTES] = {
        0U, 4U, 14U, 31U, 14U, 4U, 0U, 0U
    };
    CHARLCD_EXAMPLE_CHECK(charlcd_init(&lcd));
    CHARLCD_EXAMPLE_CHECK(charlcd_create_char(&lcd, 0U, glyph));
    CHARLCD_EXAMPLE_CHECK(charlcd_set_cursor(&lcd, 0U, 0U));
    CHARLCD_EXAMPLE_CHECK(charlcd_write_line(&lcd, first, sizeof(first) - 1U));
    CHARLCD_EXAMPLE_CHECK(charlcd_set_cursor(&lcd, 1U, 0U));
    CHARLCD_EXAMPLE_CHECK(charlcd_write_line(&lcd, second, sizeof(second) - 1U));
    CHARLCD_EXAMPLE_CHECK(charlcd_set_cursor(&lcd, 1U, 15U));
    CHARLCD_EXAMPLE_CHECK(charlcd_write_char(&lcd, 0U));
    CHARLCD_EXAMPLE_CHECK(charlcd_deinit(&lcd));
    return CHARLCD_STATUS_OK;
}

/* Attempt safe idle once after failure; do not retry an uncertain transfer. */
static void charlcd_example_cleanup(void)
{
    charlcd_status_t status = charlcd_abort(&lcd);
    if (status == CHARLCD_STATUS_OK) {
        status = charlcd_deinit(&lcd);
    }
    if (status != CHARLCD_STATUS_OK) {
        fprintf(stderr, "Cleanup failed: %u\n", (unsigned int)status);
    }
}

int main(void)
{
    charlcd_status_t status = charlcd_example_prepare();
    if (status != CHARLCD_STATUS_OK) {
        fprintf(stderr, "Binding failed: %u\n", (unsigned int)status);
        return EXIT_FAILURE;
    }
    status = charlcd_example_display();
    if (status != CHARLCD_STATUS_OK) {
        charlcd_example_cleanup();
        return EXIT_FAILURE;
    }
    printf("Blocking example completed: virtual time=%" PRIu32
        " us, E falling edges=%" PRIu32 "\n", port.now, port.enable_falls);
    return EXIT_SUCCESS;
}
