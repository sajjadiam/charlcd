/* Host controller model: independent physical clock, DDRAM and CGRAM. */
#include "charlcd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { \
    if (!(x)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

enum { TEST_INIT = 1, TEST_ABORT, TEST_DEINIT, TEST_BOOT, TEST_WRITE, TEST_READ, TEST_BL };

typedef struct {
    uint64_t time_us;
    uint64_t ready_us;
    uint8_t ddram[128];
    uint8_t cgram[64];
    uint8_t address;
    uint8_t entry;
    uint8_t display;
    uint8_t pending;
    uint8_t target;
    uint8_t value;
    uint8_t shift;
    bool two_lines;
    bool cgram_selected;
    bool initialized;
    bool synchronized;
    bool stuck;
    bool fail;
    unsigned int fail_after;
    bool cleanup_fail;
    bool hang;
    bool stall;
    bool backlight;
    unsigned int writes;
    unsigned int reads;
    unsigned int data_writes;
    unsigned int calls;
} charlcd_test_model_t;

typedef struct {
    charlcd_test_model_t model;
    charlcd_time_t time;
    charlcd_bus_t bus;
    charlcd_config_t config;
    charlcd_t lcd;
#if CHARLCD_ENABLE_SHADOW_BUFFER
    uint8_t shadow[80];
#endif
} charlcd_test_fixture_t;

/* The clock model is unwrapped; production code sees only its low word. */
static charlcd_time_us_t charlcd_test_now(void *context)
{
    const charlcd_test_model_t *m = context;
    return (uint32_t)m->time_us;
}

/* Map hardware addresses to an ordinal counter independently of the core. */
static void charlcd_test_advance(charlcd_test_model_t *m)
{
    unsigned int count = m->cgram_selected ? 64U : 80U;
    unsigned int ordinal = m->address;
    if (!m->cgram_selected && m->two_lines && ordinal >= 64U) {
        ordinal -= 24U;
    }
    ordinal = (ordinal + ((m->entry & 2U) != 0U ? 1U : count - 1U)) % count;
    if (!m->cgram_selected && m->two_lines && ordinal >= 40U) {
        ordinal += 24U;
    }
    m->address = (uint8_t)ordinal;
}

/* Execute one controller instruction using the HD44780 instruction encoding. */
static void charlcd_test_command(charlcd_test_model_t *m, uint8_t value)
{
    if ((value & 0x80U) != 0U) {
        m->address = (uint8_t)(value & 127U);
        m->cgram_selected = false;
    } else if ((value & 0x40U) != 0U) {
        m->address = (uint8_t)(value & 63U);
        m->cgram_selected = true;
    } else if ((value & 0x20U) != 0U) {
        m->two_lines = (value & 8U) != 0U;
    } else if ((value & 0xF8U) == 8U) {
        m->display = (uint8_t)(value & 7U);
    } else if ((value & 0xFCU) == 4U) {
        m->entry = (uint8_t)(value & 3U);
    } else if (value == 1U || value == 2U) {
        m->address = 0U;
        m->shift = 0U;
        m->cgram_selected = false;
        if (value == 1U) {
            memset(m->ddram, ' ', sizeof(m->ddram));
            m->entry |= 2U;
        }
    } else {
        CHECK(false);
    }
}

/* Model a complete byte, including the controller's minimum ready time. */
static charlcd_status_t charlcd_test_write(void *context, uint8_t target, uint8_t value)
{
    charlcd_test_model_t *m = context;
    CHECK(m->synchronized && m->time_us >= m->ready_us);
    if (m->fail && m->fail_after == 0U) {
        m->fail = false;
        return CHARLCD_STATUS_IO_ERROR;
    }
    if (m->fail) {
        --m->fail_after;
    }
    ++m->writes;
    if (target == CHARLCD_BUS_REGISTER_DATA) {
        ++m->data_writes;
        if (m->cgram_selected) {
            CHECK(m->address < sizeof(m->cgram));
            m->cgram[m->address] = value;
        } else {
            CHECK(m->address < (m->two_lines ? 104U : 80U));
            CHECK(!m->two_lines || m->address < 40U || m->address >= 64U);
            m->ddram[m->address] = value;
            if ((m->entry & 1U) != 0U) {
                m->shift = (uint8_t)((m->shift + ((m->entry & 2U) != 0U ? 1U : 39U)) % 40U);
            }
        }
        charlcd_test_advance(m);
    } else {
        CHECK(target == CHARLCD_BUS_REGISTER_COMMAND);
        charlcd_test_command(m, value);
    }
    m->ready_us = m->time_us + ((target == 0U && (value == 1U || value == 2U)) ? 2160U : 54U);
    return CHARLCD_STATUS_OK;
}

/* Bus lifecycle does not imply controller initialization. */
static charlcd_status_t charlcd_test_control(charlcd_test_model_t *m, uint8_t op)
{
    if (op == TEST_BOOT) {
        CHECK(m->initialized);
        m->synchronized = true;
        m->ready_us = m->time_us;
    } else {
        m->initialized = op == TEST_INIT;
        m->synchronized = false;
        if (op == TEST_ABORT && m->cleanup_fail) {
            return CHARLCD_STATUS_IO_ERROR;
        }
    }
    return CHARLCD_STATUS_OK;
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Return BF independently of production modular deadline arithmetic. */
static charlcd_status_t charlcd_test_read(void *context, uint8_t *value)
{
    charlcd_test_model_t *m = context;
    ++m->reads;
    *value = (uint8_t)((m->stuck || m->time_us < m->ready_us ? 128U : 0U) | m->address);
    return CHARLCD_STATUS_OK;
}
#endif

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/* Synchronous lifecycle adapter. */
static charlcd_status_t charlcd_test_init(void *context)
{
    return charlcd_test_control(context, TEST_INIT);
}
static charlcd_status_t charlcd_test_abort(void *context)
{
    return charlcd_test_control(context, TEST_ABORT);
}
static charlcd_status_t charlcd_test_deinit(void *context)
{
    return charlcd_test_control(context, TEST_DEINIT);
}
static charlcd_status_t charlcd_test_boot(void *context)
{
    return charlcd_test_control(context, TEST_BOOT);
}
/* Model a port wait; stall deliberately violates the time contract. */
static charlcd_status_t charlcd_test_wait(void *context, uint32_t us)
{
    charlcd_test_model_t *m = context;
    if (!m->stall) {
        m->time_us += us;
    }
    return CHARLCD_STATUS_OK;
}
#if CHARLCD_ENABLE_BACKLIGHT
/* Apply an independent backlight output. */
static charlcd_status_t charlcd_test_bl(void *context, bool enabled)
{
    ((charlcd_test_model_t *)context)->backlight = enabled;
    return CHARLCD_STATUS_OK;
}
#endif
#else
/* Accept one operation; only abort may replace an accepted request. */
static charlcd_status_t charlcd_test_start(charlcd_test_model_t *m, uint8_t op)
{
    ++m->calls;
    if (m->pending != 0U && op != TEST_ABORT) {
        return CHARLCD_STATUS_BUSY;
    }
    m->pending = op;
    return CHARLCD_STATUS_OK;
}
/* Async lifecycle adapters. */
static charlcd_status_t charlcd_test_init(void *context, uint32_t now)
{
    (void)now;
    return charlcd_test_start(context, TEST_INIT);
}
static charlcd_status_t charlcd_test_abort(void *context, uint32_t now)
{
    (void)now;
    return charlcd_test_start(context, TEST_ABORT);
}
static charlcd_status_t charlcd_test_deinit(void *context, uint32_t now)
{
    (void)now;
    return charlcd_test_start(context, TEST_DEINIT);
}
static charlcd_status_t charlcd_test_boot(void *context, uint32_t now)
{
    (void)now;
    return charlcd_test_start(context, TEST_BOOT);
}
/* Retain scalar write metadata before returning acceptance. */
static charlcd_status_t charlcd_test_start_write(void *context, uint8_t target,
                                                uint8_t value, uint32_t now)
{
    (void)now;
    charlcd_test_model_t *m = context;
    charlcd_status_t status = charlcd_test_start(m, TEST_WRITE);
    if (status == CHARLCD_STATUS_OK) {
        m->target = target;
        m->value = value;
    }
    return status;
}
#if CHARLCD_ENABLE_BUSY_FLAG
/* Accept one read and expose its result separately. */
static charlcd_status_t charlcd_test_start_read(void *context, uint32_t now)
{
    (void)now;
    return charlcd_test_start(context, TEST_READ);
}
static charlcd_status_t charlcd_test_result(void *context, uint8_t *value)
{
    charlcd_test_model_t *m = context;
    ++m->calls;
    CHECK(m->pending == 0U);
    *value = m->value;
    return CHARLCD_STATUS_OK;
}
#endif
#if CHARLCD_ENABLE_BACKLIGHT
/* Accept and retain the requested backlight value. */
static charlcd_status_t charlcd_test_bl(void *context, bool enabled, uint32_t now)
{
    (void)now;
    charlcd_test_model_t *m = context;
    charlcd_status_t status = charlcd_test_start(m, TEST_BL);
    if (status == CHARLCD_STATUS_OK) {
        m->value = (uint8_t)enabled;
    }
    return status;
}
#endif
/* Finish one accepted bus operation, or simulate a hung transport. */
static charlcd_status_t charlcd_test_process(void *context, uint32_t now)
{
    (void)now;
    charlcd_test_model_t *m = context;
    ++m->calls;
    if (m->hang && m->pending != TEST_ABORT) {
        return CHARLCD_STATUS_BUSY;
    }
    uint8_t op = m->pending;
    m->pending = 0U;
    switch (op) {
        case TEST_INIT: case TEST_ABORT: case TEST_DEINIT: case TEST_BOOT:
            return charlcd_test_control(m, op);
        case TEST_WRITE: return charlcd_test_write(m, m->target, m->value);
#if CHARLCD_ENABLE_BUSY_FLAG
        case TEST_READ: return charlcd_test_read(m, &m->value);
#endif
#if CHARLCD_ENABLE_BACKLIGHT
        case TEST_BL: m->backlight = m->value != 0U; return CHARLCD_STATUS_OK;
#endif
        default: CHECK(false); return CHARLCD_STATUS_IO_ERROR;
    }
}
#endif

static const charlcd_bus_ops_t charlcd_test_ops = {
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    .init = charlcd_test_init, .abort = charlcd_test_abort, .deinit = charlcd_test_deinit,
    .bootstrap = charlcd_test_boot, .write = charlcd_test_write,
#if CHARLCD_ENABLE_BUSY_FLAG
    .read_status = charlcd_test_read,
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    .set_backlight = charlcd_test_bl,
#endif
#else
    .start_init = charlcd_test_init, .start_abort = charlcd_test_abort,
    .start_deinit = charlcd_test_deinit, .start_bootstrap = charlcd_test_boot,
    .start_write = charlcd_test_start_write, .process = charlcd_test_process,
#if CHARLCD_ENABLE_BUSY_FLAG
    .start_read_status = charlcd_test_start_read, .get_read_result = charlcd_test_result,
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    .start_set_backlight = charlcd_test_bl,
#endif
#endif
};

/* Drive an accepted request to a terminal result with a bounded test budget. */
static charlcd_status_t charlcd_test_drain(charlcd_test_fixture_t *f, charlcd_status_t status)
{
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    if (status == CHARLCD_STATUS_OK) {
        for (unsigned int i = 0U; i < 100000U; ++i) {
            unsigned int calls = f->model.calls;
            f->model.time_us += 20U;
            status = charlcd_process(&f->lcd);
            CHECK(f->model.calls - calls <= 1U);
            if (status != CHARLCD_STATUS_BUSY) {
                CHECK(!charlcd_is_busy(&f->lcd));
                CHECK(charlcd_get_last_status(&f->lcd) == status);
                return status;
            }
        }
        CHECK(false);
    }
#else
    (void)f;
#endif
    return status;
}

#define RUN(expr) charlcd_test_drain(f, (expr))
#define OK(expr) CHECK(RUN(expr) == CHARLCD_STATUS_OK)

/* All borrowed descriptors have the fixture's lifetime. */
static void charlcd_test_setup(charlcd_test_fixture_t *f, uint8_t width, bool poll)
{
    memset(f, 0, sizeof(*f));
    f->model.time_us = UINT32_MAX - 200U;
    f->time = (charlcd_time_t){ .now_us = charlcd_test_now, .context = &f->model
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
        , .wait_us = charlcd_test_wait
#endif
    };
    f->bus = (charlcd_bus_t){ .ops = &charlcd_test_ops, .context = &f->model, .width = width };
    f->config.bus = &f->bus;
    f->config.time = &f->time;
    f->config.initial_display_state = CHARLCD_DISPLAY_ON | CHARLCD_DISPLAY_INCREMENT;
#if CHARLCD_ENABLE_BUSY_FLAG
    f->config.use_busy_flag = poll;
#else
    (void)poll;
#endif
#if CHARLCD_ENABLE_SHADOW_BUFFER
    f->config.shadow_buffer = f->shadow;
    f->config.shadow_capacity = sizeof(f->shadow);
#endif
    CHECK(charlcd_timing_set_defaults(&f->config.timing) == CHARLCD_STATUS_OK);
}

/* Verify every visible cell against a physical map specified by the test. */
static void charlcd_test_geometry(charlcd_test_fixture_t *f, const charlcd_geometry_t *g)
{
    f->config.geometry = *g;
    CHECK(charlcd_create(&f->lcd, &f->config) == CHARLCD_STATUS_OK);
    CHECK(charlcd_clear(&f->lcd) == CHARLCD_STATUS_NOT_INITIALIZED);
    OK(charlcd_init(&f->lcd));
    CHECK(charlcd_get_state(&f->lcd) == CHARLCD_STATE_READY);
    CHECK(f->model.time_us > UINT32_MAX && f->model.display == 4U);
    uint8_t data[80];
    size_t cells = (size_t)g->rows * g->columns;
    for (size_t i = 0U; i < cells; ++i) {
        data[i] = (uint8_t)(i + 1U);
    }
    OK(charlcd_write_wrap(&f->lcd, data, cells));
    for (uint8_t row = 0U; row < g->rows; ++row) {
        for (uint8_t col = 0U; col < g->columns; ++col) {
            unsigned int addr = (unsigned int)g->row_offsets[row] + col;
            if (g->split_column != 0U && col >= g->split_column) {
                addr = (unsigned int)g->row_offsets[1] + col - g->split_column;
            }
            CHECK(f->model.ddram[addr] == data[(size_t)row * g->columns + col]);
        }
    }
    OK(charlcd_deinit(&f->lcd));
}

/* Check standard and explicitly split geometries. */
static void charlcd_test_geometries(charlcd_test_fixture_t *f)
{
    const uint8_t dimensions[][2] = {{8,1},{16,1},{8,2},{16,2},{20,2},{40,2},{16,4},{20,4}};
    for (size_t i = 0U; i < sizeof(dimensions) / sizeof(dimensions[0]); ++i) {
        charlcd_geometry_t g;
        CHECK(charlcd_geometry_set_default(&g, dimensions[i][0], dimensions[i][1]) == 0U);
        CHECK(g.columns == dimensions[i][0] && g.rows == dimensions[i][1]);
        CHECK(g.row_offsets[0] == 0U && g.split_column == 0U);
        CHECK(g.line_mode == (g.rows == 1U ? CHARLCD_LINE_MODE_1 : CHARLCD_LINE_MODE_2));
        CHECK(g.row_offsets[1] == (g.rows == 1U ? 0U : 64U));
        CHECK(g.row_offsets[2] == (g.rows == 4U ? g.columns : 0U));
        CHECK(g.row_offsets[3] == (g.rows == 4U ? 64U + g.columns : 0U));
        charlcd_test_geometry(f, &g);
    }
    const charlcd_geometry_t split = {16, 1, {0, 64, 0, 0}, 8, CHARLCD_LINE_MODE_2};
    charlcd_test_geometry(f, &split);
}

/* Exercise padding, entry direction, CGRAM and rejection without bus writes. */
static void charlcd_test_content(charlcd_test_fixture_t *f)
{
    charlcd_t *lcd = &f->lcd;
    charlcd_test_model_t *m = &f->model;
    const uint8_t data[] = {'A', 'B', 'C'};
    uint8_t glyph[8] = {255, 2, 3, 4, 5, 6, 7, 8};
    OK(charlcd_set_cursor(lcd, 0, 14));
    unsigned int writes = m->writes;
    CHECK(charlcd_write_buffer(lcd, data, 3U) == CHARLCD_STATUS_OUT_OF_RANGE);
    CHECK(charlcd_write_buffer(lcd, data, SIZE_MAX) == CHARLCD_STATUS_OUT_OF_RANGE);
    CHECK(m->writes == writes);
    OK(charlcd_write_line(lcd, data, 1U));
    CHECK(m->ddram[14] == 'A' && m->ddram[15] == ' ');
    OK(charlcd_set_cursor(lcd, 1, 1));
    OK(charlcd_set_display_state(lcd, CHARLCD_DISPLAY_ON));
    OK(charlcd_write_char(lcd, 'D'));
    CHECK(m->ddram[65] == 'D' && m->address == 64U);
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    CHECK(charlcd_create_char(lcd, 2, glyph) == CHARLCD_STATUS_OK);
    memset(glyph, 0, sizeof(glyph));
    CHECK(charlcd_clear(lcd) == CHARLCD_STATUS_BUSY);
    CHECK(charlcd_test_drain(f, CHARLCD_STATUS_OK) == CHARLCD_STATUS_OK);
#else
    OK(charlcd_create_char(lcd, 2, glyph));
#endif
    CHECK(m->cgram[16] == 31U && m->cgram[23] == 8U && m->address == 64U && m->entry == 0U);
    OK(charlcd_clear(lcd));
    CHECK(m->entry == 2U && m->address == 0U);
    charlcd_display_state_t state = 0U;
    CHECK(charlcd_get_display_state(lcd, &state) == CHARLCD_STATUS_OK);
    CHECK(state == (CHARLCD_DISPLAY_ON | CHARLCD_DISPLAY_INCREMENT));
}

#if CHARLCD_ENABLE_SHADOW_BUFFER
/* Verify differential updates against observed bus transactions and memory. */
static void charlcd_test_shadow(charlcd_test_fixture_t *f)
{
    uint8_t data[32];
    memset(data, ' ', sizeof(data));
    unsigned int before = f->model.data_writes;
    OK(charlcd_update_frame(&f->lcd, data, sizeof(data)));
    CHECK(f->model.data_writes == before);
    data[17] = 'X';
    OK(charlcd_update_frame(&f->lcd, data, sizeof(data)));
    CHECK(f->model.data_writes == before + 1U && f->model.ddram[65] == 'X');
    CHECK(memcmp(f->shadow, data, sizeof(data)) == 0 && f->model.address == 0U);
    OK(charlcd_set_display_state(&f->lcd, CHARLCD_DISPLAY_INCREMENT | CHARLCD_DISPLAY_AUTOSCROLL));
    OK(charlcd_write_char(&f->lcd, 'Y'));
    CHECK(f->model.shift != 0U);
    OK(charlcd_set_display_state(&f->lcd, CHARLCD_DISPLAY_INCREMENT));
    CHECK(charlcd_update_frame(&f->lcd, data, sizeof(data)) == CHARLCD_STATUS_INVALID_CONFIG);
    OK(charlcd_home(&f->lcd));
    CHECK(f->model.shift == 0U);
    OK(charlcd_update_frame(&f->lcd, data, sizeof(data)));
}
#endif

/* Faults must block normal work until recovery; failed cleanup is distinguishable. */
static void charlcd_test_errors(charlcd_test_fixture_t *f, bool poll)
{
    charlcd_t *lcd = &f->lcd;
    charlcd_test_model_t *m = &f->model;
    const uint8_t bytes[] = {'a', 'b', 'c'};
    OK(charlcd_set_cursor(lcd, 0U, 0U));
    m->fail = true;
    m->fail_after = 1U;
    CHECK(RUN(charlcd_write_buffer(lcd, bytes, sizeof(bytes))) == CHARLCD_STATUS_IO_ERROR);
    CHECK(m->ddram[0] == 'a');
    charlcd_display_state_t state = 0xFFU;
    CHECK(charlcd_get_display_state(lcd, &state) == CHARLCD_STATUS_RECOVERY_REQUIRED);
    CHECK(state == 0xFFU);
    CHECK(charlcd_get_state(lcd) == CHARLCD_STATE_RECOVERY_REQUIRED);
    CHECK(charlcd_write_char(lcd, 'x') == CHARLCD_STATUS_RECOVERY_REQUIRED);
    OK(charlcd_recover(lcd));
#if CHARLCD_ENABLE_BUSY_FLAG
    if (poll) {
        m->stuck = true;
        CHECK(RUN(charlcd_clear(lcd)) == CHARLCD_STATUS_TIMEOUT);
        m->stuck = false;
        OK(charlcd_recover(lcd));
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
        m->stuck = true;
        m->stall = true;
        CHECK(RUN(charlcd_clear(lcd)) == CHARLCD_STATUS_TIMEOUT);
        m->stuck = false;
        m->stall = false;
        OK(charlcd_recover(lcd));
#endif
    }
#else
    (void)poll;
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    m->hang = true;
    CHECK(RUN(charlcd_write_char(lcd, 'A')) == CHARLCD_STATUS_TIMEOUT);
    m->hang = false;
    OK(charlcd_recover(lcd));
    CHECK(charlcd_write_char(lcd, 'B') == CHARLCD_STATUS_OK);
    CHECK(charlcd_process(lcd) == CHARLCD_STATUS_BUSY);
    OK(charlcd_abort(lcd));
    CHECK(charlcd_get_state(lcd) == CHARLCD_STATE_RECOVERY_REQUIRED);
    OK(charlcd_recover(lcd));
#endif
    m->fail = true;
    m->cleanup_fail = true;
    CHECK(RUN(charlcd_clear(lcd)) == CHARLCD_STATUS_IO_ERROR);
    CHECK(charlcd_get_state(lcd) == CHARLCD_STATE_ERROR);
    m->cleanup_fail = false;
    OK(charlcd_recover(lcd));
}

/* Invalid configuration must not modify the instance. */
static void charlcd_test_invalid(charlcd_test_fixture_t *f)
{
    charlcd_t snapshot = f->lcd;
    f->config.geometry.row_offsets[1] = 7U;
    CHECK(charlcd_create(&f->lcd, &f->config) == CHARLCD_STATUS_INVALID_CONFIG);
    f->config.geometry.row_offsets[1] = 64U;
    f->config.timing.byte_timeout_us = 0U;
    CHECK(charlcd_create(&f->lcd, &f->config) == CHARLCD_STATUS_INVALID_CONFIG);
    CHECK(f->lcd.config == snapshot.config && f->lcd.state == snapshot.state);
}

/* Run a complete controller scenario with one logical interface width. */
static void charlcd_test_scenario(uint8_t width, bool poll)
{
    charlcd_test_fixture_t fixture;
    charlcd_test_fixture_t *f = &fixture;
    charlcd_test_setup(f, width, poll);
    charlcd_test_geometries(f);
    CHECK(charlcd_geometry_set_default(&f->config.geometry, 16, 2) == CHARLCD_STATUS_OK);
    CHECK(charlcd_create(&f->lcd, &f->config) == CHARLCD_STATUS_OK);
    OK(charlcd_init(&f->lcd));
    charlcd_test_content(f);
#if CHARLCD_ENABLE_SHADOW_BUFFER
    charlcd_test_shadow(f);
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    OK(charlcd_set_backlight(&f->lcd, true));
    CHECK(f->model.backlight);
#endif
    charlcd_test_errors(f, poll);
    OK(charlcd_disable(&f->lcd));
    CHECK(charlcd_clear(&f->lcd) == CHARLCD_STATUS_DISABLED);
    OK(charlcd_recover(&f->lcd));
    OK(charlcd_deinit(&f->lcd));
    charlcd_test_invalid(f);
}

int main(void)
{
    charlcd_test_scenario(4U, false);
    charlcd_test_scenario(8U, false);
#if CHARLCD_ENABLE_BUSY_FLAG
    charlcd_test_scenario(4U, true);
    charlcd_test_scenario(8U, true);
#endif
    puts("charlcd_core: PASS");
    return EXIT_SUCCESS;
}
