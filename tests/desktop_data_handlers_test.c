#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_data_handlers.h"

static const os_app_action_v1_t open_action[] = {{"open", "Open"}};
static const os_app_action_v1_t other_action[] = {{"edit", "Edit"}};
static const char *const plain[] = {"text/plain"};
static const char *const mixed[] = {"image/bmp", "text/plain"};
static const os_builtin_app_entry_v1_t apps[] = {
    {.entry_id = 11, .runtime = OS_APP_RUNTIME_LINUX_ELF, .actions = open_action,
     .action_count = 1, .data_types = plain, .data_type_count = 1},
    {.entry_id = 12, .runtime = OS_APP_RUNTIME_LINUX_ELF, .actions = open_action,
     .action_count = 1, .data_types = mixed, .data_type_count = 2},
    {.entry_id = 13, .runtime = OS_APP_RUNTIME_LINUX_ELF, .actions = other_action,
     .action_count = 1, .data_types = plain, .data_type_count = 1},
    {.entry_id = 14, .runtime = OS_APP_RUNTIME_OS_NATIVE_ELF, .actions = open_action,
     .action_count = 1, .data_types = plain, .data_type_count = 1},
};

int main(void) {
    const size_t count = sizeof(apps) / sizeof(apps[0]);
    uint32_t index = 99;
    assert(desktop_handler_at(apps, count, OS_DESKTOP_DATA_TYPE_TEXT_PLAIN, 0) == &apps[0]);
    assert(desktop_handler_at(apps, count, OS_DESKTOP_DATA_TYPE_TEXT_PLAIN, 1) == &apps[1]);
    assert(!desktop_handler_at(apps, count, OS_DESKTOP_DATA_TYPE_TEXT_PLAIN, 2));
    assert(desktop_handler_resolve(apps, count, OS_DESKTOP_DATA_TYPE_TEXT_PLAIN,
                                   12, &index) == &apps[1] && index == 1);
    assert(desktop_handler_resolve(apps, count, OS_DESKTOP_DATA_TYPE_TEXT_PLAIN,
                                   13, &index) == &apps[0] && index == 0);
    assert(!desktop_handler_by_id(apps, count, OS_DESKTOP_DATA_TYPE_TEXT_PLAIN, 14, NULL));
    assert(!desktop_handler_resolve(apps, count, UINT64_MAX, 11, NULL));
    assert(!desktop_handler_by_id(apps, count, OS_DESKTOP_DATA_TYPE_TEXT_PLAIN, 0, NULL));
    assert(desktop_handler_resolve(apps, count, OS_DESKTOP_DATA_TYPE_IMAGE_BMP,
                                   0, &index) == &apps[1] && index == 0);
    assert(desktop_handler_max_bytes(OS_DESKTOP_DATA_TYPE_TEXT_PLAIN) == 4096U);
    assert(desktop_handler_max_bytes(OS_DESKTOP_DATA_TYPE_IMAGE_BMP) == 8U * 1024U * 1024U);
    assert(!desktop_handler_max_bytes(UINT64_MAX));

    desktop_handler_config_t config = {.magic = DESKTOP_HANDLER_CONFIG_MAGIC,
        .version = 2, .generation = 2, .entries = {12}};
    config.checksum = desktop_handler_checksum(&config);
    assert(desktop_handler_config_valid(&config));
    config.entries[0] ^= 1;
    assert(!desktop_handler_config_valid(&config));
    config.checksum = desktop_handler_checksum(&config);
    config.reserved = 1;
    assert(!desktop_handler_config_valid(&config));
    config.reserved = 0;
    config.generation = 0;
    config.checksum = desktop_handler_checksum(&config);
    assert(!desktop_handler_config_valid(&config));
    desktop_handler_config_v1_t old = {.magic = DESKTOP_HANDLER_CONFIG_MAGIC,
        .version = 1, .generation = 7, .text_entry = 12};
    old.checksum = desktop_handler_checksum_bytes(&old,
        offsetof(desktop_handler_config_v1_t, checksum));
    assert(desktop_handler_config_upgrade_v1(&old, &config));
    assert(desktop_handler_config_valid(&config) && config.generation == 7 &&
           config.entries[0] == 12 && config.entries[1] == 0);
    old.text_entry ^= 1;
    assert(!desktop_handler_config_upgrade_v1(&old, &config));
    puts("Desktop data handlers PASS");
    return 0;
}
