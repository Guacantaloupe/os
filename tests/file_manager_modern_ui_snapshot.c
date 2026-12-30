#include <stdio.h>
#include <string.h>

#include "../kernel/user/file_manager_modern_ui.h"

static os_fm_modern_view_t g_view;
static uint32_t g_pixels[960U * 620U];

static void set_item(uint32_t index, const char *name, uint64_t size,
                     uint8_t flags) {
    g_view.items[index].name = name;
    g_view.items[index].size = size;
    g_view.items[index].source_index = index;
    g_view.items[index].flags = flags;
}

static void sample(void) {
    memset(&g_view, 0, sizeof(g_view));
    g_view.width = 960;
    g_view.height = 620;
    g_view.dark = 0;
    g_view.path = "/data/home";
    g_view.home_path = "/data/home";
    g_view.selected_place = OS_FM_PLACE_RECENTS;
    g_view.grid_view = 1;
    g_view.sort_label = "Name A-Z";
    g_view.data_available = 1;
    g_view.ext_available = 1;
    g_view.storage_known = 1;
    g_view.storage_total = 64ULL << 20;
    g_view.storage_available = 39ULL << 20;
    g_view.can_up = 1;
    g_view.status = "9 ITEMS";
    g_view.item_count = 9;
    set_item(0, "Desktop", 0, OS_FM_ITEM_FLAG_DIRECTORY);
    set_item(1, "Documents", 0, OS_FM_ITEM_FLAG_DIRECTORY);
    set_item(2, "Downloads", 0, OS_FM_ITEM_FLAG_DIRECTORY);
    set_item(3, "Pictures", 0, OS_FM_ITEM_FLAG_DIRECTORY);
    set_item(4, "archive.zip", 512, 0);
    set_item(5, "clip.mp4", 8192, 0);
    set_item(6, "notes.txt", 1234, OS_FM_ITEM_FLAG_SELECTED);
    set_item(7, "Photo.bmp", 4096, 0);
    set_item(8, "report.pdf", 2210, 0);
}

static void write_ppm(const char *path) {
    FILE *file = fopen(path, "wb");
    if (!file) return;
    fprintf(file, "P6\n%u %u\n255\n", g_view.width, g_view.height);
    for (uint32_t i = 0; i < g_view.width * g_view.height; ++i) {
        uint32_t pixel = g_pixels[i];
        unsigned char rgb[3] = {
            (unsigned char)((pixel >> 16) & 0xffU),
            (unsigned char)((pixel >> 8) & 0xffU),
            (unsigned char)(pixel & 0xffU),
        };
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);
}

int main(void) {
    sample();
    os_fm_modern_render(&g_view, g_pixels);
    write_ppm("build/tests/file-manager-modern-grid.ppm");
    g_view.grid_view = 0;
    os_fm_modern_render(&g_view, g_pixels);
    write_ppm("build/tests/file-manager-modern-list.ppm");
    g_view.grid_view = 1;
    g_view.dark = 1;
    g_view.selected_place = OS_FM_PLACE_IMAGES;
    g_view.category = OS_FM_CATEGORY_IMAGES;
    g_view.search_query = "photo";
    os_fm_modern_render(&g_view, g_pixels);
    write_ppm("build/tests/file-manager-modern-dark-images.ppm");
    g_view.search_query = "";
    g_view.category = OS_FM_CATEGORY_ALL;
    g_view.selected_place = OS_FM_PLACE_RECENTS;
    g_view.dark = 0;
    g_view.location_editing = 1;
    g_view.location_edit = "/data/home/Documents";
    os_fm_modern_render(&g_view, g_pixels);
    write_ppm("build/tests/file-manager-modern-location-edit.ppm");
    puts("File Manager modern UI snapshots written under build/tests");
    return 0;
}
