/**
 * @file charlcd_parallel.h
 * @brief Direct GPIO transport for HD44780-compatible controllers.
 */
#ifndef CHARLCD_PARALLEL_H
#define CHARLCD_PARALLEL_H

#include <stdbool.h>
#include <stdint.h>
#include "charlcd_bus.h"

/** @brief Logical signal identifier; the port owns physical pin mapping. */
typedef uint8_t charlcd_parallel_signal_t;

enum {
    CHARLCD_PARALLEL_D0 = 0, /**< Controller DB0 (eight-bit only). */
    CHARLCD_PARALLEL_D1 = 1, /**< Controller DB1 (eight-bit only). */
    CHARLCD_PARALLEL_D2 = 2, /**< Controller DB2 (eight-bit only). */
    CHARLCD_PARALLEL_D3 = 3, /**< Controller DB3 (eight-bit only). */
    CHARLCD_PARALLEL_D4 = 4, /**< Controller DB4. */
    CHARLCD_PARALLEL_D5 = 5, /**< Controller DB5. */
    CHARLCD_PARALLEL_D6 = 6, /**< Controller DB6. */
    CHARLCD_PARALLEL_D7 = 7, /**< Controller DB7. */
    CHARLCD_PARALLEL_RS = 8, /**< Register select. */
    CHARLCD_PARALLEL_E = 9,  /**< Enable strobe. */
    CHARLCD_PARALLEL_RW = 10, /**< Optional read/write select. */
    CHARLCD_PARALLEL_BL = 11  /**< Optional backlight output. */
};

/**
 * @brief Drive or preload one logical GPIO signal without waiting.
 * @param[in,out] context Application-owned GPIO context.
 * @param[in] signal Active logical signal identifier.
 * @param[in] level Requested electrical level.
 * @return CHARLCD_STATUS_OK when applied, or a terminal error.
 * @note For an input, preload the output latch without enabling its driver.
 *       Success means the physical output change has completed, if enabled.
 */
typedef charlcd_status_t (*charlcd_parallel_gpio_write_fn)(
    void *context,
    charlcd_parallel_signal_t signal,
    bool level
);

/**
 * @brief Select input or output mode for one logical signal without waiting.
 * @param[in,out] context Application-owned GPIO context.
 * @param[in] signal Active logical signal identifier.
 * @param[in] output True for output, false for input.
 * @return CHARLCD_STATUS_OK when applied, or a terminal error.
 * @note Enabling output must drive the preloaded level without a glitch.
 *       Input mode must release the MCU driver before returning success.
 */
typedef charlcd_status_t (*charlcd_parallel_gpio_mode_fn)(
    void *context,
    charlcd_parallel_signal_t signal,
    bool output
);

#if CHARLCD_ENABLE_BUSY_FLAG
/**
 * @brief Sample one input signal immediately.
 * @param[in,out] context Application-owned GPIO context.
 * @param[in] signal Active data signal identifier.
 * @param[out] level Sampled electrical level; unchanged on failure.
 * @return CHARLCD_STATUS_OK or a terminal error.
 */
typedef charlcd_status_t (*charlcd_parallel_gpio_read_fn)(
    void *context,
    charlcd_parallel_signal_t signal,
    bool *level
);
#endif

/**
 * @brief Minimum physical timing supported by the backend, in microseconds.
 * @note HD44780U Rev.0.0, p.49, Bus Timing Characteristics, and initialization
 *       by instruction (Figs. 23 and 24). Module-specific limits may be stricter.
 */
#define CHARLCD_PARALLEL_MIN_PHASE_US (1U)
/** @brief First bootstrap wait: strictly greater than 4.1 ms. */
#define CHARLCD_PARALLEL_MIN_BOOTSTRAP_LONG_US (4101U)
/** @brief Subsequent bootstrap wait: strictly greater than 100 us. */
#define CHARLCD_PARALLEL_MIN_BOOTSTRAP_SHORT_US (101U)

/**
 * @brief Electrical and bootstrap timing requirements, in microseconds.
 * @note Each field is a physical minimum, not a raw timer tick count.
 *       Non-blocking code adds clock_guard_us to each phase before scheduling.
 *       The port must select a guard covering timestamp resolution, rounding,
 *       worst-case fast clock error and physical signal propagation.
 *       Blocking wait_us already guarantees the requested real interval.
 *       Setup, high and hold must be >= CHARLCD_PARALLEL_MIN_PHASE_US.
 *       Bootstrap intervals must meet their respective minima. A 16-bit field
 *       limits each configured phase to 65535 us; power-on wait is core-owned.
 */
typedef struct {
    uint16_t setup_us;           /**< From stable signals to E rising. */
    uint16_t enable_high_us;     /**< Minimum E high, also before read sampling. */
    uint16_t hold_us;            /**< After E falling, before bus changes. */
    uint16_t bootstrap_long_us;  /**< First raw Function Set wait. */
    uint16_t bootstrap_short_us; /**< Later raw transfer and final sync wait. */
#if CHARLCD_ENABLE_BUSY_FLAG
    uint16_t turnaround_us; /**< After RW low, before driving data outputs. */
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    uint16_t clock_guard_us; /**< Conservative extra interval for clock error. */
#endif
} charlcd_parallel_timing_t;

/** @brief Default base timing for standard direct GPIO connections. */
#define CHARLCD_PARALLEL_DEFAULT_SETUP_US (1U)
/** @brief Default minimum E-high interval. */
#define CHARLCD_PARALLEL_DEFAULT_ENABLE_HIGH_US (1U)
/** @brief Default minimum signal hold interval. */
#define CHARLCD_PARALLEL_DEFAULT_HOLD_US (1U)
/** @brief Default first raw bootstrap wait. */
#define CHARLCD_PARALLEL_DEFAULT_BOOTSTRAP_LONG_US (5000U)
/** @brief Default later raw bootstrap wait. */
#define CHARLCD_PARALLEL_DEFAULT_BOOTSTRAP_SHORT_US (150U)
#if CHARLCD_ENABLE_BUSY_FLAG
/** @brief Default read-to-write guard; verify external bus release timing. */
#define CHARLCD_PARALLEL_DEFAULT_TURNAROUND_US (1U)
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/** @brief Default extra clock margin; port must verify or increase it. */
#define CHARLCD_PARALLEL_DEFAULT_CLOCK_GUARD_US (2U)
#endif

/**
 * @brief Immutable configuration borrowed by one parallel instance.
 * @note Time descriptor, callbacks and contexts must remain valid and unchanged
 *       until the instance is no longer referenced by the core. The config may
 *       reside in read-only memory. The port owns pin uniqueness, mapping,
 *       logic-level compatibility, GPIO clocks and bus ownership. Four-bit
 *       transfers use D4..D7; eight-bit transfers use D0..D7. If RW is not
 *       available, it must be held low externally and will not be accessed.
 *       GPIO callbacks execute bounded immediate actions; no hidden delays,
 *       polling or blocking transfers. Write and set_mode are mandatory;
 *       read is mandatory only for an RW-capable instance.
 */
typedef struct {
    const charlcd_time_t *time; /**< Shared time service, non-null. */
    void *gpio_context;         /**< Port context; may be null. */
    charlcd_parallel_gpio_write_fn write;   /**< Drive/preload a signal. */
    charlcd_parallel_gpio_mode_fn set_mode; /**< Configure signal direction. */
#if CHARLCD_ENABLE_BUSY_FLAG
    charlcd_parallel_gpio_read_fn read; /**< Sample data when RW is available. */
#endif
    charlcd_parallel_timing_t timing; /**< Validated phase timing. */
#if CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH
    charlcd_bus_width_t width; /**< Actual width; 4 or 8, never BOTH. */
#endif
#if CHARLCD_ENABLE_BUSY_FLAG
    bool rw_available; /**< True when RW and bidirectional data are wired. */
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    bool backlight_available;         /**< Port controls the BL signal. */
    bool backlight_active_high;       /**< High output enables backlight. */
    bool backlight_initially_enabled; /**< Requested logical state at init. */
#endif
} charlcd_parallel_config_t;

/**
 * @brief Caller-allocated parallel backend storage.
 * @warning Members are implementation details, not application controls.
 *          Do not copy, modify or move an instance while bound to a bus.
 * @note Blocking builds need no persistent transfer FSM or read-result cache.
 *       Non-blocking state advances at most one transition and invokes at most
 *       one GPIO callback per process call. Minimum electrical intervals are
 *       anchored after physical transitions, not to stale entry timestamps.
 */
typedef struct {
    const charlcd_parallel_config_t *config; /**< Borrowed immutable configuration. */
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    charlcd_time_us_t deadline_us; /**< Current phase deadline. */
    uint8_t operation;             /**< Private active operation selector. */
    uint8_t phase;                 /**< Private transfer phase selector. */
    uint8_t io_step;               /**< Bounded GPIO substep index. */
    uint8_t transfer_index;        /**< Nibble or raw bootstrap transfer index. */
    uint8_t value;                 /**< Pending scalar or retained read byte. */
    charlcd_bus_register_t target; /**< Pending command/data selector. */
    charlcd_status_t result;       /**< Error retained during cleanup. */
#endif
    uint8_t flags; /**< Private lifecycle and optional read-valid flags. */
} charlcd_parallel_t;

/**
 * @brief Populate timing with conservative defaults for the selected build.
 * @param[out] timing Destination timing structure.
 * @return CHARLCD_STATUS_OK or CHARLCD_STATUS_NULL_POINTER.
 * @note No hardware access. Port-specific timing must still be verified.
 */
charlcd_status_t charlcd_parallel_timing_set_defaults(charlcd_parallel_timing_t *timing);

/**
 * @brief Validate and bind caller-owned backend and generic bus objects.
 * @param[out] parallel Backend instance, not currently bound or active.
 * @param[in] config Immutable configuration borrowed for instance lifetime.
 * @param[out] bus Generic bus descriptor for the selected execution model.
 * @retval CHARLCD_STATUS_OK Both outputs were initialized.
 * @retval CHARLCD_STATUS_NULL_POINTER A required pointer is null.
 * @retval CHARLCD_STATUS_INVALID_CONFIG A configuration invariant failed.
 * @pre Storage for parallel, config and bus does not overlap.
 * @note Failure leaves both outputs unchanged. No GPIO access or delay occurs.
 *       The owner validates distinct physical pin assignments before binding.
 *       At power-up the board must ensure E and any RW input are held low
 *       until GPIO initialization. Abort must lower E and RW, observe hold
 *       and turnaround timing where needed, and avoid changing backlight.
 *       Deinit leaves E/RW low and releases RS/data to inputs; backlight is
 *       unchanged. Failure to establish safe idle is reported as IO_ERROR.
 */
charlcd_status_t charlcd_parallel_create(
    charlcd_parallel_t *parallel,
    const charlcd_parallel_config_t *config,
    charlcd_bus_t *bus
);

#endif /* CHARLCD_PARALLEL_H */
