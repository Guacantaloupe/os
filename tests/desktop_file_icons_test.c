#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_file_icons.h"

int main(void) {
    assert(desktop_file_name_valid("Notes.txt"));
    assert(desktop_file_name_valid("项目"));
    assert(!desktop_file_name_valid(""));
    assert(!desktop_file_name_valid(".hidden"));
    assert(!desktop_file_name_valid("../escape"));
    assert(!desktop_file_name_valid("a/b"));
    assert(!desktop_file_name_valid("a\\b"));
    assert(!desktop_file_name_valid("a\nb"));
    char long_name[DESKTOP_FILE_NAME_CAPACITY + 1U];
    memset(long_name, 'x', sizeof(long_name));
    long_name[DESKTOP_FILE_NAME_CAPACITY] = 0;
    assert(!desktop_file_name_valid(long_name));
    long_name[DESKTOP_FILE_NAME_CAPACITY - 1U] = 0;
    assert(desktop_file_name_valid(long_name));

    desktop_file_item_t item = {DESKTOP_FILE_ITEM_MAGIC, 1,
        DESKTOP_FILE_VOLUME_DATA, DESKTOP_FILE_OPEN, "Notes.txt"};
    assert(desktop_file_item_valid(&item));
    strcpy(item.name, "../bad");
    assert(!desktop_file_item_valid(&item));
    item.action = DESKTOP_FILE_NEW_FOLDER;
    item.name[0] = 0;
    assert(desktop_file_item_valid(&item));
    item.volume = 0;
    assert(!desktop_file_item_valid(&item));

    item.volume = DESKTOP_FILE_VOLUME_DATA;
    item.action = DESKTOP_FILE_CUT;
    strcpy(item.name, "Notes.txt");
    assert(desktop_file_item_valid(&item));
    item.name[0] = 0;
    assert(!desktop_file_item_valid(&item));
    item.action = DESKTOP_FILE_COPY;
    strcpy(item.name, "Notes.txt");
    assert(desktop_file_item_valid(&item));
    item.action = DESKTOP_FILE_RENAME;
    assert(desktop_file_item_valid(&item));
    item.action = DESKTOP_FILE_PROPERTIES;
    assert(desktop_file_item_valid(&item));
    item.action = DESKTOP_FILE_NEW_FILE;
    item.name[0] = 0;
    assert(desktop_file_item_valid(&item));
    item.action = DESKTOP_FILE_ACTION_MAX + 1;
    assert(!desktop_file_item_valid(&item));

    desktop_icon_layout_t apps = {0};
    apps.entries[0] = 6;
    char names[3][DESKTOP_FILE_NAME_CAPACITY] = {"Projects", "notes.txt", "z.txt"};
    desktop_file_layout_t layout = {0}, next;
    desktop_file_layout_reconcile(&next, &layout, &apps, names, 3);
    assert(desktop_file_layout_find(&next, "Projects") == 1);
    assert(desktop_file_layout_find(&next, "notes.txt") == 2);
    assert(desktop_file_layout_seal(&next) == 0 && desktop_file_layout_valid(&next));
    layout = next;
    assert(desktop_file_layout_move(&layout, &apps, 2, 4) == 0);
    assert(desktop_file_layout_find(&layout, "notes.txt") == 4);
    assert(desktop_file_layout_move(&layout, &apps, 4, 1) == 0);
    assert(desktop_file_layout_find(&layout, "Projects") == 4);
    assert(desktop_file_layout_move(&layout, &apps, 1, 0) == -1);
    desktop_file_layout_reconcile(&next, &layout, &apps, names, 2);
    assert(desktop_file_layout_find(&next, "notes.txt") == 1);
    assert(desktop_file_layout_find(&next, "Projects") == 4);
    assert(desktop_file_layout_find(&next, "z.txt") == -1);
    next.generation = layout.generation;
    assert(desktop_file_layout_seal(&next) == 0 && desktop_file_layout_valid(&next));
    desktop_icon_position_t spot = { 420, 210 };
    assert(desktop_file_layout_position_set(&next, 4, spot) == 0);
    assert(desktop_file_layout_position_set(&next, 0, spot) == -1);
    desktop_file_layout_t moved = next;
    assert(desktop_file_layout_move(&moved, &apps, 4, 1) == 0);
    desktop_icon_position_t read = {0};
    assert(desktop_file_layout_position_get(&moved, 1, &read) && read.x == 420);
    desktop_file_layout_reconcile(&next, &moved, &apps, names, 3);
    assert(desktop_file_layout_position_get(&next, 1, &read) && read.x == 420);
    assert(next.pos_x[4] == DESKTOP_ICON_POSITION_UNSET || !next.names[4][0]);
    desktop_file_layout_v1_t legacy;
    memset(&legacy, 0, sizeof(legacy));
    legacy.magic = DESKTOP_FILE_LAYOUT_MAGIC;
    legacy.version = 1;
    legacy.generation = 5;
    strcpy(legacy.names[2], "notes.txt");
    legacy.checksum = desktop_file_layout_v1_checksum(&legacy);
    assert(desktop_file_layout_valid_v1(&legacy));
    desktop_file_layout_t from_legacy;
    assert(desktop_file_layout_migrate_v1(&legacy, &from_legacy) == 0);
    assert(desktop_file_layout_valid(&from_legacy));
    assert(desktop_file_layout_find(&from_legacy, "notes.txt") == 2 &&
           from_legacy.pos_x[2] == DESKTOP_ICON_POSITION_UNSET);
    desktop_file_layout_t bad = next;
    bad.names[1][0] ^= 1;
    assert(!desktop_file_layout_valid(&bad));
    bad = next;
    strcpy(bad.names[5], bad.names[1]);
    bad.checksum = desktop_file_layout_checksum(&bad);
    assert(!desktop_file_layout_valid(&bad));
    bad = next;
    bad.generation = UINT64_MAX;
    assert(desktop_file_layout_seal(&bad) == -1);
    puts("Desktop file icon tests PASS");
    return 0;
}
