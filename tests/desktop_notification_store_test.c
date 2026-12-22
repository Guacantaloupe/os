#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/desktop_notification_store.h"

static os_desktop_notification_record_v1_t record(uint64_t id) {
    os_desktop_notification_record_v1_t r = {0};
    r.id = id;
    r.app_entry_id = 3;
    r.title_length = 5;
    r.body_length = 4;
    memcpy(r.title, "Title", 5);
    memcpy(r.body, "Body", 4);
    return r;
}

int main(void) {
    desktop_notification_store_v1_t store, changed;
    os_desktop_notification_record_v1_t records[2] = {record(2), record(5)};
    assert(desktop_notification_store_init(&store, 7, 6, records, 2) == 0);
    assert(desktop_notification_store_valid(&store));
    changed = store;
    changed.records[0].title[0] ^= 1;
    assert(!desktop_notification_store_valid(&changed));
    changed = store;
    changed.records[1].id = 2;
    changed.checksum = desktop_notification_store_checksum(&changed);
    assert(!desktop_notification_store_valid(&changed));
    changed = store;
    changed.records[0].body[0] = '\n';
    changed.checksum = desktop_notification_store_checksum(&changed);
    assert(!desktop_notification_store_valid(&changed));
    changed = store;
    changed.records[2].id = 9;
    changed.checksum = desktop_notification_store_checksum(&changed);
    assert(!desktop_notification_store_valid(&changed));
    changed = store;
    changed.next_id = 5;
    changed.checksum = desktop_notification_store_checksum(&changed);
    assert(!desktop_notification_store_valid(&changed));
    changed = store;
    changed.records[0].title[6] = 'x';
    changed.checksum = desktop_notification_store_checksum(&changed);
    assert(!desktop_notification_store_valid(&changed));
    assert(desktop_notification_store_init(&store, 8, 6, NULL, 0) == 0);
    assert(store.count == 0 && desktop_notification_store_valid(&store));
    desktop_notification_store_v1_t copies[2] = {0};
    int valid[2] = {1, 1};
    copies[0] = store;
    copies[1] = store;
    copies[0].generation = 7;
    copies[0].checksum = desktop_notification_store_checksum(&copies[0]);
    assert(desktop_notification_store_choose(copies, valid) == 1);
    valid[1] = -1;
    assert(desktop_notification_store_choose(copies, valid) == 0);
    valid[0] = -1;
    assert(desktop_notification_store_choose(copies, valid) == -1);
    valid[1] = 1;
    assert(desktop_notification_store_choose(copies, valid) == 1);
    valid[0] = 1;
    copies[0] = copies[1];
    assert(desktop_notification_store_choose(copies, valid) == 0);
    assert(desktop_notification_store_init(&store, 0, 6, NULL, 0) == -1);
    assert(desktop_notification_store_init(&store, 1, 0, NULL, 0) == -1);
    assert(desktop_notification_store_init(&store, 1, 6, NULL, 1) == -1);
    puts("Desktop notification store tests PASS");
    return 0;
}
