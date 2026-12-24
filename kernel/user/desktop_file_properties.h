#ifndef OS_DESKTOP_FILE_PROPERTIES_H
#define OS_DESKTOP_FILE_PROPERTIES_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DESKTOP_FILE_PROPERTIES_NAME_MAX 96U
#define DESKTOP_FILE_PROPERTIES_LOCATION_MAX 160U
#define DESKTOP_FILE_PROPERTIES_TYPE_MAX 16U
#define DESKTOP_FILE_PROPERTIES_SIZE_MAX 32U
#define DESKTOP_FILE_PROPERTIES_TIME_MAX 40U
#define DESKTOP_FILE_PROPERTIES_ATTRIBUTES_MAX 64U

typedef struct {
    char name[DESKTOP_FILE_PROPERTIES_NAME_MAX];
    char location[DESKTOP_FILE_PROPERTIES_LOCATION_MAX];
    char type[DESKTOP_FILE_PROPERTIES_TYPE_MAX];
    char size[DESKTOP_FILE_PROPERTIES_SIZE_MAX];
    char modified[DESKTOP_FILE_PROPERTIES_TIME_MAX];
    char attributes[DESKTOP_FILE_PROPERTIES_ATTRIBUTES_MAX];
} desktop_file_properties_t;

static const char *desktop_file_properties_type_label(int is_directory) {
    return is_directory ? "Folder" : "File";
}

static void desktop_file_properties_format_size(uint64_t size, int is_directory,
                                                 char *out, size_t capacity) {
    if (!out || !capacity) return;
    if (is_directory) {
        (void)snprintf(out, capacity, "Not calculated");
        return;
    }
    static const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    uint64_t divisor = 1;
    uint32_t unit = 0;
    while (unit + 1U < (uint32_t)(sizeof(units) / sizeof(units[0])) &&
           size >= divisor * 1024U) {
        divisor *= 1024U;
        ++unit;
    }
    if (unit == 0U) {
        (void)snprintf(out, capacity, "%llu B", (unsigned long long)size);
        return;
    }
    uint64_t whole = size / divisor;
    uint64_t remainder = size % divisor;
    uint64_t tenths = ((remainder * 10U) + divisor / 2U) / divisor;
    if (tenths >= 10U) {
        ++whole;
        tenths = 0U;
    }
    (void)snprintf(out, capacity, "%llu.%llu %s",
                   (unsigned long long)whole,
                   (unsigned long long)tenths, units[unit]);
}

/* UTC civil date from seconds since the Unix epoch, without timezone data. */
static void desktop_file_properties_format_time(uint64_t mtime, char *out,
                                                 size_t capacity) {
    if (!out || !capacity) return;
    if (mtime == 0U || mtime > 253402300799ULL) {
        (void)snprintf(out, capacity, "Unknown");
        return;
    }
    uint64_t days = mtime / 86400U;
    uint32_t seconds = (uint32_t)(mtime % 86400U);
    int64_t z = (int64_t)days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
    int64_t year = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    uint32_t mp = (5U * doy + 2U) / 153U;
    uint32_t day = doy - (153U * mp + 2U) / 5U + 1U;
    int month = (int)mp + (mp < 10U ? 3 : -9);
    year += month <= 2;
    uint32_t hour = seconds / 3600U;
    uint32_t minute = (seconds % 3600U) / 60U;
    (void)snprintf(out, capacity, "%04d-%02d-%02u %02u:%02u UTC",
                   (int)year, month, day, hour, minute);
}

static void desktop_file_properties_format_attributes(
        const char *name, uint32_t mode, int mode_known,
        char *out, size_t capacity) {
    if (!out || !capacity) return;
    const char *visibility = (name && name[0] == '.') ? "Hidden" : "Visible";
    if (!mode_known) {
        (void)snprintf(out, capacity, "%s, Read-only unknown", visibility);
        return;
    }
    (void)snprintf(out, capacity, "%s, %s", visibility,
                   (mode & 0222U) == 0U ? "Read-only" : "Writable");
}

static void desktop_file_properties_build(desktop_file_properties_t *out,
                                          const char *name,
                                          const char *location,
                                          int is_directory, uint64_t size,
                                          uint64_t mtime, uint32_t mode,
                                          int mode_known) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    (void)snprintf(out->name, sizeof(out->name), "%s", name ? name : "");
    (void)snprintf(out->location, sizeof(out->location), "%s",
                   location ? location : "");
    (void)snprintf(out->type, sizeof(out->type), "%s",
                   desktop_file_properties_type_label(is_directory));
    desktop_file_properties_format_size(size, is_directory, out->size,
                                        sizeof(out->size));
    desktop_file_properties_format_time(mtime, out->modified,
                                        sizeof(out->modified));
    desktop_file_properties_format_attributes(name, mode, mode_known,
                                              out->attributes,
                                              sizeof(out->attributes));
}

#endif
