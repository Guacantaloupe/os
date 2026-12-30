#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/desktop_pointer_acceleration.h"

/* Independent copy of the pre-acceleration compositor scale. The OFF path
 * must remain bit-for-bit identical to this reference. */
static int32_t legacy_scale(int32_t delta, uint32_t speed_percent,
                            int32_t *remainder) {
    if (!remainder || !speed_percent) return delta;
    int64_t numerator = (int64_t)delta * speed_percent + *remainder;
    int64_t scaled = numerator / 100;
    int64_t next_remainder = numerator - scaled * 100;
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

static void test_settings_values(void) {
    assert(OS_DESKTOP_OP_GET_POINTER_ACCELERATION == 68);
    assert(OS_DESKTOP_OP_SET_POINTER_ACCELERATION == 69);
    assert(OS_DESKTOP_POINTER_ACCELERATION_OFF == 0);
    assert(OS_DESKTOP_POINTER_ACCELERATION_ON == 1);
    assert(OS_DESKTOP_POINTER_ACCELERATION_DEFAULT ==
           OS_DESKTOP_POINTER_ACCELERATION_OFF);
    assert(OS_DESKTOP_POINTER_ACCELERATION_COUNT == 2);
    assert(os_pointer_acceleration_valid(
        OS_DESKTOP_POINTER_ACCELERATION_OFF));
    assert(os_pointer_acceleration_valid(OS_DESKTOP_POINTER_ACCELERATION_ON));
    assert(!os_pointer_acceleration_valid(
        OS_DESKTOP_POINTER_ACCELERATION_COUNT));
    assert(!os_pointer_acceleration_valid(UINT32_MAX));
    assert(strcmp(os_pointer_acceleration_name(
        OS_DESKTOP_POINTER_ACCELERATION_OFF), "off") == 0);
    assert(strcmp(os_pointer_acceleration_name(
        OS_DESKTOP_POINTER_ACCELERATION_ON), "on") == 0);
}

static void test_off_is_legacy_linear_scale(void) {
    static const int32_t deltas[] = {
        0, 1, -1, 3, -3, 7, -7, 99, -99, 100, -100, 101, -101,
        123456, -123456, INT32_MAX, INT32_MIN,
    };
    static const uint32_t speeds[] = {0, 25, 50, 75, 100, 125, 150, 200, 300};
    static const int32_t remainders[] = {-99, -50, -1, 0, 1, 50, 99};
    for (size_t d = 0; d < sizeof(deltas) / sizeof(deltas[0]); ++d) {
        for (size_t s = 0; s < sizeof(speeds) / sizeof(speeds[0]); ++s) {
            for (size_t r = 0; r < sizeof(remainders) /
                                     sizeof(remainders[0]); ++r) {
                int32_t actual_remainder = remainders[r];
                int32_t reference_remainder = remainders[r];
                int32_t actual = os_pointer_linear_scale(
                    deltas[d], speeds[s], &actual_remainder);
                int32_t reference = legacy_scale(
                    deltas[d], speeds[s], &reference_remainder);
                assert(actual == reference);
                assert(actual_remainder == reference_remainder);
            }
        }
    }
    /* OFF and a factor of exactly 1000 permille with no acceleration
     * remainder must take the same path through the combined function. */
    for (size_t d = 0; d < sizeof(deltas) / sizeof(deltas[0]); ++d) {
        for (size_t s = 0; s < sizeof(speeds) / sizeof(speeds[0]); ++s) {
            int32_t speed_remainder = 37;
            int32_t linear_remainder = 37;
            int32_t acceleration_remainder = 0;
            int32_t actual = os_pointer_accelerated_scale(
                deltas[d], OS_POINTER_ACCELERATION_FACTOR_ONE, speeds[s],
                &acceleration_remainder, &speed_remainder);
            int32_t reference = legacy_scale(
                deltas[d], speeds[s], &linear_remainder);
            assert(actual == reference);
            assert(speed_remainder == linear_remainder);
            assert(acceleration_remainder == 0);
        }
    }
}

static void test_factor_curve_and_edges(void) {
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_OFF, 1000, 1000, 1) == 1000U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 0, 0, 1000) == 1000U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 3, 0, 1000) == 1500U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, -3, 0, 1000) == 1500U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 0, -3, 1000) == 1500U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 3, -3, 1000) == 1500U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 2, 0, 1000) == 1250U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 4, 0, 1000) == 1750U);
    /* 1000 px/s is the low boundary and 5000 px/s the high boundary. */
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 1, 0, 1000) == 1000U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 5, 0, 1000) == 2000U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 1000000, 0, 1000) == 2000U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, INT32_MAX, INT32_MAX, 1) ==
           2000U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, INT32_MIN, 0, 1) == 2000U);
    /* No time interval or a very long interval cannot accelerate. */
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 1000, 1000, 0) == 1000U);
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_ON, 1000, 1000, UINT64_MAX) ==
           1000U);
    /* An out-of-range setting falls back to the safe OFF factor. */
    assert(os_pointer_acceleration_factor(
               OS_DESKTOP_POINTER_ACCELERATION_COUNT, 1000, 1000, 1) ==
           1000U);
    assert(os_pointer_acceleration_factor(UINT32_MAX, 1000, 1000, 1) == 1000U);
}

static void test_clock_samples(void) {
    os_pointer_acceleration_clock_t clock = {0};
    assert(os_pointer_acceleration_sample(
               &clock, OS_DESKTOP_POINTER_ACCELERATION_ON, 3, 0, 1000000) ==
           1000U);
    assert(clock.have_last_motion == 1);
    assert(clock.last_motion_us == 1000000);
    assert(os_pointer_acceleration_sample(
               &clock, OS_DESKTOP_POINTER_ACCELERATION_ON, 3, 0, 1001000) ==
           1500U);
    /* A zero-displacement report neither accelerates nor moves the baseline. */
    assert(os_pointer_acceleration_sample(
               &clock, OS_DESKTOP_POINTER_ACCELERATION_ON, 0, 0, 1002000) ==
           1000U);
    assert(clock.last_motion_us == 1001000);
    /* A timestamp that goes backwards is ignored and becomes the new base. */
    assert(os_pointer_acceleration_sample(
               &clock, OS_DESKTOP_POINTER_ACCELERATION_ON, 3, 0, 1000500) ==
           1000U);
    assert(clock.last_motion_us == 1000500);
    assert(os_pointer_acceleration_sample(
               &clock, OS_DESKTOP_POINTER_ACCELERATION_ON, 3, 0, 1001500) ==
           1500U);
    /* An equal timestamp is not an interval either. */
    assert(os_pointer_acceleration_sample(
               &clock, OS_DESKTOP_POINTER_ACCELERATION_ON, 3, 0, 1001500) ==
           1000U);
    assert(clock.last_motion_us == 1001500);
    /* OFF still consumes samples but never accelerates. */
    assert(os_pointer_acceleration_sample(
               &clock, OS_DESKTOP_POINTER_ACCELERATION_OFF, 3, 0, 1002500) ==
           1000U);
}

static void test_remainders_and_composition(void) {
    int32_t acceleration_remainder = 0;
    int32_t speed_remainder = 0;
    /* 9 * 1.5 = 13.5 -> 13 with 0.5 carried into the following event. */
    assert(os_pointer_accelerated_scale(
               9, 1500U, 100U, &acceleration_remainder, &speed_remainder) ==
           13);
    assert(acceleration_remainder == 500);
    assert(speed_remainder == 0);
    assert(os_pointer_accelerated_scale(
               9, 1500U, 100U, &acceleration_remainder, &speed_remainder) ==
           14);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 0);

    acceleration_remainder = 0;
    speed_remainder = 0;
    assert(os_pointer_accelerated_scale(
               -9, 1500U, 125U, &acceleration_remainder, &speed_remainder) ==
           -16);
    assert(acceleration_remainder == -500);
    assert(speed_remainder == -25);
    assert(os_pointer_accelerated_scale(
               -9, 1500U, 125U, &acceleration_remainder, &speed_remainder) ==
           -17);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == -75);

    /* Acceleration is applied before the existing pointer-speed scale. */
    uint32_t factor = os_pointer_acceleration_factor(
        OS_DESKTOP_POINTER_ACCELERATION_ON, 4, 0, 1000);
    assert(factor == 1750U); /* 4 px in 1 ms = 4000 px/s */
    acceleration_remainder = 0;
    speed_remainder = 0;
    assert(os_pointer_accelerated_scale(
               4, factor, 125U, &acceleration_remainder, &speed_remainder) ==
           8);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 75);
    /* The same motion over 10 ms is 400 px/s and must stay 1.0x. */
    factor = os_pointer_acceleration_factor(
        OS_DESKTOP_POINTER_ACCELERATION_ON, 4, 0, 10000);
    assert(factor == 1000U);
    acceleration_remainder = 0;
    speed_remainder = 0;
    assert(os_pointer_accelerated_scale(
               4, factor, 125U, &acceleration_remainder, &speed_remainder) ==
           5);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 0);
    acceleration_remainder = 0;
    speed_remainder = 0;
    assert(os_pointer_accelerated_scale(
               9, 1500U, 125U, &acceleration_remainder, &speed_remainder) ==
           16);
    assert(acceleration_remainder == 500);
    assert(speed_remainder == 25);
    assert(os_pointer_accelerated_scale(
               9, 1500U, 125U, &acceleration_remainder, &speed_remainder) ==
           17);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 75);

    /* A zero delta emits no movement but must not discard carried fractions. */
    acceleration_remainder = 500;
    speed_remainder = 50;
    assert(os_pointer_accelerated_scale(
               0, 1500U, 125U, &acceleration_remainder, &speed_remainder) ==
           0);
    assert(acceleration_remainder == 500);
    assert(speed_remainder == 50);

    /* Mixed signs cancel without losing the fractional part. */
    acceleration_remainder = 0;
    speed_remainder = 0;
    assert(os_pointer_accelerated_scale(
               3, 1500U, 100U, &acceleration_remainder, &speed_remainder) == 4);
    assert(os_pointer_accelerated_scale(
               -3, 1500U, 100U, &acceleration_remainder, &speed_remainder) ==
           -4);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 0);
}

static void test_saturation(void) {
    int32_t acceleration_remainder = 0;
    int32_t speed_remainder = 0;
    assert(os_pointer_accelerated_scale(
               INT32_MAX, 2000U, 300U, &acceleration_remainder,
               &speed_remainder) == INT32_MAX);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 0);
    assert(os_pointer_accelerated_scale(
               INT32_MIN, 2000U, 300U, &acceleration_remainder,
               &speed_remainder) == INT32_MIN);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 0);
    /* A huge raw delta saturates in the acceleration stage already. */
    assert(os_pointer_accelerated_scale(
               2000000000, 2000U, 300U, &acceleration_remainder,
               &speed_remainder) == INT32_MAX);
    assert(acceleration_remainder == 0);
    assert(speed_remainder == 0);
}

static void test_preferences_version_gate(void) {
    assert(os_pointer_acceleration_to_preferences(
               OS_DESKTOP_POINTER_ACCELERATION_OFF) == 0U);
    assert(os_pointer_acceleration_to_preferences(
               OS_DESKTOP_POINTER_ACCELERATION_ON) == 0x80000000U);
    assert(os_pointer_acceleration_from_preferences(0U) ==
           OS_DESKTOP_POINTER_ACCELERATION_OFF);
    assert(os_pointer_acceleration_from_preferences(0x80000000U) ==
           OS_DESKTOP_POINTER_ACCELERATION_ON);
    /* v12 and older records never interpret bit 31. */
    assert(os_pointer_acceleration_preference_mask(12U) == 0U);
    assert(os_pointer_acceleration_from_record(12U, 0x80000000U) ==
           OS_DESKTOP_POINTER_ACCELERATION_OFF);
    assert(os_pointer_acceleration_preference_mask(13U) == 0x80000000U);
    assert(os_pointer_acceleration_from_record(13U, 0x80000000U) ==
           OS_DESKTOP_POINTER_ACCELERATION_ON);
    assert(os_pointer_acceleration_from_record(13U, 0U) ==
           OS_DESKTOP_POINTER_ACCELERATION_OFF);
}

int main(void) {
    test_settings_values();
    test_off_is_legacy_linear_scale();
    test_factor_curve_and_edges();
    test_clock_samples();
    test_remainders_and_composition();
    test_saturation();
    test_preferences_version_gate();
    puts("Desktop pointer acceleration tests PASS");
    return 0;
}
