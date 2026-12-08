/* End-to-end test: production Core and Parallel, simulated LCD pins only. */
#include "charlcd.h"
#include "charlcd_parallel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { \
    if (!(x)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

typedef struct {
    uint64_t now, ready, rise;
    bool latch[12], output[12];
    uint8_t ddram[128], cgram[64];
    uint8_t width, address, entry, display, high, read_byte;
    bool four, low_pending, read_low, two_lines, cgram_selected, rw, bl;
    bool fail_rs, stuck;
    unsigned int callbacks, data_writes, status_reads;
} charlcd_test_lcd_t;

typedef struct {
    charlcd_test_lcd_t model;
    charlcd_time_t time;
    charlcd_parallel_config_t parallel_config;
    charlcd_parallel_t parallel;
    charlcd_bus_t bus;
    charlcd_config_t config;
    charlcd_t lcd;
#if CHARLCD_ENABLE_SHADOW_BUFFER
    uint8_t shadow[80];
#endif
} charlcd_test_fixture_t;

/* Check the configured physical wiring independently of backend selection. */
static void charlcd_test_pin(const charlcd_test_lcd_t *m, uint8_t pin)
{
    CHECK(pin < 12U);
    CHECK(pin >= 8U - m->width);
    CHECK(pin != CHARLCD_PARALLEL_RW || m->rw);
    CHECK(pin != CHARLCD_PARALLEL_BL || m->bl);
}

/* Convert the controller address to an ordinal, advance, then map back. */
static void charlcd_test_advance(charlcd_test_lcd_t *m)
{
    unsigned int count = m->cgram_selected ? 64U : 80U;
    unsigned int address = m->address;
    if (!m->cgram_selected && m->two_lines && address >= 64U) {
        address -= 24U;
    }
    address = (address + ((m->entry & 2U) != 0U ? 1U : count - 1U)) % count;
    if (!m->cgram_selected && m->two_lines && address >= 40U) {
        address += 24U;
    }
    m->address = (uint8_t)address;
}

/* Decode controller instructions only after a complete electrical byte. */
static void charlcd_test_byte(charlcd_test_lcd_t *m, uint8_t value, bool data)
{
    CHECK(m->now >= m->ready);
    m->ready = m->now + ((!data && (value == 1U || value == 2U)) ? 2160U : 54U);
    if (data) {
        if (m->cgram_selected) {
            CHECK(m->address < 64U);
            m->cgram[m->address] = value;
        } else {
            CHECK(m->address < (m->two_lines ? 104U : 80U));
            CHECK(!m->two_lines || m->address < 40U || m->address >= 64U);
            m->ddram[m->address] = value;
            ++m->data_writes;
        }
        charlcd_test_advance(m);
    } else if ((value & 128U) != 0U) {
        m->address = (uint8_t)(value & 127U);
        m->cgram_selected = false;
    } else if ((value & 64U) != 0U) {
        m->address = (uint8_t)(value & 63U);
        m->cgram_selected = true;
    } else if ((value & 32U) != 0U) {
        m->four = (value & 16U) == 0U;
        m->two_lines = (value & 8U) != 0U;
    } else if ((value & 0xF8U) == 8U) {
        m->display = (uint8_t)(value & 7U);
    } else if ((value & 0xFCU) == 4U) {
        m->entry = (uint8_t)(value & 3U);
    } else if (value == 1U || value == 2U) {
        m->address = 0U;
        m->cgram_selected = false;
        if (value == 1U) {
            memset(m->ddram, ' ', sizeof(m->ddram));
            m->entry |= 2U;
        }
    } else {
        CHECK(false && "unexpected controller command");
    }
}

/* Decode raw bootstrap strobes and ordinary high/low-nibble transfers. */
static void charlcd_test_fall(charlcd_test_lcd_t *m)
{
    CHECK(m->now - m->rise >= 1U);
    if (m->latch[CHARLCD_PARALLEL_RW]) {
        if (!m->four || m->read_low) {
            ++m->status_reads;
        }
        m->read_low = m->four && !m->read_low;
        return;
    }
    uint8_t value = 0U;
    for (uint8_t pin = (uint8_t)(8U - m->width); pin < 8U; ++pin) {
        CHECK(m->output[pin]);
        if (m->latch[pin]) {
            value = (uint8_t)(value | (1U << pin));
        }
    }
    if (m->four && !m->low_pending) {
        m->high = (uint8_t)(value & 0xF0U);
        m->low_pending = true;
        return;
    }
    if (m->four) {
        value = (uint8_t)(m->high | (value >> 4U));
        m->low_pending = false;
    }
    charlcd_test_byte(m, value, m->latch[CHARLCD_PARALLEL_RS]);
}

/* Drive the pin latch; only an actual E transition clocks the LCD. */
static charlcd_status_t charlcd_test_write(void *context, uint8_t pin, bool level)
{
    charlcd_test_lcd_t *m = context;
    charlcd_test_pin(m, pin);
    ++m->callbacks;
    ++m->now;
    if (pin == CHARLCD_PARALLEL_RS && m->fail_rs) {
        m->fail_rs = false;
        return CHARLCD_STATUS_IO_ERROR;
    }
    bool old = m->latch[pin];
    m->latch[pin] = level;
    if (pin == CHARLCD_PARALLEL_E && m->output[pin] && old != level) {
        if (level) {
            m->rise = m->now;
            if (m->latch[CHARLCD_PARALLEL_RW] && !m->read_low) {
                CHECK(!m->latch[CHARLCD_PARALLEL_RS]);
                m->read_byte = (uint8_t)((m->stuck || m->now < m->ready ? 128U : 0U) |
                    m->address);
            }
        } else {
            charlcd_test_fall(m);
        }
    }
    return CHARLCD_STATUS_OK;
}

/* Check data direction before the MCU drives a controller-driven bus. */
static charlcd_status_t charlcd_test_mode(void *context, uint8_t pin, bool output)
{
    charlcd_test_lcd_t *m = context;
    charlcd_test_pin(m, pin);
    ++m->callbacks;
    ++m->now;
    CHECK(pin >= 8U || !output || !m->latch[CHARLCD_PARALLEL_RW]);
    m->output[pin] = output;
    return CHARLCD_STATUS_OK;
}

#if CHARLCD_ENABLE_BUSY_FLAG
/* Read a status bit only while the controller is driving the bus. */
static charlcd_status_t charlcd_test_read(void *context, uint8_t pin, bool *level)
{
    charlcd_test_lcd_t *m = context;
    charlcd_test_pin(m, pin);
    ++m->callbacks;
    ++m->now;
    CHECK(pin < 8U && !m->output[pin] && m->latch[CHARLCD_PARALLEL_E]);
    CHECK(m->latch[CHARLCD_PARALLEL_RW] && m->now - m->rise >= 1U);
    uint8_t bit = m->four && m->read_low ? (uint8_t)(pin - 4U) : pin;
    *level = (((unsigned int)m->read_byte >> bit) & 1U) != 0U;
    return CHARLCD_STATUS_OK;
}
#endif

/* The library sees only the low 32 bits of unwrapped physical time. */
static charlcd_time_us_t charlcd_test_now(void *context)
{
    return (uint32_t)((charlcd_test_lcd_t *)context)->now;
}

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/* Advance the physical clock instead of sleeping on the host. */
static charlcd_status_t charlcd_test_wait(void *context, uint32_t interval)
{
    ((charlcd_test_lcd_t *)context)->now += interval;
    return CHARLCD_STATUS_OK;
}
#endif

/* Drive accepted work with an independent finite host watchdog. */
static charlcd_status_t charlcd_test_complete(charlcd_test_fixture_t *f, charlcd_status_t status)
{
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    if (status == CHARLCD_STATUS_OK) {
        for (unsigned int i = 0U; i < 200000U; ++i) {
            unsigned int before = f->model.callbacks;
            status = charlcd_process(&f->lcd);
            CHECK(f->model.callbacks - before <= 1U);
            if (status != CHARLCD_STATUS_BUSY) {
                return status;
            }
            f->model.now += 3U;
        }
        CHECK(false && "host watchdog expired");
    }
#else
    (void)f;
#endif
    return status;
}
#define RUN(f, expr) CHECK(charlcd_test_complete((f), (expr)) == CHARLCD_STATUS_OK)

/* Bind both production layers with a shared clock and real bus descriptor. */
static void charlcd_test_setup(charlcd_test_fixture_t *f, uint8_t width, bool rw, bool bl)
{
    *f = (charlcd_test_fixture_t){0};
    f->model.width = width;
    f->model.rw = rw;
    f->model.bl = bl;
    f->model.now = UINT32_MAX - 100U;
    f->time = (charlcd_time_t){ .now_us = charlcd_test_now, .context = &f->model,
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
        .wait_us = charlcd_test_wait,
#endif
    };
    f->parallel_config = (charlcd_parallel_config_t){ .time = &f->time,
        .gpio_context = &f->model, .write = charlcd_test_write, .set_mode = charlcd_test_mode,
#if CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH
        .width = width,
#endif
#if CHARLCD_ENABLE_BUSY_FLAG
        .read = rw ? charlcd_test_read : NULL, .rw_available = rw,
#endif
#if CHARLCD_ENABLE_BACKLIGHT
        .backlight_available = bl, .backlight_active_high = false,
#endif
    };
    CHECK(charlcd_parallel_timing_set_defaults(&f->parallel_config.timing) == CHARLCD_STATUS_OK);
    CHECK(charlcd_parallel_create(&f->parallel, &f->parallel_config, &f->bus) == CHARLCD_STATUS_OK);
    f->config = (charlcd_config_t){ .bus = &f->bus, .time = &f->time,
        .initial_display_state = CHARLCD_DISPLAY_ON | CHARLCD_DISPLAY_INCREMENT,
#if CHARLCD_ENABLE_BUSY_FLAG
        .use_busy_flag = true,
#endif
#if CHARLCD_ENABLE_SHADOW_BUFFER
        .shadow_buffer = f->shadow, .shadow_capacity = sizeof(f->shadow),
#endif
    };
    CHECK(charlcd_timing_set_defaults(&f->config.timing) == CHARLCD_STATUS_OK);
}

/* Verify all cells, including row/bank boundaries, through the electrical model. */
static void charlcd_test_frame(charlcd_test_fixture_t *f, uint8_t columns, uint8_t rows)
{
    uint8_t frame[80];
    size_t count = (size_t)columns * rows;
    for (size_t i = 0U; i < count; ++i) {
        frame[i] = (uint8_t)(i + 32U);
    }
    RUN(f, charlcd_write_wrap(&f->lcd, frame, count));
    for (uint8_t r = 0U; r < rows; ++r) {
        for (uint8_t c = 0U; c < columns; ++c) {
            uint8_t address = rows == 1U && c >= 8U ? (uint8_t)(64U + c - 8U) :
                (uint8_t)((r % 2U) * 64U + (r / 2U) * columns + c);
            CHECK(f->model.ddram[address] == frame[(size_t)r * columns + c]);
        }
    }
#if CHARLCD_ENABLE_SHADOW_BUFFER
    unsigned int before = f->model.data_writes;
    RUN(f, charlcd_update_frame(&f->lcd, frame, count));
    CHECK(f->model.data_writes == before);
    frame[count - 1U] = 'Z';
    RUN(f, charlcd_update_frame(&f->lcd, frame, count));
    CHECK(f->model.data_writes == before + 1U);
    CHECK(memcmp(f->shadow, frame, count) == 0);
    uint8_t last = rows == 1U ? 0x47U : (rows == 4U ? 0x67U : 0x4FU);
    CHECK(f->model.ddram[last] == 'Z');
#endif
}

/* Verify glyph encoding, read policy, a GPIO failure and full recovery. */
static void charlcd_test_scenario(uint8_t width, bool rw, bool bl, uint8_t rows)
{
    charlcd_test_fixture_t f;
    charlcd_test_setup(&f, width, rw, bl);
    uint8_t columns = rows == 4U ? 20U : 16U;
    CHECK(charlcd_geometry_set_default(&f.config.geometry, columns, rows) == CHARLCD_STATUS_OK);
    if (rows == 1U) {
        f.config.geometry.line_mode = CHARLCD_LINE_MODE_2;
        f.config.geometry.split_column = 8U;
        f.config.geometry.row_offsets[1] = 0x40U;
    }
    CHECK(charlcd_create(&f.lcd, &f.config) == CHARLCD_STATUS_OK);
    RUN(&f, charlcd_init(&f.lcd));
    CHECK(f.model.four == (width == 4U) && f.model.two_lines);
    CHECK(f.model.now > UINT32_MAX && f.model.display == 4U);
    charlcd_test_frame(&f, columns, rows);
    const uint8_t glyph[8] = {0U, 1U, 2U, 4U, 8U, 16U, 31U, 255U};
    RUN(&f, charlcd_set_cursor(&f.lcd, (uint8_t)(rows == 1U ? 0U : 1U),
        (uint8_t)(rows == 1U ? 11U : 3U)));
    RUN(&f, charlcd_create_char(&f.lcd, 2U, glyph));
    for (size_t i = 0U; i < sizeof(glyph); ++i) {
        CHECK(f.model.cgram[16U + i] == (glyph[i] & 31U));
    }
    CHECK(!f.model.cgram_selected && f.model.address == 0x43U);
    CHECK((f.model.status_reads != 0U) == rw);
#if CHARLCD_ENABLE_BACKLIGHT
    if (bl) {
        RUN(&f, charlcd_set_backlight(&f.lcd, true));
        CHECK(!f.model.latch[CHARLCD_PARALLEL_BL]);
    }
#endif
    f.model.fail_rs = true;
    CHECK(charlcd_test_complete(&f, charlcd_write_char(&f.lcd, 'X')) == CHARLCD_STATUS_IO_ERROR);
    CHECK(charlcd_get_state(&f.lcd) == CHARLCD_STATE_RECOVERY_REQUIRED);
    CHECK(!f.model.latch[CHARLCD_PARALLEL_E] && !f.model.latch[CHARLCD_PARALLEL_RW]);
#if CHARLCD_ENABLE_BACKLIGHT
    if (bl) {
        CHECK(!f.model.latch[CHARLCD_PARALLEL_BL]);
    }
#endif
    RUN(&f, charlcd_recover(&f.lcd));
    CHECK(f.model.ddram[0x43U] == ' ' && f.model.address == 0U);
    RUN(&f, charlcd_write_char(&f.lcd, 'R'));
    CHECK(f.model.ddram[0] == 'R');
#if CHARLCD_ENABLE_BUSY_FLAG
    if (rw) {
        f.model.stuck = true;
        CHECK(charlcd_test_complete(&f, charlcd_write_char(&f.lcd, 'T')) == CHARLCD_STATUS_TIMEOUT);
        CHECK(charlcd_get_state(&f.lcd) == CHARLCD_STATE_RECOVERY_REQUIRED);
        f.model.stuck = false;
        RUN(&f, charlcd_recover(&f.lcd));
    }
#endif
    RUN(&f, charlcd_deinit(&f.lcd));
    CHECK(charlcd_get_state(&f.lcd) == CHARLCD_STATE_DEINITIALIZED);
    CHECK(!f.model.latch[CHARLCD_PARALLEL_E] && !f.model.latch[CHARLCD_PARALLEL_RW]);
    for (uint8_t pin = (uint8_t)(8U - width); pin < 8U; ++pin) {
        CHECK(!f.model.output[pin]);
    }
}

int main(void)
{
    unsigned int scenarios = 0U;
    for (uint8_t width = 4U; width <= 8U; width += 4U) {
        if (CHARLCD_PARALLEL_WIDTH != CHARLCD_PARALLEL_WIDTH_BOTH &&
            width != CHARLCD_PARALLEL_WIDTH) {
            continue;
        }
        for (unsigned int rw = 0U; rw <= CHARLCD_ENABLE_BUSY_FLAG; ++rw) {
            for (unsigned int bl = 0U; bl <= CHARLCD_ENABLE_BACKLIGHT; ++bl) {
                charlcd_test_scenario(width, rw != 0U, bl != 0U, 2U);
                charlcd_test_scenario(width, rw != 0U, bl != 0U, 4U);
                charlcd_test_scenario(width, rw != 0U, bl != 0U, 1U);
                scenarios += 3U;
            }
        }
    }
    printf("charlcd_integration: PASS (%u scenarios)\n", scenarios);
    return EXIT_SUCCESS;
}
