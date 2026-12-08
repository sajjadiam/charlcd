/* Deterministic host tests for the modular time service. */
#include "charlcd_time.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#define CHARLCD_TEST_RANDOM_CASES (100000U)
#define CHARLCD_TEST_CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

_Static_assert(sizeof(charlcd_time_us_t) == 4U, "Timestamp must occupy four bytes");
_Static_assert(CHARLCD_TIME_MAX_INTERVAL_US == UINT32_C(2147483647), "Half-range limit");

typedef struct {
    charlcd_time_us_t now;
    unsigned int reads;
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    unsigned int waits;
    charlcd_status_t wait_status;
#endif
} charlcd_test_clock_t;

/* Independent signed 64-bit reference, normalized into the modular range. */
static uint32_t charlcd_test_elapsed(uint32_t start, uint32_t now)
{
    const int64_t period = INT64_C(4294967296);
    int64_t delta = (int64_t)now - (int64_t)start;
    return (uint32_t)(delta < 0 ? delta + period : delta);
}

/* Compare the production helpers with a wider arithmetic reference. */
static void charlcd_test_pair(uint32_t start, uint32_t now)
{
    uint32_t elapsed = charlcd_test_elapsed(start, now);
    bool reached = elapsed < UINT32_C(2147483648);
    if (charlcd_time_elapsed(start, now) != elapsed ||
        charlcd_time_deadline_reached(now, start) != reached) {
        fprintf(stderr, "Time comparison failed: start=%08" PRIx32 " now=%08" PRIx32 "\n",
            start, now);
        exit(EXIT_FAILURE);
    }
}

/* Check interval validation and deadline construction against wide arithmetic. */
static void charlcd_test_interval(uint32_t start, uint32_t interval)
{
    bool valid = interval < UINT32_C(2147483648);
    CHARLCD_TEST_CHECK(charlcd_time_interval_is_valid(interval) == valid);
    if (!valid) {
        return;
    }
    uint64_t sum = (uint64_t)start + interval;
    uint32_t expected = (uint32_t)(sum % UINT64_C(4294967296));
    uint32_t deadline = charlcd_time_make_deadline(start, interval);
    CHARLCD_TEST_CHECK(deadline == expected);
    CHARLCD_TEST_CHECK(charlcd_time_deadline_reached(deadline, deadline));
    CHARLCD_TEST_CHECK(!charlcd_time_deadline_reached((uint32_t)(deadline - 1U), deadline));
    CHARLCD_TEST_CHECK(charlcd_time_deadline_reached((uint32_t)(deadline + 1U), deadline));
    CHARLCD_TEST_CHECK(charlcd_time_deadline_reached(start, deadline) == (interval == 0U));
}

/* Exercise equality, both half-range directions and wraparound boundaries. */
static void charlcd_test_boundaries(void)
{
    const uint32_t values[] = {
        0U, 1U, 2U, UINT32_C(0x40000000), UINT32_C(0x7ffffffe),
        UINT32_C(0x7fffffff), UINT32_C(0x80000000), UINT32_C(0x80000001),
        UINT32_C(0xc0000000), UINT32_C(0xfffffffd), UINT32_C(0xfffffffe), UINT32_MAX
    };
    const size_t count = sizeof(values) / sizeof(values[0]);
    for (size_t i = 0U; i < count; ++i) {
        for (size_t j = 0U; j < count; ++j) {
            charlcd_test_pair(values[i], values[j]);
            charlcd_test_interval(values[i], values[j]);
        }
        CHARLCD_TEST_CHECK(!charlcd_time_deadline_reached(
            (uint32_t)(values[i] + UINT32_C(0x80000000)), values[i]));
    }
    CHARLCD_TEST_CHECK(charlcd_time_elapsed(UINT32_MAX, 0U) == 1U);
    CHARLCD_TEST_CHECK(charlcd_time_make_deadline(UINT32_C(0xfffffff0), 32U) == 16U);
}

/* Fixed-seed xorshift32; wide shifts avoid signed integer promotion issues. */
static uint32_t charlcd_test_random(uint32_t *state)
{
    uint32_t value = *state;
    value ^= (uint32_t)((uint64_t)value << 13U);
    value ^= value >> 17U;
    value ^= (uint32_t)((uint64_t)value << 5U);
    *state = value;
    return value;
}

/* Sample the entire timestamp domain and valid scheduled intervals. */
static void charlcd_test_random_cases(void)
{
    uint32_t seed = UINT32_C(0x9e3779b9);
    for (unsigned int i = 0U; i < CHARLCD_TEST_RANDOM_CASES; ++i) {
        uint32_t start = charlcd_test_random(&seed);
        uint32_t now = charlcd_test_random(&seed);
        uint32_t interval = charlcd_test_random(&seed);
        charlcd_test_pair(start, now);
        charlcd_test_interval(start, interval);
        charlcd_test_interval(start, interval & UINT32_C(0x7fffffff));
    }
}

/* Record each sample and return the clock value without advancing it. */
static charlcd_time_us_t charlcd_test_now(void *context)
{
    charlcd_test_clock_t *clock = context;
    ++clock->reads;
    return clock->now;
}

/* Verify that a stateless time source may receive a null context. */
static charlcd_time_us_t charlcd_test_stateless_now(void *context)
{
    CHARLCD_TEST_CHECK(context == NULL);
    return UINT32_C(123456);
}

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/* Simulate a bounded port wait; this tests the callback interface, not hardware. */
static charlcd_status_t charlcd_test_wait(void *context, charlcd_time_us_t interval_us)
{
    charlcd_test_clock_t *clock = context;
    ++clock->waits;
    if (clock->wait_status == CHARLCD_STATUS_OK) {
        clock->now = (uint32_t)((uint64_t)clock->now + interval_us);
    }
    return clock->wait_status;
}

/* Verify the mock's success, zero-delay and failure behavior through the interface. */
static void charlcd_test_blocking_wait(void)
{
    charlcd_test_clock_t clock = { .now = UINT32_MAX, .wait_status = CHARLCD_STATUS_OK };
    const charlcd_time_t time = {
        .now_us = charlcd_test_now, .context = &clock, .wait_us = charlcd_test_wait
    };
    CHARLCD_TEST_CHECK(time.wait_us(time.context, 0U) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(clock.now == UINT32_MAX);
    CHARLCD_TEST_CHECK(time.wait_us(time.context, 2U) == CHARLCD_STATUS_OK);
    CHARLCD_TEST_CHECK(charlcd_time_now(&time) == 1U);
    clock.wait_status = CHARLCD_STATUS_TIMEOUT;
    CHARLCD_TEST_CHECK(time.wait_us(time.context, 10U) == CHARLCD_STATUS_TIMEOUT);
    clock.wait_status = CHARLCD_STATUS_IO_ERROR;
    CHARLCD_TEST_CHECK(time.wait_us(time.context, 10U) == CHARLCD_STATUS_IO_ERROR);
    CHARLCD_TEST_CHECK(clock.now == 1U && clock.waits == 4U && clock.reads == 1U);
}
#endif

/* Confirm single sampling per call and independent contexts. */
static void charlcd_test_clock(void)
{
    charlcd_test_clock_t first = { .now = UINT32_MAX };
    charlcd_test_clock_t second = { .now = 42U };
    const charlcd_time_t a = { .now_us = charlcd_test_now, .context = &first };
    const charlcd_time_t b = { .now_us = charlcd_test_now, .context = &second };
    const charlcd_time_t stateless = { .now_us = charlcd_test_stateless_now, .context = NULL };
    CHARLCD_TEST_CHECK(charlcd_time_now(&a) == UINT32_MAX);
    first.now = 0U;
    CHARLCD_TEST_CHECK(charlcd_time_now(&a) == 0U);
    CHARLCD_TEST_CHECK(charlcd_time_now(&b) == 42U);
    CHARLCD_TEST_CHECK(first.reads == 2U && second.reads == 1U);
    CHARLCD_TEST_CHECK(charlcd_time_now(&stateless) == UINT32_C(123456));
}

int main(void)
{
    charlcd_test_boundaries();
    charlcd_test_random_cases();
    charlcd_test_clock();
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    charlcd_test_blocking_wait();
#endif
    printf("charlcd_time: PASS (%u randomized iterations, 144 boundary pairs)\n",
        CHARLCD_TEST_RANDOM_CASES);
    return EXIT_SUCCESS;
}
