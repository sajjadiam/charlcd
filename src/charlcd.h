/**
 * @file charlcd.h
 * @brief Public controller API for HD44780-compatible character LCDs.
 * @note One serialized owner per instance; no heap, internal queue or ISR API.
 *       In blocking builds, OK means completion. In non-blocking builds, OK
 *       from an operation request means acceptance, not completion. Creation,
 *       configuration helpers and queries are synchronous in both builds.
 *       This library is not a machine protection or shutdown mechanism.
 */
#ifndef CHARLCD_H
#define CHARLCD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "charlcd_bus.h"

/** @brief Eight row bytes per supported 5x8 CGRAM glyph. */
#define CHARLCD_CUSTOM_CHAR_BYTES (8U)
/** @brief Number of supported 5x8 CGRAM slots. */
#define CHARLCD_CUSTOM_CHAR_SLOT_COUNT (8U)

/* HD44780U Table 6, Fig. 10 and AC characteristics: internal fosc >= 190 kHz. */
/** @brief Minimum fixed normal delay including address-counter update. */
#define CHARLCD_MIN_COMMAND_EXEC_US UINT32_C(61)
/** @brief Default fixed command/data delay. */
#define CHARLCD_DEFAULT_COMMAND_EXEC_US UINT32_C(70)
/** @brief Minimum fixed Clear/Home delay at the specified minimum oscillator rate. */
#define CHARLCD_MIN_CLEAR_HOME_US UINT32_C(2160)
/** @brief Default fixed Clear/Home delay. */
#define CHARLCD_DEFAULT_CLEAR_HOME_US UINT32_C(2500)
/** @brief Conservative power-up minimum (strictly greater than 40 ms). */
#define CHARLCD_MIN_POWER_ON_US UINT32_C(40001)
/** @brief Default wait before raw bootstrap, also used during recovery. */
#define CHARLCD_DEFAULT_POWER_ON_US UINT32_C(50000)
/** @brief Default budget for transport plus completion of one controller byte. */
#define CHARLCD_DEFAULT_BYTE_TIMEOUT_US UINT32_C(10000)
/** @brief Default budget for a normal public operation. */
#define CHARLCD_DEFAULT_OPERATION_TIMEOUT_US UINT32_C(1000000)
/** @brief Default budget for complete initialization/recovery. */
#define CHARLCD_DEFAULT_INIT_TIMEOUT_US UINT32_C(500000)
#if CHARLCD_ENABLE_BUSY_FLAG
/** @brief Default interval between status reads. */
#define CHARLCD_DEFAULT_BUSY_POLL_US (50U)
/** @brief Minimum post-BF address-counter update interval at 190 kHz. */
#define CHARLCD_MIN_ADDRESS_UPDATE_US (8U)
/** @brief Default post-BF address-counter update interval. */
#define CHARLCD_DEFAULT_ADDRESS_UPDATE_US (10U)
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/** @brief Separate finite budget for abort/cleanup after a failure. */
#define CHARLCD_DEFAULT_CLEANUP_TIMEOUT_US UINT32_C(100000)
/** @brief Default extra clock margin; the port must verify or increase it. */
#define CHARLCD_DEFAULT_CLOCK_GUARD_US (2U)
#endif

/** @brief Function Set font field; the 5x10 font requires internal one-line mode. */
typedef uint8_t charlcd_font_t;
enum {
    CHARLCD_FONT_5X8 = 0,  /**< Standard 5x8 font and eight custom slots. */
    CHARLCD_FONT_5X10 = 1  /**< 5x10 font; custom glyph API is unsupported. */
};

/** @brief Retained controller synchronization/lifecycle state. */
typedef uint8_t charlcd_state_t;
enum {
    CHARLCD_STATE_UNCONFIGURED = 0,       /**< Zero-initialized, not created. */
    CHARLCD_STATE_UNINITIALIZED = 1,      /**< Created, not synchronized. */
    CHARLCD_STATE_READY = 2,              /**< Synchronized; may accept normal work. */
    CHARLCD_STATE_DISABLED = 3,           /**< Intentionally disabled; recover to resume. */
    CHARLCD_STATE_RECOVERY_REQUIRED = 4,  /**< Controller state is uncertain. */
    CHARLCD_STATE_DEINITIALIZED = 5,      /**< Transport released. */
    CHARLCD_STATE_ERROR = 6              /**< Safe-idle cleanup failed. */
};

#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/** @brief Identity of the active or most recently accepted operation. */
typedef uint8_t charlcd_operation_t;
enum {
    CHARLCD_OP_NONE = 0,         /**< No retained operation. */
    CHARLCD_OP_INIT,             /**< Initialization. */
    CHARLCD_OP_RECOVER,          /**< Explicit recovery. */
    CHARLCD_OP_ABORT,            /**< Abort and safe-idle cleanup. */
    CHARLCD_OP_DEINIT,           /**< Transport deinitialization. */
    CHARLCD_OP_DISABLE,          /**< Disable. */
    CHARLCD_OP_CLEAR,            /**< Clear Display. */
    CHARLCD_OP_HOME,             /**< Return Home. */
    CHARLCD_OP_SET_CURSOR,       /**< Set DDRAM address. */
    CHARLCD_OP_WRITE_CHAR,       /**< Single DDRAM byte. */
    CHARLCD_OP_WRITE_BUFFER,     /**< Length-bounded row write. */
    CHARLCD_OP_WRITE_LINE,       /**< Row write padded with spaces. */
    CHARLCD_OP_WRITE_WRAP,       /**< Write across logical rows. */
    CHARLCD_OP_DISPLAY_STATE,    /**< Entry Mode and Display Control. */
    CHARLCD_OP_CUSTOM_CHAR,      /**< CGRAM glyph programming. */
#if CHARLCD_ENABLE_BACKLIGHT
    CHARLCD_OP_BACKLIGHT,        /**< Backend backlight update. */
#endif
#if CHARLCD_ENABLE_SHADOW_BUFFER
    CHARLCD_OP_SHADOW_UPDATE,    /**< Differential full-screen update. */
#endif
};
#endif

/**
 * @brief Controller timing and finite operation budgets, in microseconds.
 * @note All intervals and sums used for deadlines must fit the half-range.
 *       Fixed waits must meet the specified minima or the module's stricter
 *       limits. Byte budget must exceed the longest fixed wait plus margin;
 *       operation budget must cover a byte and init budget the power-on wait
 *       plus a byte. Actual transport and service cadence determine whether
 *       these budgets suffice. Timeouts are not substitutes for minimum waits.
 *       Blocking callbacks cannot be preempted; budgets are checked between
 *       bounded calls and polling also has a finite iteration limit.
 *       Non-blocking guard applies to minimum waits, not timeout budgets.
 */
typedef struct {
    charlcd_time_us_t power_on_us;          /**< Wait before raw synchronization. */
    charlcd_time_us_t command_exec_us;      /**< Normal fixed completion delay. */
    charlcd_time_us_t clear_home_us;        /**< Clear/Home fixed completion delay. */
    charlcd_time_us_t byte_timeout_us;      /**< Per-byte transport and execution budget. */
    charlcd_time_us_t operation_timeout_us; /**< Whole normal operation budget. */
    charlcd_time_us_t init_timeout_us;      /**< Whole init/recovery budget. */
#if CHARLCD_ENABLE_BUSY_FLAG
    uint16_t busy_poll_us;      /**< Nonzero minimum interval between reads. */
    uint16_t address_update_us; /**< >= minimum post-BF address update interval. */
#endif
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    charlcd_time_us_t cleanup_timeout_us; /**< Nonzero separate cleanup budget. */
    uint16_t clock_guard_us;              /**< Nonzero conservative clock margin. */
#endif
} charlcd_timing_t;

/**
 * @brief Immutable controller configuration borrowed for instance lifetime.
 * @note The bus descriptor, time descriptor and config must remain valid and
 *       unchanged while referenced; all layers use the same clock domain.
 *       Validate geometry, font, display flags, timing and mandatory callbacks
 *       at creation. Fixed waits are used if BF is disabled or unavailable.
 *       The application owns physical resources and all mutable storage.
 */
typedef struct {
    const charlcd_bus_t *bus;           /**< Valid bound transport. */
    const charlcd_time_t *time;         /**< Valid shared time service. */
    charlcd_timing_t timing;            /**< Controller timing policy. */
    charlcd_geometry_t geometry;        /**< Unshifted visible DDRAM mapping. */
    charlcd_font_t font;                /**< Controller font. */
    charlcd_display_state_t initial_display_state; /**< Initial display and entry flags. */
#if CHARLCD_ENABLE_BUSY_FLAG
    bool use_busy_flag; /**< Poll when readable; otherwise use fixed waits. */
#endif
#if CHARLCD_ENABLE_SHADOW_BUFFER
    uint8_t *shadow_buffer;  /**< Optional writable array of rows * columns bytes. */
    size_t shadow_capacity;  /**< Array capacity; zero when buffer is null. */
#endif
} charlcd_config_t;

/**
 * @brief Caller-allocated controller instance; members are private by contract.
 * @note Do not copy, move or modify a bound instance. Zero-initialize before
 *       queries on uncreated storage. Blocking builds omit persistent pending
 *       data and FSM state. Async buffers are borrowed; glyph rows are copied.
 *       Only the serialized owner may access the instance or its shadow array.
 */
typedef struct {
    const charlcd_config_t *config;       /**< Borrowed immutable configuration. */
#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
    union {
        const uint8_t *buffer;                    /**< Borrowed write/update data. */
        uint8_t glyph[CHARLCD_CUSTOM_CHAR_BYTES];  /**< Copied CGRAM bitmap. */
    } pending;                                   /**< Private mutually exclusive payload. */
    charlcd_time_us_t deadline_us;          /**< Minimum phase deadline. */
    charlcd_time_us_t byte_deadline_us;     /**< Current byte timeout deadline. */
    charlcd_time_us_t operation_deadline_us; /**< Whole operation or cleanup deadline. */
    charlcd_operation_t operation;          /**< Active or last accepted operation. */
    charlcd_operation_state_t operation_state; /**< Lifecycle of accepted operation. */
    charlcd_status_t last_status;           /**< Retained terminal result. */
    uint8_t phase;                          /**< Private FSM phase. */
    uint8_t sequence_index;                 /**< Command sequence index. */
    uint8_t parameter;                      /**< Pending scalar (address/state/slot/value). */
    uint8_t start_cell;                     /**< First logical cell, row-major. */
    uint8_t length;                         /**< Validated input length, <= 80. */
    uint8_t total;                          /**< Number of logical cells to visit. */
    uint8_t index;                          /**< Pending logical cell or glyph index. */
    uint8_t current_byte;                   /**< Byte currently transmitted. */
    charlcd_bus_register_t current_target;   /**< Register of current byte. */
    uint8_t pending_flags;                  /**< Private phase/cleanup bookkeeping. */
#endif
    charlcd_state_t state;               /**< Retained synchronization state. */
    charlcd_display_state_t display_state; /**< Cached completed display/entry settings. */
    uint8_t ddram_address;                /**< Cached DDRAM address, not CGRAM address. */
    uint8_t flags;                        /**< Private cache/shift/shadow validity flags. */
} charlcd_t;

/** @brief Write default controller timings; null returns NULL_POINTER. */
charlcd_status_t charlcd_timing_set_defaults(charlcd_timing_t *timing);

/**
 * @brief Build a conventional unsplit geometry preset for 8/16/20/40 columns.
 * @param[out] geometry Destination; unchanged on failure.
 * @param[in] columns Visible columns.
 * @param[in] rows Visible rows (1, 2 or 4).
 * @return OK, NULL_POINTER or INVALID_CONFIG for unsupported dimensions.
 * @note 8x1 and 16x1 presets use N=0; 8x2, 16x2, 20x2, 40x2, 16x4 and
 *       20x4 use N=1. Use explicit mapping for split 16x1 and other layouts.
 *       Module datasheet determines whether the preset is appropriate.
 */
charlcd_status_t charlcd_geometry_set_default(
    charlcd_geometry_t *geometry,
    uint8_t columns,
    uint8_t rows
);

/**
 * @brief Bind and validate a caller-owned instance without accessing hardware.
 * @param[out] lcd Instance, not already active or bound.
 * @param[in] config Immutable configuration, borrowed rather than copied.
 * @return OK, NULL_POINTER or INVALID_CONFIG; instance unchanged on failure.
 * @pre Instance, config, bus and optional shadow storage do not overlap.
 * @note Shadow storage, if provided, is initially invalid. It must not alias
 *       a source buffer or other active instance storage. No GPIO or delay.
 */
charlcd_status_t charlcd_create(charlcd_t *lcd, const charlcd_config_t *config);

/**
 * @brief Initialize transport and controller with the configured settings.
 * @param[in,out] lcd Created instance, uninitialized or deinitialized.
 * @return OK on completion/acceptance, or rejection/error status.
 * @pre Controller power is valid. Bootstrap uses fixed timing before BF reads.
 * @note Clears DDRAM, resets shift and sets the first logical cell address.
 */
charlcd_status_t charlcd_init(charlcd_t *lcd);

/**
 * @brief Explicitly recover by safe-idle cleanup and full reinitialization.
 * @param[in,out] lcd Created instance without active work.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note DDRAM is cleared; custom glyph retention is not guaranteed. Recovery
 *       does not automatically retry an interrupted application operation.
 */
charlcd_status_t charlcd_recover(charlcd_t *lcd);

/**
 * @brief Abort work and establish transport safe idle; require recovery.
 * @param[in,out] lcd Created instance.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note Async abort preempts active work; old payload is no longer accessed
 *       after acceptance. The retained operation becomes ABORT; success means
 *       safe idle, not that the interrupted transfer completed. BL unchanged.
 */
charlcd_status_t charlcd_abort(charlcd_t *lcd);

/**
 * @brief Disable normal work and establish safe idle without changing BL.
 * @param[in,out] lcd Created instance with no active operation.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note Recover explicitly to resume normal display work.
 */
charlcd_status_t charlcd_disable(charlcd_t *lcd);

/**
 * @brief Release transport resources without changing BL.
 * @param[in,out] lcd Created instance with no active operation.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note If safe idle is uncertain, abort successfully before deinit. Borrowed
 *       storage remains required until the instance is no longer referenced.
 */
charlcd_status_t charlcd_deinit(charlcd_t *lcd);

/**
 * @brief Clear DDRAM to spaces, reset display shift and set address zero.
 * @param[in,out] lcd Ready instance.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note HD44780 Clear sets I/D to increment; update cached entry state.
 */
charlcd_status_t charlcd_clear(charlcd_t *lcd);

/**
 * @brief Return to DDRAM address zero and reset display shift, preserving text.
 * @param[in,out] lcd Ready instance.
 * @return OK on completion/acceptance, or rejection/error status.
 */
charlcd_status_t charlcd_home(charlcd_t *lcd);

/**
 * @brief Select a cell in the unshifted logical DDRAM mapping.
 * @param[in,out] lcd Ready instance.
 * @param[in] row Zero-based row.
 * @param[in] column Zero-based column.
 * @return OK on completion/acceptance, OUT_OF_RANGE or rejection/error status.
 */
charlcd_status_t charlcd_set_cursor(charlcd_t *lcd, uint8_t row, uint8_t column);

/**
 * @brief Write one byte at a mapped DDRAM address using current entry mode.
 * @param[in,out] lcd Ready instance.
 * @param[in] value Character code (including zero for CGRAM slot zero).
 * @return OK on completion/acceptance, OUT_OF_RANGE if address is not mapped,
 *         or another rejection/error status.
 * @note Tracks the hardware address increment/decrement; autoscroll shifts
 *       the visible window, not the unshifted logical mapping.
 */
charlcd_status_t charlcd_write_char(charlcd_t *lcd, uint8_t value);

/**
 * @brief Write nonempty bytes within the current unshifted logical row.
 * @param[in,out] lcd Ready instance with increment entry mode and no autoscroll.
 * @param[in] data Source bytes, non-null, not a NUL-terminated string contract.
 * @param[in] length Byte count, validated against remaining row cells.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note Explicit DDRAM addressing bridges split rows; no hidden cells written.
 * @warning Async source must remain unchanged and valid until terminal result
 *          or successful acceptance of a preempting abort.
 */
charlcd_status_t charlcd_write_buffer(charlcd_t *lcd, const uint8_t *data, size_t length);

/**
 * @brief Write bytes and pad the remaining logical row with spaces.
 * @param[in,out] lcd Ready instance with increment entry mode and no autoscroll.
 * @param[in] data Source bytes; null allowed only for zero length.
 * @param[in] length Count before padding; must fit remaining row.
 * @return OK on completion/acceptance, or rejection/error status.
 * @warning Same async source lifetime as charlcd_write_buffer().
 */
charlcd_status_t charlcd_write_line(charlcd_t *lcd, const uint8_t *data, size_t length);

/**
 * @brief Write nonempty bytes across logical rows, never wrap to the top.
 * @param[in,out] lcd Ready instance with increment entry mode and no autoscroll.
 * @param[in] data Non-null source bytes.
 * @param[in] length Count, validated against remaining display cells.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note Explicit DDRAM addresses bridge row and split boundaries as needed.
 * @warning Same async source lifetime as charlcd_write_buffer().
 */
charlcd_status_t charlcd_write_wrap(charlcd_t *lcd, const uint8_t *data, size_t length);

/**
 * @brief Apply all Display Control and Entry Mode flags.
 * @param[in,out] lcd Ready instance.
 * @param[in] state Valid CHARLCD_DISPLAY_* bitmask; copied by value.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note Cache becomes trusted only after the whole sequence succeeds.
 */
charlcd_status_t charlcd_set_display_state(charlcd_t *lcd, charlcd_display_state_t state);

/**
 * @brief Program a 5x8 CGRAM slot and restore entry mode and DDRAM address.
 * @param[in,out] lcd Ready instance using 5x8 font.
 * @param[in] slot Index 0..7.
 * @param[in] bitmap Eight row bytes; only low five bits of each are used.
 * @return OK on completion/acceptance, OUT_OF_RANGE, NOT_SUPPORTED for 5x10,
 *         or another rejection/error status.
 * @note Temporarily use increment/no-shift entry mode. Async bitmap is copied
 *       before return. The previous DDRAM address and entry flags are restored.
 */
charlcd_status_t charlcd_create_char(
    charlcd_t *lcd,
    uint8_t slot,
    const uint8_t bitmap[CHARLCD_CUSTOM_CHAR_BYTES]
);

#if CHARLCD_ENABLE_BACKLIGHT
/**
 * @brief Update backend-controlled backlight on a ready instance.
 * @param[in,out] lcd Ready instance.
 * @param[in] enabled Requested logical state.
 * @return OK on completion/acceptance, NOT_SUPPORTED or rejection/error status.
 */
charlcd_status_t charlcd_set_backlight(charlcd_t *lcd, bool enabled);
#endif

#if CHARLCD_ENABLE_SHADOW_BUFFER
/**
 * @brief Update a full row-major frame, skipping known unchanged DDRAM cells.
 * @param[in,out] lcd Ready instance with attached shadow storage.
 * @param[in] data Non-null source frame, disjoint from shadow storage.
 * @param[in] length Exactly rows * columns bytes.
 * @return OK on completion/acceptance, or rejection/error status.
 * @note Requires increment entry mode, no autoscroll and unshifted display.
 *       Invalid cache causes a full refresh. Success leaves cursor at first
 *       logical cell. This cache is not physical readback. Any uncertain
 *       transfer invalidates it; clear/init may establish known spaces.
 * @warning Same async source lifetime as charlcd_write_buffer().
 */
charlcd_status_t charlcd_update_frame(charlcd_t *lcd, const uint8_t *data, size_t length);
#endif

/** @brief Return retained controller state, or UNCONFIGURED for null. */
charlcd_state_t charlcd_get_state(const charlcd_t *lcd);

/**
 * @brief Copy trusted display/entry settings; no bus access.
 * @param[in] lcd Ready instance with no active work.
 * @param[out] state Destination; unchanged on error.
 * @return OK, NULL_POINTER, BUSY or a state error.
 */
charlcd_status_t charlcd_get_display_state(const charlcd_t *lcd, charlcd_display_state_t *state);

#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/** @brief Return retained operation identity, or NONE for null. */
charlcd_operation_t charlcd_get_operation(const charlcd_t *lcd);
/** @brief Return operation lifecycle, or FAILED for null. */
charlcd_operation_state_t charlcd_get_operation_state(const charlcd_t *lcd);
/** @brief Return last terminal result, NO_RESULT before one, or NULL_POINTER. */
charlcd_status_t charlcd_get_last_status(const charlcd_t *lcd);
/** @brief True while an accepted operation is active, false for null. */
bool charlcd_is_busy(const charlcd_t *lcd);

/**
 * @brief Advance at most one bounded core/backend transition without waiting.
 * @param[in,out] lcd Created instance.
 * @return BUSY while pending, OK if idle or completed, or terminal error.
 * @note Service within the clock half-range and retire reached deadlines.
 *       Clock stalls/discontinuities require application intervention; a
 *       stopped clock alone cannot prove a wall-clock timeout. On timeout,
 *       explicitly abort and service cleanup within its separate budget.
 *       Preserve the original failure unless cleanup fails (IO_ERROR).
 *       No normal work is allowed after uncertain transfers until recovery.
 */
charlcd_status_t charlcd_process(charlcd_t *lcd);
#endif

#endif /* CHARLCD_H */
