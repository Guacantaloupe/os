#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/desktop_file_drag.h"

int main(void) {
    assert(os_file_drag_name_valid("notes.txt"));
    assert(os_file_drag_name_valid("My Folder"));
    assert(!os_file_drag_name_valid(""));
    assert(!os_file_drag_name_valid("."));
    assert(!os_file_drag_name_valid(".."));
    assert(!os_file_drag_name_valid("a/b"));
    assert(!os_file_drag_name_valid("a\\b"));
    assert(!os_file_drag_name_valid("a\nb"));
    char long_name[OS_FILE_DRAG_NAME_MAX + 1U];
    memset(long_name, 'x', sizeof(long_name));
    long_name[OS_FILE_DRAG_NAME_MAX] = 0;
    assert(!os_file_drag_name_valid(long_name));

    assert(os_file_drag_path_valid("/data/home/Desktop/notes.txt"));
    assert(!os_file_drag_path_valid("relative/path"));
    assert(!os_file_drag_path_valid("/data/../etc/passwd"));
    assert(!os_file_drag_path_valid("/data//home"));
    assert(!os_file_drag_path_valid("/data/home/"));
    assert(!os_file_drag_path_valid("/data/home/a\\b"));

    char destination[OS_FILE_DRAG_PATH_MAX];
    assert(os_file_drag_destination("/data/home/notes.txt", "/data/home/Documents",
                                    destination, sizeof(destination)) == 0);
    assert(!strcmp(destination, "/data/home/Documents/notes.txt"));
    assert(os_file_drag_destination("/data/home/notes.txt", "/", destination,
                                    sizeof(destination)) == 0);
    assert(!strcmp(destination, "/notes.txt"));
    assert(os_file_drag_destination("/data/home/../../etc/passwd", "/data/home",
                                    destination, sizeof(destination)) == -1);

    assert(os_file_drag_same_directory("/data/home/notes.txt", "/data/home"));
    assert(!os_file_drag_same_directory("/data/home/notes.txt",
                                        "/data/home/Documents"));
    assert(!os_file_drag_same_directory("/data/home/notes.txt", "/data/hom"));
    assert(os_file_drag_descendant("/data/home/Archive",
                                   "/data/home/Archive/Inner"));
    assert(os_file_drag_descendant("/data/home/Archive", "/data/home/Archive"));
    assert(!os_file_drag_descendant("/data/home/Archive",
                                    "/data/home/Archive2"));

    assert(os_file_drag_classify("/data/home/notes.txt", "/data/home/Documents",
        0, 0, 1, 1) == OS_FILE_DRAG_ACTION_MOVE);
    assert(os_file_drag_classify("/data/home/notes.txt", "/data/home/Documents",
        0, 1, 1, 1) == OS_FILE_DRAG_ACTION_COPY);
    assert(os_file_drag_classify("/data/home/notes.txt", "/data/home/Documents",
        1, 0, 1, 1) == OS_FILE_DRAG_ACTION_CONFLICT);
    assert(os_file_drag_classify("/data/home/notes.txt", "/data/home",
        1, 0, 1, 1) == OS_FILE_DRAG_ACTION_NO_OP);
    assert(os_file_drag_classify("/data/home/notes.txt", "/data/home/Documents",
        0, 0, 0, 1) == OS_FILE_DRAG_ACTION_NOT_PERMITTED);
    assert(os_file_drag_classify("/data/home/notes.txt", "/data/home/Documents",
        0, 0, 1, 0) == OS_FILE_DRAG_ACTION_NOT_PERMITTED);
    assert(os_file_drag_classify("/data/home/Archive", "/data/home/Archive/Inner",
        0, 0, 1, 1) == OS_FILE_DRAG_ACTION_DESCENDANT);
    assert(os_file_drag_classify("/data/home/notes.txt", "/data/home/../etc",
        0, 0, 1, 1) == OS_FILE_DRAG_ACTION_INVALID);
    assert(os_file_drag_classify("notes.txt", "/data/home/Documents",
        0, 0, 1, 1) == OS_FILE_DRAG_ACTION_INVALID);

    puts("Desktop file drag policy tests PASS");
    return 0;
}
