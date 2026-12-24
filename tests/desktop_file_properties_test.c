#include "../kernel/user/desktop_file_properties.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void expect_size(uint64_t size, int is_directory, const char *expected) {
    char actual[DESKTOP_FILE_PROPERTIES_SIZE_MAX];
    desktop_file_properties_format_size(size, is_directory, actual,
                                        sizeof(actual));
    assert(strcmp(actual, expected) == 0);
}

static void expect_time(uint64_t mtime, const char *expected) {
    char actual[DESKTOP_FILE_PROPERTIES_TIME_MAX];
    desktop_file_properties_format_time(mtime, actual, sizeof(actual));
    assert(strcmp(actual, expected) == 0);
}

static void expect_attributes(const char *name, uint32_t mode, int mode_known,
                              const char *expected) {
    char actual[DESKTOP_FILE_PROPERTIES_ATTRIBUTES_MAX];
    desktop_file_properties_format_attributes(name, mode, mode_known, actual,
                                               sizeof(actual));
    assert(strcmp(actual, expected) == 0);
}

int main(void) {
    expect_size(0U, 0, "0 B");
    expect_size(10U, 0, "10 B");
    expect_size(1023U, 0, "1023 B");
    expect_size(1024U, 0, "1.0 KiB");
    expect_size(1536U, 0, "1.5 KiB");
    expect_size(1048576U, 0, "1.0 MiB");
    expect_size(1073741824U, 0, "1.0 GiB");
    expect_size(1099511627776U, 0, "1.0 TiB");
    expect_size(10U, 1, "Not calculated");

    expect_time(0U, "Unknown");
    expect_time(1000000000U, "2001-09-09 01:46 UTC");
    expect_time(1000000100U, "2001-09-09 01:48 UTC");
    expect_time(1000000200U, "2001-09-09 01:50 UTC");
    expect_time(1700000000U, "2023-11-14 22:13 UTC");
    expect_time(253402300799ULL, "9999-12-31 23:59 UTC");
    expect_time(253402300800ULL, "Unknown");

    expect_attributes("alpha", 0100644U, 1, "Visible, Writable");
    expect_attributes("alpha", 0100444U, 1, "Visible, Read-only");
    expect_attributes(".hidden", 0100644U, 1, "Hidden, Writable");
    expect_attributes("alpha", 0U, 0, "Visible, Read-only unknown");
    expect_attributes(".hidden", 0U, 0, "Hidden, Read-only unknown");

    desktop_file_properties_t properties;
    desktop_file_properties_build(
        &properties, "small-10.txt", "/data/.fixtures/small-10.txt", 0, 10U,
        1000000000U, 0100644U, 1);
    assert(strcmp(properties.name, "small-10.txt") == 0);
    assert(strcmp(properties.location, "/data/.fixtures/small-10.txt") == 0);
    assert(strcmp(properties.type, "File") == 0);
    assert(strcmp(properties.size, "10 B") == 0);
    assert(strcmp(properties.modified, "2001-09-09 01:46 UTC") == 0);
    assert(strcmp(properties.attributes, "Visible, Writable") == 0);

    desktop_file_properties_build(
        &properties, "folder", "/data/home/folder", 1, 0U, 0U, 0U, 0);
    assert(strcmp(properties.type, "Folder") == 0);
    assert(strcmp(properties.size, "Not calculated") == 0);
    assert(strcmp(properties.modified, "Unknown") == 0);

    printf("Desktop file properties tests PASS\n");
    return 0;
}
