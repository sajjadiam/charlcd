/**
 * @file charlcd_bus.h
 * @brief Transport contract for blocking and cooperative character LCD backends.
 */
#ifndef CHARLCD_BUS_H
#define CHARLCD_BUS_H

#include <stdbool.h>
#include <stdint.h>
#include "charlcd_time.h"

/** @brief Controller register selector, independent of transport. */
typedef uint8_t charlcd_bus_register_t;

enum {
    CHARLCD_BUS_REGISTER_COMMAND = 0, /**< Instruction register (RS low). */
    CHARLCD_BUS_REGISTER_DATA = 1     /**< Data register (RS high). */
};

/** @brief Logical host-interface width at the controller, not the MCU bus. */
typedef uint8_t charlcd_bus_width_t;

enum {
    CHARLCD_BUS_WIDTH_4BIT = 4, /**< High nibble followed by low nibble. */
    CHARLCD_BUS_WIDTH_8BIT = 8  /**< One eight-bit transfer. */
};

#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
/**
 * @brief Complete a bounded transport lifecycle operation.
 * @param[in,out] context Valid backend instance.
 * @return CHARLCD_STATUS_OK on completion, or a terminal error.
 * @note Used for init, abort, deinit and bootstrap as specified by the table.
 *       No asynchronous work may remain pending after the call returns.
 */
typedef charlcd_status_t (*charlcd_bus_control_fn)(void *context);

/**
 * @brief Complete a command or data byte transfer, including electrical hold.
 * @param[in,out] context Valid initialized backend instance.
 * @param[in] target Controller register selector.
 * @param[in] value Complete byte to transmit.
 * @return CHARLCD_STATUS_OK on completion, or a terminal error.
 * @note Does not wait for controller instruction execution to finish.
 */
typedef charlcd_status_t (*charlcd_bus_write_fn)(
    void *context,
    charlcd_bus_register_t target,
    uint8_t value
);

#if CHARLCD_ENABLE_BUSY_FLAG
/**
 * @brief Read one complete status byte (RS low, RW high) synchronously.
 * @param[in,out] context Valid initialized readable backend.
 * @param[out] value Status byte; bit 7 is BF, bits 6..0 are address counter.
 * @return CHARLCD_STATUS_OK on completion, or a terminal error.
 * @note On failure, the output value is unchanged. Read exactly one byte;
 *       the core owns busy-flag polling and its timeout.
 */
typedef charlcd_status_t (*charlcd_bus_read_status_fn)(void *context, uint8_t *value);
#endif

#if CHARLCD_ENABLE_BACKLIGHT
/**
 * @brief Complete a bounded backlight output update.
 * @param[in,out] context Valid initialized backend instance.
 * @param[in] enabled Requested logical output state.
 * @return CHARLCD_STATUS_OK on completion, or a terminal error.
 */
typedef charlcd_status_t (*charlcd_bus_backlight_fn)(void *context, bool enabled);
#endif

#else
/**
 * @brief Accept a transport lifecycle operation without waiting.
 * @param[in,out] context Valid backend instance.
 * @param[in] now_us Current entry timestamp, in the shared clock domain.
 * @return CHARLCD_STATUS_OK if accepted, BUSY if not accepted, or an error.
 * @note Abort preempts active work and must not reject it solely as BUSY.
 */
typedef charlcd_status_t (*charlcd_bus_start_control_fn)(
    void *context,
    charlcd_time_us_t now_us
);

/**
 * @brief Accept a command or data byte transfer without waiting.
 * @param[in,out] context Valid initialized backend instance.
 * @param[in] target Controller register selector.
 * @param[in] value Complete byte to transmit; copied before return.
 * @param[in] now_us Current entry timestamp, in the shared clock domain.
 * @return CHARLCD_STATUS_OK if accepted, BUSY if not accepted, or an error.
 */
typedef charlcd_status_t (*charlcd_bus_start_write_fn)(
    void *context,
    charlcd_bus_register_t target,
    uint8_t value,
    charlcd_time_us_t now_us
);

#if CHARLCD_ENABLE_BUSY_FLAG
/**
 * @brief Accept one status-register read without waiting for BF to clear.
 * @param[in,out] context Valid initialized readable backend.
 * @param[in] now_us Current entry timestamp, in the shared clock domain.
 * @return CHARLCD_STATUS_OK if accepted, BUSY if not accepted, or an error.
 */
typedef charlcd_status_t (*charlcd_bus_start_read_status_fn)(
    void *context,
    charlcd_time_us_t now_us
);

/**
 * @brief Copy the retained byte after a successful status-register read.
 * @param[in] context Valid readable backend.
 * @param[out] value Status byte; bit 7 is BF, bits 6..0 are address counter.
 * @return CHARLCD_STATUS_OK, BUSY while the read is pending, NO_RESULT when
 *         no successful read is retained, or an argument error.
 * @note Output is unchanged on error. No I/O occurs here. The result remains
 *       valid until the next accepted bus operation or backend reset.
 */
typedef charlcd_status_t (*charlcd_bus_get_read_result_fn)(void *context, uint8_t *value);
#endif

#if CHARLCD_ENABLE_BACKLIGHT
/**
 * @brief Accept a backlight update without waiting.
 * @param[in,out] context Valid initialized backend instance.
 * @param[in] enabled Requested logical state; copied before return.
 * @param[in] now_us Current entry timestamp, in the shared clock domain.
 * @return CHARLCD_STATUS_OK if accepted, BUSY if not accepted, or an error.
 */
typedef charlcd_status_t (*charlcd_bus_start_backlight_fn)(
    void *context,
    bool enabled,
    charlcd_time_us_t now_us
);
#endif

/**
 * @brief Service one accepted bus operation with bounded work.
 * @param[in,out] context Valid backend instance.
 * @param[in] now_us Current entry timestamp, in the shared clock domain.
 * @return CHARLCD_STATUS_BUSY while pending, OK on completion, or terminal error.
 * @pre A successful start has not yet been followed by a terminal result.
 * @note Advance at most one state transition and start at most one bounded
 *       asynchronous platform primitive. No sleep, wait or catch-up loop.
 *       OK for a write/read means the complete electrical transfer has ended,
 *       not that the controller has finished executing an instruction.
 *       Use a fresh post-event timestamp for minimum electrical delays.
 */
typedef charlcd_status_t (*charlcd_bus_process_fn)(void *context, charlcd_time_us_t now_us);
#endif

/**
 * @brief Immutable operations table for the selected execution model.
 * @details Init establishes safe electrical idle; bootstrap synchronizes the
 *          controller interface width after the core's power-on wait, without
 *          configuring geometry, font or display settings. Abort cancels work
 *          and establishes safe idle (E inactive on direct parallel buses),
 *          invalidating retained reads without changing backlight state.
 *          Abort is valid even after partial initialization or a transfer error.
 *          It does not establish controller synchronization. Deinit releases
 *          resources after normal work or abort has reached safe idle.
 *          All lifecycle, write and process (when present) callbacks are
 *          mandatory. Optional callbacks may be null; asynchronous read
 *          callbacks must be either both null or both non-null.
 * @note A successful non-blocking start always requires process, even when
 *       work completes immediately. BUSY from start does not accept a request;
 *       BUSY from process means accepted work remains pending. A rejected
 *       request must not replace active work or its retained result.
 * @note A terminal transport failure must attempt bounded safe-idle cleanup;
 *       report IO_ERROR if safe idle cannot be established. Core owns the
 *       controller's recovery-required state. If the core times out pending
 *       work, it must explicitly abort and service cleanup within a separate
 *       finite bound before allowing new work. No indefinite retry is allowed.
 */
typedef struct {
#if CHARLCD_MODE == CHARLCD_MODE_BLOCKING
    charlcd_bus_control_fn init;      /**< Establish transport safe idle. */
    charlcd_bus_control_fn abort;     /**< Cancel/reset transport to safe idle. */
    charlcd_bus_control_fn deinit;    /**< Release transport resources. */
    charlcd_bus_control_fn bootstrap; /**< Synchronize controller interface. */
    charlcd_bus_write_fn write;       /**< Transfer one command or data byte. */
#if CHARLCD_ENABLE_BUSY_FLAG
    charlcd_bus_read_status_fn read_status; /**< Optional status-register read. */
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    charlcd_bus_backlight_fn set_backlight; /**< Optional backlight output. */
#endif
#else
    charlcd_bus_start_control_fn start_init;      /**< Start transport init. */
    charlcd_bus_start_control_fn start_abort;     /**< Preempt and start safe idle. */
    charlcd_bus_start_control_fn start_deinit;    /**< Start resource release. */
    charlcd_bus_start_control_fn start_bootstrap; /**< Start interface sync. */
    charlcd_bus_start_write_fn start_write;       /**< Accept one byte write. */
#if CHARLCD_ENABLE_BUSY_FLAG
    charlcd_bus_start_read_status_fn start_read_status; /**< Optional read start. */
    charlcd_bus_get_read_result_fn get_read_result;      /**< Optional read result. */
#endif
#if CHARLCD_ENABLE_BACKLIGHT
    charlcd_bus_start_backlight_fn start_set_backlight; /**< Optional output start. */
#endif
    charlcd_bus_process_fn process; /**< Service accepted work. */
#endif
} charlcd_bus_ops_t;

/**
 * @brief Bind an immutable operations table to one mutable transport instance.
 * @note Table, context and referenced resources remain valid until deinit
 *       completes. The owner serializes access; no sharing of active transport
 *       state between LCD instances without explicit external arbitration.
 *       Core validates required callbacks and width at configuration time.
 *       The backend also validates its own externally supplied configuration.
 *       Parallel width selection limits only the parallel backend, not future
 *       transports. The core and backend use the same monotonic clock domain.
 *       Callbacks own electrical timing; the core owns command execution time,
 *       DDRAM geometry, busy-flag polling and controller recovery policy.
 */
typedef struct {
    const charlcd_bus_ops_t *ops; /**< Shared, immutable operations table; non-null. */
    void *context;               /**< Backend instance; non-null. */
    charlcd_bus_width_t width;   /**< Logical controller interface width. */
} charlcd_bus_t;

#endif /* CHARLCD_BUS_H */
