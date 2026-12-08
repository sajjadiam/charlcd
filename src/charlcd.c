/* HD44780 controller core; one command planner, two execution models. */
#include "charlcd.h"

#define CHARLCD_SHIFTED (0x01U)
#define CHARLCD_SHADOW_VALID (0x02U)
#define CHARLCD_NO_CELL (0xFFU)
#define CHARLCD_POLL_LIMIT (4096U)
#define CHARLCD_PLAN_LIMIT (256U)

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
enum {
    CHARLCD_OP_INIT = 1, CHARLCD_OP_RECOVER, CHARLCD_OP_ABORT, CHARLCD_OP_DEINIT,
    CHARLCD_OP_DISABLE, CHARLCD_OP_CLEAR, CHARLCD_OP_HOME, CHARLCD_OP_SET_CURSOR,
    CHARLCD_OP_WRITE_CHAR, CHARLCD_OP_WRITE_BUFFER, CHARLCD_OP_WRITE_LINE,
    CHARLCD_OP_WRITE_WRAP, CHARLCD_OP_DISPLAY_STATE, CHARLCD_OP_CUSTOM_CHAR,
#if CHARLCD_ENABLE_BACKLIGHT
    CHARLCD_OP_BACKLIGHT,
#endif
#if CHARLCD_ENABLE_SHADOW_BUFFER
    CHARLCD_OP_SHADOW_UPDATE,
#endif
};
#endif

enum {
    CHARLCD_ACT_DONE, CHARLCD_ACT_SKIP, CHARLCD_ACT_INIT, CHARLCD_ACT_ABORT,
    CHARLCD_ACT_DEINIT, CHARLCD_ACT_BOOTSTRAP, CHARLCD_ACT_POWER_WAIT,
    CHARLCD_ACT_BYTE, CHARLCD_ACT_BACKLIGHT
};

typedef struct {
    const uint8_t *data;
    uint8_t op;
    uint8_t parameter;
    uint8_t start;
    uint8_t length;
    uint8_t total;
    uint8_t index;
    uint8_t sequence;
} charlcd_request_t;

typedef struct {
    uint8_t kind;
    charlcd_bus_register_t target;
    uint8_t value;
} charlcd_action_t;

/* The single-controller DDRAM has different address limits for N=0 and N=1. */
static bool charlcd_address_valid(const charlcd_geometry_t *g, uint8_t address)
{
    if (g->line_mode == CHARLCD_LINE_MODE_1) {
        return address <= 0x4FU;
    }
    return address <= 0x27U || (address >= 0x40U && address <= 0x67U);
}

/* Check one contiguous address range without permitting a bank crossing. */
static bool charlcd_range_valid(const charlcd_geometry_t *g, uint8_t start, uint8_t count)
{
    unsigned int end = (unsigned int)start + count - 1U;
    return end <= UINT8_MAX && charlcd_address_valid(g, start) &&
        charlcd_address_valid(g, (uint8_t)end) &&
        (g->line_mode == CHARLCD_LINE_MODE_1 || ((start ^ end) & 0x40U) == 0U);
}

/* Return the width of one contiguous segment; a split row has two segments. */
static uint8_t charlcd_segment_length(const charlcd_geometry_t *g, uint8_t segment)
{
    if (g->split_column == 0U) {
        return g->columns;
    }
    return segment == 0U ? g->split_column : (uint8_t)(g->columns - g->split_column);
}

/* Reject overlapping or impossible physical maps before accessing a bus. */
static bool charlcd_geometry_valid(const charlcd_geometry_t *g)
{
    if (g->columns == 0U || g->columns > CHARLCD_MAX_COLUMNS || g->rows == 0U ||
        g->rows > CHARLCD_MAX_ROWS || g->line_mode > CHARLCD_LINE_MODE_2 ||
        (unsigned int)g->columns * g->rows > CHARLCD_DDRAM_CAPACITY) {
        return false;
    }
    if ((g->line_mode == CHARLCD_LINE_MODE_1 && g->rows != 1U) ||
        (g->split_column != 0U && (g->rows != 1U || g->line_mode != CHARLCD_LINE_MODE_2 ||
        g->split_column >= g->columns))) {
        return false;
    }
    uint8_t count = g->split_column == 0U ? g->rows : 2U;
    for (uint8_t i = 0U; i < count; ++i) {
        uint8_t start = g->row_offsets[i];
        uint8_t length = charlcd_segment_length(g, i);
        if (!charlcd_range_valid(g, start, length)) {
            return false;
        }
        for (uint8_t j = 0U; j < i; ++j) {
            uint8_t other = g->row_offsets[j];
            if ((unsigned int)start < (unsigned int)other + charlcd_segment_length(g, j) &&
                (unsigned int)other < (unsigned int)start + length) {
                return false;
            }
        }
    }
    for (uint8_t i = count; i < CHARLCD_MAX_ROWS; ++i) {
        if (g->row_offsets[i] != 0U) {
            return false;
        }
    }
    return true;
}

/* Translate a validated row-major cell using at most three row subtractions. */
static uint8_t charlcd_cell_address(const charlcd_geometry_t *g, uint8_t cell)
{
    uint8_t row = 0U;
    while (cell >= g->columns) {
        cell = (uint8_t)(cell - g->columns);
        ++row;
    }
    if (g->split_column != 0U && cell >= g->split_column) {
        return (uint8_t)(g->row_offsets[1] + cell - g->split_column);
    }
    return (uint8_t)(g->row_offsets[row] + cell);
}

/* Find the logical cell of the hardware address, excluding hidden DDRAM. */
static uint8_t charlcd_address_cell(const charlcd_geometry_t *g, uint8_t address)
{
    uint8_t count = g->split_column == 0U ? g->rows : 2U;
    uint8_t base = 0U;
    for (uint8_t i = 0U; i < count; ++i) {
        uint8_t length = charlcd_segment_length(g, i);
        uint8_t start = g->row_offsets[i];
        if (address >= start && (unsigned int)address < (unsigned int)start + length) {
            return (uint8_t)(base + address - start);
        }
        base = (uint8_t)(base + length);
    }
    return CHARLCD_NO_CELL;
}

/* Follow the HD44780 hardware address counter, including bank discontinuities. */
static uint8_t charlcd_next_address(const charlcd_t *lcd)
{
    uint8_t address = lcd->ddram_address;
    bool one = lcd->config->geometry.line_mode == CHARLCD_LINE_MODE_1;
    uint8_t end = one ? 0x4FU : 0x67U;
    if ((lcd->display_state & CHARLCD_DISPLAY_INCREMENT) != 0U) {
        if (!one && address == 0x27U) {
            return 0x40U;
        }
        return address == end ? 0U : (uint8_t)(address + 1U);
    }
    if (!one && address == 0x40U) {
        return 0x27U;
    }
    return address == 0U ? end : (uint8_t)(address - 1U);
}

/* Validate minimum waits and timeout arithmetic without overflowing a sum. */
static bool charlcd_timing_valid(const charlcd_timing_t *t)
{
    charlcd_time_us_t guard = 0U;
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    guard = t->clock_guard_us;
    if (guard == 0U || t->cleanup_timeout_us == 0U ||
        !charlcd_time_interval_is_valid(t->cleanup_timeout_us)) {
        return false;
    }
#endif
    if (t->power_on_us < CHARLCD_MIN_POWER_ON_US ||
        t->command_exec_us < CHARLCD_MIN_COMMAND_EXEC_US ||
        t->clear_home_us < CHARLCD_MIN_CLEAR_HOME_US ||
        !charlcd_time_interval_is_valid(t->init_timeout_us) ||
        !charlcd_time_interval_is_valid(t->operation_timeout_us) ||
        t->byte_timeout_us > t->operation_timeout_us || t->byte_timeout_us <= guard ||
        t->command_exec_us >= t->byte_timeout_us - guard ||
        t->clear_home_us >= t->byte_timeout_us - guard || t->init_timeout_us <= guard ||
        t->power_on_us >= t->init_timeout_us - guard ||
        t->byte_timeout_us >= t->init_timeout_us - guard - t->power_on_us) {
        return false;
    }
#if CHARLCD_ENABLE_BUSY_FLAG
    if (t->busy_poll_us == 0U || t->address_update_us < CHARLCD_MIN_ADDRESS_UPDATE_US ||
        t->busy_poll_us >= t->byte_timeout_us - guard ||
        t->address_update_us >= t->byte_timeout_us - guard) {
        return false;
    }
#endif
    return true;
}

/* Require the selected transport callbacks and coherent clock descriptor. */
static bool charlcd_bus_valid(const charlcd_config_t *c)
{
    if (c->bus == NULL || c->bus->ops == NULL || c->bus->context == NULL ||
        c->time == NULL || c->time->now_us == NULL ||
        (c->bus->width != CHARLCD_BUS_WIDTH_4BIT && c->bus->width != CHARLCD_BUS_WIDTH_8BIT)) {
        return false;
    }
    const charlcd_bus_ops_t *o = c->bus->ops;
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    return c->time->wait_us != NULL && o->init != NULL && o->abort != NULL &&
        o->deinit != NULL && o->bootstrap != NULL && o->write != NULL;
#else
#if CHARLCD_ENABLE_BUSY_FLAG
    if ((o->start_read_status == NULL) != (o->get_read_result == NULL)) {
        return false;
    }
#endif
    return o->start_init != NULL && o->start_abort != NULL && o->start_deinit != NULL &&
        o->start_bootstrap != NULL && o->start_write != NULL && o->process != NULL;
#endif
}

/* Check all immutable instance invariants before publishing it. */
static bool charlcd_config_valid(const charlcd_config_t *c)
{
    if (!charlcd_geometry_valid(&c->geometry) || !charlcd_timing_valid(&c->timing) ||
        !charlcd_bus_valid(c) || c->font > CHARLCD_FONT_5X10 ||
        (c->font == CHARLCD_FONT_5X10 && c->geometry.line_mode != CHARLCD_LINE_MODE_1) ||
        c->initial_display_state > CHARLCD_DISPLAY_VALID_MASK) {
        return false;
    }
#if CHARLCD_ENABLE_SHADOW_BUFFER
    size_t cells = (size_t)c->geometry.columns * c->geometry.rows;
    if (c->shadow_buffer == NULL ? c->shadow_capacity != 0U : c->shadow_capacity < cells) {
        return false;
    }
#endif
    return true;
}

/* Check creation and serialized ownership before accepting normal work. */
static charlcd_status_t charlcd_available(const charlcd_t *lcd)
{
    if (lcd == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (lcd->config == NULL || lcd->state == CHARLCD_STATE_UNCONFIGURED) {
        return CHARLCD_STATUS_NOT_INITIALIZED;
    }
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    if (lcd->operation_state == CHARLCD_OPERATION_ACTIVE) {
        return CHARLCD_STATUS_BUSY;
    }
#endif
    return CHARLCD_STATUS_OK;
}

/* Distinguish readiness from disabled and uncertain controller state. */
static charlcd_status_t charlcd_ready(const charlcd_t *lcd)
{
    charlcd_status_t status = charlcd_available(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    switch (lcd->state) {
        case CHARLCD_STATE_READY: return CHARLCD_STATUS_OK;
        case CHARLCD_STATE_DISABLED: return CHARLCD_STATUS_DISABLED;
        case CHARLCD_STATE_RECOVERY_REQUIRED:
        case CHARLCD_STATE_ERROR: return CHARLCD_STATUS_RECOVERY_REQUIRED;
        default: return CHARLCD_STATUS_NOT_INITIALIZED;
    }
}

/* Identify initialization so raw bootstrap and initial instructions use fixed waits. */
static bool charlcd_is_init(uint8_t op)
{
    return op == CHARLCD_OP_INIT || op == CHARLCD_OP_RECOVER;
}

/* Encode the HD44780 Entry Mode Set instruction from the explicit flags. */
static uint8_t charlcd_entry(uint8_t state)
{
    return (uint8_t)(0x04U | ((state >> 3U) & 3U));
}

/* Encode the HD44780 Display Control instruction. */
static uint8_t charlcd_display(uint8_t state)
{
    return (uint8_t)(0x08U | (state & 7U));
}

/* Build one instruction-register action. */
static charlcd_action_t charlcd_command(uint8_t value)
{
    return (charlcd_action_t){ CHARLCD_ACT_BYTE, CHARLCD_BUS_REGISTER_COMMAND, value };
}

/* Select transport operations and data transfers without touching hardware. */
static charlcd_action_t charlcd_action(uint8_t kind, uint8_t value)
{
    return (charlcd_action_t){ kind, CHARLCD_BUS_REGISTER_DATA, value };
}

/* Plan initialization, with a preemptive safe-idle step only for recovery. */
static charlcd_action_t charlcd_init_plan(const charlcd_t *lcd, charlcd_request_t *r)
{
    uint8_t step = r->sequence++;
    if (r->op == CHARLCD_OP_RECOVER) {
        if (step == 0U) {
            return charlcd_action(CHARLCD_ACT_ABORT, 0U);
        }
        --step;
    }
    const charlcd_config_t *c = lcd->config;
    switch (step) {
        case 0: return charlcd_action(CHARLCD_ACT_INIT, 0U);
        case 1: return charlcd_action(CHARLCD_ACT_POWER_WAIT, 0U);
        case 2: return charlcd_action(CHARLCD_ACT_BOOTSTRAP, 0U);
        case 3: return charlcd_command((uint8_t)(0x20U |
            (c->bus->width == CHARLCD_BUS_WIDTH_8BIT ? 0x10U : 0U) |
            ((unsigned int)c->geometry.line_mode << 3U) | ((unsigned int)c->font << 2U)));
        case 4: return charlcd_command(0x08U);
        case 5: return charlcd_command(0x01U);
        case 6: return charlcd_command(charlcd_entry(c->initial_display_state));
        case 7: return charlcd_command(charlcd_display(c->initial_display_state));
        case 8: return charlcd_command((uint8_t)(0x80U | c->geometry.row_offsets[0]));
        default: return charlcd_action(CHARLCD_ACT_DONE, 0U);
    }
}

/* Plan glyph writes without modifying the cached DDRAM address or entry mode. */
static charlcd_action_t charlcd_glyph_plan(const charlcd_t *lcd, charlcd_request_t *r)
{
    uint8_t step = r->sequence++;
    switch (step) {
        case 0: return charlcd_command(0x06U);
        case 1: return charlcd_command((uint8_t)(0x40U | ((unsigned int)r->parameter << 3U)));
        case 10: return charlcd_command((uint8_t)(0x80U | lcd->ddram_address));
        case 11: return charlcd_command(charlcd_entry(lcd->display_state));
        default:
            if (step >= 2U && step < 10U) {
                return charlcd_action(CHARLCD_ACT_BYTE, (uint8_t)(r->data[step - 2U] & 0x1FU));
            }
            return charlcd_action(CHARLCD_ACT_DONE, 0U);
    }
}

/* Plan one logical cell, explicitly crossing row and split boundaries as needed. */
static charlcd_action_t charlcd_buffer_plan(const charlcd_t *lcd, charlcd_request_t *r)
{
    const charlcd_geometry_t *g = &lcd->config->geometry;
    if (r->index >= r->total) {
#if CHARLCD_ENABLE_SHADOW_BUFFER
        if (r->op == CHARLCD_OP_SHADOW_UPDATE && lcd->ddram_address != g->row_offsets[0]) {
            return charlcd_command((uint8_t)(0x80U | g->row_offsets[0]));
        }
#endif
        return charlcd_action(CHARLCD_ACT_DONE, 0U);
    }
    uint8_t cell = (uint8_t)(r->start + r->index);
    uint8_t value = r->index < r->length ? r->data[r->index] : 0x20U;
#if CHARLCD_ENABLE_SHADOW_BUFFER
    if (r->op == CHARLCD_OP_SHADOW_UPDATE && (lcd->flags & CHARLCD_SHADOW_VALID) != 0U &&
        lcd->config->shadow_buffer[cell] == value) {
        ++r->index;
        return charlcd_action(CHARLCD_ACT_SKIP, 0U);
    }
#endif
    uint8_t address = charlcd_cell_address(g, cell);
    if (address != lcd->ddram_address) {
        return charlcd_command((uint8_t)(0x80U | address));
    }
    ++r->index;
    return charlcd_action(CHARLCD_ACT_BYTE, value);
}

/* Dispatch one finite operation step. Only the executors perform I/O. */
static charlcd_action_t charlcd_plan(const charlcd_t *lcd, charlcd_request_t *r)
{
    if (charlcd_is_init(r->op)) {
        return charlcd_init_plan(lcd, r);
    }
    switch (r->op) {
        case CHARLCD_OP_WRITE_BUFFER:
        case CHARLCD_OP_WRITE_LINE:
        case CHARLCD_OP_WRITE_WRAP:
#if CHARLCD_ENABLE_SHADOW_BUFFER
        case CHARLCD_OP_SHADOW_UPDATE:
#endif
            return charlcd_buffer_plan(lcd, r);
        case CHARLCD_OP_CUSTOM_CHAR: return charlcd_glyph_plan(lcd, r);
        default: break;
    }
    uint8_t step = r->sequence++;
    if (r->op == CHARLCD_OP_DISPLAY_STATE && step == 1U) {
        return charlcd_command(charlcd_display(r->parameter));
    }
    if (step != 0U) {
        return charlcd_action(CHARLCD_ACT_DONE, 0U);
    }
    switch (r->op) {
        case CHARLCD_OP_ABORT:
        case CHARLCD_OP_DISABLE: return charlcd_action(CHARLCD_ACT_ABORT, 0U);
        case CHARLCD_OP_DEINIT: return charlcd_action(CHARLCD_ACT_DEINIT, 0U);
        case CHARLCD_OP_CLEAR: return charlcd_command(0x01U);
        case CHARLCD_OP_HOME: return charlcd_command(0x02U);
        case CHARLCD_OP_SET_CURSOR: return charlcd_command((uint8_t)(0x80U | r->parameter));
        case CHARLCD_OP_WRITE_CHAR: return charlcd_action(CHARLCD_ACT_BYTE, r->parameter);
        case CHARLCD_OP_DISPLAY_STATE: return charlcd_command(charlcd_entry(r->parameter));
#if CHARLCD_ENABLE_BACKLIGHT
        case CHARLCD_OP_BACKLIGHT: return charlcd_action(CHARLCD_ACT_BACKLIGHT, r->parameter);
#endif
        default: return charlcd_action(CHARLCD_ACT_DONE, 0U);
    }
}

#if CHARLCD_ENABLE_SHADOW_BUFFER
/* Clear establishes a known full DDRAM image; the array is at most 80 bytes. */
static void charlcd_shadow_clear(charlcd_t *lcd)
{
    if (lcd->config->shadow_buffer != NULL) {
        unsigned int cells = (unsigned int)lcd->config->geometry.columns *
            lcd->config->geometry.rows;
        for (unsigned int i = 0U; i < cells; ++i) {
            lcd->config->shadow_buffer[i] = 0x20U;
        }
        lcd->flags |= CHARLCD_SHADOW_VALID;
    }
}
#endif

/* Commit only completed DDRAM transfers; CGRAM writes do not advance DDRAM. */
static void charlcd_commit_byte(charlcd_t *lcd, uint8_t op, charlcd_action_t action)
{
    if (op == CHARLCD_OP_CUSTOM_CHAR) {
        return;
    }
    if (action.target == CHARLCD_BUS_REGISTER_DATA) {
#if CHARLCD_ENABLE_SHADOW_BUFFER
        if (lcd->config->shadow_buffer != NULL) {
            uint8_t cell = charlcd_address_cell(&lcd->config->geometry, lcd->ddram_address);
            if (cell != CHARLCD_NO_CELL) {
                lcd->config->shadow_buffer[cell] = action.value;
            }
        }
#endif
        if ((lcd->display_state & CHARLCD_DISPLAY_AUTOSCROLL) != 0U) {
            lcd->flags |= CHARLCD_SHIFTED;
        }
        lcd->ddram_address = charlcd_next_address(lcd);
    } else if ((action.value & 0x80U) != 0U) {
        lcd->ddram_address = (uint8_t)(action.value & 0x7FU);
    } else if (action.value == 1U || action.value == 2U) {
        lcd->ddram_address = 0U;
        lcd->flags &= (uint8_t)~CHARLCD_SHIFTED;
        if (action.value == 1U) {
            lcd->display_state |= CHARLCD_DISPLAY_INCREMENT;
#if CHARLCD_ENABLE_SHADOW_BUFFER
            charlcd_shadow_clear(lcd);
#endif
        }
    }
}

/* Publish high-level state only after the complete public operation succeeds. */
static void charlcd_finish(charlcd_t *lcd, uint8_t op, uint8_t parameter)
{
    if (charlcd_is_init(op)) {
        lcd->state = CHARLCD_STATE_READY;
        lcd->display_state = lcd->config->initial_display_state;
    } else if (op == CHARLCD_OP_ABORT || op == CHARLCD_OP_DISABLE || op == CHARLCD_OP_DEINIT) {
        lcd->flags = 0U;
        lcd->state = op == CHARLCD_OP_ABORT ? CHARLCD_STATE_RECOVERY_REQUIRED :
            (op == CHARLCD_OP_DISABLE ? CHARLCD_STATE_DISABLED : CHARLCD_STATE_DEINITIALIZED);
    } else if (op == CHARLCD_OP_DISPLAY_STATE) {
        lcd->display_state = parameter;
#if CHARLCD_ENABLE_SHADOW_BUFFER
    } else if (op == CHARLCD_OP_SHADOW_UPDATE) {
        lcd->flags |= CHARLCD_SHADOW_VALID;
#endif
    }
}

/* Choose the physical execution delay (HD44780U Table 6). */
static charlcd_time_us_t charlcd_fixed_wait(const charlcd_t *lcd, charlcd_action_t action)
{
    return action.target == CHARLCD_BUS_REGISTER_COMMAND &&
        (action.value == 1U || action.value == 2U) ? lcd->config->timing.clear_home_us :
        lcd->config->timing.command_exec_us;
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Bootstrap uses fixed delays; unavailable RW falls back to fixed timing. */
static bool charlcd_poll_enabled(const charlcd_t *lcd, uint8_t op)
{
    if (charlcd_is_init(op) || !lcd->config->use_busy_flag) {
        return false;
    }
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    return lcd->config->bus->ops->read_status != NULL;
#else
    return lcd->config->bus->ops->start_read_status != NULL;
#endif
}
#endif

/* Bound each public operation using the appropriate configured budget. */
static charlcd_time_us_t charlcd_budget(const charlcd_t *lcd, uint8_t op)
{
    return charlcd_is_init(op) ? lcd->config->timing.init_timeout_us :
        lcd->config->timing.operation_timeout_us;
}

/* BUSY from a synchronous transport or wait callback violates its contract. */
static charlcd_status_t charlcd_terminal(charlcd_status_t status)
{
    return status == CHARLCD_STATUS_BUSY || status == CHARLCD_STATUS_RECOVERY_REQUIRED ?
        CHARLCD_STATUS_IO_ERROR : status;
}

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/* Blocking uses only local request and timeout storage, never the async FSM. */
typedef struct {
    charlcd_time_us_t start;
    charlcd_time_us_t budget;
    charlcd_time_us_t byte_start;
} charlcd_limits_t;

/* Check elapsed time after each bounded platform call. */
static bool charlcd_expired(const charlcd_t *lcd, const charlcd_limits_t *limit, bool byte)
{
    charlcd_time_us_t now = charlcd_time_now(lcd->config->time);
    return charlcd_time_elapsed(limit->start, now) >= limit->budget ||
        (byte && charlcd_time_elapsed(limit->byte_start, now) >=
        lcd->config->timing.byte_timeout_us);
}

/* Enforce the physical interval through the port's bounded wait contract. */
static charlcd_status_t charlcd_wait(const charlcd_t *lcd, charlcd_time_us_t interval)
{
    const charlcd_time_t *time = lcd->config->time;
    return charlcd_terminal(time->wait_us(time->context, interval));
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Bound polling even if the clock stalls; a port wait must also be bounded. */
static charlcd_status_t charlcd_poll(const charlcd_t *lcd, const charlcd_limits_t *limit)
{
    const charlcd_bus_t *bus = lcd->config->bus;
    for (unsigned int i = 0U; i < CHARLCD_POLL_LIMIT; ++i) {
        uint8_t value = 0U;
        if (charlcd_expired(lcd, limit, true)) {
            return CHARLCD_STATUS_TIMEOUT;
        }
        charlcd_status_t status = charlcd_terminal(bus->ops->read_status(bus->context, &value));
        if (status != CHARLCD_STATUS_OK) {
            return status;
        }
        if (charlcd_expired(lcd, limit, true)) {
            return CHARLCD_STATUS_TIMEOUT;
        }
        bool ready = (value & 0x80U) == 0U;
        status = charlcd_wait(lcd, ready ? lcd->config->timing.address_update_us :
            lcd->config->timing.busy_poll_us);
        if (status != CHARLCD_STATUS_OK || ready) {
            return status;
        }
    }
    return CHARLCD_STATUS_TIMEOUT;
}
#endif

/* Execute one byte, including controller execution time and per-byte deadline. */
static charlcd_status_t charlcd_block_byte(
    charlcd_t *lcd,
    uint8_t op,
    charlcd_action_t action,
    charlcd_limits_t *limit
)
{
    const charlcd_bus_t *bus = lcd->config->bus;
    limit->byte_start = charlcd_time_now(lcd->config->time);
    charlcd_status_t status = charlcd_terminal(bus->ops->write(bus->context,
        action.target, action.value));
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    if (charlcd_expired(lcd, limit, true)) {
        return CHARLCD_STATUS_TIMEOUT;
    }
#if CHARLCD_ENABLE_BUSY_FLAG
    if (charlcd_poll_enabled(lcd, op)) {
        status = charlcd_poll(lcd, limit);
    } else
#endif
    {
        status = charlcd_wait(lcd, charlcd_fixed_wait(lcd, action));
    }
    if (status == CHARLCD_STATUS_OK && charlcd_expired(lcd, limit, true)) {
        status = CHARLCD_STATUS_TIMEOUT;
    }
    if (status == CHARLCD_STATUS_OK) {
        charlcd_commit_byte(lcd, op, action);
    }
    return status;
}

/* Run a lifecycle callback or one physical wait; normalize unexpected BUSY. */
static charlcd_status_t charlcd_block_control(const charlcd_t *lcd, charlcd_action_t action)
{
    const charlcd_bus_t *b = lcd->config->bus;
    charlcd_status_t status;
    switch (action.kind) {
        case CHARLCD_ACT_INIT: status = b->ops->init(b->context); break;
        case CHARLCD_ACT_ABORT: status = b->ops->abort(b->context); break;
        case CHARLCD_ACT_DEINIT: status = b->ops->deinit(b->context); break;
        case CHARLCD_ACT_BOOTSTRAP: status = b->ops->bootstrap(b->context); break;
        case CHARLCD_ACT_POWER_WAIT: return charlcd_wait(lcd, lcd->config->timing.power_on_us);
#if CHARLCD_ENABLE_BACKLIGHT
        case CHARLCD_ACT_BACKLIGHT: status = b->ops->set_backlight(b->context,
            action.value != 0U); break;
#endif
        case CHARLCD_ACT_SKIP: return CHARLCD_STATUS_OK;
        default: return CHARLCD_STATUS_IO_ERROR;
    }
    return charlcd_terminal(status);
}

/* Invalidate software state and attempt bounded safe idle once on failure. */
static charlcd_status_t charlcd_block_error(charlcd_t *lcd, charlcd_status_t status)
{
    lcd->flags = 0U;
    const charlcd_bus_t *b = lcd->config->bus;
    if (b->ops->abort(b->context) != CHARLCD_STATUS_OK) {
        lcd->state = CHARLCD_STATE_ERROR;
        return CHARLCD_STATUS_IO_ERROR;
    }
    lcd->state = CHARLCD_STATE_RECOVERY_REQUIRED;
    return status;
}

/* Execute the shared planner in the caller-owned temporary request storage. */
static charlcd_status_t charlcd_submit(charlcd_t *lcd, charlcd_request_t *r)
{
    charlcd_limits_t limit = { .start = charlcd_time_now(lcd->config->time),
        .budget = charlcd_budget(lcd, r->op) };
    for (unsigned int i = 0U; i < CHARLCD_PLAN_LIMIT; ++i) {
        if (charlcd_expired(lcd, &limit, false)) {
            return charlcd_block_error(lcd, CHARLCD_STATUS_TIMEOUT);
        }
        charlcd_action_t action = charlcd_plan(lcd, r);
        if (action.kind == CHARLCD_ACT_DONE) {
            charlcd_finish(lcd, r->op, r->parameter);
            return CHARLCD_STATUS_OK;
        }
        charlcd_status_t status = action.kind == CHARLCD_ACT_BYTE ?
            charlcd_block_byte(lcd, r->op, action, &limit) : charlcd_block_control(lcd, action);
        if (status != CHARLCD_STATUS_OK) {
            return charlcd_block_error(lcd, status);
        }
    }
    return charlcd_block_error(lcd, CHARLCD_STATUS_IO_ERROR);
}
#else
enum {
    CHARLCD_PHASE_PLAN, CHARLCD_PHASE_CONTROL_START, CHARLCD_PHASE_CONTROL_PROCESS,
    CHARLCD_PHASE_POWER_WAIT, CHARLCD_PHASE_WRITE_START, CHARLCD_PHASE_WRITE_PROCESS,
    CHARLCD_PHASE_FIXED_WAIT, CHARLCD_PHASE_BF_WAIT, CHARLCD_PHASE_BF_START,
    CHARLCD_PHASE_BF_PROCESS, CHARLCD_PHASE_BF_RESULT, CHARLCD_PHASE_POST_BF,
    CHARLCD_PHASE_CLEAN_START, CHARLCD_PHASE_CLEAN_PROCESS
};

/* Store only the accepted request, copying glyphs but borrowing text buffers. */
static charlcd_status_t charlcd_submit(charlcd_t *lcd, charlcd_request_t r)
{
    lcd->operation = r.op;
    lcd->operation_state = CHARLCD_OPERATION_ACTIVE;
    lcd->phase = CHARLCD_PHASE_PLAN;
    lcd->parameter = r.parameter;
    lcd->start_cell = r.start;
    lcd->length = r.length;
    lcd->total = r.total;
    lcd->index = 0U;
    lcd->sequence_index = 0U;
    lcd->pending_flags = 0U;
    if (r.op == CHARLCD_OP_CUSTOM_CHAR) {
        for (uint8_t i = 0U; i < CHARLCD_CUSTOM_CHAR_BYTES; ++i) {
            lcd->pending.glyph[i] = r.data[i];
        }
    } else {
        lcd->pending.buffer = r.data;
    }
    lcd->operation_deadline_us = charlcd_time_make_deadline(charlcd_time_now(lcd->config->time),
        charlcd_budget(lcd, r.op));
    return CHARLCD_STATUS_OK;
}

/* Schedule a minimum delay using a fresh post-event clock sample and margin. */
static void charlcd_schedule(charlcd_t *lcd, charlcd_time_us_t delay, uint8_t phase)
{
    lcd->deadline_us = charlcd_time_make_deadline(charlcd_time_now(lcd->config->time),
        delay + lcd->config->timing.clock_guard_us);
    lcd->phase = phase;
}

/* Retain terminal status and stop accessing the borrowed payload. */
static charlcd_status_t charlcd_complete(charlcd_t *lcd, charlcd_status_t status)
{
    lcd->last_status = status;
    lcd->operation_state = status == CHARLCD_STATUS_OK ? CHARLCD_OPERATION_SUCCEEDED :
        (status == CHARLCD_STATUS_CANCELLED ? CHARLCD_OPERATION_CANCELLED :
        CHARLCD_OPERATION_FAILED);
    lcd->pending.buffer = NULL;
    return status;
}

/* Preserve failure reason while scheduling a separate bounded cleanup. */
static charlcd_status_t charlcd_fail(charlcd_t *lcd, charlcd_status_t status)
{
    lcd->flags = 0U;
    if (lcd->phase >= CHARLCD_PHASE_CLEAN_START) {
        lcd->state = CHARLCD_STATE_ERROR;
        return charlcd_complete(lcd, CHARLCD_STATUS_IO_ERROR);
    }
    lcd->state = CHARLCD_STATE_RECOVERY_REQUIRED;
    lcd->pending_flags = charlcd_terminal(status);
    lcd->pending.buffer = NULL;
    lcd->phase = CHARLCD_PHASE_CLEAN_START;
    lcd->operation_deadline_us = charlcd_time_make_deadline(charlcd_time_now(lcd->config->time),
        lcd->config->timing.cleanup_timeout_us);
    return CHARLCD_STATUS_BUSY;
}

/* Reconstruct a small planner view; all durable progress stays in the instance. */
static charlcd_status_t charlcd_plan_step(charlcd_t *lcd, charlcd_time_us_t now)
{
    charlcd_request_t r = { .data = lcd->operation == CHARLCD_OP_CUSTOM_CHAR ?
        lcd->pending.glyph : lcd->pending.buffer, .op = lcd->operation, .parameter = lcd->parameter,
        .start = lcd->start_cell, .length = lcd->length, .total = lcd->total,
        .index = lcd->index, .sequence = lcd->sequence_index };
    charlcd_action_t action = charlcd_plan(lcd, &r);
    lcd->index = r.index;
    lcd->sequence_index = r.sequence;
    switch (action.kind) {
        case CHARLCD_ACT_DONE:
            charlcd_finish(lcd, lcd->operation, lcd->parameter);
            return charlcd_complete(lcd, CHARLCD_STATUS_OK);
        case CHARLCD_ACT_SKIP: break;
        case CHARLCD_ACT_POWER_WAIT:
            charlcd_schedule(lcd, lcd->config->timing.power_on_us, CHARLCD_PHASE_POWER_WAIT);
            break;
        case CHARLCD_ACT_BYTE:
            lcd->current_target = action.target;
            lcd->current_byte = action.value;
            lcd->byte_deadline_us = charlcd_time_make_deadline(now,
                lcd->config->timing.byte_timeout_us);
            lcd->phase = CHARLCD_PHASE_WRITE_START;
            break;
        default:
            lcd->current_byte = action.kind;
            lcd->phase = CHARLCD_PHASE_CONTROL_START;
            break;
    }
    return CHARLCD_STATUS_BUSY;
}

/* Start one accepted transport lifecycle request; retry rejected BUSY only until deadline. */
static charlcd_status_t charlcd_control_start(charlcd_t *lcd, charlcd_time_us_t now)
{
    const charlcd_bus_t *b = lcd->config->bus;
    charlcd_status_t status;
    switch (lcd->current_byte) {
        case CHARLCD_ACT_INIT: status = b->ops->start_init(b->context, now); break;
        case CHARLCD_ACT_ABORT: status = b->ops->start_abort(b->context, now); break;
        case CHARLCD_ACT_DEINIT: status = b->ops->start_deinit(b->context, now); break;
        case CHARLCD_ACT_BOOTSTRAP: status = b->ops->start_bootstrap(b->context, now); break;
#if CHARLCD_ENABLE_BACKLIGHT
        case CHARLCD_ACT_BACKLIGHT: status = b->ops->start_set_backlight(b->context,
            lcd->parameter != 0U, now); break;
#endif
        default: return charlcd_fail(lcd, CHARLCD_STATUS_IO_ERROR);
    }
    if (status == CHARLCD_STATUS_OK) {
        lcd->phase = CHARLCD_PHASE_CONTROL_PROCESS;
    } else if (status != CHARLCD_STATUS_BUSY) {
        return charlcd_fail(lcd, status);
    }
    return CHARLCD_STATUS_BUSY;
}

/* Finish one electrical byte only after the controller's minimum delay has passed. */
static charlcd_status_t charlcd_byte_complete(charlcd_t *lcd)
{
    charlcd_commit_byte(lcd, lcd->operation, (charlcd_action_t){ CHARLCD_ACT_BYTE,
        lcd->current_target, lcd->current_byte });
    lcd->phase = CHARLCD_PHASE_PLAN;
    return CHARLCD_STATUS_BUSY;
}

/* Start a byte or status read; BUSY here means no request was accepted. */
static charlcd_status_t charlcd_byte_start(charlcd_t *lcd, charlcd_time_us_t now)
{
    const charlcd_bus_t *b = lcd->config->bus;
    charlcd_status_t status;
    if (lcd->phase == CHARLCD_PHASE_WRITE_START) {
        status = b->ops->start_write(b->context, lcd->current_target, lcd->current_byte, now);
        if (status == CHARLCD_STATUS_OK) {
            lcd->phase = CHARLCD_PHASE_WRITE_PROCESS;
        }
#if CHARLCD_ENABLE_BUSY_FLAG
    } else {
        status = b->ops->start_read_status(b->context, now);
        if (status == CHARLCD_STATUS_OK) {
            lcd->phase = CHARLCD_PHASE_BF_PROCESS;
        }
#endif
    }
#if !CHARLCD_ENABLE_BUSY_FLAG
    else {
        return charlcd_fail(lcd, CHARLCD_STATUS_IO_ERROR);
    }
#endif
    return status == CHARLCD_STATUS_OK || status == CHARLCD_STATUS_BUSY ?
        CHARLCD_STATUS_BUSY : charlcd_fail(lcd, status);
}

/* Process one backend transition and schedule the next core phase on success. */
static charlcd_status_t charlcd_bus_step(charlcd_t *lcd, charlcd_time_us_t now)
{
    const charlcd_bus_t *b = lcd->config->bus;
    charlcd_status_t status = b->ops->process(b->context, now);
    if (status != CHARLCD_STATUS_OK) {
        return status == CHARLCD_STATUS_BUSY ? status : charlcd_fail(lcd, status);
    }
    if (lcd->phase == CHARLCD_PHASE_CONTROL_PROCESS) {
        lcd->phase = CHARLCD_PHASE_PLAN;
    } else if (lcd->phase == CHARLCD_PHASE_WRITE_PROCESS) {
#if CHARLCD_ENABLE_BUSY_FLAG
        if (charlcd_poll_enabled(lcd, lcd->operation)) {
            lcd->phase = CHARLCD_PHASE_BF_START;
            return CHARLCD_STATUS_BUSY;
        }
#endif
        charlcd_schedule(lcd, charlcd_fixed_wait(lcd, (charlcd_action_t){ CHARLCD_ACT_BYTE,
            lcd->current_target, lcd->current_byte }), CHARLCD_PHASE_FIXED_WAIT);
    } else {
        lcd->phase = CHARLCD_PHASE_BF_RESULT;
    }
    return CHARLCD_STATUS_BUSY;
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Retrieve one complete status byte and enforce tADD after BF clears. */
static charlcd_status_t charlcd_bf_result(charlcd_t *lcd)
{
    const charlcd_bus_t *b = lcd->config->bus;
    uint8_t value = 0U;
    charlcd_status_t status = b->ops->get_read_result(b->context, &value);
    if (status != CHARLCD_STATUS_OK) {
        return charlcd_fail(lcd, charlcd_terminal(status));
    }
    bool ready = (value & 0x80U) == 0U;
    charlcd_schedule(lcd, ready ? lcd->config->timing.address_update_us :
        lcd->config->timing.busy_poll_us, ready ? CHARLCD_PHASE_POST_BF : CHARLCD_PHASE_BF_WAIT);
    return CHARLCD_STATUS_BUSY;
}
#endif

/* Retire minimum waits without starting a second backend transition. */
static charlcd_status_t charlcd_wait_step(charlcd_t *lcd, charlcd_time_us_t now)
{
    if (!charlcd_time_deadline_reached(now, lcd->deadline_us)) {
        return CHARLCD_STATUS_BUSY;
    }
    if (lcd->phase == CHARLCD_PHASE_POWER_WAIT) {
        lcd->phase = CHARLCD_PHASE_PLAN;
    } else if (lcd->phase == CHARLCD_PHASE_BF_WAIT) {
        lcd->phase = CHARLCD_PHASE_BF_START;
    } else {
        return charlcd_byte_complete(lcd);
    }
    return CHARLCD_STATUS_BUSY;
}

/* Abort accepted work once, then report the retained original error after safe idle. */
static charlcd_status_t charlcd_cleanup_step(charlcd_t *lcd, charlcd_time_us_t now)
{
    const charlcd_bus_t *b = lcd->config->bus;
    if (lcd->phase == CHARLCD_PHASE_CLEAN_START) {
        charlcd_status_t status = b->ops->start_abort(b->context, now);
        if (status != CHARLCD_STATUS_OK) {
            return charlcd_fail(lcd, CHARLCD_STATUS_IO_ERROR);
        }
        lcd->phase = CHARLCD_PHASE_CLEAN_PROCESS;
        return CHARLCD_STATUS_BUSY;
    }
    charlcd_status_t status = b->ops->process(b->context, now);
    if (status == CHARLCD_STATUS_BUSY) {
        return status;
    }
    return status == CHARLCD_STATUS_OK ? charlcd_complete(lcd, lcd->pending_flags) :
        charlcd_fail(lcd, CHARLCD_STATUS_IO_ERROR);
}
#endif

/* Keep the temporary request in the caller for blocking execution.
 * Non-blocking submission retains only the payload and scalar fields, and
 * keeps its existing by-value calling convention to avoid a code-size penalty.
 * Neither implementation retains the address of the temporary request.
 */
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
#define CHARLCD_SUBMIT_REQUEST(lcd, ...) charlcd_submit((lcd), &(charlcd_request_t){ __VA_ARGS__ })
#else
#define CHARLCD_SUBMIT_REQUEST(lcd, ...) charlcd_submit((lcd), (charlcd_request_t){ __VA_ARGS__ })
#endif

/* Submit a scalar operation only after normal-state validation. */
static charlcd_status_t charlcd_scalar(charlcd_t *lcd, uint8_t op, uint8_t parameter)
{
    charlcd_status_t status = charlcd_ready(lcd);
    return status == CHARLCD_STATUS_OK ?
        CHARLCD_SUBMIT_REQUEST(lcd, .op = op, .parameter = parameter) : status;
}

/* Validate the bounded row-major write before retaining any source pointer. */
static charlcd_status_t charlcd_buffer(
    charlcd_t *lcd,
    uint8_t op,
    const uint8_t *data,
    size_t length
)
{
    charlcd_status_t status = charlcd_ready(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    if (data == NULL && length != 0U) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (length == 0U && op != CHARLCD_OP_WRITE_LINE) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    if ((lcd->display_state & (CHARLCD_DISPLAY_INCREMENT | CHARLCD_DISPLAY_AUTOSCROLL)) !=
        CHARLCD_DISPLAY_INCREMENT) {
        return CHARLCD_STATUS_INVALID_CONFIG;
    }
    const charlcd_geometry_t *g = &lcd->config->geometry;
    uint8_t cell = charlcd_address_cell(g, lcd->ddram_address);
    if (cell == CHARLCD_NO_CELL) {
        return CHARLCD_STATUS_OUT_OF_RANGE;
    }
    uint8_t column = cell;
    while (column >= g->columns) {
        column = (uint8_t)(column - g->columns);
    }
    unsigned int remaining = op == CHARLCD_OP_WRITE_WRAP ?
        (unsigned int)g->columns * g->rows - cell : (unsigned int)g->columns - column;
    if (length > remaining) {
        return CHARLCD_STATUS_OUT_OF_RANGE;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = op, .data = data, .start = cell,
        .length = (uint8_t)length,
        .total = (uint8_t)(op == CHARLCD_OP_WRITE_LINE ? remaining : length));
}

/* =========================================================================
 * API 01: charlcd_timing_set_defaults
 * ========================================================================= */
charlcd_status_t charlcd_timing_set_defaults(charlcd_timing_t *timing)
{
    if (timing == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    *timing = (charlcd_timing_t){ .power_on_us = CHARLCD_DEFAULT_POWER_ON_US,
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
    };
    return CHARLCD_STATUS_OK;
}

/* =========================================================================
 * API 02: charlcd_geometry_set_default
 * ========================================================================= */
charlcd_status_t charlcd_geometry_set_default(
    charlcd_geometry_t *geometry,
    uint8_t columns,
    uint8_t rows
)
{
    if (geometry == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    bool valid = (rows == 1U && (columns == 8U || columns == 16U)) ||
        (rows == 2U && (columns == 8U || columns == 16U || columns == 20U || columns == 40U)) ||
        (rows == 4U && (columns == 16U || columns == 20U));
    if (!valid) {
        return CHARLCD_STATUS_INVALID_CONFIG;
    }
    *geometry = (charlcd_geometry_t){ .columns = columns, .rows = rows,
        .row_offsets = { 0U, rows > 1U ? 0x40U : 0U, rows == 4U ? columns : 0U,
            rows == 4U ? (uint8_t)(0x40U + columns) : 0U },
        .line_mode = rows == 1U ? CHARLCD_LINE_MODE_1 : CHARLCD_LINE_MODE_2 };
    return CHARLCD_STATUS_OK;
}

/* =========================================================================
 * API 03: charlcd_create
 * ========================================================================= */
charlcd_status_t charlcd_create(charlcd_t *lcd, const charlcd_config_t *config)
{
    if (lcd == NULL || config == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (!charlcd_config_valid(config)) {
        return CHARLCD_STATUS_INVALID_CONFIG;
    }
    *lcd = (charlcd_t){ .config = config, .state = CHARLCD_STATE_UNINITIALIZED,
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
        .last_status = CHARLCD_STATUS_NO_RESULT,
#endif
    };
    return CHARLCD_STATUS_OK;
}

/* =========================================================================
 * API 04: charlcd_init
 * ========================================================================= */
charlcd_status_t charlcd_init(charlcd_t *lcd)
{
    charlcd_status_t status = charlcd_available(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    if (lcd->state != CHARLCD_STATE_UNINITIALIZED && lcd->state != CHARLCD_STATE_DEINITIALIZED) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_INIT);
}

/* =========================================================================
 * API 05: charlcd_recover
 * ========================================================================= */
charlcd_status_t charlcd_recover(charlcd_t *lcd)
{
    charlcd_status_t status = charlcd_available(lcd);
    return status == CHARLCD_STATUS_OK ?
        CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_RECOVER) : status;
}

/* =========================================================================
 * API 06: charlcd_abort
 * ========================================================================= */
charlcd_status_t charlcd_abort(charlcd_t *lcd)
{
    charlcd_status_t status = charlcd_available(lcd);
    if (status != CHARLCD_STATUS_OK && status != CHARLCD_STATUS_BUSY) {
        return status;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_ABORT);
}

/* =========================================================================
 * API 07: charlcd_disable
 * ========================================================================= */
charlcd_status_t charlcd_disable(charlcd_t *lcd)
{
    charlcd_status_t status = charlcd_available(lcd);
    return status == CHARLCD_STATUS_OK ?
        CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_DISABLE) : status;
}

/* =========================================================================
 * API 08: charlcd_deinit
 * ========================================================================= */
charlcd_status_t charlcd_deinit(charlcd_t *lcd)
{
    charlcd_status_t status = charlcd_available(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    if (lcd->state == CHARLCD_STATE_ERROR) {
        return CHARLCD_STATUS_RECOVERY_REQUIRED;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_DEINIT);
}

/* =========================================================================
 * API 09: charlcd_clear
 * ========================================================================= */
charlcd_status_t charlcd_clear(charlcd_t *lcd)
{
    return charlcd_scalar(lcd, CHARLCD_OP_CLEAR, 0U);
}

/* =========================================================================
 * API 10: charlcd_home
 * ========================================================================= */
charlcd_status_t charlcd_home(charlcd_t *lcd)
{
    return charlcd_scalar(lcd, CHARLCD_OP_HOME, 0U);
}

/* =========================================================================
 * API 11: charlcd_set_cursor
 * ========================================================================= */
charlcd_status_t charlcd_set_cursor(charlcd_t *lcd, uint8_t row, uint8_t column)
{
    charlcd_status_t status = charlcd_ready(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    const charlcd_geometry_t *g = &lcd->config->geometry;
    if (row >= g->rows || column >= g->columns) {
        return CHARLCD_STATUS_OUT_OF_RANGE;
    }
    uint8_t address = charlcd_cell_address(g, (uint8_t)((unsigned int)row * g->columns + column));
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_SET_CURSOR,
        .parameter = address);
}

/* =========================================================================
 * API 12: charlcd_write_char
 * ========================================================================= */
charlcd_status_t charlcd_write_char(charlcd_t *lcd, uint8_t value)
{
    charlcd_status_t status = charlcd_ready(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    if (charlcd_address_cell(&lcd->config->geometry, lcd->ddram_address) == CHARLCD_NO_CELL) {
        return CHARLCD_STATUS_OUT_OF_RANGE;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_WRITE_CHAR,
        .parameter = value);
}

/* =========================================================================
 * API 13: charlcd_write_buffer
 * ========================================================================= */
charlcd_status_t charlcd_write_buffer(charlcd_t *lcd, const uint8_t *data, size_t length)
{
    return charlcd_buffer(lcd, CHARLCD_OP_WRITE_BUFFER, data, length);
}

/* =========================================================================
 * API 14: charlcd_write_line
 * ========================================================================= */
charlcd_status_t charlcd_write_line(charlcd_t *lcd, const uint8_t *data, size_t length)
{
    return charlcd_buffer(lcd, CHARLCD_OP_WRITE_LINE, data, length);
}

/* =========================================================================
 * API 15: charlcd_write_wrap
 * ========================================================================= */
charlcd_status_t charlcd_write_wrap(charlcd_t *lcd, const uint8_t *data, size_t length)
{
    return charlcd_buffer(lcd, CHARLCD_OP_WRITE_WRAP, data, length);
}

/* =========================================================================
 * API 16: charlcd_set_display_state
 * ========================================================================= */
charlcd_status_t charlcd_set_display_state(charlcd_t *lcd, charlcd_display_state_t state)
{
    if (state > CHARLCD_DISPLAY_VALID_MASK) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    return charlcd_scalar(lcd, CHARLCD_OP_DISPLAY_STATE, state);
}

/* =========================================================================
 * API 17: charlcd_create_char
 * ========================================================================= */
charlcd_status_t charlcd_create_char(
    charlcd_t *lcd,
    uint8_t slot,
    const uint8_t bitmap[CHARLCD_CUSTOM_CHAR_BYTES]
)
{
    charlcd_status_t status = charlcd_ready(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    if (bitmap == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (slot >= CHARLCD_CUSTOM_CHAR_SLOT_COUNT) {
        return CHARLCD_STATUS_OUT_OF_RANGE;
    }
    if (lcd->config->font != CHARLCD_FONT_5X8) {
        return CHARLCD_STATUS_NOT_SUPPORTED;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_CUSTOM_CHAR,
        .parameter = slot, .data = bitmap);
}

#if CHARLCD_ENABLE_BACKLIGHT
/* =========================================================================
 * API 18: charlcd_set_backlight
 * ========================================================================= */
charlcd_status_t charlcd_set_backlight(charlcd_t *lcd, bool enabled)
{
    charlcd_status_t status = charlcd_ready(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    if (lcd->config->bus->ops->set_backlight == NULL) {
#else
    if (lcd->config->bus->ops->start_set_backlight == NULL) {
#endif
        return CHARLCD_STATUS_NOT_SUPPORTED;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_BACKLIGHT,
        .parameter = (uint8_t)enabled);
}
#endif

#if CHARLCD_ENABLE_SHADOW_BUFFER
/* =========================================================================
 * API 19: charlcd_update_frame
 * ========================================================================= */
charlcd_status_t charlcd_update_frame(charlcd_t *lcd, const uint8_t *data, size_t length)
{
    charlcd_status_t status = charlcd_ready(lcd);
    if (status != CHARLCD_STATUS_OK) {
        return status;
    }
    if (data == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (lcd->config->shadow_buffer == NULL) {
        return CHARLCD_STATUS_NOT_SUPPORTED;
    }
    size_t cells = (size_t)lcd->config->geometry.columns * lcd->config->geometry.rows;
    if (length != cells || data == lcd->config->shadow_buffer) {
        return CHARLCD_STATUS_INVALID_ARGUMENT;
    }
    if ((lcd->flags & CHARLCD_SHIFTED) != 0U ||
        (lcd->display_state & (CHARLCD_DISPLAY_INCREMENT | CHARLCD_DISPLAY_AUTOSCROLL)) !=
        CHARLCD_DISPLAY_INCREMENT) {
        return CHARLCD_STATUS_INVALID_CONFIG;
    }
    return CHARLCD_SUBMIT_REQUEST(lcd, .op = CHARLCD_OP_SHADOW_UPDATE, .data = data,
        .length = (uint8_t)length, .total = (uint8_t)length);
}
#endif

/* =========================================================================
 * API 20: charlcd_get_state
 * ========================================================================= */
charlcd_state_t charlcd_get_state(const charlcd_t *lcd)
{
    return lcd == NULL ? CHARLCD_STATE_UNCONFIGURED : lcd->state;
}

/* =========================================================================
 * API 21: charlcd_get_display_state
 * ========================================================================= */
charlcd_status_t charlcd_get_display_state(const charlcd_t *lcd, charlcd_display_state_t *state)
{
    if (state == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    charlcd_status_t status = charlcd_ready(lcd);
    if (status == CHARLCD_STATUS_OK) {
        *state = lcd->display_state;
    }
    return status;
}

#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/* =========================================================================
 * API 22: charlcd_get_operation
 * ========================================================================= */
charlcd_operation_t charlcd_get_operation(const charlcd_t *lcd)
{
    return lcd == NULL ? CHARLCD_OP_NONE : lcd->operation;
}

/* =========================================================================
 * API 23: charlcd_get_operation_state
 * ========================================================================= */
charlcd_operation_state_t charlcd_get_operation_state(const charlcd_t *lcd)
{
    return lcd == NULL ? CHARLCD_OPERATION_FAILED : lcd->operation_state;
}

/* =========================================================================
 * API 24: charlcd_get_last_status
 * ========================================================================= */
charlcd_status_t charlcd_get_last_status(const charlcd_t *lcd)
{
    if (lcd == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    return lcd->config == NULL ? CHARLCD_STATUS_NO_RESULT : lcd->last_status;
}

/* =========================================================================
 * API 25: charlcd_is_busy
 * ========================================================================= */
bool charlcd_is_busy(const charlcd_t *lcd)
{
    return lcd != NULL && lcd->operation_state == CHARLCD_OPERATION_ACTIVE;
}

/* =========================================================================
 * API 26: charlcd_process
 * ========================================================================= */
charlcd_status_t charlcd_process(charlcd_t *lcd)
{
    if (lcd == NULL) {
        return CHARLCD_STATUS_NULL_POINTER;
    }
    if (lcd->config == NULL) {
        return CHARLCD_STATUS_NOT_INITIALIZED;
    }
    if (!charlcd_is_busy(lcd)) {
        return CHARLCD_STATUS_OK;
    }
    charlcd_time_us_t now = charlcd_time_now(lcd->config->time);
    if (charlcd_time_deadline_reached(now, lcd->operation_deadline_us) ||
        (lcd->phase >= CHARLCD_PHASE_WRITE_START && lcd->phase <= CHARLCD_PHASE_POST_BF &&
        charlcd_time_deadline_reached(now, lcd->byte_deadline_us))) {
        return charlcd_fail(lcd, CHARLCD_STATUS_TIMEOUT);
    }
    switch (lcd->phase) {
        case CHARLCD_PHASE_PLAN: return charlcd_plan_step(lcd, now);
        case CHARLCD_PHASE_CONTROL_START: return charlcd_control_start(lcd, now);
        case CHARLCD_PHASE_WRITE_START:
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_PHASE_BF_START:
#endif
            return charlcd_byte_start(lcd, now);
        case CHARLCD_PHASE_CONTROL_PROCESS:
        case CHARLCD_PHASE_WRITE_PROCESS:
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_PHASE_BF_PROCESS:
#endif
            return charlcd_bus_step(lcd, now);
        case CHARLCD_PHASE_POWER_WAIT:
        case CHARLCD_PHASE_FIXED_WAIT:
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_PHASE_BF_WAIT:
        case CHARLCD_PHASE_POST_BF:
#endif
            return charlcd_wait_step(lcd, now);
#if CHARLCD_ENABLE_BUSY_FLAG
        case CHARLCD_PHASE_BF_RESULT: return charlcd_bf_result(lcd);
#endif
        case CHARLCD_PHASE_CLEAN_START:
        case CHARLCD_PHASE_CLEAN_PROCESS: return charlcd_cleanup_step(lcd, now);
        default: return charlcd_fail(lcd, CHARLCD_STATUS_IO_ERROR);
    }
}
#endif
