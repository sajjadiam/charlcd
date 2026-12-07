/**
 * @file charlcd_time.h
 * @brief Monotonic time and bounded wait contract for character LCDs.
 * @details Time is measured in microseconds modulo 2^32. The application owns
 *          the clock, its context and, in blocking builds, the wait primitive.
 */
#ifndef CHARLCD_TIME_H
#define CHARLCD_TIME_H

#include <stdbool.h>
#include <stdint.h>
#include "charlcd_types.h"

/** @brief Microsecond timestamp or interval, modulo 2^32. */
typedef uint32_t charlcd_time_us_t;

/** @brief Largest interval supported by modular deadline comparisons. */
#define CHARLCD_TIME_MAX_INTERVAL_US UINT32_C(0x7FFFFFFF)

/**
 * @brief Read a coherent monotonic microsecond timestamp.
 * @param[in] context Application-owned clock context; may be null.
 * @return Current timestamp, modulo 2^32.
 * @note Must execute in bounded time, without waiting for a tick or performing
 *       blocking I/O. The clock must advance while the library is in use.
 *       Resolution, accuracy and quantization bounds must be documented by
 *       the port; a torn counter read is not permitted.
 */
typedef charlcd_time_us_t (*charlcd_time_now_us_fn)(void *context);

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/**
 * @brief Wait for at least the requested interval, or report an error.
 * @param[in] context Application-owned time context; may be null.
 * @param[in] interval_us Requested minimum elapsed time, within the half-range.
 * @retval CHARLCD_STATUS_OK The minimum real interval has elapsed.
 * @retval CHARLCD_STATUS_TIMEOUT The wait could not complete within its bound.
 * @retval CHARLCD_STATUS_IO_ERROR The platform timing service failed.
 * @note The port must document its maximum wait duration and overshoot, account
 *       for clock resolution and accuracy, and return even if its clock stalls.
 *       It must not globally mask interrupts for the wait. Short waits may use
 *       a bounded hardware delay; longer waits may yield or sleep when safe.
 *       A zero interval may return immediately. No unbounded polling is allowed.
 * @warning Blocking waits occupy the calling context and are not ISR-safe by
 *          default. The port owns enforcement of its execution-time bound.
 */
typedef charlcd_status_t (*charlcd_time_wait_us_fn)(
    void *context,
    charlcd_time_us_t interval_us
);
#endif

/**
 * @brief Time service bound to one instance or transport.
 * @note Callbacks and context must remain valid while referenced. The clock is
 *       mandatory in both modes; the wait callback is mandatory only in blocking
 *       builds. Validate callbacks during configuration, not on the hot path.
 */
typedef struct {
    charlcd_time_now_us_fn now_us; /**< Coherent monotonic clock. */
    void *context;                 /**< Context shared by the time callbacks. */
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    charlcd_time_wait_us_fn wait_us; /**< Bounded platform wait. */
#endif
} charlcd_time_t;

/**
 * @brief Read the timestamp from an already validated time service.
 * @param[in] time Valid time descriptor.
 * @return Current timestamp in microseconds.
 * @pre time and time->now_us are non-null.
 * @note Sample once for process-entry decisions. For a minimum delay following
 *       a physical GPIO transition or transfer completion, sample again after
 *       that event, unless its actual completion timestamp is already known.
 *       Never anchor a minimum electrical interval to a stale entry timestamp.
 */
static inline charlcd_time_us_t charlcd_time_now(const charlcd_time_t *time)
{
    return time->now_us(time->context);
}

/**
 * @brief Compute elapsed microseconds modulo 2^32.
 * @param[in] start Earlier timestamp.
 * @param[in] now Current timestamp.
 * @return Modular elapsed duration; real elapsed time must be less than 2^32 us.
 */
static inline charlcd_time_us_t charlcd_time_elapsed(charlcd_time_us_t start, charlcd_time_us_t now)
{
    return (charlcd_time_us_t)((unsigned long)now - (unsigned long)start);
}

/**
 * @brief Check whether an interval is valid for half-range deadline ordering.
 * @param[in] interval_us Candidate interval; zero is valid.
 * @return True when the interval is at most CHARLCD_TIME_MAX_INTERVAL_US.
 */
static inline bool charlcd_time_interval_is_valid(charlcd_time_us_t interval_us)
{
    return interval_us <= CHARLCD_TIME_MAX_INTERVAL_US;
}

/**
 * @brief Construct a modular deadline from a timestamp and validated interval.
 * @param[in] now Reference timestamp.
 * @param[in] interval_us Valid interval, including any required timing margin.
 * @return Deadline timestamp, modulo 2^32.
 * @pre interval_us <= CHARLCD_TIME_MAX_INTERVAL_US.
 * @note The caller must include conservative clock quantization and accuracy
 *       margins when converting a physical minimum delay to a clock interval.
 */
static inline charlcd_time_us_t charlcd_time_make_deadline(
    charlcd_time_us_t now,
    charlcd_time_us_t interval_us
)
{
    return (charlcd_time_us_t)((unsigned long)now + (unsigned long)interval_us);
}

/**
 * @brief Check whether a deadline has been reached or passed.
 * @param[in] now Current timestamp.
 * @param[in] deadline Previously constructed deadline.
 * @return True at equality or up to half-range minus one after the deadline.
 * @note The scheduled interval and lateness must each be <= the half-range
 *       limit. Service pending work within that limit and retire reached
 *       deadlines. Exactly half-range separation is ambiguous and returns false.
 *       After a longer interruption or clock discontinuity, the application
 *       must invalidate timing state and recover before resuming the instance.
 */
static inline bool charlcd_time_deadline_reached(charlcd_time_us_t now, charlcd_time_us_t deadline)
{
    return charlcd_time_elapsed(deadline, now) <= CHARLCD_TIME_MAX_INTERVAL_US;
}

#endif /* CHARLCD_TIME_H */
