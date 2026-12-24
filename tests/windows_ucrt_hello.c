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

#include <errno.h>
#include <locale.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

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

static int ucrt_float_case_ok(const char *format, double value,
                              const char *expected) {
    char output[128];
    int length = snprintf(output, sizeof(output), format, value);
    if (length < 0 || (size_t)length >= sizeof(output)) return 0;
    return strcmp(output, expected) == 0;
}

static const char *ucrt_float_format_check(void) {
    static const struct {
        const char *name;
        const char *format;
        double value;
        const char *expected;
    } cases[] = {
        {"f basic", "%f", 3.14159, "3.141590"},
        {"f precision", "%.2f", 3.14159, "3.14"},
        {"f negative", "%f", -2.5, "-2.500000"},
        {"f zero", "%.3f", 0.0, "0.000"},
        {"f large", "%f", 1000000.0, "1000000.000000"},
        {"f plus zero pad", "%+08.2f", 3.5, "+0003.50"},
        {"f left", "%-8.2f", 3.5, "3.50    "},
        {"f alternate", "%#.0f", 2.0, "2."},
        {"e basic", "%e", 1234.5, "1.234500e+03"},
        {"e small", "%.2e", 0.00123, "1.23e-03"},
        {"e zero", "%e", 0.0, "0.000000e+00"},
        {"E upper", "%.1E", 1234.5, "1.2E+03"},
        {"g basic", "%g", 1234.5, "1234.5"},
        {"g precision", "%.3g", 1234.5, "1.23e+03"},
        {"g small", "%g", 0.00012345, "0.00012345"},
        {"g threshold", "%g", 0.00001, "1e-05"},
        {"g large", "%g", 1000000.0, "1e+06"},
        {"g zero", "%g", 0.0, "0"},
        {"g alternate", "%#g", 1.0, "1.00000"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        if (!ucrt_float_case_ok(cases[i].format, cases[i].value,
                                cases[i].expected))
            return cases[i].name;
    }
    union {
        uint64_t bits;
        double value;
    } special;
    special.bits = 0x7FF0000000000000ULL;
    if (!ucrt_float_case_ok("%f", special.value, "inf"))
        return "float inf";
    special.bits = 0x7FF8000000000000ULL;
    if (!ucrt_float_case_ok("%F", special.value, "NAN"))
        return "float nan";
    special.bits = 0xFFF0000000000000ULL;
    if (!ucrt_float_case_ok("%e", special.value, "-inf"))
        return "float negative inf";
    return 0;
}

static const char *ucrt_convert_check(void) {
    char *end = 0;
    if (atoi("  -42xyz") != -42) return "atoi";
    if (atol("123456") != 123456L) return "atol";
    if (atoll("-1234567890123") != -1234567890123LL) return "atoll";
    if (strtol("0x1f", &end, 0) != 31 || *end != 0) return "strtol hex";
    if (strtol("077", &end, 0) != 63 || *end != 0) return "strtol octal";
    if (strtol("123abc", &end, 10) != 123 || *end != 'a')
        return "strtol endptr";
    if (strtol("  +2a", &end, 16) != 42 || *end != 0)
        return "strtol hex sign";
    if (strtoul("4294967295", &end, 10) != 4294967295UL)
        return "strtoul max";
    if (strtoul("-1", &end, 10) != 4294967295UL)
        return "strtoul negative";
    if (strtoull("18446744073709551615", &end, 10) !=
        18446744073709551615ULL) return "strtoull max";
    if (strtoll("-9223372036854775808", &end, 10) !=
        (-9223372036854775807LL - 1LL)) return "strtoll min";
    if (strtoll("9223372036854775807", &end, 10) !=
        9223372036854775807LL) return "strtoll max";
    if (strtol("999999999999999999999", &end, 10) != 2147483647L)
        return "strtol overflow";
    if (strtol("-999999999999999999999", &end, 10) !=
        (-2147483647L - 1L)) return "strtol negative overflow";
    return 0;
}

static const char *ucrt_errno_check(void) {
    if (_errno() == 0) return "errno pointer";
    errno = 17;
    if (errno != 17) return "errno set/read";
    int value = 0;
    if (_set_errno(ERANGE) != 0) return "_set_errno";
    if (_get_errno(&value) != 0 || value != ERANGE) return "_get_errno";
    if (_get_errno(0) == 0) return "_get_errno null";
    errno = 0;
    FILE *missing = fopen("/ext/ucrt-errno-missing.txt", "r");
    if (missing) {
        fclose(missing);
        return "fopen missing unexpectedly succeeded";
    }
    if (errno != ENOENT) return "fopen missing errno";
    errno = 0;
    FILE *bad_mode = fopen("/ext/ucrt-io.txt", "invalid");
    if (bad_mode) {
        fclose(bad_mode);
        return "fopen invalid mode unexpectedly succeeded";
    }
    if (errno != EINVAL) return "fopen invalid mode errno";
    char *end = 0;
    errno = 0;
    if (strtol("999999999999999999999", &end, 10) != 2147483647L ||
        errno != ERANGE)
        return "strtol overflow errno";
    errno = 0;
    if (strtol("1", &end, 1) != 0 || errno != EINVAL)
        return "strtol invalid base errno";
    errno = 0;
    if (strtoul("4294967296", &end, 10) != 4294967295UL ||
        errno != ERANGE)
        return "strtoul overflow errno";
    errno = 0;
    if (strtoull("-1", &end, 10) != 18446744073709551615ULL || errno != 0)
        return "strtoull negative errno";
    errno = 0;
    return 0;
}

static const char *ucrt_float_parse_check(void) {
    char input[16] = "xyz";
    char *end = 0;
    char output[64];
    if (strtod(input, &end) != 0.0 || end != input)
        return "strtod no conversion";
    if (strtod("  -2.5x", &end) != -2.5 || *end != 'x')
        return "strtod negative fraction";
    if (strtod("0.125", &end) != 0.125 || *end != 0)
        return "strtod exact fraction";
    if (strtod("1024.5", &end) != 1024.5 || *end != 0)
        return "strtod decimal";
    if (strtod(".5", &end) != 0.5 || *end != 0)
        return "strtod leading point";
    if (strtod("5.", &end) != 5.0 || *end != 0)
        return "strtod trailing point";
    if (strtod("1e3", &end) != 1000.0 || *end != 0)
        return "strtod exponent";
    if (strtod("1e", &end) != 1.0 || *end != 'e')
        return "strtod incomplete exponent";
    if (atof("  -12.5") != -12.5) return "atof";
    if (snprintf(output, sizeof(output), "%.5f", strtod("3.14159", &end)) < 0 ||
        strcmp(output, "3.14159") != 0) return "strtod 3.14159";
    if (snprintf(output, sizeof(output), "%.5f", strtod("0.00123", &end)) < 0 ||
        strcmp(output, "0.00123") != 0) return "strtod small";
    if (snprintf(output, sizeof(output), "%.4f", strtod("2.5e-2", &end)) < 0 ||
        strcmp(output, "0.0250") != 0) return "strtod exponent small";
    if (snprintf(output, sizeof(output), "%.3f", strtod("123.456", &end)) < 0 ||
        strcmp(output, "123.456") != 0) return "strtod 123.456";
    double infinity = strtod("infinity!", &end);
    if (*end != '!' || snprintf(output, sizeof(output), "%f", infinity) < 0 ||
        strcmp(output, "inf") != 0) return "strtod infinity";
    double not_a_number = strtod("NaN", &end);
    if (not_a_number == not_a_number) return "strtod nan";
    errno = 0;
    double huge = strtod("1e400", &end);
    union {
        double value;
        uint64_t bits;
    } huge_parts;
    huge_parts.value = huge;
    if (((huge_parts.bits >> 52) & 0x7FFU) != 0x7FFU ||
        (huge_parts.bits & 0x000FFFFFFFFFFFFFULL) != 0 ||
        errno != ERANGE) return "strtod overflow";
    errno = 0;
    if (strtod("1e-400", &end) != 0.0 || errno != ERANGE)
        return "strtod underflow";
    if (strtof("0.125", &end) != 0.125f) return "strtof";
    errno = 0;
    float overflow = strtof("1e100", &end);
    union {
        float value;
        uint32_t bits;
    } float_parts;
    float_parts.value = overflow;
    if ((float_parts.bits & 0x7F800000U) != 0x7F800000U ||
        (float_parts.bits & 0x007FFFFFU) != 0 || errno != ERANGE)
        return "strtof overflow";
    errno = 0;
    if (strtof("1e-50", &end) != 0.0f || errno != ERANGE)
        return "strtof underflow";
    errno = 0;
    return 0;
}

static const char *ucrt_wide_string_check(void) {
    if (wcslen(L"") != 0 || wcslen(L"wide") != 4) return "wcslen";
    if (wcsnlen(L"wide", 3) != 3 || wcsnlen(L"wide", 8) != 4)
        return "wcsnlen";

    wchar_t text[32];
    wcscpy(text, L"hello");
    if (wcscmp(text, L"hello") != 0) return "wcscpy/wcscmp";
    wcscat(text, L" wide");
    if (wcscmp(text, L"hello wide") != 0) return "wcscat";
    wcsncat(text, L" strings", 4);
    if (wcscmp(text, L"hello wide str") != 0) return "wcsncat";

    wchar_t padded[16];
    for (unsigned int i = 0; i < 16; ++i) padded[i] = L'q';
    wcsncpy(padded, L"ab", 4);
    if (padded[0] != L'a' || padded[1] != L'b' ||
        padded[2] != 0 || padded[3] != 0 || padded[4] != L'q')
        return "wcsncpy";

    if (wcsncmp(L"alpha", L"alpine", 2) != 0 ||
        wcsncmp(L"alpha", L"alpine", 3) != 0 ||
        wcsncmp(L"alpha", L"alpine", 4) >= 0)
        return "wcsncmp";
    if (_wcsicmp(L"MiXeD", L"mixed") != 0 ||
        _wcsnicmp(L"Alpha", L"ALPHA", 5) != 0 ||
        _wcsnicmp(L"Alpha", L"ALPHB", 5) >= 0)
        return "_wcsicmp";

    wchar_t search[16];
    wcscpy(search, L"abcabc");
    if (wcschr(search, L'b') != search + 1) return "wcschr";
    if (wcsrchr(search, L'b') != search + 4) return "wcsrchr";
    if (wcsstr(search, L"cab") != search + 2) return "wcsstr";
    if (wcsstr(search, L"") != search) return "wcsstr empty";
    if (wcsstr(search, L"xyz") != 0) return "wcsstr absent";
    if (wcsspn(L"aaabbb", L"a") != 3) return "wcsspn";
    if (wcscspn(L"aaabbb", L"b") != 3) return "wcscspn";

    wchar_t source[6] = { L'a', L'b', L'c', L'd', L'e', L'f' };
    wchar_t destination[6] = { 0, 0, 0, 0, 0, 0 };
    if (wmemcpy(destination, source, 4) != destination ||
        wmemcmp(destination, source, 4) != 0 ||
        wmemchr(destination, L'c', 4) != destination + 2 ||
        wmemchr(destination, L'z', 4) != 0)
        return "wmemcpy/wmemcmp/wmemchr";
    if (wmemset(destination, L'z', 2) != destination ||
        destination[0] != L'z' || destination[1] != L'z' ||
        destination[2] != L'c')
        return "wmemset";
    if (wmemmove(source + 1, source, 4) != source + 1 ||
        source[0] != L'a' || source[1] != L'a' || source[2] != L'b' ||
        source[3] != L'c' || source[4] != L'd' || source[5] != L'f')
        return "wmemmove";
    return 0;
}

static const char *ucrt_wide_numeric_check(void) {
    wchar_t *end = 0;
    if (wcstol(L"  -123tail", &end, 10) != -123L ||
        wcscmp(end, L"tail") != 0)
        return "wcstol";
    if (wcstoul(L"0x1f!", &end, 0) != 31UL || wcscmp(end, L"!") != 0)
        return "wcstoul";
    if (wcstoll(L"9223372036854775807", &end, 10) !=
            9223372036854775807LL || wcscmp(end, L"") != 0)
        return "wcstoll";
    if (wcstoull(L"18446744073709551615", &end, 10) !=
            18446744073709551615ULL || wcscmp(end, L"") != 0)
        return "wcstoull";
    if (wcstol(L"077x", &end, 0) != 63L || wcscmp(end, L"x") != 0)
        return "wcstol octal";
    if (wcstod(L"3.5e2rest", &end) != 350.0 ||
        wcscmp(end, L"rest") != 0)
        return "wcstod";
    if (wcstof(L"-2.5x", &end) != -2.5F || wcscmp(end, L"x") != 0)
        return "wcstof";
    if (wcstol(L"12\u00E93", &end, 10) != 12L ||
        wcscmp(end, L"\u00E93") != 0)
        return "wcstol non-ascii";
    return 0;
}

static const char *ucrt_wide_helper_check(void) {
    if (_wtoi(L" -123tail") != -123) return "_wtoi";
    if (_wtol(L"123456789") != 123456789L) return "_wtol";
    if (_wtoi64(L"4294967296") != 4294967296LL) return "_wtoi64";
    if (_wtof(L"3.5x") != 3.5) return "_wtof";
    wchar_t lower[16];
    if (wcscpy(lower, L"MiXeD 123") != lower || _wcslwr(lower) != lower ||
        wcscmp(lower, L"mixed 123") != 0)
        return "_wcslwr";
    wchar_t upper[16];
    if (wcscpy(upper, L"MiXeD 123") != upper || _wcsupr(upper) != upper ||
        wcscmp(upper, L"MIXED 123") != 0)
        return "_wcsupr";
    const wchar_t source[16] = L"wide copy";
    wchar_t *copy = _wcsdup(source);
    if (!copy || copy == source || wcscmp(copy, source) != 0) {
        free(copy);
        return "_wcsdup";
    }
    free(copy);
    wchar_t second[16];
    wcscpy(second, L"second copy");
    wchar_t *second_copy = wcsdup(second);
    if (!second_copy || second_copy == second ||
        wcscmp(second_copy, second) != 0) {
        free(second_copy);
        return "wcsdup";
    }
    free(second_copy);
    return 0;
}

static const char *ucrt_multibyte_check(void) {
    wchar_t wide[8];
    if (mbtowc(0, 0, 0) != 0) return "mbtowc reset";
    if (mbtowc(wide, "A", 1) != 1 || wide[0] != L'A') return "mbtowc ascii";
    if (mbtowc(wide, "", 1) != 0 || wide[0] != 0) return "mbtowc nul";
    char invalid_one[1] = {(char)0x80};
    _set_errno(0);
    if (mbtowc(wide, invalid_one, 1) != -1) return "mbtowc invalid";
    int error = 0;
    _get_errno(&error);
    if (error != 42) return "mbtowc errno";
    char byte[2] = {0, 0};
    if (wctomb(0, 0) != 0) return "wctomb reset";
    if (wctomb(byte, L'Z') != 1 || byte[0] != 'Z') return "wctomb ascii";
    _set_errno(0);
    if (wctomb(byte, (wchar_t)0x80) != -1) return "wctomb invalid";
    _get_errno(&error);
    if (error != 42) return "wctomb errno";
    if (mbstowcs(wide, "abc", sizeof(wide)) != 3 ||
        wcscmp(wide, L"abc") != 0)
        return "mbstowcs ascii";
    if (mbstowcs(0, "abc", 0) != 3) return "mbstowcs length";
    wchar_t limited[2] = {L'x', L'y'};
    if (mbstowcs(limited, "abc", 2) != 2 ||
        limited[0] != L'a' || limited[1] != L'b')
        return "mbstowcs limit";
    char invalid_mb[2] = {'a', (char)0x80};
    _set_errno(0);
    if (mbstowcs(wide, invalid_mb, sizeof(wide)) != (size_t)-1)
        return "mbstowcs invalid";
    _get_errno(&error);
    if (error != 42) return "mbstowcs errno";
    char narrow[8];
    if (wcstombs(narrow, L"xy", sizeof(narrow)) != 2 ||
        strcmp(narrow, "xy") != 0)
        return "wcstombs ascii";
    if (wcstombs(0, L"xy", 0) != 2) return "wcstombs length";
    char limited_mb[2] = {'?', '?'};
    if (wcstombs(limited_mb, L"xyz", 2) != 2 ||
        limited_mb[0] != 'x' || limited_mb[1] != 'y')
        return "wcstombs limit";
    wchar_t invalid_wide[3] = {L'x', (wchar_t)0x80, 0};
    _set_errno(0);
    if (wcstombs(narrow, invalid_wide, sizeof(narrow)) != (size_t)-1)
        return "wcstombs invalid";
    _get_errno(&error);
    if (error != 42) return "wcstombs errno";
    return 0;
}

static int ucrt_test_vswprintf(wchar_t *buffer, size_t count,
                               const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = vswprintf(buffer, count, format, arguments);
    va_end(arguments);
    return result;
}

static int ucrt_test_vsnwprintf(wchar_t *buffer, size_t count,
                                const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = _vsnwprintf(buffer, count, format, arguments);
    va_end(arguments);
    return result;
}

static const char *ucrt_wide_format_check(void) {
    wchar_t buffer[128];
    int written = swprintf(buffer, sizeof(buffer) / sizeof(buffer[0]),
                           L"%d|%s|%S|%04x|%c|%C|%%",
                           -7, L"wide", "narrow", 0x2a,
                           (wint_t)L'Q', 'R');
    if (written < 0 || wcscmp(buffer, L"-7|wide|narrow|002a|Q|R|%") != 0)
        return "swprintf format";
    written = ucrt_test_vswprintf(buffer,
                                  sizeof(buffer) / sizeof(buffer[0]),
                                  L"%d:%s", 42, L"ok");
    if (written != 5 || wcscmp(buffer, L"42:ok") != 0)
        return "vswprintf format";
    written = swprintf(buffer, sizeof(buffer) / sizeof(buffer[0]),
                       L"[%6s][%-6S]", L"ab", "cd");
    if (written != 16 || wcscmp(buffer, L"[    ab][cd    ]") != 0)
        return "swprintf width";
    written = swprintf(buffer, sizeof(buffer) / sizeof(buffer[0]),
                       L"[%3c][%3C]", (wint_t)L'X', 'y');
    if (written != 10 || wcscmp(buffer, L"[  X][  y]") != 0)
        return "swprintf character";
    written = _snwprintf(buffer, sizeof(buffer) / sizeof(buffer[0]),
                         L"%s-%d", L"sn", 7);
    if (written != 4 || wcscmp(buffer, L"sn-7") != 0)
        return "snwprintf format";
    written = ucrt_test_vsnwprintf(buffer,
                                   sizeof(buffer) / sizeof(buffer[0]),
                                   L"%S=%d", "vs", 9);
    if (written != 4 || wcscmp(buffer, L"vs=9") != 0)
        return "vsnwprintf format";
    return 0;
}

static int ucrt_test_vwprintf(const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = vwprintf(format, arguments);
    va_end(arguments);
    return result;
}

static int ucrt_test_vfwprintf(FILE *stream, const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = vfwprintf(stream, format, arguments);
    va_end(arguments);
    return result;
}

static const char *ucrt_wide_stream_check(void) {
    if (wprintf(L"wide stream wprintf=%d %s\n", 42, L"ok") < 0)
        return "wprintf";
    if (fwprintf(stdout, L"wide stream fwprintf=%d\n", 7) < 0)
        return "fwprintf";
    if (ucrt_test_vwprintf(L"wide stream vwprintf=%d\n", 11) < 0)
        return "vwprintf";
    if (ucrt_test_vfwprintf(stdout, L"wide stream vfwprintf=%d\n", 13) < 0)
        return "vfwprintf";
    if (fflush(stdout) != 0) return "wide stream flush";
    return 0;
}

static const char *ucrt_output_helper_check(void) {
    if (putchar('A') != 'A') return "putchar";
    if (putchar('\n') < 0) return "putchar newline";
    if (fputws(L"wide fputws line\n", stdout) < 0) return "fputws";
    if (putwchar(L'Z') != (wint_t)L'Z') return "putwchar";
    if (putchar('\n') < 0) return "putwchar newline";
    if (fputwc(L'Y', stdout) != (wint_t)L'Y') return "fputwc";
    if (putchar('\n') < 0) return "fputwc newline";
    if (putwc(L'X', stdout) != (wint_t)L'X') return "putwc";
    if (putchar('\n') < 0) return "putwc newline";
    if (fflush(stdout) != 0) return "output helper flush";
    return 0;
}

static const char *ucrt_wide_input_check(void) {
    static const char path[] = "/ext/ucrt-wide-input.txt";
    FILE *file = fopen(path, "w");
    if (!file) return "wide input create";
    if (fputs("alpha\nbeta\n", file) < 0) {
        fclose(file);
        return "wide input write";
    }
    if (fclose(file) != 0) return "wide input close";
    file = fopen(path, "r");
    if (!file) return "wide input open";
    wchar_t line[16];
    if (!fgetws(line, 16, file) || wcscmp(line, L"alpha\n") != 0) {
        fclose(file);
        return "fgetws alpha";
    }
    if (!fgetws(line, 16, file) || wcscmp(line, L"beta\n") != 0) {
        fclose(file);
        return "fgetws beta";
    }
    if (fgetws(line, 16, file) != 0) {
        fclose(file);
        return "fgetws eof";
    }
    rewind(file);
    if (fgetwc(file) != L'a') {
        fclose(file);
        return "fgetwc";
    }
    if (getwc(file) != L'l') {
        fclose(file);
        return "getwc";
    }
    if (getc(file) != 'p') {
        fclose(file);
        return "getc";
    }
    if (fgetc(file) != 'h') {
        fclose(file);
        return "fgetc";
    }
    if (fclose(file) != 0) return "wide input close read";
    return 0;
}

static const char *ucrt_utility_check(void) {
    if (strspn("abc123", "abc") != 3) return "strspn";
    if (strcspn("abc123", "123") != 3) return "strcspn";
    char *found = strpbrk("hello", "l");
    if (!found || *found != 'l') return "strpbrk";
    if (strpbrk("hello", "xyz") != 0) return "strpbrk absent";
    char tokens[] = "alpha,beta;gamma";
    if (strcmp(strtok(tokens, ",;"), "alpha") != 0) return "strtok first";
    if (strcmp(strtok(0, ",;"), "beta") != 0) return "strtok second";
    if (strcmp(strtok(0, ",;"), "gamma") != 0) return "strtok third";
    if (strtok(0, ",;") != 0) return "strtok end";
    if (strcmp(strerror(EINVAL), "Invalid argument") != 0)
        return "strerror";
    if (strcmp(strerror(9999), "Unknown error") != 0)
        return "strerror unknown";
    _set_errno(EINVAL);
    perror("ucrt utility perror");
    _set_errno(0);

    static const char path[] = "/ext/ucrt-utility.txt";
    FILE *file = fopen(path, "w+");
    if (!file) return "utility create";
    if (fputs("abcdef", file) < 0) {
        fclose(file);
        return "utility write";
    }
    rewind(file);
    if (fgetc(file) != 'a') {
        fclose(file);
        return "utility first character";
    }
    long long position = 0;
    if (fgetpos(file, &position) != 0) {
        fclose(file);
        return "fgetpos";
    }
    if (fgetc(file) != 'b') {
        fclose(file);
        return "utility second character";
    }
    if (fsetpos(file, &position) != 0) {
        fclose(file);
        return "fsetpos";
    }
    if (fgetc(file) != 'b') {
        fclose(file);
        return "fsetpos verification";
    }
    if (fclose(file) != 0) return "utility close";

    static const char old_path[] = "/ext/ucrt-utility-old.txt";
    static const char new_path[] = "/ext/ucrt-utility-new.txt";
    file = fopen(old_path, "w");
    if (!file) return "remove create";
    if (fputs("x", file) < 0) {
        fclose(file);
        return "remove write";
    }
    if (fclose(file) != 0) return "remove close";
    if (rename(old_path, new_path) != 0) return "rename";
    FILE *stale = fopen(old_path, "r");
    if (stale) {
        fclose(stale);
        return "rename old remains";
    }
    file = fopen(new_path, "r");
    if (!file) return "rename open";
    if (fclose(file) != 0) return "rename close";
    if (remove(new_path) != 0) return "remove";
    stale = fopen(new_path, "r");
    if (stale) {
        fclose(stale);
        return "remove remains";
    }

    unsigned char *memory = (unsigned char *)malloc(4);
    if (!memory) return "realloc malloc";
    memory[0] = 'a';
    memory[1] = 'b';
    memory[2] = 'c';
    memory[3] = 'd';
    memory = (unsigned char *)realloc(memory, 8);
    if (!memory || memory[0] != 'a' || memory[1] != 'b' ||
        memory[2] != 'c' || memory[3] != 'd')
        return "realloc grow";
    memory[4] = 'e';
    memory = (unsigned char *)realloc(memory, 2);
    if (!memory || memory[0] != 'a' || memory[1] != 'b')
        return "realloc shrink";
    void *realloc_zero = realloc(memory, 0);
    if (realloc_zero) {
        free(realloc_zero);
        return "realloc zero";
    }
    void *fresh = realloc(0, 16);
    if (!fresh) return "realloc null";
    free(fresh);
    srand(1);
    int first_random = rand();
    int second_random = rand();
    if (first_random < 0 || first_random > 32767 ||
        second_random < 0 || second_random > 32767)
        return "rand range";
    srand(1);
    if (rand() != first_random || rand() != second_random)
        return "srand repeat";
    char *duplicate = strdup("ucrt duplicate");
    if (!duplicate || strcmp(duplicate, "ucrt duplicate") != 0)
        return "strdup";
    free(duplicate);
    char *duplicate2 = _strdup("ucrt duplicate 2");
    if (!duplicate2 || strcmp(duplicate2, "ucrt duplicate 2") != 0)
        return "_strdup";
    free(duplicate2);
    return 0;
}

static const char *ucrt_runtime_check(void) {
    char *temp = getenv("TEMP");
    if (!temp || strcmp(temp, "/ext") != 0) return "getenv TEMP";
    if (getenv("UCRT_MISSING_ENV") != 0) return "getenv missing";
    if (!setlocale(LC_ALL, "C")) return "setlocale C";
    char *current = setlocale(LC_ALL, 0);
    if (!current || strcmp(current, "C") != 0) return "setlocale query";
    if (setlocale(LC_ALL, "zz_ZZ") != 0) return "setlocale unsupported";
    time_t now = 0;
    if (time(&now) != now || now < 1700000000) return "time";
    if (time(0) < 1700000000) return "time null";
    if (clock() < 0) return "clock";
    time_t known = (time_t)1700000000LL;
    struct tm *gm = gmtime(&known);
    if (!gm || gm->tm_year != 123 || gm->tm_mon != 10 ||
        gm->tm_mday != 14 || gm->tm_hour != 22 || gm->tm_min != 13 ||
        gm->tm_sec != 20 || gm->tm_wday != 2 || gm->tm_yday != 317 ||
        gm->tm_isdst != 0)
        return "gmtime";
    struct tm snapshot = *gm;
    char formatted[96];
    if (strftime(formatted, sizeof(formatted),
                 "%Y-%m-%d %H:%M:%S %a %A %b %B %j %w %u %z %Z %%",
                 &snapshot) == 0 ||
        strcmp(formatted,
               "2023-11-14 22:13:20 Tue Tuesday Nov November 318 2 2 +0000 UTC %") != 0)
        return "strftime";
    if (strftime(formatted, 4, "%Y-%m-%d", &snapshot) != 0)
        return "strftime small";
    if (strftime(formatted, sizeof(formatted), "%c", &snapshot) == 0 ||
        strcmp(formatted, "Tue Nov 14 22:13:20 2023") != 0)
        return "strftime c";
    char *asc = asctime(&snapshot);
    if (!asc || strcmp(asc, "Tue Nov 14 22:13:20 2023\n") != 0)
        return "asctime";
    char *ct = ctime(&known);
    if (!ct || strcmp(ct, "Tue Nov 14 22:13:20 2023\n") != 0)
        return "ctime";
    struct tm copy = snapshot;
    if (mktime(&copy) != known) return "mktime";
    struct tm *local = localtime(&known);
    if (!local || local->tm_year != 123 || local->tm_mon != 10 ||
        local->tm_mday != 14 || local->tm_hour != 22)
        return "localtime";
    if (difftime((time_t)1700000010LL, known) != 10.0)
        return "difftime";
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

    const char *wide_error = ucrt_wide_string_check();
    if (wide_error) return fail(wide_error);
    printf("ucrt features: wide strings\n");
    const char *wide_numeric_error = ucrt_wide_numeric_check();
    if (wide_numeric_error) return fail(wide_numeric_error);
    printf("ucrt features: wide numeric\n");
    const char *wide_helper_error = ucrt_wide_helper_check();
    if (wide_helper_error) return fail(wide_helper_error);
    printf("ucrt features: wide helpers\n");
    const char *multibyte_error = ucrt_multibyte_check();
    if (multibyte_error) return fail(multibyte_error);
    printf("ucrt features: multibyte\n");
    const char *wide_format_error = ucrt_wide_format_check();
    if (wide_format_error) return fail(wide_format_error);
    printf("ucrt features: wide format\n");
    const char *wide_stream_error = ucrt_wide_stream_check();
    if (wide_stream_error) return fail(wide_stream_error);
    printf("ucrt features: wide stream\n");
    const char *output_helper_error = ucrt_output_helper_check();
    if (output_helper_error) return fail(output_helper_error);
    printf("ucrt features: output helpers\n");
    const char *wide_input_error = ucrt_wide_input_check();
    if (wide_input_error) return fail(wide_input_error);
    printf("ucrt features: wide input\n");
    const char *utility_error = ucrt_utility_check();
    if (utility_error) return fail(utility_error);
    printf("ucrt features: utility\n");
    const char *runtime_error = ucrt_runtime_check();
    if (runtime_error) return fail(runtime_error);
    printf("ucrt features: env time locale\n");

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

    const char *float_error = ucrt_float_format_check();
    if (float_error) return fail(float_error);
    printf("ucrt features: float\n");

    const char *convert_error = ucrt_convert_check();
    if (convert_error) return fail(convert_error);
    printf("ucrt features: convert\n");

    const char *errno_error = ucrt_errno_check();
    if (errno_error) return fail(errno_error);
    printf("ucrt features: errno\n");

    const char *float_parse_error = ucrt_float_parse_check();
    if (float_parse_error) return fail(float_parse_error);
    printf("ucrt features: strtod\n");

    printf("ucrt features: PASS\n");
    return 0;
}
