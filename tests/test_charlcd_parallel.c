/* Deterministic host tests for the direct parallel transport. */
#include "charlcd_parallel.h"

#include <stdio.h>
#include <stdlib.h>

#define CHARLCD_TEST_CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

#define CHARLCD_TEST_PROCESS_LIMIT (20000U)

typedef struct {
    bool latch[12];
    bool output[12];
    bool failed_preload[12];
    uint64_t now;
    uint64_t stable;
    uint64_t rise;
    uint64_t fall;
    uint64_t rw_fall;
    uint64_t edges[8];
    unsigned int calls;
    unsigned int fail_at;
    unsigned int fail_again;
    unsigned int pulses;
    uint8_t raw[8];
    bool rs[8];
    uint8_t read_byte;
    uint8_t width;
    bool rw;
    bool bl;
    bool had_fall;
    bool had_rw_fall;
    bool faulted;
    bool aborting;
} charlcd_test_gpio_t;

typedef struct {
    charlcd_test_gpio_t gpio;
    charlcd_time_t time;
    charlcd_parallel_config_t config;
    charlcd_parallel_t backend;
    charlcd_bus_t bus;
} charlcd_test_fixture_t;

enum {
    CHARLCD_TEST_INIT, CHARLCD_TEST_BOOTSTRAP, CHARLCD_TEST_WRITE, CHARLCD_TEST_READ,
    CHARLCD_TEST_BL, CHARLCD_TEST_ABORT, CHARLCD_TEST_DEINIT
};

/* Fail a selected callback before it changes the simulated hardware. */
static bool charlcd_test_fault(charlcd_test_gpio_t *f)
{
    ++f->calls;
    if (f->calls == f->fail_at || f->calls == f->fail_again) {
        f->faulted = true;
        return true;
    }
    return false;
}

/* Reject accesses to unconnected signals, including unused low data pins. */
static void charlcd_test_check_pin(const charlcd_test_gpio_t *f, uint8_t pin)
{
    CHARLCD_TEST_CHECK(pin < 12U);
    CHARLCD_TEST_CHECK(pin >= 8U - f->width);
    CHARLCD_TEST_CHECK(pin != CHARLCD_PARALLEL_RW || f->rw);
    CHARLCD_TEST_CHECK(pin != CHARLCD_PARALLEL_BL || f->bl);
}

/* Record bus setup/hold; error cleanup may intentionally truncate a transfer. */
static void charlcd_test_change(charlcd_test_gpio_t *f, uint8_t pin)
{
    if (pin == CHARLCD_PARALLEL_E || pin == CHARLCD_PARALLEL_BL) {
        return;
    }
    if (!f->faulted && !f->aborting) {
        CHARLCD_TEST_CHECK(!f->latch[CHARLCD_PARALLEL_E]);
        CHARLCD_TEST_CHECK(!f->had_fall || f->now - f->fall >= 4U);
    }
    f->stable = f->now;
}

/* Observe the physical write strobe and record the actual bus levels. */
static void charlcd_test_rising(charlcd_test_gpio_t *f)
{
    CHARLCD_TEST_CHECK(f->output[CHARLCD_PARALLEL_E]);
    CHARLCD_TEST_CHECK(f->now - f->stable >= 3U);
    CHARLCD_TEST_CHECK(f->pulses < 8U);
    uint8_t raw = 0U;
    bool reading = f->latch[CHARLCD_PARALLEL_RW];
    for (uint8_t pin = (uint8_t)(8U - f->width); pin < 8U; ++pin) {
        CHARLCD_TEST_CHECK(f->output[pin] != reading);
        if (f->latch[pin]) {
            raw = (uint8_t)(raw | (uint8_t)(1U << pin));
        }
    }
    f->rise = f->now;
    f->raw[f->pulses] = raw;
    f->rs[f->pulses] = f->latch[CHARLCD_PARALLEL_RS];
    f->edges[f->pulses++] = f->now;
}

/* Drive or preload a pin; callback time is deliberately nonzero. */
static charlcd_status_t charlcd_test_gpio_write(void *context, uint8_t pin, bool level)
{
    charlcd_test_gpio_t *f = context;
    charlcd_test_check_pin(f, pin);
    if (charlcd_test_fault(f)) {
        f->failed_preload[pin] = true;
        return CHARLCD_STATUS_IO_ERROR;
    }
    f->failed_preload[pin] = false;
    if (f->latch[pin] != level) {
        charlcd_test_change(f, pin);
        if (pin == CHARLCD_PARALLEL_E && level) {
            charlcd_test_rising(f);
        } else if (pin == CHARLCD_PARALLEL_E) {
            CHARLCD_TEST_CHECK(f->faulted || f->aborting || f->now - f->rise >= 5U);
            f->fall = f->now;
            f->had_fall = true;
        } else if (pin == CHARLCD_PARALLEL_RW && !level) {
            f->rw_fall = f->now;
            f->had_rw_fall = true;
        }
    }
    f->latch[pin] = level;
    ++f->now;
    return CHARLCD_STATUS_OK;
}

/* Detect direction contention and enabling an output after failed preload. */
static charlcd_status_t charlcd_test_gpio_mode(void *context, uint8_t pin, bool output)
{
    charlcd_test_gpio_t *f = context;
    charlcd_test_check_pin(f, pin);
    if (charlcd_test_fault(f)) {
        return CHARLCD_STATUS_IO_ERROR;
    }
    if (output) {
        CHARLCD_TEST_CHECK(!f->failed_preload[pin]);
        if (pin < 8U) {
            CHARLCD_TEST_CHECK(!f->latch[CHARLCD_PARALLEL_RW]);
            CHARLCD_TEST_CHECK(!f->had_rw_fall || f->now - f->rw_fall >= 6U);
        }
    }
    if (f->output[pin] != output) {
        charlcd_test_change(f, pin);
    }
    f->output[pin] = output;
    ++f->now;
    return CHARLCD_STATUS_OK;
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Emulate controller data only during the read strobe. */
static charlcd_status_t charlcd_test_gpio_read(void *context, uint8_t pin, bool *level)
{
    charlcd_test_gpio_t *f = context;
    charlcd_test_check_pin(f, pin);
    if (charlcd_test_fault(f)) {
        return CHARLCD_STATUS_IO_ERROR;
    }
    CHARLCD_TEST_CHECK(pin < 8U && !f->output[pin]);
    CHARLCD_TEST_CHECK(f->latch[CHARLCD_PARALLEL_E] && f->latch[CHARLCD_PARALLEL_RW]);
    CHARLCD_TEST_CHECK(!f->latch[CHARLCD_PARALLEL_RS]);
    CHARLCD_TEST_CHECK(f->now - f->rise >= 5U);
    uint8_t bit = (f->width == 4U && f->pulses == 2U) ? (uint8_t)(pin - 4U) : pin;
    *level = (((unsigned int)f->read_byte >> bit) & 1U) != 0U;
    ++f->now;
    return CHARLCD_STATUS_OK;
}
#endif

/* Return only the low 32 bits of the independent physical clock. */
static charlcd_time_us_t charlcd_test_clock_now(void *context)
{
    return (uint32_t)((charlcd_test_gpio_t *)context)->now;
}

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/* Wait without real sleeping; fault injection includes timing callbacks. */
static charlcd_status_t charlcd_test_clock_wait(void *context, charlcd_time_us_t delay)
{
    charlcd_test_gpio_t *f = context;
    if (charlcd_test_fault(f)) {
        return CHARLCD_STATUS_TIMEOUT;
    }
    f->now += delay;
    return CHARLCD_STATUS_OK;
}
#define CHARLCD_TEST_CONTROL(f, name) ((f)->bus.ops->name((f)->bus.context))
#else
/* Advance one process call at a time, checking its GPIO work bound. */
static charlcd_status_t charlcd_test_drain(charlcd_test_fixture_t *f, charlcd_status_t status)
{
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    for (unsigned int i = 0U; i < CHARLCD_TEST_PROCESS_LIMIT; ++i) {
        unsigned int before = f->gpio.calls;
        status = f->bus.ops->process(f->bus.context, (uint32_t)f->gpio.now);
        CHARLCD_TEST_CHECK(f->gpio.calls - before <= 1U);
        if (status != CHARLCD_STATUS_BUSY) {
            return status;
        }
        ++f->gpio.now;
    }
    CHARLCD_TEST_CHECK(false && "process did not terminate");
    return CHARLCD_STATUS_IO_ERROR;
}
#define CHARLCD_TEST_CONTROL(f, name) \
    charlcd_test_drain((f), (f)->bus.ops->start_##name((f)->bus.context, (uint32_t)(f)->gpio.now))
#endif

/* Dispatch one public bus operation in the selected execution mode. */
static charlcd_status_t charlcd_test_execute(
    charlcd_test_fixture_t *f,
    uint8_t op,
    uint8_t target,
    uint8_t *value
)
{
    const charlcd_bus_ops_t *ops = f->bus.ops;
    void *context = f->bus.context;
    switch (op) {
        case CHARLCD_TEST_INIT: return CHARLCD_TEST_CONTROL(f, init);
        case CHARLCD_TEST_BOOTSTRAP: return CHARLCD_TEST_CONTROL(f, bootstrap);
        case CHARLCD_TEST_ABORT: return CHARLCD_TEST_CONTROL(f, abort);
        case CHARLCD_TEST_DEINIT: return CHARLCD_TEST_CONTROL(f, deinit);
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
        case CHARLCD_TEST_WRITE: return ops->write(context, target, *value);
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_TEST_READ: return ops->read_status(context, value);
#endif
#if CHARLCD_ENABLE_BACKLIGHT
        case CHARLCD_TEST_BL: return ops->set_backlight(context, *value != 0U);
#endif
#else
        case CHARLCD_TEST_WRITE:
            return charlcd_test_drain(
                f, ops->start_write(context, target, *value, (uint32_t)f->gpio.now));
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_TEST_READ: {
            charlcd_status_t status = charlcd_test_drain(
                f, ops->start_read_status(context, (uint32_t)f->gpio.now));
            return status == CHARLCD_STATUS_OK ? ops->get_read_result(context, value) : status;
        }
#endif
#if CHARLCD_ENABLE_BACKLIGHT
        case CHARLCD_TEST_BL:
            return charlcd_test_drain(f, ops->start_set_backlight(context, *value != 0U,
                (uint32_t)f->gpio.now));
#endif
#endif
        default: CHARLCD_TEST_CHECK(false); return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
}

/* Initialize a fresh fixture and use non-default timings to catch hardcoding. */
static void charlcd_test_setup(charlcd_test_fixture_t *f, uint8_t width, bool rw, bool bl)
{
    *f = (charlcd_test_fixture_t){0};
    f->gpio = (charlcd_test_gpio_t){ .now = UINT32_MAX - 100U, .width = width, .rw = rw, .bl = bl };
    f->time = (charlcd_time_t){ .now_us = charlcd_test_clock_now, .context = &f->gpio,
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
        .wait_us = charlcd_test_clock_wait,
#endif
    };
    f->config = (charlcd_parallel_config_t){ .time = &f->time, .gpio_context = &f->gpio,
        .write = charlcd_test_gpio_write, .set_mode = charlcd_test_gpio_mode,
#if CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH
        .width = width,
#endif
#if CHARLCD_ENABLE_BUSY_FLAG
        .rw_available = rw, .read = rw ? charlcd_test_gpio_read : NULL,
#endif
#if CHARLCD_ENABLE_BACKLIGHT
        .backlight_available = bl, .backlight_active_high = false,
#endif
    };
    CHARLCD_TEST_CHECK(charlcd_parallel_timing_set_defaults(&f->config.timing) ==
        CHARLCD_STATUS_OK);
    f->config.timing.setup_us = 3U;
    f->config.timing.enable_high_us = 5U;
    f->config.timing.hold_us = 4U;
#if CHARLCD_ENABLE_BUSY_FLAG
    f->config.timing.turnaround_us = 6U;
#endif
    CHARLCD_TEST_CHECK(charlcd_parallel_create(&f->backend, &f->config, &f->bus) ==
        CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(f->bus.width == width && f->gpio.calls == 0U);
}

/* Check transactional configuration rejection before any hardware access. */
static void charlcd_test_invalid_config(charlcd_test_fixture_t *f)
{
    charlcd_parallel_config_t invalid = f->config;
    invalid.timing.setup_us = 0U;
    CHARLCD_TEST_CHECK(charlcd_parallel_create(&f->backend, &invalid, &f->bus) ==
        CHARLCD_STATUS_INVALID_CONFIG);
    CHARLCD_TEST_CHECK(f->backend.config == &f->config && f->bus.context == &f->backend);
    CHARLCD_TEST_CHECK(f->gpio.calls == 0U);
}

/* Bootstrap and verify raw strobes, inter-transfer waits and clock rollover. */
static void charlcd_test_ready(charlcd_test_fixture_t *f)
{
    uint8_t value = 0U;
    f->gpio.pulses = 0U;
    CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_INIT, 0U, &value) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_BOOTSTRAP, 0U, &value) ==
        CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(f->gpio.pulses == (f->gpio.width == 4U ? 4U : 3U));
    for (unsigned int i = 0U; i < f->gpio.pulses; ++i) {
        CHARLCD_TEST_CHECK(f->gpio.raw[i] == (i == 3U ? 0x20U : 0x30U));
        CHARLCD_TEST_CHECK(!f->gpio.rs[i]);
        if (i != 0U) {
            CHARLCD_TEST_CHECK(f->gpio.edges[i] - f->gpio.edges[i - 1U] >=
                (i == 1U ? 5000U : 150U) + 5U);
        }
    }
    CHARLCD_TEST_CHECK(f->gpio.now - f->gpio.fall >= 150U);
    CHARLCD_TEST_CHECK(f->gpio.now > UINT32_MAX);
    f->gpio.pulses = 0U;
}

/* Exhaustively exercise both write registers and every byte value. */
static void charlcd_test_writes(charlcd_test_fixture_t *f)
{
    for (uint8_t target = 0U; target < 2U; ++target) {
        for (unsigned int byte = 0U; byte < 256U; ++byte) {
            uint8_t value = (uint8_t)byte;
            f->gpio.pulses = 0U;
            CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_WRITE, target, &value) ==
                CHARLCD_STATUS_OK);
            CHARLCD_TEST_CHECK(f->gpio.pulses == (f->gpio.width == 4U ? 2U : 1U));
            CHARLCD_TEST_CHECK(f->gpio.rs[0] == (target != 0U));
            if (f->gpio.width == 4U) {
                CHARLCD_TEST_CHECK(f->gpio.raw[0] == (byte & 0xf0U));
                CHARLCD_TEST_CHECK(f->gpio.raw[1] == ((byte & 0x0fU) << 4U));
                CHARLCD_TEST_CHECK(f->gpio.rs[1] == (target != 0U));
            } else {
                CHARLCD_TEST_CHECK(f->gpio.raw[0] == byte);
            }
        }
    }
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Exhaustively verify returned bytes and restored data direction. */
static void charlcd_test_reads(charlcd_test_fixture_t *f)
{
    for (unsigned int byte = 0U; byte < 256U; ++byte) {
        uint8_t value = 0U;
        f->gpio.pulses = 0U;
        f->gpio.read_byte = (uint8_t)byte;
        CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_READ, 0U, &value) ==
            CHARLCD_STATUS_OK);
        CHARLCD_TEST_CHECK(value == byte && !f->gpio.latch[CHARLCD_PARALLEL_RW]);
        CHARLCD_TEST_CHECK(f->gpio.pulses == (f->gpio.width == 4U ? 2U : 1U));
        for (unsigned int pin = 8U - f->gpio.width; pin < 8U; ++pin) {
            CHARLCD_TEST_CHECK(f->gpio.output[pin]);
        }
    }
}
#endif

#if CHARLCD_ENABLE_BUSY_FLAG && CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/* A retained read survives a rejected request but not the next accepted one. */
static void charlcd_test_retained_read(charlcd_test_fixture_t *f)
{
    const charlcd_bus_ops_t *ops = f->bus.ops;
    void *ctx = f->bus.context;
    uint8_t value = 0U;
    CHARLCD_TEST_CHECK(ops->get_read_result(ctx, &value) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(value == UINT8_MAX);
    CHARLCD_TEST_CHECK(ops->start_write(ctx, 2U, 0U, (uint32_t)f->gpio.now) ==
        CHARLCD_STATUS_INVALID_ARGUMENT);
    CHARLCD_TEST_CHECK(ops->get_read_result(ctx, &value) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(ops->start_read_status(ctx, (uint32_t)f->gpio.now) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(ops->get_read_result(ctx, &value) == CHARLCD_STATUS_BUSY);
    f->gpio.pulses = 0U;
    CHARLCD_TEST_CHECK(charlcd_test_drain(f, CHARLCD_STATUS_OK) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(ops->get_read_result(ctx, &value) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(value == UINT8_MAX);
    f->gpio.pulses = 0U;
    CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_WRITE, 1U, &value) ==
        CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(ops->get_read_result(ctx, &value) == CHARLCD_STATUS_NO_RESULT);
}
#endif

/* Require the successful cleanup electrical state, independent of status. */
static void charlcd_test_safe_idle(const charlcd_test_fixture_t *f)
{
    CHARLCD_TEST_CHECK(!f->gpio.latch[CHARLCD_PARALLEL_E]);
    CHARLCD_TEST_CHECK(!f->gpio.latch[CHARLCD_PARALLEL_RW]);
    for (unsigned int pin = 8U - f->gpio.width; pin < 8U; ++pin) {
        CHARLCD_TEST_CHECK(!f->gpio.output[pin]);
    }
}

/* Prepare a fresh fixture in the correct lifecycle state for the operation. */
static void charlcd_test_prepare(charlcd_test_fixture_t *f, uint8_t op)
{
    uint8_t value = 0U;
    if (op == CHARLCD_TEST_BOOTSTRAP) {
        CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_INIT, 0U, &value) ==
            CHARLCD_STATUS_OK);
    } else if (op != CHARLCD_TEST_INIT) {
        charlcd_test_ready(f);
    }
}

/* Sweep every callback position of each operation, including blocking waits. */
static unsigned int faults(uint8_t width, bool rw, bool bl, uint8_t op)
{
    charlcd_test_fixture_t f;
    uint8_t value = 0xa5U;
    charlcd_test_setup(&f, width, rw, bl);
    charlcd_test_prepare(&f, op);
    unsigned int before = f.gpio.calls;
    CHARLCD_TEST_CHECK(charlcd_test_execute(&f, op, 1U, &value) == CHARLCD_STATUS_OK);
    unsigned int count = f.gpio.calls - before;
    for (unsigned int i = 1U; i <= count; ++i) {
        charlcd_test_setup(&f, width, rw, bl);
        charlcd_test_prepare(&f, op);
        f.gpio.fail_at = f.gpio.calls + i;
        value = 0xa5U;
        charlcd_status_t status = charlcd_test_execute(&f, op, 1U, &value);
        CHARLCD_TEST_CHECK(status == CHARLCD_STATUS_IO_ERROR || status == CHARLCD_STATUS_TIMEOUT);
        CHARLCD_TEST_CHECK(f.gpio.faulted);
        if (op == CHARLCD_TEST_READ) {
            CHARLCD_TEST_CHECK(value == 0xa5U);
        }
        if (op != CHARLCD_TEST_ABORT && op != CHARLCD_TEST_DEINIT) {
            charlcd_test_safe_idle(&f);
        }
        f.gpio.fail_at = 0U;
        CHARLCD_TEST_CHECK(charlcd_test_execute(&f, CHARLCD_TEST_ABORT, 0U, &value) ==
            CHARLCD_STATUS_OK);
        charlcd_test_safe_idle(&f);
        f.gpio.faulted = false;
        charlcd_test_ready(&f);
    }
    return count;
}

#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/* Reject overlapping work, then preempt a transfer with Enable asserted. */
static void charlcd_test_preemption(charlcd_test_fixture_t *f)
{
    const charlcd_bus_ops_t *ops = f->bus.ops;
    void *ctx = f->bus.context;
    f->gpio.pulses = 0U;
    unsigned int before = f->gpio.calls;
    CHARLCD_TEST_CHECK(ops->start_write(ctx, 1U, 0x55U, (uint32_t)f->gpio.now) ==
        CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(ops->start_write(ctx, 0U, 0U, (uint32_t)f->gpio.now) == CHARLCD_STATUS_BUSY);
    CHARLCD_TEST_CHECK(f->gpio.calls == before);
    for (unsigned int i = 0U; i < 100U && !f->gpio.latch[CHARLCD_PARALLEL_E]; ++i) {
        CHARLCD_TEST_CHECK(ops->process(ctx, (uint32_t)f->gpio.now) == CHARLCD_STATUS_BUSY);
        ++f->gpio.now;
    }
    CHARLCD_TEST_CHECK(f->gpio.latch[CHARLCD_PARALLEL_E]);
    f->gpio.aborting = true;
    CHARLCD_TEST_CHECK(CHARLCD_TEST_CONTROL(f, abort) == CHARLCD_STATUS_OK);
    charlcd_test_safe_idle(f);
    f->gpio.aborting = false;
    charlcd_test_ready(f);
}
#endif

/* A cleanup failure must be observable, not silently reported as safe idle. */
static void charlcd_test_double_fault(charlcd_test_fixture_t *f)
{
    uint8_t value = 0x55U;
    f->gpio.fail_at = f->gpio.calls + 1U;
    f->gpio.fail_again = f->gpio.calls + 2U;
    CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_WRITE, 1U, &value) ==
        CHARLCD_STATUS_IO_ERROR);
    f->gpio.fail_at = 0U;
    f->gpio.fail_again = 0U;
    CHARLCD_TEST_CHECK(charlcd_test_execute(f, CHARLCD_TEST_ABORT, 0U, &value) ==
        CHARLCD_STATUS_OK);
    charlcd_test_safe_idle(f);
}

/* Exercise a single physical capability combination. */
static unsigned int scenario(uint8_t width, bool rw, bool bl)
{
    charlcd_test_fixture_t f;
    uint8_t value = 0U;
    charlcd_test_setup(&f, width, rw, bl);
    charlcd_test_invalid_config(&f);
    CHARLCD_TEST_CHECK(charlcd_test_execute(&f, CHARLCD_TEST_WRITE, 0U, &value) ==
        CHARLCD_STATUS_NOT_INITIALIZED);
    charlcd_test_ready(&f);
    CHARLCD_TEST_CHECK(charlcd_test_execute(&f, CHARLCD_TEST_WRITE, 2U, &value) ==
        CHARLCD_STATUS_INVALID_ARGUMENT);
#if CHARLCD_ENABLE_BUSY_FLAG
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    CHARLCD_TEST_CHECK((f.bus.ops->read_status != NULL) == rw);
#else
    CHARLCD_TEST_CHECK((f.bus.ops->start_read_status != NULL) == rw);
    CHARLCD_TEST_CHECK((f.bus.ops->get_read_result != NULL) == rw);
#endif
#endif
#if CHARLCD_ENABLE_BACKLIGHT
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    CHARLCD_TEST_CHECK((f.bus.ops->set_backlight != NULL) == bl);
#else
    CHARLCD_TEST_CHECK((f.bus.ops->start_set_backlight != NULL) == bl);
#endif
#endif
    charlcd_test_writes(&f);
#if CHARLCD_ENABLE_BUSY_FLAG
    if (rw) {
        charlcd_test_reads(&f);
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
        charlcd_test_retained_read(&f);
#endif
    }
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    if (bl) {
        value = 1U;
        CHARLCD_TEST_CHECK(charlcd_test_execute(&f, CHARLCD_TEST_BL, 0U, &value) ==
            CHARLCD_STATUS_OK);
        CHARLCD_TEST_CHECK(!f.gpio.latch[CHARLCD_PARALLEL_BL]);
        value = 0U;
        CHARLCD_TEST_CHECK(charlcd_test_execute(&f, CHARLCD_TEST_BL, 0U, &value) ==
            CHARLCD_STATUS_OK);
        CHARLCD_TEST_CHECK(f.gpio.latch[CHARLCD_PARALLEL_BL]);
    }
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    charlcd_test_preemption(&f);
#endif
    charlcd_test_double_fault(&f);
    unsigned int count = 0U;
    for (uint8_t op = CHARLCD_TEST_INIT; op <= CHARLCD_TEST_DEINIT; ++op) {
        if ((op != CHARLCD_TEST_READ || rw) && (op != CHARLCD_TEST_BL || bl)) {
            count += faults(width, rw, bl, op);
        }
    }
    return count;
}

int main(void)
{
    unsigned int scenarios = 0U;
    unsigned int injected = 0U;
    for (uint8_t width = 4U; width <= 8U; width = (uint8_t)(width + 4U)) {
        if (CHARLCD_PARALLEL_WIDTH != 12U && width != CHARLCD_PARALLEL_WIDTH) {
            continue;
        }
        for (unsigned int rw = 0U; rw <= CHARLCD_ENABLE_BUSY_FLAG; ++rw) {
            for (unsigned int bl = 0U; bl <= CHARLCD_ENABLE_BACKLIGHT; ++bl) {
                injected += scenario(width, rw != 0U, bl != 0U);
                ++scenarios;
            }
        }
    }
    printf("charlcd_parallel: PASS (%u scenarios, %u single callback faults)\n",
        scenarios, injected);
    return EXIT_SUCCESS;
}
