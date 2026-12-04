typedef unsigned long long uint64_t;

__declspec(dllimport) void *malloc(unsigned long long size);
__declspec(dllimport) void free(void *pointer);
__declspec(dllimport) void *memset(void *destination, int value,
                                   unsigned long long count);
__declspec(dllimport) unsigned long long strlen(const char *text);
__declspec(dllimport) int strcmp(const char *left, const char *right);
__declspec(dllimport) char *_strdup(const char *text);
__declspec(dllimport) long strtol(const char *text, char **end, int base);
__declspec(dllimport) void qsort(void *base, unsigned long long count,
                                 unsigned long long width,
                                 int (*compare)(const void *, const void *));
__declspec(dllimport) void *bsearch(const void *key, const void *base,
                                    unsigned long long count,
                                    unsigned long long width,
                                    int (*compare)(const void *, const void *));
__declspec(dllimport) __declspec(noreturn) void ExitProcess(unsigned int code);

__declspec(dllexport) volatile uint64_t windows_msvcrt_smoke_result;

static int compare_int(const void *left, const void *right) {
    int a = *(const int *)left;
    int b = *(const int *)right;
    return (a > b) - (a < b);
}

void pe_msvcrt_smoke_entry(void) {
    char *buffer = (char *)malloc(32);
    if (!buffer) return;
    (void)memset(buffer, 0, 32);
    buffer[0] = 'm'; buffer[1] = 's'; buffer[2] = 'v';
    buffer[3] = 'c'; buffer[4] = 'r'; buffer[5] = 't';
    int values[] = {4, 1, 3, 2};
    qsort(values, 4, sizeof(values[0]), compare_int);
    int key = 3;
    char *end = 0;
    char *duplicate = _strdup(buffer);
    long parsed = strtol("-42tail", &end, 10);
    if (strlen(buffer) == 6 && strcmp(buffer, "msvcrt") == 0 &&
        duplicate && strcmp(duplicate, buffer) == 0 &&
        values[0] == 1 && values[1] == 2 && values[2] == 3 && values[3] == 4 &&
        bsearch(&key, values, 4, sizeof(values[0]), compare_int) == &values[2] &&
        parsed == -42 && end && *end == 't')
        windows_msvcrt_smoke_result = 0x4D53564352544F4BULL;
    free(duplicate);
    free(buffer);
    ExitProcess(0);
}
