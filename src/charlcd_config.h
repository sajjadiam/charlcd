/**
 * @file charlcd_config.h
 * @brief Build-wide configuration for the portable character LCD library.
 *
 * Override the default settings using compiler definitions (for example, -D).
 * All library and application translation units must use identical settings.
 * These settings may change public types and instance storage layouts.
 * Use preprocessing integer constants; runtime settings do not belong here.
 */

#ifndef CHARLCD_CONFIG_H
#define CHARLCD_CONFIG_H

/** @brief Major component of the library's semantic version. */
#define CHARLCD_VERSION_MAJOR 0
/** @brief Minor component of the library's semantic version. */
#define CHARLCD_VERSION_MINOR 1
/** @brief Patch component of the library's semantic version. */
#define CHARLCD_VERSION_PATCH 0

/* Stringification helpers; not application configuration options. */
#define CHARLCD_VERSION_STRINGIFY_IMPL(value) #value
#define CHARLCD_VERSION_STRINGIFY(value) CHARLCD_VERSION_STRINGIFY_IMPL(value)

/** @brief Library version as a string literal, with no mandatory runtime storage. */
#define CHARLCD_VERSION_STRING \
    CHARLCD_VERSION_STRINGIFY(CHARLCD_VERSION_MAJOR) "." \
    CHARLCD_VERSION_STRINGIFY(CHARLCD_VERSION_MINOR) "." \
    CHARLCD_VERSION_STRINGIFY(CHARLCD_VERSION_PATCH)

/** @brief Synchronous execution with bounded waits. */
#define CHARLCD_MODE_BLOCKING (0U)

/** @brief Cooperative execution with bounded process calls. */
#define CHARLCD_MODE_NON_BLOCKING (1U)

/** @brief Compile only the four-bit parallel transfer path. */
#define CHARLCD_PARALLEL_WIDTH_4BIT (4U)

/** @brief Compile only the eight-bit parallel transfer path. */
#define CHARLCD_PARALLEL_WIDTH_8BIT (8U)

/** @brief Compile both parallel widths for per-instance selection. */
#define CHARLCD_PARALLEL_WIDTH_BOTH (12U)

#ifndef CHARLCD_MODE
/** @brief Select one execution model for the entire build. */
#define CHARLCD_MODE CHARLCD_MODE_BLOCKING
#endif

#ifndef CHARLCD_PARALLEL_WIDTH
/** @brief Select the parallel transfer paths included in the build. */
#define CHARLCD_PARALLEL_WIDTH CHARLCD_PARALLEL_WIDTH_4BIT
#endif

#ifndef CHARLCD_ENABLE_BUSY_FLAG
/**
 * @brief Include controller busy-flag polling and its transport read path.
 * @note Set to 1U to include read support; actual RW availability is per instance.
 *       Set to 0U for write-only builds using fixed instruction timing.
 */
#define CHARLCD_ENABLE_BUSY_FLAG (0U)
#endif

#ifndef CHARLCD_ENABLE_BACKLIGHT
/** @brief Include optional backlight control (0U or 1U). */
#define CHARLCD_ENABLE_BACKLIGHT (0U)
#endif

#ifndef CHARLCD_ENABLE_SHADOW_BUFFER
/**
 * @brief Include optional differential display updates (0U or 1U).
 * @note When disabled, the feature must not require instance storage or code.
 */
#define CHARLCD_ENABLE_SHADOW_BUFFER (0U)
#endif

/* Reject invalid values, including undefined symbolic settings, at compile time. */
_Static_assert((CHARLCD_MODE == CHARLCD_MODE_BLOCKING) ||
               (CHARLCD_MODE == CHARLCD_MODE_NON_BLOCKING),
               "Invalid CHARLCD_MODE");

_Static_assert((CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_4BIT) ||
               (CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_8BIT) ||
               (CHARLCD_PARALLEL_WIDTH == CHARLCD_PARALLEL_WIDTH_BOTH),
               "Invalid CHARLCD_PARALLEL_WIDTH");

_Static_assert((CHARLCD_ENABLE_BUSY_FLAG == 0U) || (CHARLCD_ENABLE_BUSY_FLAG == 1U),
               "CHARLCD_ENABLE_BUSY_FLAG must be 0 or 1");

_Static_assert((CHARLCD_ENABLE_BACKLIGHT == 0U) || (CHARLCD_ENABLE_BACKLIGHT == 1U),
               "CHARLCD_ENABLE_BACKLIGHT must be 0 or 1");

_Static_assert((CHARLCD_ENABLE_SHADOW_BUFFER == 0U) || (CHARLCD_ENABLE_SHADOW_BUFFER == 1U),
               "CHARLCD_ENABLE_SHADOW_BUFFER must be 0 or 1");

#endif /* CHARLCD_CONFIG_H */
