/*
 * Real Windows Universal CRT console test program.
 *
 * Build it with a UCRT-targeting Windows toolchain (for example the
 * MSYS2 clang64 cc driver) using -fno-builtin, so the calls below resolve
 * through the guest api-ms-win-crt-* API set DLLs instead of being folded
 * into compiler builtins.  The program checks the narrow stdio path
 * (printf/puts/fwrite), file streams under /ext, heap zeroing, and a
 * selection of UCRT string and memory routines used by ordinary console
 * applications.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Thread_local int ucrt_tls_value = 40;

typedef void (*ucrt_tls_callback_t)(void *, unsigned long, void *);
static volatile unsigned long ucrt_tls_callback_seen;
static void ucrt_tls_callback(void *handle, unsigned long reason, void *reserved) {
    if (handle && reason == 1UL && !reserved)
        ucrt_tls_callback_seen = 0x5A5AUL;
}
static ucrt_tls_callback_t const ucrt_tls_callback_entry
    __attribute__((section(".CRT$XLC"), used)) = ucrt_tls_callback;

static __attribute__((noinline)) int ucrt_tls_read(void) {
    return ucrt_tls_value;
}

static __attribute__((noinline)) void ucrt_tls_write(int value) {
    ucrt_tls_value = value;
}

static int fail(const char *what) {
    printf("ucrt features: FAIL %s\n", what);
    return 1;
}

static int __cdecl ucrt_compare_int(const void *left, const void *right) {
    int left_value = *(const int *)left;
    int right_value = *(const int *)right;
    return (left_value > right_value) - (left_value < right_value);
}

struct ucrt_sort_record {
    int key;
    char payload[12];
};

static int __cdecl ucrt_compare_record(const void *left, const void *right) {
    const struct ucrt_sort_record *left_record =
        (const struct ucrt_sort_record *)left;
    const struct ucrt_sort_record *right_record =
        (const struct ucrt_sort_record *)right;
    return (left_record->key > right_record->key) -
           (left_record->key < right_record->key);
}

static const char *ucrt_file_io_check(void) {
    const char *path = "/ext/ucrt-io.txt";
    FILE *file = fopen(path, "w+");
    if (!file) return "fopen write";
    if (fputs("ucrt file line\n", file) < 0) {
        fclose(file);
        return "fputs";
    }
    if (fputc('x', file) == EOF) {
        fclose(file);
        return "fputc";
    }
    if (fprintf(file, "=%d\n", 42) != 4) {
        fclose(file);
        return "fprintf";
    }
    if (fclose(file) != 0) return "fclose write";
    file = fopen(path, "a");
    if (!file) return "fopen append";
    if (fwrite("!\n", 1, 2, file) != 2) {
        fclose(file);
        return "fwrite append";
    }
    if (fclose(file) != 0) return "fclose append";
    file = fopen(path, "r");
    if (!file) return "fopen read";
    char buffer[64];
    if (ftell(file) != 0) {
        fclose(file);
        return "ftell start";
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return "fseek end";
    }
    if (ftell(file) != 22) {
        fclose(file);
        return "ftell end";
    }
    if (fgetc(file) != EOF) {
        fclose(file);
        return "fgetc at end";
    }
    if (!feof(file)) {
        fclose(file);
        return "feof at end";
    }
    clearerr(file);
    if (feof(file)) {
        fclose(file);
        return "clearerr";
    }
    rewind(file);
    if (ftell(file) != 0) {
        fclose(file);
        return "rewind";
    }
    if (!fgets(buffer, sizeof(buffer), file) ||
        strcmp(buffer, "ucrt file line\n") != 0) {
        fclose(file);
        return "fgets";
    }
    if (ftell(file) != 15) {
        fclose(file);
        return "ftell after fgets";
    }
    if (fgetc(file) != 'x') {
        fclose(file);
        return "fgetc";
    }
    if (fread(buffer, 1, 5, file) != 5 ||
        memcmp(buffer, "=42\n!", 5) != 0) {
        fclose(file);
        return "fread";
    }
    if (fgetc(file) != '\n') {
        fclose(file);
        return "fgetc newline";
    }
    if (fgetc(file) != EOF) {
        fclose(file);
        return "fgetc eof";
    }
    if (!feof(file)) {
        fclose(file);
        return "feof";
    }
    if (ferror(file)) {
        fclose(file);
        return "ferror";
    }
    if (fclose(file) != 0) return "fclose read";
    return 0;
}

int main(int argc, char **argv) {
    printf("hello from ucrt: argc=%d argv0=%s\n", argc,
           argv && argv[0] ? argv[0] : "(null)");

    if (puts("ucrt features: puts") < 0) return fail("puts");
    const char fwrite_message[] = "ucrt features: fwrite\n";
    if (fwrite(fwrite_message, 1, sizeof(fwrite_message) - 1, stdout) !=
        sizeof(fwrite_message) - 1)
        return fail("fwrite");

    char buffer[64];
    strcpy(buffer, "abc");
    if (strcmp(buffer, "abc") != 0) return fail("strcpy/strcmp");
    if (strncmp(buffer, "abd", 2) != 0) return fail("strncmp");
    if (strlen(buffer) != 3) return fail("strlen");

    memset(buffer, 'x', 4);
    buffer[4] = 0;
    if (memcmp(buffer, "xxxx", 4) != 0) return fail("memset/memcmp");
    if (memchr(buffer, 'x', 4) != buffer) return fail("memchr");
    if (memchr(buffer, 'y', 4) != 0) return fail("memchr absent");

    char overlap[] = "abcdefgh";
    memmove(overlap + 2, overlap, 4);
    if (strcmp(overlap, "ababcdgh") != 0) return fail("memmove");

    char padded[8];
    memset(padded, 'q', sizeof(padded));
    strncpy(padded, "abc", sizeof(padded));
    if (padded[0] != 'a' || padded[1] != 'b' || padded[2] != 'c' ||
        padded[3] != 0 || padded[7] != 0)
        return fail("strncpy padding");

    strcpy(buffer, "foo");
    strcat(buffer, "bar");
    if (strcmp(buffer, "foobar") != 0) return fail("strcat");
    strncat(buffer, "baz", 2);
    if (strcmp(buffer, "foobarba") != 0) return fail("strncat");
    if (strchr(buffer, 'b') != buffer + 3) return fail("strchr");
    if (strrchr(buffer, 'b') != buffer + 6) return fail("strrchr");
    if (strstr(buffer, "bar") != buffer + 3) return fail("strstr");
    if (strstr(buffer, "qux") != 0) return fail("strstr absent");
    if (strnlen(buffer, 4) != 4) return fail("strnlen limit");
    if (strnlen(buffer, 64) != 8) return fail("strnlen length");

    unsigned char *block = (unsigned char *)calloc(4, 8);
    if (!block) return fail("calloc");
    if (block[0] != 0 || block[31] != 0) return fail("calloc zero");
    memset(block, 0x5A, 32);
    if (block[31] != 0x5A) return fail("memset heap");
    free(block);

    char formatted[64];
    int written = snprintf(formatted, sizeof(formatted), "%d:%s", 42, "ok");
    if (written != 5 || strcmp(formatted, "42:ok") != 0)
        return fail("snprintf");
    written = snprintf(formatted, 4, "%s", "abcdef");
    if (written != 6 || strcmp(formatted, "abc") != 0)
        return fail("snprintf truncation");
    written = snprintf(0, 0, "%d", 12345);
    if (written != 5) return fail("snprintf length");
    written = snprintf(formatted, sizeof(formatted), "%05d|%-5s|%X|%+d",
                       42, "ab", 255, -7);
    if (written != 17 ||
        strcmp(formatted, "00042|ab   |FF|-7") != 0)
        return fail("snprintf format");
    written = sprintf(formatted, "%s=%d", "x", 7);
    if (written != 3 || strcmp(formatted, "x=7") != 0)
        return fail("sprintf");
    printf("ucrt features: snprintf\n");

    if (ucrt_tls_read() != 40) return fail("tls initial");
    ucrt_tls_write(42);
    if (ucrt_tls_read() != 42) return fail("tls update");
    printf("ucrt features: tls\n");
    if (ucrt_tls_callback_seen != 0x5A5AUL) return fail("tls callback");
    printf("ucrt features: tls callback\n");

    const char *file_error = ucrt_file_io_check();
    if (file_error) return fail(file_error);
    printf("ucrt features: file io\n");
    printf("ucrt features: file seek\n");

    int values[6] = {5, 1, 8, 3, 2, 3};
    int expected_values[6] = {1, 2, 3, 3, 5, 8};
    qsort(values, 6, sizeof(values[0]), ucrt_compare_int);
    if (memcmp(values, expected_values, sizeof(expected_values)) != 0)
        return fail("qsort ints");
    int key = 5;
    int *found = (int *)bsearch(&key, values, 6, sizeof(values[0]),
                                ucrt_compare_int);
    if (!found || found != &values[4]) return fail("bsearch");
    key = 7;
    if (bsearch(&key, values, 6, sizeof(values[0]), ucrt_compare_int) != 0)
        return fail("bsearch absent");

    struct ucrt_sort_record records[4] = {
        {30, "thirty"},
        {10, "ten"},
        {40, "forty"},
        {20, "twenty"},
    };
    qsort(records, 4, sizeof(records[0]), ucrt_compare_record);
    if (records[0].key != 10 || strcmp(records[0].payload, "ten") != 0 ||
        records[3].key != 40 || strcmp(records[3].payload, "forty") != 0)
        return fail("qsort records");
    printf("ucrt features: qsort\n");

    printf("ucrt features: PASS\n");
    return 0;
}
