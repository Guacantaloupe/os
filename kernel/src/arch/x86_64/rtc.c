#include "rtc.h"

#include "acpi.h"
#include "../../io.h"

typedef struct {
    uint8_t second;
    uint8_t minute;
    uint8_t hour;
    uint8_t day;
    uint8_t month;
    uint8_t year;
    uint8_t century;
    uint8_t status_b;
} rtc_snapshot_t;

static uint8_t cmos_read(uint8_t index) {
    outb(0x70U, index & 0x7FU);
    return inb(0x71U);
}

static int wait_for_update_end(void) {
    for (uint32_t attempt = 0; attempt < 100000U; ++attempt)
        if (!(cmos_read(0x0AU) & 0x80U)) return 0;
    return -1;
}

static int read_snapshot(uint8_t century_index, rtc_snapshot_t *snapshot) {
    if (wait_for_update_end() != 0) return -1;
    snapshot->second = cmos_read(0x00U);
    snapshot->minute = cmos_read(0x02U);
    snapshot->hour = cmos_read(0x04U);
    snapshot->day = cmos_read(0x07U);
    snapshot->month = cmos_read(0x08U);
    snapshot->year = cmos_read(0x09U);
    snapshot->century = century_index ? cmos_read(century_index) : 0U;
    snapshot->status_b = cmos_read(0x0BU);
    return 0;
}

static int snapshots_equal(const rtc_snapshot_t *a,
                           const rtc_snapshot_t *b) {
    return a->second == b->second && a->minute == b->minute &&
           a->hour == b->hour && a->day == b->day &&
           a->month == b->month && a->year == b->year &&
           a->century == b->century && a->status_b == b->status_b;
}

static int decode_field(uint8_t raw, int binary_mode, uint8_t *value) {
    if (!value) return -1;
    if (binary_mode) {
        *value = raw;
        return 0;
    }
    uint8_t low = raw & 0x0FU;
    uint8_t high = (raw >> 4) & 0x0FU;
    if (low > 9U || high > 9U) return -1;
    *value = (uint8_t)(high * 10U + low);
    return 0;
}

static int leap_year(uint32_t year) {
    return (year % 4U == 0U) && ((year % 100U != 0U) || (year % 400U == 0U));
}

static uint8_t month_days(uint32_t year, uint8_t month) {
    static const uint8_t days[12] = {
        31U, 28U, 31U, 30U, 31U, 30U,
        31U, 31U, 30U, 31U, 30U, 31U,
    };
    if (month == 2U && leap_year(year)) return 29U;
    return month >= 1U && month <= 12U ? days[month - 1U] : 0U;
}

int x86_64_rtc_read_unix_seconds(uint64_t *seconds) {
    if (!seconds) return -1;

    uint8_t century_index = 0;
    const uint8_t *fadt = acpi_find_table("FACP", 0);
    if (fadt) {
        uint32_t length = (uint32_t)fadt[4] |
                          ((uint32_t)fadt[5] << 8) |
                          ((uint32_t)fadt[6] << 16) |
                          ((uint32_t)fadt[7] << 24);
        if (length > 108U && fadt[108] < 0x80U)
            century_index = fadt[108];
    }

    rtc_snapshot_t current, previous;
    int stable = 0;
    for (uint32_t attempt = 0; attempt < 8U; ++attempt) {
        if (read_snapshot(century_index, &previous) != 0 ||
            wait_for_update_end() != 0 ||
            read_snapshot(century_index, &current) != 0)
            continue;
        if (snapshots_equal(&previous, &current)) {
            stable = 1;
            break;
        }
    }
    if (!stable) return -1;

    int binary_mode = (current.status_b & 0x04U) != 0;
    int hour_24 = (current.status_b & 0x02U) != 0;
    uint8_t second, minute, hour, day, month, year, century = 0;
    uint8_t hour_pm = current.hour & 0x80U;
    if (decode_field(current.second, binary_mode, &second) != 0 ||
        decode_field(current.minute, binary_mode, &minute) != 0 ||
        decode_field((uint8_t)(current.hour & 0x7FU), binary_mode, &hour) != 0 ||
        decode_field(current.day, binary_mode, &day) != 0 ||
        decode_field(current.month, binary_mode, &month) != 0 ||
        decode_field(current.year, binary_mode, &year) != 0)
        return -1;
    if (year > 99U) return -1;

    uint32_t full_year;
    if (century_index) {
        if (decode_field(current.century, binary_mode, &century) != 0 ||
            century < 19U || century > 99U)
            return -1;
        full_year = (uint32_t)century * 100U + year;
    } else {
        full_year = year >= 70U ? 1900U + year : 2000U + year;
    }
    if (!hour_24) {
        if (hour < 1U || hour > 12U) return -1;
        hour = (uint8_t)(hour % 12U);
        if (hour_pm) hour = (uint8_t)(hour + 12U);
    }
    if (full_year < 1970U || full_year > 9999U ||
        month < 1U || month > 12U || day < 1U ||
        day > month_days(full_year, month) || hour > 23U ||
        minute > 59U || second > 59U)
        return -1;

    int64_t days = 0;
    if (full_year >= 1970U) {
        for (uint32_t y = 1970U; y < full_year; ++y)
            days += leap_year(y) ? 366 : 365;
    }
    for (uint8_t m = 1U; m < month; ++m)
        days += month_days(full_year, m);
    days += day - 1U;
    *seconds = (uint64_t)days * 86400ULL + (uint64_t)hour * 3600ULL +
               (uint64_t)minute * 60ULL + second;
    return 0;
}
