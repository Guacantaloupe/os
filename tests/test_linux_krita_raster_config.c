#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "linux_krita_raster_config.h"

static char *read_text(const char *path)
{
    FILE *file = fopen(path, "rb");
    long size;
    char *buffer;

    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    size = ftell(file);
    if (size < 0) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    buffer = malloc((size_t)size + 1);
    if (!buffer) {
        fclose(file);
        return NULL;
    }
    if (fread(buffer, 1, (size_t)size, file) != (size_t)size) {
        free(buffer);
        fclose(file);
        return NULL;
    }
    buffer[size] = '\0';
    fclose(file);
    return buffer;
}

static int write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    if (fputs(text, file) == EOF) {
        fclose(file);
        return -1;
    }
    return fclose(file);
}

static int contains(const char *text, const char *needle)
{
    return text && strstr(text, needle) != NULL;
}

static int test_existing_general(const char *directory)
{
    char display[1024], arc[1024], display_backup[1024], arc_backup[1024];
    char *text;
    int result = 0;

    snprintf(display, sizeof(display), "%s/kritadisplayrc", directory);
    snprintf(arc, sizeof(arc), "%s/kritarc", directory);
    snprintf(display_backup, sizeof(display_backup),
             "%s/kritadisplayrc.os-raster-backup", directory);
    snprintf(arc_backup, sizeof(arc_backup), "%s/kritarc.os-raster-backup",
             directory);
    if (write_text(display,
                   "[General]\nOpenGLRenderer=desktop\ncanvasState=OPENGL_SUCCESS\n"
                   "canvasSurfaceBitDepthMode=8bit\n") != 0 ||
        write_text(arc,
                   "someSetting=true\n\n[General]\nOpenGLRenderer=desktop\n"
                   "useOpenGL=true\ncanvasState=OPENGL_SUCCESS\n\n"
                   "[Other]\nvalue=1\n") != 0)
        return -1;
    if (krita_ensure_raster_config(directory) != 0) return -1;
    text = read_text(display);
    if (!contains(text, "OpenGLRenderer=none") ||
        !contains(text, "canvasSurfaceBitDepthMode=8bit") ||
        contains(text, "OpenGLRenderer=desktop")) {
        free(text);
        return -1;
    }
    free(text);
    text = read_text(arc);
    if (!contains(text, "OpenGLRenderer=none") ||
        !contains(text, "useOpenGL=false") ||
        contains(text, "useOpenGL=true") ||
        !contains(text, "canvasState=OPENGL_SUCCESS") ||
        !contains(text, "[Other]\nvalue=1\n") ||
        contains(text, "OpenGLRenderer=desktop")) {
        free(text);
        return -1;
    }
    free(text);
    text = read_text(display_backup);
    if (!contains(text, "OpenGLRenderer=desktop")) result = -1;
    free(text);
    text = read_text(arc_backup);
    if (!contains(text, "OpenGLRenderer=desktop")) result = -1;
    free(text);
    if (result == 0) {
        char *backup_before;
        char *backup_after;
        char *again;
        if (krita_ensure_raster_config(directory) != 0) return -1;
        backup_before = read_text(arc_backup);
        again = read_text(arc);
        if (!again || !contains(again, "OpenGLRenderer=none")) result = -1;
        free(again);
        backup_after = read_text(arc_backup);
        if (!backup_before || !backup_after ||
            strcmp(backup_before, backup_after) != 0)
            result = -1;
        free(backup_before);
        free(backup_after);
    }
    return result;
}

static int test_missing_files(char *template_dir)
{
    char directory[512];
    char display[1024], arc[1024];
    char *text;
    int result = 0;

    if (!mkdtemp(template_dir)) return -1;
    snprintf(directory, sizeof(directory), "%s", template_dir);
    snprintf(display, sizeof(display), "%s/kritadisplayrc", directory);
    snprintf(arc, sizeof(arc), "%s/kritarc", directory);
    if (krita_ensure_raster_config(directory) != 0) return -1;
    text = read_text(display);
    if (!contains(text, "[General]\nOpenGLRenderer=none\n")) result = -1;
    free(text);
    text = read_text(arc);
    if (!contains(text, "[General]\nOpenGLRenderer=none\n")) result = -1;
    free(text);
    return result;
}

static int test_general_without_key(char *template_dir)
{
    char directory[512], display[1024], arc[1024];
    char *text;
    int result = 0;

    if (!mkdtemp(template_dir)) return -1;
    snprintf(directory, sizeof(directory), "%s", template_dir);
    snprintf(display, sizeof(display), "%s/kritadisplayrc", directory);
    snprintf(arc, sizeof(arc), "%s/kritarc", directory);
    if (write_text(display,
                   "[General]\ncanvasState=OPENGL_SUCCESS\n\n[Other]\nvalue=1\n") != 0 ||
        write_text(arc, "top=1\n") != 0)
        return -1;
    if (krita_ensure_raster_config(directory) != 0) return -1;
    text = read_text(display);
    if (!contains(text, "[General]\nOpenGLRenderer=none\n") ||
        !contains(text, "[Other]\nvalue=1\n")) result = -1;
    free(text);
    text = read_text(arc);
    if (!contains(text, "[General]\nOpenGLRenderer=none\n")) result = -1;
    free(text);
    return result;
}

int main(void)
{
    char first_template[] = "/tmp/krita-config-test-existing-XXXXXX";
    char missing_template[] = "/tmp/krita-config-test-missing-XXXXXX";
    char general_template[] = "/tmp/krita-config-test-general-XXXXXX";
    char directory[512];

    if (!mkdtemp(first_template)) {
        perror("mkdtemp");
        return 1;
    }
    snprintf(directory, sizeof(directory), "%s", first_template);
    if (test_existing_general(directory) != 0 ||
        test_missing_files(missing_template) != 0 ||
        test_general_without_key(general_template) != 0) {
        printf("RASTER_CONFIG_TEST_FAIL\n");
        return 1;
    }
    printf("RASTER_CONFIG_TEST_PASS\n");
    return 0;
}
