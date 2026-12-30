#ifndef OS_DESKTOP_POINTER_ACCELERATION_H
#define OS_DESKTOP_POINTER_ACCELERATION_H

#include <stdint.h>
#include "../include/abi/desktop_session.h"

/* Bounded, opt-in pointer acceleration.
 *
 * OFF leaves the existing pointer behavior untouched: raw motion is multiplied
 * by pointer_speed_percent in hundredths and the fractional remainder carries
 * to the next event. ON first derives one acceleration factor for the whole
 * motion vector from the raw displacement magnitude and the monotonic time
 * since the previous motion event, applies it to each axis, and only then
 * applies the existing pointer-speed scale and its remainder. The order is:
 *
 *   raw axis delta
 *     -> acceleration in thousandths + acceleration remainder
 *     -> accelerated integer delta
 *     -> pointer-speed percent + existing speed remainder
 *     -> delivered integer delta
 *
 * Speed is max(|dx|, |dy|) / elapsed in pixels/second. The factor is 1.0x at or
 * below 1000 px/s, rises linearly to 2.0x at or above 5000 px/s, and is clamped
 * there. Zero motion, zero elapsed time, an invalid setting, or a timestamp
 * that does not advance all fall back to 1.0x, so stale or non-monotonic
 * clocks cannot accelerate. Integer math saturates at INT32_MIN/INT32_MAX when
 * a delta cannot fit.
 *
 * Preferences store acceleration in bit 31 of the desktop settings shell
 * preferences word. That bit is free in the v12 record and earlier; format v13
 * is the first version that interprets it. Older records therefore load with
 * acceleration off. */

#define OS_POINTER_ACCELERATION_FACTOR_ONE 1000U
#define OS_POINTER_ACCELERATION_LOW_SPEED_PER_SECOND 1000U
#define OS_POINTER_ACCELERATION_HIGH_SPEED_PER_SECOND 5000U
#define OS_POINTER_ACCELERATION_MAX_FACTOR 2000U

#define OS_POINTER_ACCELERATION_FORMAT_VERSION 13U
#define OS_POINTER_ACCELERATION_PREF_SHIFT 31U
#define OS_POINTER_ACCELERATION_PREF_MASK \
    (1U << OS_POINTER_ACCELERATION_PREF_SHIFT)

typedef struct {
    uint64_t last_motion_us;
    int have_last_motion;
} os_pointer_acceleration_clock_t;

static inline int os_pointer_acceleration_valid(uint32_t acceleration) {
    return acceleration < OS_DESKTOP_POINTER_ACCELERATION_COUNT;
}

static inline const char *os_pointer_acceleration_name(uint32_t acceleration) {
    return acceleration == OS_DESKTOP_POINTER_ACCELERATION_ON ? "on" : "off";
}

static inline uint32_t os_pointer_acceleration_from_preferences(
    uint32_t preferences) {
    return (preferences & OS_POINTER_ACCELERATION_PREF_MASK) != 0
        ? OS_DESKTOP_POINTER_ACCELERATION_ON
        : OS_DESKTOP_POINTER_ACCELERATION_OFF;
}

static inline uint32_t os_pointer_acceleration_to_preferences(
    uint32_t acceleration) {
    return acceleration == OS_DESKTOP_POINTER_ACCELERATION_ON
        ? OS_POINTER_ACCELERATION_PREF_MASK : 0U;
}

/* Only the bit is meaningful once the record format knows about it. Older
 * records must ignore the bit even if a damaged or future writer set it. */
static inline uint32_t os_pointer_acceleration_preference_mask(
    uint32_t format_version) {
    return format_version >= OS_POINTER_ACCELERATION_FORMAT_VERSION
        ? OS_POINTER_ACCELERATION_PREF_MASK : 0U;
}

static inline uint32_t os_pointer_acceleration_from_record(
    uint32_t format_version, uint32_t preferences) {
    return format_version >= OS_POINTER_ACCELERATION_FORMAT_VERSION
        ? os_pointer_acceleration_from_preferences(preferences)
        : OS_DESKTOP_POINTER_ACCELERATION_OFF;
}

static inline uint64_t os_pointer_acceleration_magnitude(
    int32_t dx, int32_t dy) {
    int64_t x = dx < 0 ? -(int64_t)dx : (int64_t)dx;
    int64_t y = dy < 0 ? -(int64_t)dy : (int64_t)dy;
    return (uint64_t)(x > y ? x : y);
}

static inline uint32_t os_pointer_acceleration_factor(
    uint32_t acceleration, int32_t dx, int32_t dy, uint64_t elapsed_us) {
    if (acceleration != OS_DESKTOP_POINTER_ACCELERATION_ON ||
        (dx == 0 && dy == 0) || elapsed_us == 0U)
        return OS_POINTER_ACCELERATION_FACTOR_ONE;
    /* 2^31 * 1,000,000 still fits in uint64_t. */
    uint64_t speed = os_pointer_acceleration_magnitude(dx, dy) * 1000000U /
                     elapsed_us;
    if (speed <= OS_POINTER_ACCELERATION_LOW_SPEED_PER_SECOND)
        return OS_POINTER_ACCELERATION_FACTOR_ONE;
    if (speed >= OS_POINTER_ACCELERATION_HIGH_SPEED_PER_SECOND)
        return OS_POINTER_ACCELERATION_MAX_FACTOR;
    uint64_t span = OS_POINTER_ACCELERATION_HIGH_SPEED_PER_SECOND -
                    OS_POINTER_ACCELERATION_LOW_SPEED_PER_SECOND;
    uint64_t extra = (speed - OS_POINTER_ACCELERATION_LOW_SPEED_PER_SECOND) *
                     (OS_POINTER_ACCELERATION_MAX_FACTOR -
                      OS_POINTER_ACCELERATION_FACTOR_ONE) / span;
    return (uint32_t)(OS_POINTER_ACCELERATION_FACTOR_ONE + extra);
}

/* Updates the clock for every nonzero motion. A zero delta leaves the clock
 * alone so an inserted no-motion report cannot shorten the next interval and
 * misreport speed. A rollback (now <= last) also yields 1.0x and rebases the
 * clock to the new timestamp. */
static inline uint32_t os_pointer_acceleration_sample(
    os_pointer_acceleration_clock_t *clock, uint32_t acceleration,
    int32_t dx, int32_t dy, uint64_t now_us) {
    if (!clock || (dx == 0 && dy == 0))
        return os_pointer_acceleration_factor(acceleration, dx, dy, 0U);
    uint64_t elapsed = 0;
    if (clock->have_last_motion && now_us > clock->last_motion_us)
        elapsed = now_us - clock->last_motion_us;
    clock->last_motion_us = now_us;
    clock->have_last_motion = 1;
    return os_pointer_acceleration_factor(acceleration, dx, dy, elapsed);
}

/* Shared fixed-point scaler for the existing percent scale (one = 100) and the
 * acceleration permille scale (one = 1000). It keeps the original behavior
 * exactly, including truncation toward zero and zero remainders on saturation. */
static inline int32_t os_pointer_fixed_scale(int32_t delta, uint32_t scale,
    uint32_t one, int32_t *remainder) {
    if (!remainder || !scale) return delta;
    int64_t numerator = (int64_t)delta * scale + *remainder;
    int64_t scaled = numerator / (int64_t)one;
    int64_t next_remainder = numerator - scaled * (int64_t)one;
    if (scaled > INT32_MAX) {
        scaled = INT32_MAX;
        next_remainder = 0;
    } else if (scaled < INT32_MIN) {
        scaled = INT32_MIN;
        next_remainder = 0;
    }
    *remainder = (int32_t)next_remainder;
    return (int32_t)scaled;
}

static inline int32_t os_pointer_linear_scale(int32_t delta,
    uint32_t speed_percent, int32_t *remainder) {
    return os_pointer_fixed_scale(delta, speed_percent, 100U, remainder);
}

static inline int32_t os_pointer_accelerated_scale(int32_t delta,
    uint32_t factor_permille, uint32_t speed_percent,
    int32_t *acceleration_remainder, int32_t *speed_remainder) {
    int32_t accelerated = os_pointer_fixed_scale(delta, factor_permille,
        OS_POINTER_ACCELERATION_FACTOR_ONE, acceleration_remainder);
    return os_pointer_linear_scale(accelerated, speed_percent,
                                   speed_remainder);
}

#endif
