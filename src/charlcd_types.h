/**
 * @file charlcd_types.h
 * @brief Hardware-independent public types for character LCD controllers.
 * @note Status and flag types use fixed-width storage, not the compiler's enum ABI.
 */
#ifndef CHARLCD_TYPES_H
#define CHARLCD_TYPES_H

#include <stdint.h>
#include "charlcd_config.h"

/** @brief Maximum visible rows represented by one controller instance. */
#define CHARLCD_MAX_ROWS (4U)
/** @brief Maximum visible columns per logical row. */
#define CHARLCD_MAX_COLUMNS (40U)
/** @brief Total DDRAM character capacity of one HD44780 controller. */
#define CHARLCD_DDRAM_CAPACITY (80U)

/** @brief Result code; values are defined by the status constants below. */
typedef uint8_t charlcd_status_t;

enum {
    CHARLCD_STATUS_OK = 0,                /**< Completed, or accepted by an async start. */
    CHARLCD_STATUS_NULL_POINTER = 1,      /**< Required pointer is null. */
    CHARLCD_STATUS_INVALID_ARGUMENT = 2,  /**< Invalid argument or combination. */
    CHARLCD_STATUS_INVALID_CONFIG = 3,    /**< Invalid instance or port configuration. */
    CHARLCD_STATUS_OUT_OF_RANGE = 4,      /**< Index or value outside supported range. */
    CHARLCD_STATUS_NOT_INITIALIZED = 5,   /**< Initialization has not succeeded. */
    CHARLCD_STATUS_DISABLED = 6,         /**< Instance is disabled. */
    CHARLCD_STATUS_NOT_SUPPORTED = 7,    /**< Requested capability is unavailable. */
    CHARLCD_STATUS_TIMEOUT = 8,          /**< A bounded operation exceeded its deadline. */
    CHARLCD_STATUS_IO_ERROR = 9,         /**< Transport or platform I/O failed. */
    CHARLCD_STATUS_BUSY = 10,            /**< Another operation is active. */
    CHARLCD_STATUS_CANCELLED = 11,       /**< Accepted operation was cancelled. */
    CHARLCD_STATUS_RECOVERY_REQUIRED = 12, /**< Synchronization is uncertain. */
    CHARLCD_STATUS_NO_RESULT = 13         /**< No completed result is retained. */
};

#if CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING
/** @brief Lifecycle of an accepted asynchronous operation. */
typedef uint8_t charlcd_operation_state_t;

enum {
    CHARLCD_OPERATION_IDLE = 0,       /**< No operation has been accepted or retained. */
    CHARLCD_OPERATION_ACTIVE = 1,     /**< Work is pending; service is required. */
    CHARLCD_OPERATION_SUCCEEDED = 2,  /**< Most recent operation completed. */
    CHARLCD_OPERATION_FAILED = 3,     /**< Most recent operation failed. */
    CHARLCD_OPERATION_CANCELLED = 4   /**< Most recent operation was cancelled. */
};
#endif

/** @brief Internal HD44780 line mode, independent of physical row count. */
typedef uint8_t charlcd_line_mode_t;

enum {
    CHARLCD_LINE_MODE_1 = 0, /**< Function Set N=0; DDRAM 0x00 through 0x4F. */
    CHARLCD_LINE_MODE_2 = 1  /**< Function Set N=1; DDRAM 0x00..0x27, 0x40..0x67. */
};

/**
 * @brief Visible geometry and DDRAM mapping for one controller.
 * @details Coordinates are zero-based. Each ordinary row maps to a contiguous
 *          address range. With a split row, columns before split_column use
 *          row_offsets[0]; remaining columns use row_offsets[1], starting at
 *          that offset. A split row is supported only for rows == 1 and N=1.
 *          N=0 requires one unsplit row. N=1 allows one to four physical rows.
 *          Each active range must lie within one valid address bank and must
 *          not overlap another active range. Unused offsets must be zero.
 *          The visible cell count cannot exceed CHARLCD_DDRAM_CAPACITY.
 * @note Module datasheets determine the actual offsets and line mode. Dual
 *       controller modules are outside this geometry contract.
 * @note Examples (columns, rows, offsets, split column, line mode):
 *       16x2: 16, 2, {0x00, 0x40, 0, 0}, 0, CHARLCD_LINE_MODE_2.
 *       20x4: 20, 4, {0x00, 0x40, 0x14, 0x54}, 0, CHARLCD_LINE_MODE_2.
 *       Split 16x1: 16, 1, {0x00, 0x40, 0, 0}, 8, CHARLCD_LINE_MODE_2.
 */
typedef struct {
    uint8_t columns;                       /**< Visible columns, 1..40. */
    uint8_t rows;                          /**< Visible rows, 1..4. */
    uint8_t row_offsets[CHARLCD_MAX_ROWS];  /**< DDRAM start of each active range. */
    uint8_t split_column;                  /**< 0 for unsplit; otherwise 1..columns-1. */
    charlcd_line_mode_t line_mode;         /**< Controller Function Set line mode. */
} charlcd_geometry_t;

/**
 * @brief Cached display and entry-mode settings, encoded as explicit bit masks.
 * @details Combine CHARLCD_DISPLAY_* flags using bitwise OR. Zero means display,
 *          cursor, blink and automatic shift off, with decreasing DDRAM address.
 *          Bits 5..7 are reserved and must be zero. The low three bits match
 *          Display Control D/C/B; bits 4..3 match Entry Mode Set I/D and S.
 * @note This cache records software settings, not physical display verification.
 *       Invalidate it on uncertain transfers or loss of controller synchronization.
 *       Access belongs to the serialized instance owner; masks are not atomic.
 */
typedef uint8_t charlcd_display_state_t;

#define CHARLCD_DISPLAY_BLINK (0x01U)      /**< Enable cursor-position blinking. */
#define CHARLCD_DISPLAY_CURSOR (0x02U)     /**< Enable cursor underline. */
#define CHARLCD_DISPLAY_ON (0x04U)         /**< Enable visible character pixels. */
#define CHARLCD_DISPLAY_AUTOSCROLL (0x08U) /**< Shift display on each character write. */
#define CHARLCD_DISPLAY_INCREMENT (0x10U)  /**< Increment rather than decrement address. */
#define CHARLCD_DISPLAY_VALID_MASK (0x1FU) /**< All defined display and entry flags. */

#endif /* CHARLCD_TYPES_H */
