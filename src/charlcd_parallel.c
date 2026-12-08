/* Direct parallel transport: shared electrical sequences, separate execution models. */
#include "charlcd_parallel.h"

#include <stddef.h>

#define CHARLCD_PARALLEL_INITIALIZED (0x01U)
#define CHARLCD_PARALLEL_SYNCED (0x02U)
#define CHARLCD_PARALLEL_READ_VALID (0x04U)
#define CHARLCD_PARALLEL_WAITING (0x01U)
#define CHARLCD_PARALLEL_CLEANUP_FAILED (0x02U)
#define CHARLCD_PARALLEL_SKIP_MODE (0x04U)
#define CHARLCD_PARALLEL_STEP_LIMIT (128U)

enum {
    CHARLCD_OP_IDLE, CHARLCD_OP_INIT, CHARLCD_OP_ABORT, CHARLCD_OP_DEINIT,
    CHARLCD_OP_BOOTSTRAP, CHARLCD_OP_WRITE, CHARLCD_OP_READ, CHARLCD_OP_BL,
    CHARLCD_OP_ERROR
};

enum {
    CHARLCD_ACT_DONE, CHARLCD_ACT_SKIP, CHARLCD_ACT_WRITE, CHARLCD_ACT_MODE,
    CHARLCD_ACT_WAIT, CHARLCD_ACT_READ
};

/* Internal action word (not a public ABI or serialized representation).
 * Bits 0..2: action kind. For GPIO actions, bits 3..6: signal, bits 7..9:
 * value or read-bit index. For WAIT, bits 3..18: full uint16_t delay.
 * Returning one scalar avoids aggregate return storage on Cortex-M0.
 */
typedef uint32_t charlcd_parallel_action_t;

#define CHARLCD_ACTION_KIND(action) ((uint8_t)((action) & 7U))
#define CHARLCD_ACTION_SIGNAL(action) ((uint8_t)(((action) >> 3U) & 15U))
#define CHARLCD_ACTION_VALUE(action) ((uint8_t)(((action) >> 7U) & 7U))
#define CHARLCD_ACTION_DELAY(action) ((uint16_t)((action) >> 3U))

_Static_assert(CHARLCD_ACT_READ <= 7, "Action kind must fit three bits");
_Static_assert(CHARLCD_PARALLEL_BL <= 15, "GPIO signal must fit four bits");

/* Determine controller width without retaining a redundant runtime field. */
static charlcd_bus_width_t charlcd_parallel_width(const charlcd_parallel_config_t *config)
{
#if CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH
    return config->width;
#else
    (void)config;
    return CHARLCD_PARALLEL_WIDTH;
#endif
}

/* Determine the first physical data signal for the selected width. */
static uint8_t charlcd_parallel_first(const charlcd_parallel_config_t *config)
{
    return (uint8_t)(8U - charlcd_parallel_width(config));
}

/* Build a single immediate action without accessing hardware. */
static charlcd_parallel_action_t charlcd_parallel_action(uint8_t kind, uint8_t pin, uint8_t value)
{
    return (uint32_t)kind | ((uint32_t)pin << 3U) | ((uint32_t)value << 7U);
}

/* Represent a physical minimum delay separately from the preceding GPIO action. */
static charlcd_parallel_action_t charlcd_parallel_delay(uint16_t delay_us)
{
    return (uint32_t)CHARLCD_ACT_WAIT | ((uint32_t)delay_us << 3U);
}

/* Normalize a port contract violation; immediate GPIO cannot return BUSY. */
static charlcd_status_t charlcd_parallel_port_status(charlcd_status_t status)
{
    if (status == CHARLCD_STATUS_OK || status == CHARLCD_STATUS_TIMEOUT) {
        return status;
    }
    return CHARLCD_STATUS_IO_ERROR;
}

/* Preload an output before enabling its driver. */
static charlcd_parallel_action_t charlcd_parallel_output(uint8_t step, uint8_t pin, bool level)
{
    if ((step & 1U) == 0U) {
        return charlcd_parallel_action(CHARLCD_ACT_WRITE, pin, (uint8_t)level);
    }
    return charlcd_parallel_action(CHARLCD_ACT_MODE, pin, 1U);
}

/* Establish inactive E and RW before touching any data output driver. */
static charlcd_parallel_action_t charlcd_parallel_idle_prefix(
    const charlcd_parallel_config_t *config,
    uint8_t step
)
{
    if (step < 2U) {
        return charlcd_parallel_output(step, CHARLCD_PARALLEL_E, false);
    }
    if (step == 2U) {
        return charlcd_parallel_delay(config->timing.hold_us);
    }
#if CHARLCD_ENABLE_BUSY_FLAG
    if (config->rw_available) {
        if (step < 5U) {
            return charlcd_parallel_output((uint8_t)(step - 3U), CHARLCD_PARALLEL_RW, false);
        }
        return charlcd_parallel_delay(config->timing.turnaround_us);
    }
#endif
    return charlcd_parallel_action(CHARLCD_ACT_SKIP, 0U, 0U);
}

/* Map initialization and safe-idle release to finite GPIO sequences. */
static charlcd_parallel_action_t charlcd_parallel_lifecycle(
    const charlcd_parallel_config_t *config,
    uint8_t op,
    uint8_t step
)
{
    uint8_t width = charlcd_parallel_width(config);
    uint8_t first = charlcd_parallel_first(config);
    if (step < 6U) {
        return charlcd_parallel_idle_prefix(config, step);
    }
    step = (uint8_t)(step - 6U);
    if (op != CHARLCD_OP_INIT) {
        if (step < width) {
            return charlcd_parallel_action(CHARLCD_ACT_MODE, (uint8_t)(first + step), 0U);
        }
        if (step == width) {
            return charlcd_parallel_action(CHARLCD_ACT_MODE, CHARLCD_PARALLEL_RS, 0U);
        }
    } else {
        if (step < 2U) {
            return charlcd_parallel_output(step, CHARLCD_PARALLEL_RS, false);
        }
        step = (uint8_t)(step - 2U);
        if (step < 2U * width) {
            return charlcd_parallel_output(step, (uint8_t)(first + step / 2U), false);
        }
#if CHARLCD_ENABLE_BACKLIGHT
        step = (uint8_t)(step - 2U * width);
        if (config->backlight_available && step < 2U) {
            return charlcd_parallel_output(step, CHARLCD_PARALLEL_BL,
                config->backlight_initially_enabled == config->backlight_active_high);
        }
#endif
    }
    return charlcd_parallel_action(CHARLCD_ACT_DONE, 0U, 0U);
}

/* Generate one E pulse, including setup, high and hold (HD44780U bus timing). */
static charlcd_parallel_action_t charlcd_parallel_pulse(
    const charlcd_parallel_config_t *config,
    uint8_t step
)
{
    switch (step) {
        case 0: return charlcd_parallel_delay(config->timing.setup_us);
        case 1: return charlcd_parallel_action(CHARLCD_ACT_WRITE, CHARLCD_PARALLEL_E, 1U);
        case 2: return charlcd_parallel_delay(config->timing.enable_high_us);
        case 3: return charlcd_parallel_action(CHARLCD_ACT_WRITE, CHARLCD_PARALLEL_E, 0U);
        case 4: return charlcd_parallel_delay(config->timing.hold_us);
        default: return charlcd_parallel_action(CHARLCD_ACT_DONE, 0U, 0U);
    }
}

/* Emit a raw bootstrap transfer or normal byte, high nibble first. */
static charlcd_parallel_action_t charlcd_parallel_transmit(
    const charlcd_parallel_config_t *config,
    uint8_t op,
    uint8_t step,
    uint8_t value
)
{
    uint8_t width = charlcd_parallel_width(config);
    uint8_t stride = (uint8_t)(width + 6U);
    uint8_t index = 0U;
    uint8_t phase = step;
    uint8_t count = (width == 4U) ? 2U : 1U;
    if (op == CHARLCD_OP_BOOTSTRAP) {
        count = (width == 4U) ? 4U : 3U;
    }
    /* At most four arithmetic subtractions; avoid a software divider. */
    while (phase >= stride && index < count) {
        phase = (uint8_t)(phase - stride);
        index++;
    }
    if (index >= count) {
        return charlcd_parallel_action(CHARLCD_ACT_DONE, 0U, 0U);
    }
    if (op == CHARLCD_OP_BOOTSTRAP) {
        value = (index == 3U) ? 0x20U : 0x30U;
    }
    if (op == CHARLCD_OP_WRITE && width == 4U && index == 1U) {
        value = (uint8_t)((unsigned int)value << 4U);
    }
    if (phase < width) {
        uint8_t pin = (uint8_t)(charlcd_parallel_first(config) + phase);
        return charlcd_parallel_action(CHARLCD_ACT_WRITE, pin,
            (uint8_t)(((unsigned int)value >> pin) & 1U));
    }
    if (phase == width + 5U) {
        if (op == CHARLCD_OP_BOOTSTRAP) {
            return charlcd_parallel_delay(index == 0U ? config->timing.bootstrap_long_us :
                config->timing.bootstrap_short_us);
        }
        return charlcd_parallel_action(CHARLCD_ACT_SKIP, 0U, 0U);
    }
    return charlcd_parallel_pulse(config, (uint8_t)(phase - width));
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Read one complete status byte; the second nibble advances the address cycle. */
static charlcd_parallel_action_t charlcd_parallel_receive(
    const charlcd_parallel_config_t *config,
    uint8_t step
)
{
    uint8_t width = charlcd_parallel_width(config);
    uint8_t first = charlcd_parallel_first(config);
    uint8_t stride = (uint8_t)(width + 5U);
    uint8_t count = (width == 4U) ? 2U : 1U;
    if (step < width) {
        return charlcd_parallel_action(CHARLCD_ACT_MODE, (uint8_t)(first + step), 0U);
    }
    step = (uint8_t)(step - width);
    if (step == 0U) {
        return charlcd_parallel_action(CHARLCD_ACT_WRITE, CHARLCD_PARALLEL_RW, 1U);
    }
    step--;
    if (step < count * stride) {
        uint8_t phase = (step >= stride) ? (uint8_t)(step - stride) : step;
        if (phase < 3U) {
            return charlcd_parallel_pulse(config, phase);
        }
        if (phase < width + 3U) {
            uint8_t pin = (uint8_t)(first + phase - 3U);
            uint8_t bit = (step >= stride) ? (uint8_t)(pin - 4U) : pin;
            return charlcd_parallel_action(CHARLCD_ACT_READ, pin, bit);
        }
        return charlcd_parallel_pulse(config, (uint8_t)(phase - width));
    }
    step = (uint8_t)(step - count * stride);
    if (step == 0U) {
        return charlcd_parallel_action(CHARLCD_ACT_WRITE, CHARLCD_PARALLEL_RW, 0U);
    }
    if (step == 1U) {
        return charlcd_parallel_delay(config->timing.turnaround_us);
    }
    step = (uint8_t)(step - 2U);
    if (step < 2U * width) {
        return charlcd_parallel_output(step, (uint8_t)(first + step / 2U), false);
    }
    return charlcd_parallel_action(CHARLCD_ACT_DONE, 0U, 0U);
}
#endif

/* Dispatch a finite sequence; no physical action is performed by this planner. */
static charlcd_parallel_action_t charlcd_parallel_plan(
    const charlcd_parallel_config_t *config,
    uint8_t op,
    uint8_t step,
    uint8_t value
)
{
    switch (op) {
        case CHARLCD_OP_INIT:
        case CHARLCD_OP_ABORT:
        case CHARLCD_OP_DEINIT:
        case CHARLCD_OP_ERROR:
            return charlcd_parallel_lifecycle(config, op, step);
        case CHARLCD_OP_BOOTSTRAP:
        case CHARLCD_OP_WRITE:
            return charlcd_parallel_transmit(config, op, step, value);
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_OP_READ:
            return charlcd_parallel_receive(config, step);
#endif
#if CHARLCD_ENABLE_BACKLIGHT
        case CHARLCD_OP_BL:
            if (step == 0U) {
                return charlcd_parallel_action(CHARLCD_ACT_WRITE, CHARLCD_PARALLEL_BL,
                    (uint8_t)((value != 0U) == config->backlight_active_high));
            }
            break;
#endif
        default: break;
    }
    return charlcd_parallel_action(CHARLCD_ACT_DONE, 0U, 0U);
}

/* Add RS setup before any transfer; the remainder of the sequence is shared. */
static charlcd_parallel_action_t charlcd_parallel_next(
    const charlcd_parallel_config_t *config,
    uint8_t op,
    uint8_t step,
    uint16_t request
)
{
    if (op == CHARLCD_OP_WRITE || op == CHARLCD_OP_BOOTSTRAP || op == CHARLCD_OP_READ) {
        if (step == 0U) {
            return charlcd_parallel_action(CHARLCD_ACT_WRITE, CHARLCD_PARALLEL_RS,
                (uint8_t)(request >> 8U));
        }
        step--;
    }
    return charlcd_parallel_plan(config, op, step, (uint8_t)request);
}

/* Execute at most one immediate GPIO callback and accumulate a read bit. */
static charlcd_status_t charlcd_parallel_apply(
    const charlcd_parallel_config_t *config,
    charlcd_parallel_action_t action,
    uint8_t *value
)
{
    charlcd_status_t status;
    switch (CHARLCD_ACTION_KIND(action)) {
        case CHARLCD_ACT_WRITE:
            status = config->write(config->gpio_context, CHARLCD_ACTION_SIGNAL(action),
                CHARLCD_ACTION_VALUE(action) != 0U);
            break;
        case CHARLCD_ACT_MODE:
            status = config->set_mode(config->gpio_context, CHARLCD_ACTION_SIGNAL(action),
                CHARLCD_ACTION_VALUE(action) != 0U);
            break;
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_ACT_READ: {
            bool level = false;
            status = config->read(config->gpio_context, CHARLCD_ACTION_SIGNAL(action), &level);
            if (status == CHARLCD_STATUS_OK && level) {
                *value = (uint8_t)(*value | (uint8_t)(1U << CHARLCD_ACTION_VALUE(action)));
            }
            break;
        }
#else
        (void)value;
#endif
        default: return CHARLCD_STATUS_OK;
    }
    return charlcd_parallel_port_status(status);
}

/* Check lifecycle and feature availability before accepting a request. */
static charlcd_status_t charlcd_parallel_check(const charlcd_parallel_t *parallel, uint8_t op)
{
    if (parallel == NULL || parallel->config == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (op == CHARLCD_OP_INIT || op == CHARLCD_OP_ABORT || op == CHARLCD_OP_DEINIT) {
        return CHARLCD_STATUS_OK;
    }
    if ((parallel->flags & CHARLCD_PARALLEL_INITIALIZED) == 0U) {
        return CHARLCD_STATUS_NOT_INITIALIZED;
    }
    if (op != CHARLCD_OP_BOOTSTRAP && op != CHARLCD_OP_BL &&
        (parallel->flags & CHARLCD_PARALLEL_SYNCED) == 0U) {
        return CHARLCD_STATUS_RECOVERY_REQUIRED;
    }
#if CHARLCD_ENABLE_BUSY_FLAG
    if (op == CHARLCD_OP_READ && !parallel->config->rw_available) {
        return CHARLCD_STATUS_NOT_SUPPORTED;
    }
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    if (op == CHARLCD_OP_BL && !parallel->config->backlight_available) {
        return CHARLCD_STATUS_NOT_SUPPORTED;
    }
#endif
    return CHARLCD_STATUS_OK;
}

/* Invalidate results on acceptance and commit lifecycle flags only on success. */
static void charlcd_parallel_finish(charlcd_parallel_t *parallel, uint8_t op)
{
    if (op == CHARLCD_OP_INIT) {
        parallel->flags = CHARLCD_PARALLEL_INITIALIZED;
    } else if (op == CHARLCD_OP_BOOTSTRAP) {
        parallel->flags |= CHARLCD_PARALLEL_SYNCED;
    } else if (op == CHARLCD_OP_ABORT || op == CHARLCD_OP_DEINIT || op == CHARLCD_OP_ERROR) {
        parallel->flags = 0U;
    } else if (op == CHARLCD_OP_READ) {
        parallel->flags |= CHARLCD_PARALLEL_READ_VALID;
    }
}

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/* Execute one action, including a bounded wait. */
static charlcd_status_t charlcd_parallel_block_action(
    const charlcd_parallel_config_t *config,
    charlcd_parallel_action_t action,
    uint8_t *value
)
{
    const charlcd_time_t *time = config->time;
    return CHARLCD_ACTION_KIND(action) == CHARLCD_ACT_WAIT ?
        charlcd_parallel_port_status(time->wait_us(time->context, CHARLCD_ACTION_DELAY(action))) :
        charlcd_parallel_apply(config, action, value);
}

/* Execute a finite sequence locally; continue best-effort cleanup after errors. */
static charlcd_status_t charlcd_parallel_run(
    charlcd_parallel_t *parallel,
    uint8_t op,
    uint16_t request,
    uint8_t *value
)
{
    charlcd_status_t result = CHARLCD_STATUS_OK;
    bool skip_mode = false;
    for (uint8_t step = 0U; step < CHARLCD_PARALLEL_STEP_LIMIT; step++) {
        charlcd_parallel_action_t action = charlcd_parallel_next(parallel->config, op, step,
            request);
        if (CHARLCD_ACTION_KIND(action) == CHARLCD_ACT_DONE) {
            return result;
        }
        if (skip_mode) {
            skip_mode = false;
            continue;
        }
        charlcd_status_t status = charlcd_parallel_block_action(parallel->config, action, value);
        if (status != CHARLCD_STATUS_OK) {
            if (op != CHARLCD_OP_ABORT && op != CHARLCD_OP_DEINIT && op != CHARLCD_OP_ERROR) {
                return status;
            }
            result = CHARLCD_STATUS_IO_ERROR;
            /* A failed preload must not enable an unknown output latch. */
            skip_mode = CHARLCD_ACTION_KIND(action) == CHARLCD_ACT_WRITE;
        }
    }
    return CHARLCD_STATUS_IO_ERROR;
}

/* Execute accepted work and clean up once if it fails. */
static charlcd_status_t charlcd_parallel_execute(
    charlcd_parallel_t *parallel,
    uint8_t op,
    uint16_t request,
    uint8_t *value
)
{
    charlcd_status_t status = charlcd_parallel_check(parallel, op);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    parallel->flags &= (uint8_t)~CHARLCD_PARALLEL_READ_VALID;
    status = charlcd_parallel_run(parallel, op, request, value);
    if (status == CHARLCD_STATUS_OK) {
        charlcd_parallel_finish(parallel, op);
        return status;
    }
    parallel->flags = 0U;
    if (op != CHARLCD_OP_ABORT && op != CHARLCD_OP_DEINIT &&
        charlcd_parallel_run(parallel, CHARLCD_OP_ERROR, 0U, value) != CHARLCD_STATUS_OK) {
        return CHARLCD_STATUS_IO_ERROR;
    }
    return status;
}

/* Bind lifecycle operations to their shared synchronous executor. */
static charlcd_status_t charlcd_parallel_init(void *context)
{
    uint8_t value = 0U;
    return charlcd_parallel_execute(context, CHARLCD_OP_INIT, 0U, &value);
}

/* Cancel any controller synchronization and release data signals. */
static charlcd_status_t charlcd_parallel_abort(void *context)
{
    uint8_t value = 0U;
    return charlcd_parallel_execute(context, CHARLCD_OP_ABORT, 0U, &value);
}

/* Release bus pins without changing backlight state. */
static charlcd_status_t charlcd_parallel_deinit(void *context)
{
    uint8_t value = 0U;
    return charlcd_parallel_execute(context, CHARLCD_OP_DEINIT, 0U, &value);
}

/* Synchronize interface width using raw Function Set strobes. */
static charlcd_status_t charlcd_parallel_bootstrap(void *context)
{
    uint8_t value = 0U;
    return charlcd_parallel_execute(context, CHARLCD_OP_BOOTSTRAP, 0U, &value);
}

/* Pack register selection and byte into the immutable sequence request. */
static charlcd_status_t charlcd_parallel_write(void *context, charlcd_bus_register_t target,
                                               uint8_t value)
{
    if (target > CHARLCD_BUS_REGISTER_DATA) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    uint16_t request = (uint16_t)(((unsigned int)target << 8U) | value);
    return charlcd_parallel_execute(context, CHARLCD_OP_WRITE, request, &value);
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Publish a read byte only after complete electrical success. */
static charlcd_status_t charlcd_parallel_read(void *context, uint8_t *value)
{
    uint8_t sample = 0U;
    if (value == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    charlcd_status_t status = charlcd_parallel_execute(context, CHARLCD_OP_READ, 0U, &sample);
    if (status == CHARLCD_STATUS_OK) {
        *value = sample;
    }
    return status;
}
#endif

#if CHARLCD_ENABLE_BACKLIGHT
/* Apply logical backlight polarity through the common sequence. */
static charlcd_status_t charlcd_parallel_backlight(void *context, bool enabled)
{
    uint8_t value = (uint8_t)enabled;
    return charlcd_parallel_execute(context, CHARLCD_OP_BL, value, &value);
}
#endif
#else
/* Capture a request without touching GPIO; abort may preempt pending work. */
static charlcd_status_t charlcd_parallel_start(
    charlcd_parallel_t *parallel,
    uint8_t op,
    uint8_t target,
    uint8_t value
)
{
    if (parallel == NULL || parallel->config == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (parallel->operation != CHARLCD_OP_IDLE && op != CHARLCD_OP_ABORT) {
        return CHARLCD_STATUS_BUSY;
    }
    charlcd_status_t status = charlcd_parallel_check(parallel, op);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    parallel->flags &= (uint8_t)~CHARLCD_PARALLEL_READ_VALID;
    if (op == CHARLCD_OP_ABORT || op == CHARLCD_OP_INIT || op == CHARLCD_OP_DEINIT) {
        parallel->flags = 0U;
    }
    parallel->operation = op;
    parallel->phase = 0U;
    parallel->io_step = 0U;
    parallel->target = target;
    parallel->value = value;
    parallel->result = CHARLCD_STATUS_OK;
    return CHARLCD_STATUS_OK;
}

/* Accept initialization; electrical work is deferred to process. */
static charlcd_status_t charlcd_parallel_init(void *context, charlcd_time_us_t now_us)
{
    (void)now_us;
    return charlcd_parallel_start(context, CHARLCD_OP_INIT, 0U, 0U);
}

/* Preempt active work and schedule bounded safe-idle release. */
static charlcd_status_t charlcd_parallel_abort(void *context, charlcd_time_us_t now_us)
{
    (void)now_us;
    return charlcd_parallel_start(context, CHARLCD_OP_ABORT, 0U, 0U);
}

/* Accept transport deinitialization. */
static charlcd_status_t charlcd_parallel_deinit(void *context, charlcd_time_us_t now_us)
{
    (void)now_us;
    return charlcd_parallel_start(context, CHARLCD_OP_DEINIT, 0U, 0U);
}

/* Accept the raw interface synchronization sequence. */
static charlcd_status_t charlcd_parallel_bootstrap(void *context, charlcd_time_us_t now_us)
{
    (void)now_us;
    return charlcd_parallel_start(context, CHARLCD_OP_BOOTSTRAP, 0U, 0U);
}

/* Capture register and byte before returning to the owner. */
static charlcd_status_t charlcd_parallel_write(
    void *context,
    charlcd_bus_register_t target,
    uint8_t value,
    charlcd_time_us_t now_us
)
{
    (void)now_us;
    if (target > CHARLCD_BUS_REGISTER_DATA) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    return charlcd_parallel_start(context, CHARLCD_OP_WRITE, target, value);
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Accept a single status read, not a controller-ready polling loop. */
static charlcd_status_t charlcd_parallel_read(void *context, charlcd_time_us_t now_us)
{
    (void)now_us;
    return charlcd_parallel_start(context, CHARLCD_OP_READ, 0U, 0U);
}

/* Expose the retained result without accessing hardware. */
static charlcd_status_t charlcd_parallel_read_result(void *context, uint8_t *value)
{
    const charlcd_parallel_t *parallel = context;
    if (parallel == NULL || value == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (parallel->operation == CHARLCD_OP_READ) {
        return CHARLCD_STATUS_BUSY;
    }
    if ((parallel->flags & CHARLCD_PARALLEL_READ_VALID) == 0U) {
        return CHARLCD_STATUS_NO_RESULT;
    }
    *value = parallel->value;
    return CHARLCD_STATUS_OK;
}
#endif

#if CHARLCD_ENABLE_BACKLIGHT
/* Accept a logical backlight update. */
static charlcd_status_t charlcd_parallel_backlight(void *context, bool enabled,
                                                   charlcd_time_us_t now_us)
{
    (void)now_us;
    return charlcd_parallel_start(context, CHARLCD_OP_BL, 0U, (uint8_t)enabled);
}
#endif

/* Preserve the original failure unless safe-idle cleanup itself fails. */
static void charlcd_parallel_error(charlcd_parallel_t *parallel, charlcd_status_t status)
{
    parallel->flags = 0U;
    if (parallel->operation == CHARLCD_OP_ABORT || parallel->operation == CHARLCD_OP_DEINIT ||
        parallel->operation == CHARLCD_OP_ERROR) {
        parallel->phase |= CHARLCD_PARALLEL_CLEANUP_FAILED;
        return;
    }
    parallel->operation = CHARLCD_OP_ERROR;
    parallel->result = status;
    parallel->io_step = 0U;
    parallel->phase = 0U;
}

/* Complete the pending operation exactly once. */
static charlcd_status_t charlcd_parallel_complete(charlcd_parallel_t *parallel)
{
    charlcd_status_t status = parallel->result;
    if ((parallel->phase & CHARLCD_PARALLEL_CLEANUP_FAILED) != 0U) {
        status = CHARLCD_STATUS_IO_ERROR;
    }
    if (status == CHARLCD_STATUS_OK) {
        charlcd_parallel_finish(parallel, parallel->operation);
    }
    parallel->operation = CHARLCD_OP_IDLE;
    return status;
}

/* Advance one action or wait transition; never catch up in a loop. */
static charlcd_status_t charlcd_parallel_process(void *context, charlcd_time_us_t now_us)
{
    charlcd_parallel_t *parallel = context;
    if (parallel == NULL || parallel->config == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (parallel->operation == CHARLCD_OP_IDLE) {
        return CHARLCD_STATUS_NO_RESULT;
    }
    if ((parallel->phase & CHARLCD_PARALLEL_WAITING) != 0U) {
        if (charlcd_time_deadline_reached(now_us, parallel->deadline_us)) {
            parallel->phase &= (uint8_t)~CHARLCD_PARALLEL_WAITING;
        }
        return CHARLCD_STATUS_BUSY;
    }
    uint16_t request = (uint16_t)(((unsigned int)parallel->target << 8U) | parallel->value);
    charlcd_parallel_action_t action = charlcd_parallel_next(parallel->config, parallel->operation,
        parallel->io_step, request);
    if (CHARLCD_ACTION_KIND(action) == CHARLCD_ACT_DONE) {
        return charlcd_parallel_complete(parallel);
    }
    parallel->io_step++;
    if ((parallel->phase & CHARLCD_PARALLEL_SKIP_MODE) != 0U) {
        parallel->phase &= (uint8_t)~CHARLCD_PARALLEL_SKIP_MODE;
        return CHARLCD_STATUS_BUSY;
    }
    if (CHARLCD_ACTION_KIND(action) == CHARLCD_ACT_WAIT) {
        charlcd_time_us_t interval = (charlcd_time_us_t)CHARLCD_ACTION_DELAY(action) +
            parallel->config->timing.clock_guard_us;
        parallel->deadline_us = charlcd_time_make_deadline(
            charlcd_time_now(parallel->config->time), interval);
        parallel->phase |= CHARLCD_PARALLEL_WAITING;
    } else {
        charlcd_status_t status = charlcd_parallel_apply(
            parallel->config, action, &parallel->value);
        if (status != CHARLCD_STATUS_OK) {
            charlcd_parallel_error(parallel, status);
            /* Skip output activation only for a failed cleanup preload. */
            if (CHARLCD_ACTION_KIND(action) == CHARLCD_ACT_WRITE &&
                (parallel->phase & CHARLCD_PARALLEL_CLEANUP_FAILED) != 0U) {
                parallel->phase |= CHARLCD_PARALLEL_SKIP_MODE;
            }
        }
    }
    return CHARLCD_STATUS_BUSY;
}
#endif

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
#define CHARLCD_COMMON_OPS .init = charlcd_parallel_init, .abort = charlcd_parallel_abort, \
    .deinit = charlcd_parallel_deinit, .bootstrap = charlcd_parallel_bootstrap, \
    .write = charlcd_parallel_write
#define CHARLCD_READ_OPS .read_status = charlcd_parallel_read
#define CHARLCD_BL_OPS .set_backlight = charlcd_parallel_backlight
#else
#define CHARLCD_COMMON_OPS .start_init = charlcd_parallel_init, \
    .start_abort = charlcd_parallel_abort, .start_deinit = charlcd_parallel_deinit, \
    .start_bootstrap = charlcd_parallel_bootstrap, .start_write = charlcd_parallel_write, \
    .process = charlcd_parallel_process
#define CHARLCD_READ_OPS .start_read_status = charlcd_parallel_read, \
    .get_read_result = charlcd_parallel_read_result
#define CHARLCD_BL_OPS .start_set_backlight = charlcd_parallel_backlight
#endif

static const charlcd_bus_ops_t charlcd_parallel_ops = { CHARLCD_COMMON_OPS };
#if CHARLCD_ENABLE_BUSY_FLAG
static const charlcd_bus_ops_t charlcd_parallel_ops_rw = { CHARLCD_COMMON_OPS, CHARLCD_READ_OPS };
#endif
#if CHARLCD_ENABLE_BACKLIGHT
static const charlcd_bus_ops_t charlcd_parallel_ops_bl = { CHARLCD_COMMON_OPS, CHARLCD_BL_OPS };
#endif
#if CHARLCD_ENABLE_BUSY_FLAG && CHARLCD_ENABLE_BACKLIGHT
static const charlcd_bus_ops_t charlcd_parallel_ops_rw_bl = {
    CHARLCD_COMMON_OPS, CHARLCD_READ_OPS, CHARLCD_BL_OPS
};
#endif

/* Select only callbacks physically available on the configured instance. */
static const charlcd_bus_ops_t *charlcd_parallel_select(const charlcd_parallel_config_t *config)
{
#if CHARLCD_ENABLE_BUSY_FLAG && CHARLCD_ENABLE_BACKLIGHT
    if (config->rw_available && config->backlight_available) {
        return &charlcd_parallel_ops_rw_bl;
    }
#endif
#if CHARLCD_ENABLE_BUSY_FLAG
    if (config->rw_available) {
        return &charlcd_parallel_ops_rw;
    }
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    if (config->backlight_available) {
        return &charlcd_parallel_ops_bl;
    }
#endif
    (void)config;
    return &charlcd_parallel_ops;
}

/* =========================================================================
 * API 01: charlcd_parallel_timing_set_defaults
 * ========================================================================= */
charlcd_status_t charlcd_parallel_timing_set_defaults(charlcd_parallel_timing_t *timing)
{
    if (timing == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    *timing = (charlcd_parallel_timing_t){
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
    };
    return CHARLCD_STATUS_OK;
}

/* =========================================================================
 * API 02: charlcd_parallel_create
 * ========================================================================= */

/* Validate physical minimum timing before publishing a backend descriptor. */
static bool charlcd_parallel_timing_valid(const charlcd_parallel_timing_t *timing)
{
    return timing->setup_us >= CHARLCD_PARALLEL_MIN_PHASE_US &&
        timing->enable_high_us >= CHARLCD_PARALLEL_MIN_PHASE_US &&
        timing->hold_us >= CHARLCD_PARALLEL_MIN_PHASE_US &&
        timing->bootstrap_long_us >= CHARLCD_PARALLEL_MIN_BOOTSTRAP_LONG_US &&
        timing->bootstrap_short_us >= CHARLCD_PARALLEL_MIN_BOOTSTRAP_SHORT_US
#if CHARLCD_ENABLE_BUSY_FLAG
        && timing->turnaround_us >= CHARLCD_PARALLEL_MIN_PHASE_US
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
        && timing->clock_guard_us >= 1U
#endif
        ;
}

/* Validate required time and GPIO functions, width and optional read capability. */
static bool charlcd_parallel_config_valid(const charlcd_parallel_config_t *config)
{
    if (config->time == NULL || config->time->now_us == NULL || config->write == NULL ||
        config->set_mode == NULL || !charlcd_parallel_timing_valid(&config->timing)) {
        return false;
    }
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    if (config->time->wait_us == NULL) {
        return false;
    }
#endif
#if CHARLCD_ENABLE_BUSY_FLAG
    if (config->rw_available && config->read == NULL) {
        return false;
    }
#endif
    charlcd_bus_width_t width = charlcd_parallel_width(config);
    return width == CHARLCD_BUS_WIDTH_4BIT || width == CHARLCD_BUS_WIDTH_8BIT;
}

charlcd_status_t charlcd_parallel_create(
    charlcd_parallel_t *parallel,
    const charlcd_parallel_config_t *config,
    charlcd_bus_t *bus
)
{
    if (parallel == NULL || config == NULL || bus == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (!charlcd_parallel_config_valid(config)) {
        return CHARLCD_STATUS_INVALID_CONFIG;
    }
    *parallel = (charlcd_parallel_t){ .config = config };
    *bus = (charlcd_bus_t){ .ops = charlcd_parallel_select(config), .context = parallel,
        .width = charlcd_parallel_width(config) };
    return CHARLCD_STATUS_OK;
}
