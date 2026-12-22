#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/desktop_installed_catalog.h"

static uint8_t image[OS_APP_MANAGER_INSTALLED_SNAPSHOT_PAGES * 4096U];
static desktop_installed_app_t apps[OS_APP_MANAGER_INSTALLED_LIMIT];

static size_t make_snapshot(void) {
    const char id[] = "org.example.clock", name[] = "Example Clock";
    os_app_manager_installed_snapshot_v1_t h = {0};
    os_app_manager_installed_record_v1_t r = {0};
    memset(image, 0, sizeof(image));
    h.magic = OS_APP_MANAGER_INSTALLED_SNAPSHOT_MAGIC;
    h.version = 1U; h.header_size = sizeof(h); h.generation = 9U;
    h.record_count = 1U; h.records_offset = sizeof(h);
    h.strings_offset = sizeof(h) + sizeof(r);
    h.strings_size = sizeof(id) - 1U + sizeof(name) - 1U;
    h.total_size = h.strings_offset + h.strings_size;
    r.entry_id = os_app_manager_installed_entry_id(id, sizeof(id) - 1U);
    r.application_id_offset = h.strings_offset;
    r.application_id_length = sizeof(id) - 1U;
    r.display_name_offset = r.application_id_offset + r.application_id_length;
    r.display_name_length = sizeof(name) - 1U;
    memcpy(image, &h, sizeof(h));
    memcpy(image + h.records_offset, &r, sizeof(r));
    memcpy(image + r.application_id_offset, id, sizeof(id) - 1U);
    memcpy(image + r.display_name_offset, name, sizeof(name) - 1U);
    return h.total_size;
}

int main(void) {
    size_t size = make_snapshot();
    assert(desktop_installed_catalog_decode(image, size, 9U, 1U, apps) == 0);
    assert(strcmp(apps[0].application_id, "org.example.clock") == 0);
    assert(strcmp(apps[0].display_name, "Example Clock") == 0);
    assert(desktop_installed_catalog_decode(image, size - 1U, 9U, 1U, apps) != 0);
    assert(desktop_installed_catalog_decode(image, size, 8U, 1U, apps) != 0);
    assert(desktop_installed_catalog_decode(image, size, 9U, 2U, apps) != 0);
    assert(desktop_installed_catalog_decode(image, size, 0U, 1U, apps) != 0);
    os_app_manager_installed_record_v1_t r;
    memcpy(&r, image + sizeof(os_app_manager_installed_snapshot_v1_t), sizeof(r));
    r.entry_id ^= 1U;
    memcpy(image + sizeof(os_app_manager_installed_snapshot_v1_t), &r, sizeof(r));
    assert(desktop_installed_catalog_decode(image, size, 9U, 1U, apps) != 0);
    size = make_snapshot();
    image[size - 1U] = 0;
    assert(desktop_installed_catalog_decode(image, size, 9U, 1U, apps) != 0);
    size = make_snapshot();
    memcpy(&r, image + sizeof(os_app_manager_installed_snapshot_v1_t), sizeof(r));
    r.display_name_offset = UINT32_MAX;
    memcpy(image + sizeof(os_app_manager_installed_snapshot_v1_t), &r, sizeof(r));
    assert(desktop_installed_catalog_decode(image, size, 9U, 1U, apps) != 0);
    assert(!desktop_installed_app_id_valid("org..clock", 10U));
    assert(!desktop_installed_app_id_valid("org.-clock", 10U));
    puts("PASS installed catalog decoding and malformed snapshot rejection");
    return 0;
}
