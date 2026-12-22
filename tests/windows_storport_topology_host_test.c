#include <stdio.h>
#include <stdint.h>

#include "driver_compat_windows_storport_topology.h"

#define CHECK(expression) do { if (!(expression)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expression); return 1; \
} } while (0)

int main(void) {
    uint64_t value[2], four = (4ULL << 32) | 2U;
    uint8_t group[DRIVER_COMPAT_WINDOWS_STORPORT_GROUP_INFO_SIZE];
    size_t size;
    CHECK(!driver_compat_windows_storport_group_info(four, group));
    CHECK(group[0] == 4 && group[4] == 80 && group[8] == 1 && group[10] == 1);
    CHECK(group[32] == 4 && group[33] == 4 && group[72] == 15);
    for (size_t i = 0; i < sizeof(group); ++i)
        if (i != 0 && i != 4 && i != 8 && i != 10 && i != 32 && i != 33 && i != 72)
            CHECK(group[i] == 0);
    CHECK(!driver_compat_windows_storport_group_info(64ULL << 32, group));
    for (size_t i = 72; i < sizeof(group); ++i) CHECK(group[i] == 255);
    CHECK(!driver_compat_windows_storport_group_info(1ULL << 32, group));
    CHECK(group[32] == 1 && group[33] == 1 && group[72] == 1);
    CHECK(driver_compat_windows_storport_group_info(0, group));
    CHECK(driver_compat_windows_storport_group_info(65ULL << 32, group));
    CHECK(driver_compat_windows_storport_group_info((4ULL << 32) | 4U, group));
    CHECK(driver_compat_windows_storport_group_info(four, NULL));
    CHECK(!driver_compat_windows_storport_topology(17, four, 0, 0, value, &size));
    CHECK(size == 4 && value[0] == (2ULL << 16) && value[1] == 0);
    CHECK(!driver_compat_windows_storport_topology(18, four, 0, 0, value, &size));
    CHECK(size == 2 && value[0] == 1);
    CHECK(!driver_compat_windows_storport_topology(19, four, 0, 0, value, &size));
    CHECK(size == 8 && value[0] == 15);
    CHECK(!driver_compat_windows_storport_topology(20, four, 0, 0, value, &size));
    CHECK(size == 4 && value[0] == 1);
    CHECK(!driver_compat_windows_storport_topology(21, four, 0, 0, value, &size));
    CHECK(size == 16 && value[0] == 15 && value[1] == 0);
    CHECK(!driver_compat_windows_storport_topology(22, four, 0, 0, value, &size));
    CHECK(size == 4 && value[0] == 0);
    CHECK(!driver_compat_windows_storport_topology(56, four, 0, 3U << 16, value, &size));
    CHECK(size == 4 && value[0] == 3);
    CHECK(!driver_compat_windows_storport_topology(94, four, 0, 0, value, &size));
    CHECK(size == 4 && value[0] == 4);
    CHECK(!driver_compat_windows_storport_topology(19, 64ULL << 32, 0, 0, value, &size));
    CHECK(value[0] == UINT64_MAX);
    CHECK(!driver_compat_windows_storport_topology(19, 1ULL << 32, 0, 0, value, &size));
    CHECK(value[0] == 1);
    CHECK(driver_compat_windows_storport_topology(19, four, 1, 0, value, &size));
    CHECK(driver_compat_windows_storport_topology(21, four, 1, 0, value, &size));
    CHECK(driver_compat_windows_storport_topology(56, four, 0, 1, value, &size));
    CHECK(driver_compat_windows_storport_topology(56, four, 0, 4U << 16, value, &size));
    CHECK(driver_compat_windows_storport_topology(17, 0, 0, 0, value, &size));
    CHECK(driver_compat_windows_storport_topology(17, 65ULL << 32, 0, 0, value, &size));
    CHECK(driver_compat_windows_storport_topology(17, (4ULL << 32) | 4U, 0, 0, value, &size));
    CHECK(driver_compat_windows_storport_topology(23, four, 0, 0, value, &size));
    return 0;
}
