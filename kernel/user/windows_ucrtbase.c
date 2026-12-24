/*
 * Guest ucrtbase.dll subset for the UCRT-based Windows console smoke.
 *
 * This DLL owns the small UCRT runtime pieces a program built against the
 * Windows Universal CRT needs before and after main(): argument and
 * environment access, the narrow stdio FILE shims, a bounded printf
 * formatter, heap allocation through kernel32, atexit and a few startup
 * hooks.  It deliberately does not link Microsoft's runtime, ntdll, or a
 * complete CRT.  The behavior is single-threaded, uses a process-global errno
 * compatible with the narrow UCRT subset, and remains locale-free.
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define UCRT_API __declspec(dllexport)
#define UCRT_NORETURN __attribute__((noreturn))

/* Required by the Windows C compiler/CRT convention when floating-point
 * arithmetic is present; no floating-point initialization is needed here. */
int _fltused = 0;

/* Successful imports are resolved by the guest PE loader from kernel32.dll. */
extern void *__cdecl GetProcessHeap(void);
extern void *__cdecl HeapAlloc(void *heap, uint32_t flags, uint64_t bytes);
extern int __cdecl HeapFree(void *heap, uint32_t flags, void *memory);
extern uint64_t __cdecl HeapSize(void *heap, uint32_t flags,
                                 const void *memory);
extern const char *__cdecl GetCommandLineA(void);
extern char *__cdecl GetEnvironmentStringsA(void);
extern int __cdecl FreeEnvironmentStringsA(char *environment);
extern void *__cdecl GetStdHandle(int32_t standard_handle);
extern int __cdecl WriteFile(void *handle, const void *buffer,
                             uint32_t bytes_to_write,
                             uint32_t *bytes_written, void *overlapped);
extern void *__cdecl CreateFileA(
    const char *path, uint32_t desired_access, uint32_t share_mode,
    void *security_attributes, uint32_t creation_disposition,
    uint32_t flags_and_attributes, void *template_file);
extern int __cdecl ReadFile(void *handle, void *buffer,
                            uint32_t bytes_to_read, uint32_t *bytes_read,
                            void *overlapped);
extern int __cdecl CloseHandle(void *handle);
extern int __cdecl SetFilePointerEx(void *handle, const int64_t *distance,
                                    int64_t *new_position,
                                    uint32_t move_method);
extern void __cdecl ExitProcess(uint32_t exit_code);
extern uint32_t __cdecl GetLastError(void);
extern void __cdecl GetSystemTimeAsFileTime(void *file_time);
extern uint64_t __cdecl GetTickCount64(void);
extern int __cdecl FileTimeToSystemTime(const void *file_time,
                                        void *system_time);
extern int __cdecl SystemTimeToFileTime(const void *system_time,
                                        void *file_time);
extern int __cdecl DeleteFileA(const char *path);
extern int __cdecl MoveFileA(const char *existing_path, const char *new_path);
extern int __cdecl RemoveDirectoryA(const char *path);

#define UCRT_ARG_STORAGE_MAX 64U
#define UCRT_ENV_STORAGE_MAX 64U
#define UCRT_ATEXIT_MAX 64U
#define UCRT_QUICK_EXIT_MAX 64U
#define UCRT_SIGNAL_MAX 32U
#define UCRT_FORMAT_WIDTH_MAX 4096
#define UCRT_FORMAT_PRECISION_MAX 4096
#define UCRT_FLOAT_PRECISION_MAX 128
#define UCRT_FLOAT_CONTENT_MAX 256
#define UCRT_FLOAT_DIGIT_MAX (UCRT_FLOAT_PRECISION_MAX + 2U)
#define UCRT_LONG_MAX 2147483647L
#define UCRT_LONG_MIN (-2147483647L - 1L)
#define UCRT_ULONG_MAX 4294967295UL
#define UCRT_LLONG_MAX 9223372036854775807LL
#define UCRT_LLONG_MIN (-9223372036854775807LL - 1LL)
#define UCRT_ULLONG_MAX 18446744073709551615ULL
#define UCRT_ENOENT 2
#define UCRT_EIO 5
#define UCRT_EBADF 9
#define UCRT_ENOMEM 12
#define UCRT_EACCES 13
#define UCRT_EEXIST 17
#define UCRT_EXDEV 18
#define UCRT_ENOTDIR 20
#define UCRT_EINVAL 22
#define UCRT_ENOSPC 28
#define UCRT_EROFS 30
#define UCRT_ERANGE 34
#define UCRT_ENAMETOOLONG 38
#define UCRT_EILSEQ 42
#define UCRT_FLT_MAX 3.4028234663852886e38F

#define UCRT_STREAM_MAGIC 0x55435254U
#define UCRT_STREAM_READ 1U
#define UCRT_STREAM_WRITE 2U
#define UCRT_GENERIC_READ 0x80000000U
#define UCRT_GENERIC_WRITE 0x40000000U
#define UCRT_CREATE_ALWAYS 2U
#define UCRT_OPEN_EXISTING 3U
#define UCRT_OPEN_ALWAYS 4U
#define UCRT_FILE_ATTRIBUTE_NORMAL 0x80U
#define UCRT_FILE_END 2U
#define UCRT_INVALID_HANDLE_VALUE ((void *)(intptr_t)-1)

enum {
    UCRT_STREAM_STDIN = 0,
    UCRT_STREAM_STDOUT = 1,
    UCRT_STREAM_STDERR = 2,
    UCRT_STREAM_FILE = 3,
};

typedef void (__cdecl *ucrt_void_fn)(void);
typedef int (__cdecl *ucrt_int_fn)(void);
typedef int (__cdecl *ucrt_compare_fn)(const void *, const void *);

typedef struct {
    uint32_t magic;
    uint32_t flags;
    uint32_t kind;
    uint32_t reserved;
    void *handle;
    int eof;
    int error;
} ucrt_stream_t;

typedef struct {
    void *handle;
    int failed;
    uint64_t total;
    char *buffer;
    size_t capacity;
    int buffer_mode;
    uint32_t chunk_limit;
    uint16_t *wide_buffer;
    size_t wide_capacity;
    int wide_mode;
} ucrt_writer_t;

/* ------------------------------------------------------------------ */
/* Process-wide state                                                  */
/* ------------------------------------------------------------------ */

static int ucrt_argc;
static char **ucrt_argv;
static int ucrt_args_ready;
static char ucrt_command_line[1024];
static char *ucrt_argv_storage[UCRT_ARG_STORAGE_MAX];

static char **ucrt_environ;
static int ucrt_environment_ready;
static char *ucrt_environment_storage[UCRT_ENV_STORAGE_MAX];

static uint16_t *ucrt_wide_argv_storage[1];
static uint16_t **ucrt_wide_argv = ucrt_wide_argv_storage;
static uint16_t *ucrt_wide_environment_storage[1];
static uint16_t **ucrt_wide_environment = ucrt_wide_environment_storage;

static int ucrt_errno_value;
static int ucrt_commode;
static uint32_t ucrt_rand_state = 1U;
static int ucrt_fmode;
static volatile int ucrt_app_type;
static int ucrt_new_mode;
static int ucrt_thread_locale_mode;
static void *ucrt_invalid_parameter_handler;
static void *volatile ucrt_math_error_handler;
static void *ucrt_signal_handlers[UCRT_SIGNAL_MAX];

static int ucrt_daylight;
static long ucrt_timezone;
static char ucrt_tzname_utc0[] = "UTC";
static char ucrt_tzname_utc1[] = "UTC";
static char *ucrt_tzname[2] = {ucrt_tzname_utc0, ucrt_tzname_utc1};

static ucrt_void_fn ucrt_atexit_handlers[UCRT_ATEXIT_MAX];
static uint32_t ucrt_atexit_count;
static ucrt_void_fn ucrt_quick_exit_handlers[UCRT_QUICK_EXIT_MAX];
static uint32_t ucrt_quick_exit_count;
static int ucrt_atexit_ran;

static ucrt_stream_t ucrt_streams[3] = {
    {.magic = UCRT_STREAM_MAGIC, .flags = UCRT_STREAM_READ,
     .kind = UCRT_STREAM_STDIN},
    {.magic = UCRT_STREAM_MAGIC, .flags = UCRT_STREAM_WRITE,
     .kind = UCRT_STREAM_STDOUT},
    {.magic = UCRT_STREAM_MAGIC, .flags = UCRT_STREAM_WRITE,
     .kind = UCRT_STREAM_STDERR},
};

/* ------------------------------------------------------------------ */
/* Narrow errno support                                                */
/* ------------------------------------------------------------------ */

static int ucrt_errno_from_win32(uint32_t error) {
    switch (error) {
    case 2U:
    case 3U:
    case 123U:
        return UCRT_ENOENT;
    case 5U:
        return UCRT_EACCES;
    case 6U:
        return UCRT_EBADF;
    case 8U:
        return UCRT_ENOMEM;
    case 17U:
        return UCRT_EXDEV;
    case 19U:
        return UCRT_EROFS;
    case 32U:
    case 33U:
        return UCRT_EACCES;
    case 80U:
    case 183U:
        return UCRT_EEXIST;
    case 87U:
        return UCRT_EINVAL;
    case 112U:
        return UCRT_ENOSPC;
    case 206U:
        return UCRT_ENAMETOOLONG;
    case 267U:
        return UCRT_ENOTDIR;
    default:
        return UCRT_EIO;
    }
}

static void ucrt_set_errno_from_last_error(void) {
    ucrt_errno_value = ucrt_errno_from_win32(GetLastError());
}

UCRT_API int *__cdecl _errno(void) {
    return &ucrt_errno_value;
}

UCRT_API int __cdecl _set_errno(int value) {
    ucrt_errno_value = value;
    return 0;
}

UCRT_API int __cdecl _get_errno(int *value) {
    if (!value) {
        ucrt_errno_value = UCRT_EINVAL;
        return UCRT_EINVAL;
    }
    *value = ucrt_errno_value;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Small internal helpers (no dependency on the exported functions)    */
/* ------------------------------------------------------------------ */

static void ucrt_copy(void *destination, const void *source, size_t size) {
    unsigned char *dst = (unsigned char *)destination;
    const unsigned char *src = (const unsigned char *)source;
    for (size_t i = 0; i < size; ++i) dst[i] = src[i];
}

static size_t ucrt_length(const char *text) {
    const char *cursor = text;
    while (*cursor) ++cursor;
    return (size_t)(cursor - text);
}

static size_t ucrt_bounded_length(const char *text, size_t limit) {
    size_t length = 0;
    while (length < limit && text[length]) ++length;
    return length;
}

static int ucrt_digit(int character) {
    return character >= '0' && character <= '9';
}

/* ------------------------------------------------------------------ */
/* Command line, environment, and wide-argv stubs                      */
/* ------------------------------------------------------------------ */

static void ucrt_initialize_arguments(void) {
    if (ucrt_args_ready) return;
    ucrt_args_ready = 1;
    const char *command = GetCommandLineA();
    uint32_t argc = 0;
    if (!command) {
        ucrt_argc = 0;
        ucrt_argv = ucrt_argv_storage;
        ucrt_argv_storage[0] = 0;
        return;
    }
    size_t length = ucrt_length(command);
    if (length >= sizeof(ucrt_command_line))
        length = sizeof(ucrt_command_line) - 1U;
    ucrt_copy(ucrt_command_line, command, length);
    ucrt_command_line[length] = 0;

    char *src = ucrt_command_line;
    char *dst = ucrt_command_line;
    while (*src && argc + 1U < UCRT_ARG_STORAGE_MAX) {
        while (*src == ' ' || *src == '\t') ++src;
        if (!*src) break;
        char *token = dst;
        if (*src == '"') {
            ++src;
            while (*src && *src != '"') *dst++ = *src++;
            if (*src == '"') ++src;
        } else {
            while (*src && *src != ' ' && *src != '\t')
                *dst++ = *src++;
        }
        while (*src == ' ' || *src == '\t') ++src;
        *dst++ = 0;
        ucrt_argv_storage[argc++] = token;
    }
    ucrt_argv_storage[argc] = 0;
    ucrt_argc = (int)argc;
    ucrt_argv = ucrt_argv_storage;
}

static void ucrt_initialize_environment(void) {
    if (ucrt_environment_ready) return;
    ucrt_environment_ready = 1;
    uint32_t count = 0;
    char *block = GetEnvironmentStringsA();
    if (block) {
        char *cursor = block;
        while (*cursor && count + 1U < UCRT_ENV_STORAGE_MAX) {
            ucrt_environment_storage[count++] = cursor;
            while (*cursor) ++cursor;
            ++cursor;
        }
    }
    ucrt_environment_storage[count] = 0;
    ucrt_environ = ucrt_environment_storage;
}

UCRT_API int *__cdecl __p___argc(void) {
    ucrt_initialize_arguments();
    return &ucrt_argc;
}

UCRT_API char ***__cdecl __p___argv(void) {
    ucrt_initialize_arguments();
    return &ucrt_argv;
}

UCRT_API uint16_t ***__cdecl __p___wargv(void) {
    return &ucrt_wide_argv;
}

UCRT_API char ***__cdecl __p__environ(void) {
    ucrt_initialize_environment();
    return &ucrt_environ;
}

UCRT_API uint16_t ***__cdecl __p__wenviron(void) {
    return &ucrt_wide_environment;
}

UCRT_API int __cdecl _configure_narrow_argv(int mode) {
    (void)mode;
    ucrt_initialize_arguments();
    return 0;
}

UCRT_API int __cdecl _configure_wide_argv(int mode) {
    (void)mode;
    return 0;
}

UCRT_API int __cdecl _initialize_narrow_environment(void) {
    ucrt_initialize_environment();
    return 0;
}

UCRT_API int __cdecl _initialize_wide_environment(void) {
    return 0;
}

UCRT_API char *__cdecl getenv(const char *name) {
    if (!name || !*name) return 0;
    ucrt_initialize_environment();
    size_t length = ucrt_length(name);
    for (uint32_t i = 0; i < UCRT_ENV_STORAGE_MAX &&
                         ucrt_environment_storage[i] != 0; ++i) {
        const char *entry = ucrt_environment_storage[i];
        size_t index = 0;
        while (index < length && entry[index] == name[index]) ++index;
        if (index == length && entry[index] == '=')
            return (char *)entry + index + 1U;
    }
    return 0;
}

UCRT_API int *__cdecl __p__commode(void) {
    return &ucrt_commode;
}

UCRT_API int *__cdecl __p__fmode(void) {
    return &ucrt_fmode;
}

UCRT_API int *__cdecl __daylight(void) {
    return &ucrt_daylight;
}

UCRT_API long *__cdecl __timezone(void) {
    return &ucrt_timezone;
}

UCRT_API char **__cdecl __tzname(void) {
    return ucrt_tzname;
}

UCRT_API void __cdecl _tzset(void) {
    /* The guest has no timezone database; keep the fixed UTC names. */
}

UCRT_API char *__cdecl setlocale(int category, const char *locale) {
    if (category < 0 || category > 5) return 0;
    if (!locale) return "C";
    if (locale[0] == 0 || (locale[0] == 'C' && locale[1] == 0))
        return "C";
    return 0;
}

typedef struct {
    uint32_t low;
    uint32_t high;
} ucrt_win32_filetime_t;

typedef struct {
    uint16_t year;
    uint16_t month;
    uint16_t day_of_week;
    uint16_t day;
    uint16_t hour;
    uint16_t minute;
    uint16_t second;
    uint16_t milliseconds;
} ucrt_system_time_t;

typedef struct {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
} ucrt_tm_t;

static int ucrt_time64_to_filetime(long long seconds,
                                   ucrt_win32_filetime_t *file_time) {
    if (!file_time || seconds < -11644473600LL) return -1;
    uint64_t ticks = (uint64_t)(seconds + 11644473600LL) * 10000000ULL;
    file_time->low = (uint32_t)ticks;
    file_time->high = (uint32_t)(ticks >> 32);
    return 0;
}

static long long ucrt_filetime_to_time64(
    const ucrt_win32_filetime_t *file_time) {
    uint64_t ticks = ((uint64_t)file_time->high << 32) | file_time->low;
    return (long long)(ticks / 10000000ULL) - 11644473600LL;
}

static int ucrt_is_leap_year(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int ucrt_day_of_year(int year, int month, int day) {
    static const int month_days[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    int total = day - 1;
    for (int index = 0; index < month - 1 && index < 12; ++index) {
        total += month_days[index];
        if (index == 1 && ucrt_is_leap_year(year)) ++total;
    }
    return total;
}

static int ucrt_tm_from_epoch(long long seconds, ucrt_tm_t *result) {
    ucrt_win32_filetime_t file_time;
    ucrt_system_time_t system_time;
    if (!result || ucrt_time64_to_filetime(seconds, &file_time) != 0)
        return -1;
    if (!FileTimeToSystemTime(&file_time, &system_time)) return -1;
    result->tm_sec = (int)system_time.second;
    result->tm_min = (int)system_time.minute;
    result->tm_hour = (int)system_time.hour;
    result->tm_mday = (int)system_time.day;
    result->tm_mon = (int)system_time.month - 1;
    result->tm_year = (int)system_time.year - 1900;
    result->tm_wday = (int)system_time.day_of_week;
    result->tm_yday = ucrt_day_of_year((int)system_time.year,
                                       (int)system_time.month,
                                       (int)system_time.day);
    result->tm_isdst = 0;
    return 0;
}

static long long ucrt_time64_now(void) {
    ucrt_win32_filetime_t file_time = {0, 0};
    GetSystemTimeAsFileTime(&file_time);
    uint64_t ticks = ((uint64_t)file_time.high << 32) | file_time.low;
    if (ticks < 116444736000000000ULL) return -1;
    return (long long)((ticks - 116444736000000000ULL) / 10000000ULL);
}

UCRT_API long long __cdecl _time64(long long *result) {
    long long value = ucrt_time64_now();
    if (value < 0) return -1;
    if (result) *result = value;
    return value;
}

UCRT_API long long __cdecl time(long long *result) {
    return _time64(result);
}

UCRT_API long __cdecl clock(void) {
    return (long)GetTickCount64();
}

static ucrt_tm_t ucrt_tm_utc_storage;

UCRT_API ucrt_tm_t *__cdecl _gmtime64(const long long *value) {
    if (!value) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    if (ucrt_tm_from_epoch(*value, &ucrt_tm_utc_storage) != 0) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    return &ucrt_tm_utc_storage;
}

UCRT_API ucrt_tm_t *__cdecl _localtime64(const long long *value) {
    /* The guest has no timezone database; local time is UTC. */
    return _gmtime64(value);
}

UCRT_API long long __cdecl _mktime64(ucrt_tm_t *value) {
    if (!value || value->tm_year < -1900 || value->tm_year > 8099 ||
        value->tm_mon < 0 || value->tm_mon > 11 ||
        value->tm_mday < 1 || value->tm_mday > 31 ||
        value->tm_hour < 0 || value->tm_hour > 23 ||
        value->tm_min < 0 || value->tm_min > 59 ||
        value->tm_sec < 0 || value->tm_sec > 59) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    ucrt_system_time_t system_time = {0};
    system_time.year = (uint16_t)(value->tm_year + 1900);
    system_time.month = (uint16_t)(value->tm_mon + 1);
    system_time.day = (uint16_t)value->tm_mday;
    system_time.hour = (uint16_t)value->tm_hour;
    system_time.minute = (uint16_t)value->tm_min;
    system_time.second = (uint16_t)value->tm_sec;
    ucrt_win32_filetime_t file_time;
    if (!SystemTimeToFileTime(&system_time, &file_time)) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    long long seconds = ucrt_filetime_to_time64(&file_time);
    (void)ucrt_tm_from_epoch(seconds, value);
    return seconds;
}

UCRT_API double __cdecl _difftime64(long long left, long long right) {
    return (double)left - (double)right;
}

UCRT_API ucrt_tm_t *__cdecl gmtime(const long long *value) {
    return _gmtime64(value);
}

UCRT_API ucrt_tm_t *__cdecl localtime(const long long *value) {
    return _localtime64(value);
}

UCRT_API long long __cdecl mktime(ucrt_tm_t *value) {
    return _mktime64(value);
}

UCRT_API double __cdecl difftime(long long left, long long right) {
    return _difftime64(left, right);
}

typedef struct {
    char *buffer;
    size_t capacity;
    size_t length;
    int overflow;
} ucrt_text_output_t;

static void ucrt_text_char(ucrt_text_output_t *output, char value) {
    if (output->length + 1U < output->capacity)
        output->buffer[output->length] = value;
    else
        output->overflow = 1;
    ++output->length;
}

static void ucrt_text_string(ucrt_text_output_t *output, const char *text) {
    while (*text) ucrt_text_char(output, *text++);
}

static void ucrt_text_number(ucrt_text_output_t *output, int value, int width,
                             int space_pad) {
    char digits[12];
    int count = 0;
    unsigned int number = value < 0 ? 0U : (unsigned int)value;
    do {
        digits[count++] = (char)('0' + (int)(number % 10U));
        number /= 10U;
    } while (number && count < (int)sizeof(digits));
    while (count < width && count < (int)sizeof(digits))
        digits[count++] = space_pad ? ' ' : '0';
    while (count > 0) ucrt_text_char(output, digits[--count]);
}

static const char *const ucrt_weekday_short[7] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};
static const char *const ucrt_weekday_long[7] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
    "Saturday"
};
static const char *const ucrt_month_short[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};
static const char *const ucrt_month_long[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

static void ucrt_strftime_process(ucrt_text_output_t *output,
                                  const char *format, const ucrt_tm_t *tm) {
    int month = tm->tm_mon;
    int weekday = tm->tm_wday;
    if (month < 0 || month > 11) month = 0;
    if (weekday < 0 || weekday > 6) weekday = 0;
    int year = tm->tm_year + 1900;
    int hour12 = tm->tm_hour % 12;
    if (hour12 <= 0) hour12 += 12;
    for (; *format; ++format) {
        if (*format != '%') {
            ucrt_text_char(output, *format);
            continue;
        }
        char spec = *++format;
        if (!spec) {
            ucrt_text_char(output, '%');
            break;
        }
        switch (spec) {
        case '%': ucrt_text_char(output, '%'); break;
        case 'Y': ucrt_text_number(output, year, 4, 0); break;
        case 'y': ucrt_text_number(output, (year % 100 + 100) % 100, 2, 0); break;
        case 'm': ucrt_text_number(output, month + 1, 2, 0); break;
        case 'd': ucrt_text_number(output, tm->tm_mday, 2, 0); break;
        case 'e': ucrt_text_number(output, tm->tm_mday, 2, 1); break;
        case 'H': ucrt_text_number(output, tm->tm_hour, 2, 0); break;
        case 'I': ucrt_text_number(output, hour12, 2, 0); break;
        case 'M': ucrt_text_number(output, tm->tm_min, 2, 0); break;
        case 'S': ucrt_text_number(output, tm->tm_sec, 2, 0); break;
        case 'p': ucrt_text_string(output, tm->tm_hour < 12 ? "AM" : "PM"); break;
        case 'a': ucrt_text_string(output, ucrt_weekday_short[weekday]); break;
        case 'A': ucrt_text_string(output, ucrt_weekday_long[weekday]); break;
        case 'b': ucrt_text_string(output, ucrt_month_short[month]); break;
        case 'B': ucrt_text_string(output, ucrt_month_long[month]); break;
        case 'j': ucrt_text_number(output, tm->tm_yday + 1, 3, 0); break;
        case 'w': ucrt_text_number(output, weekday, 1, 0); break;
        case 'u': ucrt_text_number(output, weekday == 0 ? 7 : weekday, 1, 0); break;
        case 'z': ucrt_text_string(output, "+0000"); break;
        case 'Z': ucrt_text_string(output, "UTC"); break;
        case 'n': ucrt_text_char(output, '\n'); break;
        case 't': ucrt_text_char(output, '\t'); break;
        case 'c':
            ucrt_strftime_process(output, "%a %b %e %H:%M:%S %Y", tm);
            break;
        case 'D':
        case 'x':
            ucrt_strftime_process(output, "%m/%d/%y", tm);
            break;
        case 'F':
            ucrt_strftime_process(output, "%Y-%m-%d", tm);
            break;
        case 'R':
            ucrt_strftime_process(output, "%H:%M", tm);
            break;
        case 'T':
        case 'X':
            ucrt_strftime_process(output, "%H:%M:%S", tm);
            break;
        default:
            ucrt_text_char(output, '%');
            ucrt_text_char(output, spec);
            break;
        }
    }
}

UCRT_API size_t __cdecl strftime(char *buffer, size_t capacity,
                                 const char *format, const ucrt_tm_t *tm) {
    if (!buffer || !format || !tm) return 0;
    ucrt_text_output_t output = {buffer, capacity, 0, 0};
    ucrt_strftime_process(&output, format, tm);
    if (output.overflow) return 0;
    if (capacity) buffer[output.length] = 0;
    return output.length;
}

static char ucrt_asctime_buffer[32];
static char ucrt_ctime_buffer[32];

static char *ucrt_format_asctime(const ucrt_tm_t *tm, char *buffer) {
    ucrt_text_output_t output = {buffer, 32, 0, 0};
    ucrt_strftime_process(&output, "%a %b %e %H:%M:%S %Y", tm);
    ucrt_text_char(&output, '\n');
    if (output.overflow) return 0;
    buffer[output.length] = 0;
    return buffer;
}

UCRT_API char *__cdecl asctime(const ucrt_tm_t *tm) {
    if (!tm) return 0;
    return ucrt_format_asctime(tm, ucrt_asctime_buffer);
}

UCRT_API char *__cdecl _ctime64(const long long *value) {
    if (!value) return 0;
    ucrt_tm_t *tm = _gmtime64(value);
    if (!tm) return 0;
    return ucrt_format_asctime(tm, ucrt_ctime_buffer);
}

UCRT_API char *__cdecl ctime(const long long *value) {
    return _ctime64(value);
}

/* ------------------------------------------------------------------ */
/* Startup and handler state                                           */
/* ------------------------------------------------------------------ */

UCRT_API void __cdecl _set_app_type(int type) {
    ucrt_app_type = type;
}

UCRT_API int __cdecl _set_new_mode(int mode) {
    int previous = ucrt_new_mode;
    ucrt_new_mode = mode;
    return previous;
}

UCRT_API void __cdecl __setusermatherr(void *handler) {
    ucrt_math_error_handler = handler;
}

UCRT_API void *__cdecl _set_invalid_parameter_handler(void *handler) {
    void *previous = ucrt_invalid_parameter_handler;
    ucrt_invalid_parameter_handler = handler;
    return previous;
}

UCRT_API int __cdecl _configthreadlocale(int flag) {
    int previous = ucrt_thread_locale_mode;
    ucrt_thread_locale_mode = flag;
    return previous;
}

/* The C-locale/ASCII-only subset reports the ACP-less default code page and a
 * one-byte multibyte character set.  Wide CRT headers import these helpers
 * when their conversion paths are used. */
UCRT_API int __cdecl ___lc_codepage_func(void) {
    return 0;
}

UCRT_API int __cdecl ___mb_cur_max_func(void) {
    return 1;
}

UCRT_API void *__cdecl signal(int signal_number, void *handler) {
    if (signal_number < 0 || signal_number >= (int)UCRT_SIGNAL_MAX)
        return (void *)(intptr_t)-1;
    void *previous = ucrt_signal_handlers[signal_number];
    ucrt_signal_handlers[signal_number] = handler;
    return previous;
}

/* ------------------------------------------------------------------ */
/* Heap and primitive string functions                                 */
/* ------------------------------------------------------------------ */

UCRT_API void *__cdecl malloc(size_t size) {
    void *heap = GetProcessHeap();
    if (!heap) {
        ucrt_errno_value = UCRT_ENOMEM;
        return 0;
    }
    if (size == 0) size = 1;
    void *result = HeapAlloc(heap, 0, (uint64_t)size);
    if (!result) ucrt_errno_value = UCRT_ENOMEM;
    return result;
}

UCRT_API void __cdecl free(void *memory) {
    if (!memory) return;
    (void)HeapFree(GetProcessHeap(), 0, memory);
}

UCRT_API void *__cdecl realloc(void *memory, size_t size) {
    if (!memory) return malloc(size);
    if (size == 0) {
        free(memory);
        return 0;
    }
    void *heap = GetProcessHeap();
    if (!heap) {
        ucrt_errno_value = UCRT_ENOMEM;
        return 0;
    }
    uint64_t old_size = HeapSize(heap, 0, memory);
    if (old_size == UINT64_MAX) {
        ucrt_errno_value = UCRT_ENOMEM;
        return 0;
    }
    void *result = HeapAlloc(heap, 0, (uint64_t)size);
    if (!result) {
        ucrt_errno_value = UCRT_ENOMEM;
        return 0;
    }
    size_t copy = old_size < (uint64_t)size ? (size_t)old_size : size;
    const unsigned char *source = (const unsigned char *)memory;
    unsigned char *destination = (unsigned char *)result;
    for (size_t i = 0; i < copy; ++i) destination[i] = source[i];
    (void)HeapFree(heap, 0, memory);
    return result;
}

UCRT_API void *__cdecl calloc(size_t count, size_t size) {
    if (size != 0 && count > (size_t)-1 / size) {
        ucrt_errno_value = UCRT_ENOMEM;
        return 0;
    }
    uint64_t total = (uint64_t)count * (uint64_t)size;
    if (total == 0) total = 1;
    void *heap = GetProcessHeap();
    if (!heap) {
        ucrt_errno_value = UCRT_ENOMEM;
        return 0;
    }
    void *result = HeapAlloc(heap, 8U /* HEAP_ZERO_MEMORY */, total);
    if (!result) ucrt_errno_value = UCRT_ENOMEM;
    return result;
}

UCRT_API void __cdecl srand(unsigned int seed) {
    ucrt_rand_state = seed;
}

UCRT_API int __cdecl rand(void) {
    ucrt_rand_state = ucrt_rand_state * 214013U + 2531011U;
    return (int)((ucrt_rand_state >> 16) & 0x7FFFU);
}

UCRT_API void *__cdecl memcpy(void *destination, const void *source,
                              size_t size) {
    ucrt_copy(destination, source, size);
    return destination;
}

UCRT_API size_t __cdecl strlen(const char *text) {
    return ucrt_length(text);
}

UCRT_API int __cdecl strncmp(const char *left, const char *right,
                             size_t count) {
    while (count && *left && *left == *right) {
        ++left;
        ++right;
        --count;
    }
    if (!count) return 0;
    return (int)(unsigned char)*left - (int)(unsigned char)*right;
}

UCRT_API void *__cdecl memmove(void *destination, const void *source,
                               size_t size) {
    unsigned char *dst = (unsigned char *)destination;
    const unsigned char *src = (const unsigned char *)source;
    if ((uintptr_t)dst < (uintptr_t)src) {
        for (size_t i = 0; i < size; ++i) dst[i] = src[i];
    } else if ((uintptr_t)dst > (uintptr_t)src) {
        for (size_t i = size; i > 0; --i) dst[i - 1] = src[i - 1];
    }
    return destination;
}

UCRT_API void *__cdecl memset(void *destination, int value, size_t size) {
    unsigned char *dst = (unsigned char *)destination;
    unsigned char byte = (unsigned char)value;
    for (size_t i = 0; i < size; ++i) dst[i] = byte;
    return destination;
}

UCRT_API int __cdecl memcmp(const void *left, const void *right,
                            size_t size) {
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    for (size_t i = 0; i < size; ++i) {
        if (a[i] != b[i])
            return (int)a[i] - (int)b[i];
    }
    return 0;
}

UCRT_API void *__cdecl memchr(const void *memory, int value, size_t size) {
    const unsigned char *bytes = (const unsigned char *)memory;
    unsigned char wanted = (unsigned char)value;
    for (size_t i = 0; i < size; ++i) {
        if (bytes[i] == wanted) return (void *)(bytes + i);
    }
    return 0;
}

UCRT_API int __cdecl strcmp(const char *left, const char *right) {
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return (int)*a - (int)*b;
}

UCRT_API char *__cdecl strcpy(char *destination, const char *source) {
    char *write = destination;
    while ((*write++ = *source++) != 0) {}
    return destination;
}

UCRT_API char *__cdecl strncpy(char *destination, const char *source,
                               size_t count) {
    size_t index = 0;
    while (index < count && source[index]) {
        destination[index] = source[index];
        ++index;
    }
    while (index < count) destination[index++] = 0;
    return destination;
}

UCRT_API char *__cdecl strcat(char *destination, const char *source) {
    char *write = destination;
    while (*write) ++write;
    while ((*write++ = *source++) != 0) {}
    return destination;
}

UCRT_API char *__cdecl strncat(char *destination, const char *source,
                               size_t count) {
    char *write = destination;
    while (*write) ++write;
    size_t index = 0;
    while (index < count && source[index]) {
        write[index] = source[index];
        ++index;
    }
    write[index] = 0;
    return destination;
}

UCRT_API char *__cdecl strchr(const char *text, int value) {
    char wanted = (char)value;
    for (;; ++text) {
        if (*text == wanted) return (char *)text;
        if (!*text) return 0;
    }
}

UCRT_API char *__cdecl strrchr(const char *text, int value) {
    char wanted = (char)value;
    const char *found = 0;
    for (;; ++text) {
        if (*text == wanted) found = text;
        if (!*text) break;
    }
    return (char *)found;
}

UCRT_API char *__cdecl strstr(const char *text, const char *needle) {
    if (!*needle) return (char *)text;
    for (; *text; ++text) {
        const char *a = text;
        const char *b = needle;
        while (*a && *b && *a == *b) {
            ++a;
            ++b;
        }
        if (!*b) return (char *)text;
    }
    return 0;
}

UCRT_API size_t __cdecl strnlen(const char *text, size_t maximum) {
    size_t length = 0;
    while (length < maximum && text[length]) ++length;
    return length;
}

UCRT_API char *__cdecl _strdup(const char *text) {
    if (!text) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    size_t length = ucrt_length(text);
    char *copy = (char *)malloc(length + 1U);
    if (!copy) return 0;
    for (size_t i = 0; i <= length; ++i) copy[i] = text[i];
    return copy;
}

UCRT_API char *__cdecl strdup(const char *text) {
    return _strdup(text);
}

static int ucrt_byte_in_set(unsigned char value, const char *set) {
    while (*set) {
        if ((unsigned char)*set == value) return 1;
        ++set;
    }
    return 0;
}

UCRT_API size_t __cdecl strspn(const char *text, const char *set) {
    size_t count = 0;
    while (text[count] && ucrt_byte_in_set((unsigned char)text[count], set))
        ++count;
    return count;
}

UCRT_API size_t __cdecl strcspn(const char *text, const char *set) {
    size_t count = 0;
    while (text[count] && !ucrt_byte_in_set((unsigned char)text[count], set))
        ++count;
    return count;
}

UCRT_API char *__cdecl strpbrk(const char *text, const char *set) {
    while (*text) {
        if (ucrt_byte_in_set((unsigned char)*text, set))
            return (char *)text;
        ++text;
    }
    return 0;
}

static char *ucrt_strtok_next;

UCRT_API char *__cdecl strtok(char *text, const char *delimiters) {
    char *cursor = text ? text : ucrt_strtok_next;
    if (!cursor) return 0;
    while (*cursor && ucrt_byte_in_set((unsigned char)*cursor, delimiters))
        ++cursor;
    if (!*cursor) {
        ucrt_strtok_next = 0;
        return 0;
    }
    char *token = cursor;
    while (*cursor && !ucrt_byte_in_set((unsigned char)*cursor, delimiters))
        ++cursor;
    if (*cursor) {
        *cursor++ = 0;
        ucrt_strtok_next = cursor;
    } else {
        ucrt_strtok_next = 0;
    }
    return token;
}

UCRT_API char *__cdecl strerror(int error) {
    switch (error) {
    case 0: return "No error";
    case UCRT_ENOENT: return "No such file or directory";
    case UCRT_EIO: return "Input/output error";
    case UCRT_EBADF: return "Bad file descriptor";
    case UCRT_ENOMEM: return "Cannot allocate memory";
    case UCRT_EACCES: return "Permission denied";
    case UCRT_EEXIST: return "File exists";
    case UCRT_EXDEV: return "Invalid cross-device link";
    case UCRT_ENOTDIR: return "Not a directory";
    case UCRT_EINVAL: return "Invalid argument";
    case UCRT_ENOSPC: return "No space left on device";
    case UCRT_EROFS: return "Read-only file system";
    case UCRT_ERANGE: return "Numerical result out of range";
    case UCRT_ENAMETOOLONG: return "File name too long";
    case UCRT_EILSEQ: return "Illegal byte sequence";
    default: return "Unknown error";
    }
}

/* ------------------------------------------------------------------ */
/* Wide-character strings and memory                                   */
/* ------------------------------------------------------------------ */

_Static_assert(sizeof(wchar_t) == 2, "UCRT expects a 16-bit wchar_t");

static unsigned short ucrt_wide_lower(unsigned short value) {
    return value >= (unsigned short)'A' && value <= (unsigned short)'Z'
        ? (unsigned short)(value + ((unsigned short)'a' - (unsigned short)'A'))
        : value;
}

static int ucrt_wide_in_set(wchar_t value, const wchar_t *set) {
    while (*set) {
        if (*set == value) return 1;
        ++set;
    }
    return 0;
}

UCRT_API size_t __cdecl wcslen(const wchar_t *text) {
    size_t length = 0;
    while (text[length]) ++length;
    return length;
}

UCRT_API size_t __cdecl wcsnlen(const wchar_t *text, size_t maximum) {
    size_t length = 0;
    while (length < maximum && text[length]) ++length;
    return length;
}

UCRT_API wchar_t *__cdecl wcscpy(wchar_t *destination,
                                  const wchar_t *source) {
    wchar_t *write = destination;
    while ((*write++ = *source++) != 0) {}
    return destination;
}

UCRT_API wchar_t *__cdecl wcsncpy(wchar_t *destination,
                                   const wchar_t *source, size_t count) {
    size_t index = 0;
    while (index < count && source[index]) {
        destination[index] = source[index];
        ++index;
    }
    while (index < count) destination[index++] = 0;
    return destination;
}

UCRT_API wchar_t *__cdecl wcscat(wchar_t *destination,
                                  const wchar_t *source) {
    wchar_t *write = destination;
    while (*write) ++write;
    while ((*write++ = *source++) != 0) {}
    return destination;
}

UCRT_API wchar_t *__cdecl wcsncat(wchar_t *destination,
                                   const wchar_t *source, size_t count) {
    wchar_t *write = destination;
    while (*write) ++write;
    size_t index = 0;
    while (index < count && source[index]) {
        write[index] = source[index];
        ++index;
    }
    write[index] = 0;
    return destination;
}

UCRT_API int __cdecl wcscmp(const wchar_t *left, const wchar_t *right) {
    while (*left && *left == *right) {
        ++left;
        ++right;
    }
    return (int)(unsigned short)*left - (int)(unsigned short)*right;
}

UCRT_API int __cdecl wcsncmp(const wchar_t *left, const wchar_t *right,
                              size_t count) {
    while (count && *left && *left == *right) {
        ++left;
        ++right;
        --count;
    }
    if (!count) return 0;
    return (int)(unsigned short)*left - (int)(unsigned short)*right;
}

UCRT_API wchar_t *__cdecl wcschr(const wchar_t *text, wchar_t value) {
    for (;; ++text) {
        if (*text == value) return (wchar_t *)text;
        if (!*text) return 0;
    }
}

UCRT_API wchar_t *__cdecl wcsrchr(const wchar_t *text, wchar_t value) {
    const wchar_t *found = 0;
    for (;; ++text) {
        if (*text == value) found = text;
        if (!*text) break;
    }
    return (wchar_t *)found;
}

UCRT_API wchar_t *__cdecl wcsstr(const wchar_t *text,
                                  const wchar_t *needle) {
    if (!*needle) return (wchar_t *)text;
    for (; *text; ++text) {
        const wchar_t *a = text;
        const wchar_t *b = needle;
        while (*a && *b && *a == *b) {
            ++a;
            ++b;
        }
        if (!*b) return (wchar_t *)text;
    }
    return 0;
}

UCRT_API size_t __cdecl wcsspn(const wchar_t *text,
                                const wchar_t *accept) {
    size_t length = 0;
    while (text[length] && ucrt_wide_in_set(text[length], accept)) ++length;
    return length;
}

UCRT_API size_t __cdecl wcscspn(const wchar_t *text,
                                 const wchar_t *reject) {
    size_t length = 0;
    while (text[length] && !ucrt_wide_in_set(text[length], reject)) ++length;
    return length;
}

UCRT_API int __cdecl _wcsicmp(const wchar_t *left,
                               const wchar_t *right) {
    for (;;) {
        unsigned short a = ucrt_wide_lower((unsigned short)*left);
        unsigned short b = ucrt_wide_lower((unsigned short)*right);
        if (a != b || !a)
            return (int)a - (int)b;
        ++left;
        ++right;
    }
}

UCRT_API int __cdecl _wcsnicmp(const wchar_t *left, const wchar_t *right,
                                size_t count) {
    while (count) {
        unsigned short a = ucrt_wide_lower((unsigned short)*left);
        unsigned short b = ucrt_wide_lower((unsigned short)*right);
        if (a != b || !a)
            return (int)a - (int)b;
        ++left;
        ++right;
        --count;
    }
    return 0;
}

UCRT_API wchar_t *__cdecl wmemcpy(wchar_t *destination,
                                   const wchar_t *source, size_t count) {
    for (size_t index = 0; index < count; ++index)
        destination[index] = source[index];
    return destination;
}

UCRT_API wchar_t *__cdecl wmemmove(wchar_t *destination,
                                    const wchar_t *source, size_t count) {
    if ((uintptr_t)destination < (uintptr_t)source) {
        for (size_t index = 0; index < count; ++index)
            destination[index] = source[index];
    } else if ((uintptr_t)destination > (uintptr_t)source) {
        for (size_t index = count; index > 0; --index)
            destination[index - 1U] = source[index - 1U];
    }
    return destination;
}

UCRT_API wchar_t *__cdecl wmemset(wchar_t *destination, wchar_t value,
                                   size_t count) {
    for (size_t index = 0; index < count; ++index)
        destination[index] = value;
    return destination;
}

UCRT_API int __cdecl wmemcmp(const wchar_t *left, const wchar_t *right,
                              size_t count) {
    for (size_t index = 0; index < count; ++index) {
        if (left[index] != right[index])
            return (int)(unsigned short)left[index] -
                (int)(unsigned short)right[index];
    }
    return 0;
}

UCRT_API wchar_t *__cdecl wmemchr(const wchar_t *memory, wchar_t value,
                                   size_t count) {
    for (size_t index = 0; index < count; ++index) {
        if (memory[index] == value)
            return (wchar_t *)(memory + index);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Initializer arrays and exit                                         */
/* ------------------------------------------------------------------ */

UCRT_API void __cdecl _initterm(ucrt_void_fn *first, ucrt_void_fn *last) {
    if (!first || !last) return;
    for (ucrt_void_fn *cursor = first; cursor < last; ++cursor) {
        if (*cursor) (*cursor)();
    }
}

UCRT_API int __cdecl _initterm_e(ucrt_int_fn *first, ucrt_int_fn *last) {
    if (!first || !last) return 0;
    for (ucrt_int_fn *cursor = first; cursor < last; ++cursor) {
        if (*cursor) {
            int result = (*cursor)();
            if (result) return result;
        }
    }
    return 0;
}

UCRT_API int __cdecl _crt_atexit(ucrt_void_fn function) {
    if (!function || ucrt_atexit_count >= UCRT_ATEXIT_MAX) return -1;
    ucrt_atexit_handlers[ucrt_atexit_count++] = function;
    return 0;
}

UCRT_API int __cdecl _crt_at_quick_exit(ucrt_void_fn function) {
    if (!function || ucrt_quick_exit_count >= UCRT_QUICK_EXIT_MAX) return -1;
    ucrt_quick_exit_handlers[ucrt_quick_exit_count++] = function;
    return 0;
}

static void ucrt_run_atexit(void) {
    if (ucrt_atexit_ran) return;
    ucrt_atexit_ran = 1;
    while (ucrt_atexit_count) {
        ucrt_void_fn function = ucrt_atexit_handlers[--ucrt_atexit_count];
        if (function) function();
    }
}

UCRT_API void __cdecl _cexit(void) {
    ucrt_run_atexit();
}

UCRT_API UCRT_NORETURN void __cdecl _exit(int status) {
    ExitProcess((uint32_t)status);
    __builtin_unreachable();
}

UCRT_API UCRT_NORETURN void __cdecl exit(int status) {
    ucrt_run_atexit();
    ExitProcess((uint32_t)status);
    __builtin_unreachable();
}

UCRT_API UCRT_NORETURN void __cdecl abort(void) {
    ExitProcess(3U);
    __builtin_unreachable();
}

/* ------------------------------------------------------------------ */
/* Narrow stdio stream storage                                         */
/* ------------------------------------------------------------------ */

UCRT_API void *__cdecl __acrt_iob_func(unsigned index) {
    if (index >= 3U) return 0;
    return (void *)&ucrt_streams[index];
}

static int ucrt_stream_is_standard(void *stream) {
    uintptr_t address = (uintptr_t)stream;
    uintptr_t first = (uintptr_t)&ucrt_streams[0];
    uintptr_t last = (uintptr_t)&ucrt_streams[3];
    if (address < first || address >= last) return 0;
    return (address - first) % sizeof(ucrt_streams[0]) == 0;
}

static ucrt_stream_t *ucrt_stream_resolve(void *stream) {
    if (!stream) return 0;
    if (ucrt_stream_is_standard(stream)) return (ucrt_stream_t *)stream;
    ucrt_stream_t *candidate = (ucrt_stream_t *)stream;
    if (candidate->magic != UCRT_STREAM_MAGIC) return 0;
    return candidate;
}

static void *ucrt_stream_handle(ucrt_stream_t *stream) {
    if (!stream) return 0;
    if (!stream->handle) {
        if (stream->kind == UCRT_STREAM_STDIN)
            stream->handle = GetStdHandle(-10);
        else if (stream->kind == UCRT_STREAM_STDOUT)
            stream->handle = GetStdHandle(-11);
        else if (stream->kind == UCRT_STREAM_STDERR)
            stream->handle = GetStdHandle(-12);
    }
    return stream->handle;
}

static void ucrt_zero_memory(void *destination, size_t size) {
    unsigned char *bytes = (unsigned char *)destination;
    for (size_t i = 0; i < size; ++i) bytes[i] = 0;
}

static ucrt_stream_t *ucrt_allocate_file_stream(void) {
    ucrt_stream_t *stream = (ucrt_stream_t *)HeapAlloc(
        GetProcessHeap(), 0, sizeof(*stream));
    if (!stream) return 0;
    ucrt_zero_memory(stream, sizeof(*stream));
    stream->magic = UCRT_STREAM_MAGIC;
    stream->kind = UCRT_STREAM_FILE;
    return stream;
}

static void ucrt_writer_init(ucrt_writer_t *writer, ucrt_stream_t *stream) {
    writer->handle = 0;
    writer->failed = 1;
    writer->total = 0;
    writer->buffer = 0;
    writer->capacity = 0;
    writer->buffer_mode = 0;
    writer->chunk_limit = 0;
    writer->wide_buffer = 0;
    writer->wide_capacity = 0;
    writer->wide_mode = 0;
    if (!stream || !(stream->flags & UCRT_STREAM_WRITE)) {
        ucrt_errno_value = UCRT_EBADF;
        return;
    }
    void *handle = ucrt_stream_handle(stream);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_errno_value = UCRT_EBADF;
        return;
    }
    writer->handle = handle;
    writer->failed = 0;
    writer->chunk_limit =
        stream->kind == UCRT_STREAM_FILE ? 65536U : 255U;
}

static void ucrt_writer_init_buffer(ucrt_writer_t *writer, char *buffer,
                                    size_t capacity) {
    writer->handle = 0;
    writer->failed = 0;
    writer->total = 0;
    writer->buffer = buffer;
    writer->capacity = capacity;
    writer->buffer_mode = 1;
    writer->chunk_limit = 0;
    writer->wide_buffer = 0;
    writer->wide_capacity = 0;
    writer->wide_mode = 0;
    if (capacity != 0 && !buffer) {
        writer->failed = 1;
        ucrt_errno_value = UCRT_EINVAL;
    }
}

static void ucrt_writer_init_wide_buffer(ucrt_writer_t *writer,
                                         uint16_t *buffer, size_t capacity) {
    writer->handle = 0;
    writer->failed = 0;
    writer->total = 0;
    writer->buffer = 0;
    writer->capacity = 0;
    writer->buffer_mode = 0;
    writer->chunk_limit = 0;
    writer->wide_buffer = buffer;
    writer->wide_capacity = capacity;
    writer->wide_mode = 1;
    if (capacity != 0 && !buffer) {
        writer->failed = 1;
        ucrt_errno_value = UCRT_EINVAL;
    }
}

static void ucrt_writer_init_wide_stream(ucrt_writer_t *writer,
                                         ucrt_stream_t *stream) {
    ucrt_writer_init(writer, stream);
    if (!writer->failed) writer->wide_mode = 2;
}

static void ucrt_writer_write(ucrt_writer_t *writer, const char *data,
                              size_t size) {
    if (!writer || writer->failed || !size) return;
    if (writer->wide_mode == 1) {
        if (writer->wide_buffer && writer->wide_capacity > 0) {
            uint64_t limit = (uint64_t)writer->wide_capacity - 1U;
            uint64_t used = writer->total < limit ? writer->total : limit;
            uint64_t room = limit - used;
            uint64_t copy = (uint64_t)size < room ? (uint64_t)size : room;
            for (uint64_t i = 0; i < copy; ++i)
                writer->wide_buffer[used + i] =
                    (uint16_t)(unsigned char)data[i];
        }
        writer->total += (uint64_t)size;
        return;
    }
    if (writer->buffer_mode) {
        if (writer->buffer && writer->capacity > 0) {
            uint64_t limit = (uint64_t)writer->capacity - 1U;
            uint64_t used = writer->total < limit ? writer->total : limit;
            uint64_t room = limit - used;
            uint64_t copy = (uint64_t)size < room ? (uint64_t)size : room;
            if (copy) ucrt_copy(writer->buffer + used, data, (size_t)copy);
        }
        writer->total += (uint64_t)size;
        return;
    }
    if (!writer->chunk_limit) {
        writer->failed = 1;
        ucrt_errno_value = UCRT_EIO;
        return;
    }
    uint64_t offset = 0;
    while (offset < size) {
        uint64_t remaining = size - offset;
        uint32_t chunk = remaining > writer->chunk_limit
            ? writer->chunk_limit : (uint32_t)remaining;
        uint32_t written = 0;
        if (!WriteFile(writer->handle, data + offset, chunk, &written, 0) ||
            written != chunk) {
            ucrt_set_errno_from_last_error();
            writer->failed = 1;
            return;
        }
        writer->total += written;
        offset += written;
    }
}

static void ucrt_writer_write_wide(ucrt_writer_t *writer,
                                   const uint16_t *data, size_t size) {
    if (!writer || writer->failed || !size) return;
    if (writer->wide_mode == 2) {
        char bytes[256];
        size_t used = 0;
        for (size_t i = 0; i < size; ++i) {
            uint16_t code = data[i];
            bytes[used++] = code < 0x80U ? (char)code : '?';
            if (used == sizeof(bytes)) {
                ucrt_writer_write(writer, bytes, used);
                used = 0;
                if (writer->failed) return;
            }
        }
        if (used) ucrt_writer_write(writer, bytes, used);
        return;
    }
    if (writer->wide_mode != 1) {
        writer->failed = 1;
        ucrt_errno_value = UCRT_EINVAL;
        return;
    }
    if (writer->wide_buffer && writer->wide_capacity > 0) {
        uint64_t limit = (uint64_t)writer->wide_capacity - 1U;
        uint64_t used = writer->total < limit ? writer->total : limit;
        uint64_t room = limit - used;
        uint64_t copy = (uint64_t)size < room ? (uint64_t)size : room;
        for (uint64_t i = 0; i < copy; ++i)
            writer->wide_buffer[used + i] = data[i];
    }
    writer->total += (uint64_t)size;
}

static void ucrt_writer_repeat(ucrt_writer_t *writer, char value, int count) {
    char buffer[32];
    for (uint32_t i = 0; i < sizeof(buffer); ++i) buffer[i] = value;
    while (count > 0) {
        int chunk = count > (int)sizeof(buffer) ? (int)sizeof(buffer) : count;
        ucrt_writer_write(writer, buffer, (size_t)chunk);
        count -= chunk;
        if (writer->failed) return;
    }
}

static int ucrt_parse_file_mode(const char *mode, uint32_t *access,
                                uint32_t *disposition, int *append,
                                uint32_t *flags) {
    if (!mode || !mode[0] || !access || !disposition || !append || !flags)
        return -1;
    char base = mode[0];
    int plus = 0;
    if (base != 'r' && base != 'w' && base != 'a') return -1;
    for (const char *cursor = mode + 1; *cursor; ++cursor) {
        if (*cursor == '+') {
            if (plus) return -1;
            plus = 1;
        } else if (*cursor != 'b' && *cursor != 't') {
            return -1;
        }
    }
    int readable = 0;
    int writable = 0;
    *append = 0;
    if (base == 'r') {
        readable = 1;
        writable = plus;
        *disposition = UCRT_OPEN_EXISTING;
    } else if (base == 'w') {
        writable = 1;
        readable = plus;
        *disposition = UCRT_CREATE_ALWAYS;
    } else {
        writable = 1;
        readable = plus;
        *append = 1;
        *disposition = UCRT_OPEN_ALWAYS;
    }
    *access = (readable ? UCRT_GENERIC_READ : 0U) |
              (writable ? UCRT_GENERIC_WRITE : 0U);
    *flags = (readable ? UCRT_STREAM_READ : 0U) |
             (writable ? UCRT_STREAM_WRITE : 0U);
    return 0;
}

UCRT_API int __cdecl fflush(void *stream) {
    if (!stream) return 0;
    if (!ucrt_stream_resolve(stream)) {
        ucrt_errno_value = UCRT_EBADF;
        return -1;
    }
    return 0;
}

UCRT_API int __cdecl setvbuf(void *stream, char *buffer, int mode,
                             size_t size) {
    (void)stream;
    (void)buffer;
    (void)mode;
    (void)size;
    return 0;
}

UCRT_API size_t __cdecl fwrite(const void *data, size_t size, size_t count,
                               void *stream) {
    if (size != 0 && count > (size_t)-1 / size) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    uint64_t total = (uint64_t)size * (uint64_t)count;
    if (!total) return count;
    if (!data) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_WRITE)) {
        ucrt_errno_value = UCRT_EBADF;
        return 0;
    }
    ucrt_writer_t writer;
    ucrt_writer_init(&writer, file);
    ucrt_writer_write(&writer, (const char *)data, (size_t)total);
    return writer.failed ? 0 : count;
}

UCRT_API int __cdecl puts(const char *text) {
    if (!text) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    ucrt_writer_t writer;
    ucrt_writer_init(&writer, &ucrt_streams[UCRT_STREAM_STDOUT]);
    if (writer.failed) return -1;
    ucrt_writer_write(&writer, text, ucrt_length(text));
    ucrt_writer_write(&writer, "\n", 1U);
    return writer.failed ? -1 : 0;
}

UCRT_API void *__cdecl fopen(const char *path, const char *mode) {
    if (!path) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    uint32_t access = 0, disposition = 0, flags = 0;
    int append = 0;
    if (ucrt_parse_file_mode(mode, &access, &disposition, &append, &flags) != 0) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    void *handle = CreateFileA(path, access, 0, 0, disposition,
                               UCRT_FILE_ATTRIBUTE_NORMAL, 0);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_set_errno_from_last_error();
        return 0;
    }
    if (append) {
        int64_t distance = 0;
        if (!SetFilePointerEx(handle, &distance, 0, UCRT_FILE_END)) {
            ucrt_set_errno_from_last_error();
            (void)CloseHandle(handle);
            return 0;
        }
    }
    ucrt_stream_t *stream = ucrt_allocate_file_stream();
    if (!stream) {
        ucrt_errno_value = UCRT_ENOMEM;
        (void)CloseHandle(handle);
        return 0;
    }
    stream->flags = flags;
    stream->handle = handle;
    return (void *)stream;
}

UCRT_API int __cdecl fclose(void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file) {
        ucrt_errno_value = UCRT_EBADF;
        return -1;
    }
    if (ucrt_stream_is_standard(stream)) return 0;
    int result = 0;
    if (file->handle && file->handle != UCRT_INVALID_HANDLE_VALUE &&
        !CloseHandle(file->handle)) {
        ucrt_set_errno_from_last_error();
        result = -1;
    }
    file->magic = 0;
    file->handle = 0;
    HeapFree(GetProcessHeap(), 0, file);
    return result;
}

UCRT_API int __cdecl remove(const char *path) {
    if (!path || !*path) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    if (DeleteFileA(path)) return 0;
    if (RemoveDirectoryA(path)) return 0;
    ucrt_set_errno_from_last_error();
    return -1;
}

UCRT_API int __cdecl rename(const char *existing_path,
                            const char *new_path) {
    if (!existing_path || !*existing_path || !new_path || !*new_path) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    if (MoveFileA(existing_path, new_path)) return 0;
    ucrt_set_errno_from_last_error();
    return -1;
}

UCRT_API int __cdecl fputs(const char *text, void *stream) {
    if (!text) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_WRITE)) {
        ucrt_errno_value = UCRT_EBADF;
        return -1;
    }
    ucrt_writer_t writer;
    ucrt_writer_init(&writer, file);
    if (writer.failed) return -1;
    ucrt_writer_write(&writer, text, ucrt_length(text));
    return writer.failed ? -1 : 0;
}

UCRT_API char *__cdecl fgets(char *buffer, int size, void *stream) {
    if (!buffer || size <= 0) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_READ)) {
        ucrt_errno_value = UCRT_EBADF;
        return 0;
    }
    void *handle = ucrt_stream_handle(file);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_errno_value = UCRT_EBADF;
        file->error = 1;
        return 0;
    }
    if (size == 1) {
        buffer[0] = 0;
        return buffer;
    }
    int used = 0;
    while (used < size - 1) {
        uint8_t character = 0;
        uint32_t got = 0;
        if (!ReadFile(handle, &character, 1U, &got, 0)) {
            ucrt_set_errno_from_last_error();
            file->error = 1;
            break;
        }
        if (!got) {
            file->eof = 1;
            break;
        }
        buffer[used++] = (char)character;
        if (character == '\n') break;
    }
    if (!used) return 0;
    buffer[used] = 0;
    return buffer;
}

UCRT_API size_t __cdecl fread(void *buffer, size_t size, size_t count,
                              void *stream) {
    if (size == 0 || count == 0) return 0;
    if (count > (size_t)-1 / size || !buffer) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    size_t total = size * count;
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_READ)) {
        ucrt_errno_value = UCRT_EBADF;
        return 0;
    }
    void *handle = ucrt_stream_handle(file);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_errno_value = UCRT_EBADF;
        file->error = 1;
        return 0;
    }
    uint64_t done = 0;
    while (done < (uint64_t)total) {
        uint64_t remaining = (uint64_t)total - done;
        uint32_t chunk = remaining > 65536ULL ? 65536U : (uint32_t)remaining;
        uint32_t got = 0;
        if (!ReadFile(handle, (uint8_t *)buffer + done, chunk, &got, 0)) {
            ucrt_set_errno_from_last_error();
            file->error = 1;
            break;
        }
        if (!got) {
            file->eof = 1;
            break;
        }
        if (got > chunk) {
            ucrt_errno_value = UCRT_EIO;
            file->error = 1;
            break;
        }
        done += got;
    }
    return (size_t)(done / (uint64_t)size);
}

UCRT_API int __cdecl fseek(void *stream, long offset, int origin) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file) {
        ucrt_errno_value = UCRT_EBADF;
        return -1;
    }
    if (origin < 0 || origin > 2) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    void *handle = ucrt_stream_handle(file);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_errno_value = UCRT_EBADF;
        file->error = 1;
        return -1;
    }
    int64_t distance = (int64_t)offset;
    if (!SetFilePointerEx(handle, &distance, 0, (uint32_t)origin)) {
        ucrt_set_errno_from_last_error();
        file->error = 1;
        return -1;
    }
    file->eof = 0;
    return 0;
}

UCRT_API long __cdecl ftell(void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file) {
        ucrt_errno_value = UCRT_EBADF;
        return -1;
    }
    void *handle = ucrt_stream_handle(file);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_errno_value = UCRT_EBADF;
        file->error = 1;
        return -1;
    }
    int64_t distance = 0;
    int64_t position = 0;
    if (!SetFilePointerEx(handle, &distance, &position, 1U)) {
        ucrt_set_errno_from_last_error();
        file->error = 1;
        return -1;
    }
    if (position < 0 || position > 0x7FFFFFFFLL) {
        ucrt_errno_value = UCRT_ERANGE;
        return -1;
    }
    return (long)position;
}

UCRT_API int __cdecl fgetpos(void *stream, long long *position) {
    if (!position) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    long value = ftell(stream);
    if (value < 0) return -1;
    *position = (long long)value;
    return 0;
}

UCRT_API int __cdecl fsetpos(void *stream, const long long *position) {
    if (!position) {
        ucrt_errno_value = UCRT_EINVAL;
        return -1;
    }
    if (*position < 0 || *position > 0x7FFFFFFFLL) {
        ucrt_errno_value = UCRT_ERANGE;
        return -1;
    }
    return fseek(stream, (long)*position, 0) == 0 ? 0 : -1;
}

UCRT_API void __cdecl rewind(void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file) {
        ucrt_errno_value = UCRT_EBADF;
        return;
    }
    void *handle = ucrt_stream_handle(file);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_errno_value = UCRT_EBADF;
        file->error = 1;
        return;
    }
    int64_t distance = 0;
    if (!SetFilePointerEx(handle, &distance, 0, 0U)) {
        ucrt_set_errno_from_last_error();
        file->error = 1;
        return;
    }
    file->eof = 0;
    file->error = 0;
}

UCRT_API void __cdecl clearerr(void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file) return;
    file->eof = 0;
    file->error = 0;
}

UCRT_API int __cdecl fgetc(void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_READ)) {
        ucrt_errno_value = UCRT_EBADF;
        return -1;
    }
    void *handle = ucrt_stream_handle(file);
    if (!handle || handle == UCRT_INVALID_HANDLE_VALUE) {
        ucrt_errno_value = UCRT_EBADF;
        file->error = 1;
        return -1;
    }
    uint8_t character = 0;
    uint32_t got = 0;
    if (!ReadFile(handle, &character, 1U, &got, 0)) {
        ucrt_set_errno_from_last_error();
        file->error = 1;
        return -1;
    }
    if (!got) {
        file->eof = 1;
        return -1;
    }
    return (int)character;
}

UCRT_API int __cdecl getc(void *stream) {
    return fgetc(stream);
}

UCRT_API int __cdecl getchar(void) {
    return fgetc(__acrt_iob_func(0));
}

UCRT_API uint16_t __cdecl fgetwc(void *stream) {
    int character = fgetc(stream);
    if (character < 0) return 0xFFFFU;
    if (character > 0x7F) {
        ucrt_errno_value = UCRT_EILSEQ;
        return 0xFFFFU;
    }
    return (uint16_t)character;
}

UCRT_API uint16_t __cdecl getwc(void *stream) {
    return fgetwc(stream);
}

UCRT_API uint16_t __cdecl getwchar(void) {
    return fgetwc(__acrt_iob_func(0));
}

UCRT_API wchar_t * __cdecl fgetws(wchar_t *buffer, int count,
                                  void *stream) {
    if (!buffer || count <= 0) {
        ucrt_errno_value = UCRT_EINVAL;
        return 0;
    }
    int length = 0;
    while (length < count - 1) {
        uint16_t character = fgetwc(stream);
        if (character == 0xFFFFU) {
            ucrt_stream_t *file = ucrt_stream_resolve(stream);
            if (length == 0 || (file && file->error)) return 0;
            break;
        }
        buffer[length++] = (wchar_t)character;
        if (character == (uint16_t)'\n') break;
    }
    buffer[length] = 0;
    return buffer;
}

UCRT_API int __cdecl fputc(int character, void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_WRITE)) {
        ucrt_errno_value = UCRT_EBADF;
        return -1;
    }
    ucrt_writer_t writer;
    ucrt_writer_init(&writer, file);
    if (writer.failed) return -1;
    char byte = (char)(unsigned char)character;
    ucrt_writer_write(&writer, &byte, 1U);
    return writer.failed ? -1 : (int)(unsigned char)character;
}

UCRT_API void __cdecl perror(const char *prefix) {
    ucrt_stream_t *stream = ucrt_stream_resolve(__acrt_iob_func(2));
    if (!stream) return;
    if (prefix && *prefix) {
        (void)fputs(prefix, stream);
        (void)fputs(": ", stream);
    }
    (void)fputs(strerror(ucrt_errno_value), stream);
    (void)fputc('\n', stream);
}

UCRT_API int __cdecl putchar(int character) {
    return fputc(character, __acrt_iob_func(1));
}

static uint16_t ucrt_fputwc_stream(wchar_t character, void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_WRITE)) {
        ucrt_errno_value = UCRT_EBADF;
        return 0xFFFFU;
    }
    ucrt_writer_t writer;
    ucrt_writer_init_wide_stream(&writer, file);
    if (writer.failed) return 0xFFFFU;
    uint16_t code = (uint16_t)character;
    ucrt_writer_write_wide(&writer, &code, 1U);
    return writer.failed ? 0xFFFFU : code;
}

UCRT_API uint16_t __cdecl fputwc(wchar_t character, void *stream) {
    return ucrt_fputwc_stream(character, stream);
}

UCRT_API uint16_t __cdecl putwc(wchar_t character, void *stream) {
    return fputwc(character, stream);
}

UCRT_API uint16_t __cdecl putwchar(wchar_t character) {
    return ucrt_fputwc_stream(character, __acrt_iob_func(1));
}

UCRT_API int __cdecl fputws(const wchar_t *text, void *stream) {
    if (!text) {
        ucrt_errno_value = UCRT_EINVAL;
        return (int)0xFFFFU;
    }
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    if (!file || !(file->flags & UCRT_STREAM_WRITE)) {
        ucrt_errno_value = UCRT_EBADF;
        return (int)0xFFFFU;
    }
    ucrt_writer_t writer;
    ucrt_writer_init_wide_stream(&writer, file);
    if (writer.failed) return (int)0xFFFFU;
    size_t length = 0;
    while (text[length]) ++length;
    ucrt_writer_write_wide(&writer, (const uint16_t *)text, length);
    return writer.failed ? (int)0xFFFFU : 0;
}

UCRT_API int __cdecl feof(void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    return file && file->eof ? 1 : 0;
}

UCRT_API int __cdecl ferror(void *stream) {
    ucrt_stream_t *file = ucrt_stream_resolve(stream);
    return file && file->error ? 1 : 0;
}

static void ucrt_swap_bytes(unsigned char *left, unsigned char *right,
                            size_t size) {
    unsigned char temporary[32];
    while (size) {
        size_t chunk = size > sizeof(temporary) ? sizeof(temporary) : size;
        for (size_t i = 0; i < chunk; ++i) {
            temporary[i] = left[i];
            left[i] = right[i];
            right[i] = temporary[i];
        }
        left += chunk;
        right += chunk;
        size -= chunk;
    }
}

static void ucrt_heap_sift(unsigned char *base, size_t size, size_t root,
                           size_t end, ucrt_compare_fn compare) {
    if (!end) return;
    for (;;) {
        size_t child = root * 2U + 1U;
        if (child >= end || child < root) return;
        if (child < end - 1U &&
            compare(base + child * size, base + (child + 1U) * size) < 0)
            ++child;
        if (compare(base + root * size, base + child * size) >= 0) return;
        ucrt_swap_bytes(base + root * size, base + child * size, size);
        root = child;
    }
}

UCRT_API void __cdecl qsort(void *base, size_t count, size_t size,
                            ucrt_compare_fn compare) {
    if (!base || !compare || !size || count < 2U) return;
    if (count > (size_t)-1 / size) return;
    unsigned char *bytes = (unsigned char *)base;
    for (size_t i = count / 2U; i > 0U; --i)
        ucrt_heap_sift(bytes, size, i - 1U, count, compare);
    for (size_t end = count; end > 1U; --end) {
        ucrt_swap_bytes(bytes, bytes + (end - 1U) * size, size);
        ucrt_heap_sift(bytes, size, 0U, end - 1U, compare);
    }
}

UCRT_API void *__cdecl bsearch(const void *key, const void *base,
                               size_t count, size_t size,
                               ucrt_compare_fn compare) {
    if (!key || !base || !compare || !size || !count) return 0;
    if (count > (size_t)-1 / size) return 0;
    const unsigned char *bytes = (const unsigned char *)base;
    size_t low = 0;
    size_t high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2U;
        int order = compare(key, bytes + middle * size);
        if (order < 0)
            high = middle;
        else if (order > 0)
            low = middle + 1U;
        else
            return (void *)(bytes + middle * size);
    }
    return 0;
}

static int ucrt_convert_digit(char character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'z') return character - 'a' + 10;
    if (character >= 'A' && character <= 'Z') return character - 'A' + 10;
    return -1;
}

static int ucrt_convert_space(char character) {
    return character == ' ' || character == '\t' || character == '\n' ||
           character == '\v' || character == '\f' || character == '\r';
}

static uint64_t ucrt_convert_parse(const char *text, int base, char **endptr,
                                   int *negative, int *overflow) {
    const char *start = text;
    *negative = 0;
    *overflow = 0;
    if (!text || base < 0 || base == 1 || base > 36) {
        ucrt_errno_value = UCRT_EINVAL;
        if (endptr) *endptr = (char *)text;
        return 0;
    }
    while (ucrt_convert_space(*text)) ++text;
    if (*text == '+' || *text == '-') {
        *negative = *text == '-';
        ++text;
    }
    if (base == 0) {
        if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X') &&
            ucrt_convert_digit(text[2]) >= 0 &&
            ucrt_convert_digit(text[2]) < 16) {
            base = 16;
            text += 2;
        } else if (text[0] == '0') {
            base = 8;
        } else {
            base = 10;
        }
    } else if (base == 16 && text[0] == '0' &&
               (text[1] == 'x' || text[1] == 'X') &&
               ucrt_convert_digit(text[2]) >= 0 &&
               ucrt_convert_digit(text[2]) < 16) {
        text += 2;
    }
    uint64_t value = 0;
    int any = 0;
    for (;;) {
        int digit = ucrt_convert_digit(*text);
        if (digit < 0 || digit >= base) break;
        any = 1;
        if (value > (UINT64_MAX - (uint64_t)digit) / (uint64_t)base) {
            *overflow = 1;
        } else {
            value = value * (uint64_t)base + (uint64_t)digit;
        }
        ++text;
    }
    if (!any) {
        if (endptr) *endptr = (char *)start;
        return 0;
    }
    if (endptr) *endptr = (char *)text;
    return value;
}

UCRT_API long __cdecl strtol(const char *text, char **endptr, int base) {
    int negative = 0;
    int overflow = 0;
    uint64_t value =
        ucrt_convert_parse(text, base, endptr, &negative, &overflow);
    if (overflow) {
        ucrt_errno_value = UCRT_ERANGE;
        return negative ? UCRT_LONG_MIN : UCRT_LONG_MAX;
    }
    if (negative) {
        if (value > 0x80000000ULL) {
            ucrt_errno_value = UCRT_ERANGE;
            return UCRT_LONG_MIN;
        }
        if (value == 0x80000000ULL) return UCRT_LONG_MIN;
        return -(long)value;
    }
    if (value > 0x7FFFFFFFULL) {
        ucrt_errno_value = UCRT_ERANGE;
        return UCRT_LONG_MAX;
    }
    return (long)value;
}

UCRT_API unsigned long __cdecl strtoul(const char *text, char **endptr,
                                       int base) {
    int negative = 0;
    int overflow = 0;
    uint64_t value =
        ucrt_convert_parse(text, base, endptr, &negative, &overflow);
    if (overflow || value > 0xFFFFFFFFULL) {
        ucrt_errno_value = UCRT_ERANGE;
        return UCRT_ULONG_MAX;
    }
    uint32_t result = (uint32_t)value;
    if (negative) result = (uint32_t)(0U - result);
    return (unsigned long)result;
}

UCRT_API long long __cdecl strtoll(const char *text, char **endptr, int base) {
    int negative = 0;
    int overflow = 0;
    uint64_t value =
        ucrt_convert_parse(text, base, endptr, &negative, &overflow);
    if (overflow) {
        ucrt_errno_value = UCRT_ERANGE;
        return negative ? UCRT_LLONG_MIN : UCRT_LLONG_MAX;
    }
    if (negative) {
        if (value > 0x8000000000000000ULL) {
            ucrt_errno_value = UCRT_ERANGE;
            return UCRT_LLONG_MIN;
        }
        if (value == 0x8000000000000000ULL) return UCRT_LLONG_MIN;
        return -(long long)value;
    }
    if (value > 0x7FFFFFFFFFFFFFFFULL) {
        ucrt_errno_value = UCRT_ERANGE;
        return UCRT_LLONG_MAX;
    }
    return (long long)value;
}

UCRT_API unsigned long long __cdecl strtoull(const char *text, char **endptr,
                                             int base) {
    int negative = 0;
    int overflow = 0;
    uint64_t value =
        ucrt_convert_parse(text, base, endptr, &negative, &overflow);
    if (overflow) {
        ucrt_errno_value = UCRT_ERANGE;
        return UCRT_ULLONG_MAX;
    }
    if (negative) value = 0U - value;
    return (unsigned long long)value;
}

UCRT_API int __cdecl atoi(const char *text) {
    return (int)strtol(text, 0, 10);
}

UCRT_API long __cdecl atol(const char *text) {
    return strtol(text, 0, 10);
}

UCRT_API long long __cdecl atoll(const char *text) {
    return strtoll(text, 0, 10);
}

static char ucrt_ascii_lower(char character) {
    if (character >= 'A' && character <= 'Z')
        return (char)(character + ('a' - 'A'));
    return character;
}

static int ucrt_prefix_ci(const char *text, const char *word) {
    while (*word) {
        if (!*text) return 0;
        if (ucrt_ascii_lower(*text) != *word) return 0;
        ++text;
        ++word;
    }
    return 1;
}

static int ucrt_nchar(char character) {
    return (character >= '0' && character <= '9') ||
           (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z') || character == '_';
}

static double ucrt_double_from_bits(uint64_t bits) {
    union {
        uint64_t bits;
        double value;
    } parts;
    parts.bits = bits;
    return parts.value;
}

static uint64_t ucrt_double_to_bits(double value) {
    union {
        uint64_t bits;
        double value;
    } parts;
    parts.value = value;
    return parts.bits;
}

static int ucrt_double_is_infinite(double value) {
    uint64_t bits = ucrt_double_to_bits(value);
    return ((bits >> 52) & 0x7FFU) == 0x7FFU &&
           (bits & 0x000FFFFFFFFFFFFFULL) == 0;
}

static int ucrt_double_is_subnormal(double value) {
    uint64_t bits = ucrt_double_to_bits(value);
    return ((bits >> 52) & 0x7FFU) == 0 &&
           (bits & 0x000FFFFFFFFFFFFFULL) != 0;
}

static double ucrt_scale_double10(double value, int exponent) {
    static const double positive[] = {
        1e1, 1e2, 1e4, 1e8, 1e16, 1e32, 1e64, 1e128, 1e256
    };
    static const double negative[] = {
        1e-1, 1e-2, 1e-4, 1e-8, 1e-16, 1e-32, 1e-64, 1e-128, 1e-256
    };
    if (exponent > 0) {
        unsigned int magnitude = (unsigned int)exponent;
        if (magnitude > 511U)
            return ucrt_double_from_bits(0x7FF0000000000000ULL);
        int bit = 0;
        while (magnitude) {
            if (magnitude & 1U) value *= positive[bit];
            magnitude >>= 1U;
            ++bit;
        }
    } else if (exponent < 0) {
        unsigned int magnitude = (unsigned int)(-exponent);
        if (magnitude > 511U) return 0.0;
        int bit = 0;
        while (magnitude) {
            if (magnitude & 1U) value *= negative[bit];
            magnitude >>= 1U;
            ++bit;
        }
    }
    return value;
}

static double ucrt_parse_decimal_double(const char *text, char **endptr) {
    const char *original = text;
    if (!text) {
        if (endptr) *endptr = 0;
        return 0.0;
    }
    while (ucrt_convert_space(*text)) ++text;
    int negative = 0;
    if (*text == '+' || *text == '-') {
        negative = *text == '-';
        ++text;
    }
    if (ucrt_prefix_ci(text, "inf")) {
        const char *cursor = text + 3;
        if (ucrt_prefix_ci(cursor, "inity")) cursor += 5;
        if (endptr) *endptr = (char *)cursor;
        return ucrt_double_from_bits(negative ? 0xFFF0000000000000ULL
                                              : 0x7FF0000000000000ULL);
    }
    if (ucrt_prefix_ci(text, "nan")) {
        const char *cursor = text + 3;
        if (*cursor == '(') {
            const char *scan = cursor + 1;
            while (*scan && ucrt_nchar(*scan)) ++scan;
            if (*scan == ')') cursor = scan + 1;
        }
        if (endptr) *endptr = (char *)cursor;
        return ucrt_double_from_bits(negative ? 0xFFF8000000000000ULL
                                              : 0x7FF8000000000000ULL);
    }
    uint64_t mantissa = 0;
    int stored = 0;
    int total = 0;
    int fraction = 0;
    int any = 0;
    int saw_point = 0;
    for (;;) {
        char character = *text;
        if (character == '.' && !saw_point) {
            saw_point = 1;
            ++text;
            continue;
        }
        int digit = ucrt_convert_digit(character);
        if (digit < 0 || digit > 9) break;
        any = 1;
        if (saw_point && fraction < 1000000) ++fraction;
        if (mantissa != 0 || digit != 0) {
            if (total < 1000000) ++total;
            if (stored < 19) {
                mantissa = mantissa * 10U + (uint64_t)digit;
                ++stored;
            }
        }
        ++text;
    }
    int explicit_exponent = 0;
    if (*text == 'e' || *text == 'E') {
        const char *cursor = text + 1;
        int exponent_negative = 0;
        if (*cursor == '+' || *cursor == '-') {
            exponent_negative = *cursor == '-';
            ++cursor;
        }
        int exponent_digit = ucrt_convert_digit(*cursor);
        if (exponent_digit >= 0 && exponent_digit <= 9) {
            int exponent_value = 0;
            for (;;) {
                int digit = ucrt_convert_digit(*cursor);
                if (digit < 0 || digit > 9) break;
                if (exponent_value < 1000000) {
                    exponent_value = exponent_value * 10 + digit;
                    if (exponent_value > 1000000) exponent_value = 1000000;
                }
                ++cursor;
            }
            explicit_exponent =
                exponent_negative ? -exponent_value : exponent_value;
            text = cursor;
        }
    }
    if (!any) {
        if (endptr) *endptr = (char *)original;
        return 0.0;
    }
    if (endptr) *endptr = (char *)text;
    if (mantissa == 0) return negative ? -0.0 : 0.0;
    int exponent10 = total - stored - fraction + explicit_exponent;
    double value = (double)mantissa;
    value = ucrt_scale_double10(value, exponent10);
    if (ucrt_double_is_infinite(value)) {
        ucrt_errno_value = UCRT_ERANGE;
    } else if (value == 0.0 || ucrt_double_is_subnormal(value)) {
        ucrt_errno_value = UCRT_ERANGE;
    }
    if (negative) value = -value;
    return value;
}

UCRT_API double __cdecl strtod(const char *text, char **endptr) {
    return ucrt_parse_decimal_double(text, endptr);
}

UCRT_API float __cdecl strtof(const char *text, char **endptr) {
    double value = ucrt_parse_decimal_double(text, endptr);
    float result = (float)value;
    if (value == value && !ucrt_double_is_infinite(value)) {
        if (result > UCRT_FLT_MAX || result < -UCRT_FLT_MAX) {
            ucrt_errno_value = UCRT_ERANGE;
        } else if (value != 0.0 && result == 0.0F) {
            ucrt_errno_value = UCRT_ERANGE;
        }
    }
    return result;
}

UCRT_API double __cdecl atof(const char *text) {
    return strtod(text, 0);
}

/* The numeric parsers above are ASCII/locale-free.  Wide conversion therefore
 * uses a same-position ASCII buffer (non-ASCII becomes an invalid delimiter),
 * delegates to the narrow parser, and maps the end pointer back to the wide
 * input.  This preserves errno, overflow and endptr behavior of the bounded
 * narrow implementation. */
static char *ucrt_wide_ascii_alloc(const wchar_t *text) {
    size_t length = wcslen(text);
    char *ascii = (char *)malloc(length + 1U);
    if (!ascii) return 0;
    for (size_t i = 0; i < length; ++i) {
        uint32_t character = (uint32_t)text[i];
        ascii[i] = character < 0x80U ? (char)character : '?';
    }
    ascii[length] = 0;
    return ascii;
}

UCRT_API long __cdecl wcstol(const wchar_t *text, wchar_t **endptr, int base) {
    if (!text) {
        if (endptr) *endptr = 0;
        return 0;
    }
    char *ascii = ucrt_wide_ascii_alloc(text);
    if (!ascii) {
        if (endptr) *endptr = (wchar_t *)text;
        return 0;
    }
    char *narrow_end = 0;
    long result = strtol(ascii, &narrow_end, base);
    if (endptr) *endptr = (wchar_t *)(text + (size_t)(narrow_end - ascii));
    free(ascii);
    return result;
}

UCRT_API unsigned long __cdecl wcstoul(const wchar_t *text, wchar_t **endptr,
                                       int base) {
    if (!text) {
        if (endptr) *endptr = 0;
        return 0;
    }
    char *ascii = ucrt_wide_ascii_alloc(text);
    if (!ascii) {
        if (endptr) *endptr = (wchar_t *)text;
        return 0;
    }
    char *narrow_end = 0;
    unsigned long result = strtoul(ascii, &narrow_end, base);
    if (endptr) *endptr = (wchar_t *)(text + (size_t)(narrow_end - ascii));
    free(ascii);
    return result;
}

UCRT_API long long __cdecl wcstoll(const wchar_t *text, wchar_t **endptr,
                                   int base) {
    if (!text) {
        if (endptr) *endptr = 0;
        return 0;
    }
    char *ascii = ucrt_wide_ascii_alloc(text);
    if (!ascii) {
        if (endptr) *endptr = (wchar_t *)text;
        return 0;
    }
    char *narrow_end = 0;
    long long result = strtoll(ascii, &narrow_end, base);
    if (endptr) *endptr = (wchar_t *)(text + (size_t)(narrow_end - ascii));
    free(ascii);
    return result;
}

UCRT_API unsigned long long __cdecl wcstoull(const wchar_t *text,
                                             wchar_t **endptr, int base) {
    if (!text) {
        if (endptr) *endptr = 0;
        return 0;
    }
    char *ascii = ucrt_wide_ascii_alloc(text);
    if (!ascii) {
        if (endptr) *endptr = (wchar_t *)text;
        return 0;
    }
    char *narrow_end = 0;
    unsigned long long result = strtoull(ascii, &narrow_end, base);
    if (endptr) *endptr = (wchar_t *)(text + (size_t)(narrow_end - ascii));
    free(ascii);
    return result;
}

UCRT_API double __cdecl wcstod(const wchar_t *text, wchar_t **endptr) {
    if (!text) {
        if (endptr) *endptr = 0;
        return 0.0;
    }
    char *ascii = ucrt_wide_ascii_alloc(text);
    if (!ascii) {
        if (endptr) *endptr = (wchar_t *)text;
        return 0.0;
    }
    char *narrow_end = 0;
    double result = strtod(ascii, &narrow_end);
    if (endptr) *endptr = (wchar_t *)(text + (size_t)(narrow_end - ascii));
    free(ascii);
    return result;
}

UCRT_API float __cdecl wcstof(const wchar_t *text, wchar_t **endptr) {
    if (!text) {
        if (endptr) *endptr = 0;
        return 0.0F;
    }
    char *ascii = ucrt_wide_ascii_alloc(text);
    if (!ascii) {
        if (endptr) *endptr = (wchar_t *)text;
        return 0.0F;
    }
    char *narrow_end = 0;
    float result = strtof(ascii, &narrow_end);
    if (endptr) *endptr = (wchar_t *)(text + (size_t)(narrow_end - ascii));
    free(ascii);
    return result;
}

UCRT_API int __cdecl _wtoi(const wchar_t *text) {
    return (int)wcstol(text, 0, 10);
}

UCRT_API long __cdecl _wtol(const wchar_t *text) {
    return wcstol(text, 0, 10);
}

UCRT_API long long __cdecl _wtoi64(const wchar_t *text) {
    return wcstoll(text, 0, 10);
}

UCRT_API double __cdecl _wtof(const wchar_t *text) {
    return wcstod(text, 0);
}

UCRT_API wchar_t *__cdecl _wcsdup(const wchar_t *text) {
    if (!text) return 0;
    size_t length = wcslen(text);
    wchar_t *copy = (wchar_t *)malloc((length + 1U) * sizeof(wchar_t));
    if (!copy) return 0;
    for (size_t i = 0; i <= length; ++i) copy[i] = text[i];
    return copy;
}

UCRT_API wchar_t *__cdecl wcsdup(const wchar_t *text) {
    return _wcsdup(text);
}

UCRT_API wchar_t *__cdecl _wcslwr(wchar_t *text) {
    if (!text) return 0;
    for (wchar_t *cursor = text; *cursor; ++cursor)
        if (*cursor >= L'A' && *cursor <= L'Z')
            *cursor = (wchar_t)(*cursor + (L'a' - L'A'));
    return text;
}

UCRT_API wchar_t *__cdecl _wcsupr(wchar_t *text) {
    if (!text) return 0;
    for (wchar_t *cursor = text; *cursor; ++cursor)
        if (*cursor >= L'a' && *cursor <= L'z')
            *cursor = (wchar_t)(*cursor - (L'a' - L'A'));
    return text;
}

UCRT_API int __cdecl mbtowc(wchar_t *destination, const char *source,
                            size_t count) {
    if (!source) return 0;
    if (!count) return 0;
    unsigned char byte = (unsigned char)source[0];
    if (byte >= 0x80U) {
        ucrt_errno_value = UCRT_EILSEQ;
        return -1;
    }
    if (destination) *destination = (wchar_t)byte;
    return byte ? 1 : 0;
}

UCRT_API int __cdecl wctomb(char *destination, wchar_t value) {
    if (!destination) return 0;
    if ((uint32_t)value > 0x7FU) {
        ucrt_errno_value = UCRT_EILSEQ;
        return -1;
    }
    destination[0] = (char)value;
    return 1;
}

UCRT_API size_t __cdecl mbstowcs(wchar_t *destination, const char *source,
                                 size_t count) {
    if (!source) return 0;
    size_t produced = 0;
    if (!destination) {
        for (size_t index = 0;; ++index) {
            unsigned char byte = (unsigned char)source[index];
            if (byte >= 0x80U) {
                ucrt_errno_value = UCRT_EILSEQ;
                return (size_t)-1;
            }
            if (!byte) return produced;
            ++produced;
        }
    }
    if (!count) return 0;
    for (size_t index = 0;; ++index) {
        unsigned char byte = (unsigned char)source[index];
        if (byte >= 0x80U) {
            ucrt_errno_value = UCRT_EILSEQ;
            return (size_t)-1;
        }
        if (!byte) {
            destination[produced] = 0;
            return produced;
        }
        destination[produced] = (wchar_t)byte;
        ++produced;
        if (produced == count) return produced;
    }
}

UCRT_API size_t __cdecl wcstombs(char *destination, const wchar_t *source,
                                 size_t count) {
    if (!source) return 0;
    size_t produced = 0;
    if (!destination) {
        for (size_t index = 0;; ++index) {
            wchar_t value = source[index];
            if ((uint32_t)value > 0x7FU) {
                ucrt_errno_value = UCRT_EILSEQ;
                return (size_t)-1;
            }
            if (!value) return produced;
            ++produced;
        }
    }
    if (!count) return 0;
    for (size_t index = 0;; ++index) {
        wchar_t value = source[index];
        if ((uint32_t)value > 0x7FU) {
            ucrt_errno_value = UCRT_EILSEQ;
            return (size_t)-1;
        }
        if (!value) {
            destination[produced] = 0;
            return produced;
        }
        destination[produced] = (char)value;
        ++produced;
        if (produced == count) return produced;
    }
}

static void ucrt_write_integer(ucrt_writer_t *writer, uint64_t value,
                               unsigned base, int upper, int negative,
                               int plus, int space, int alternate, int left,
                               int zero, int width, int precision) {
    char digits[64];
    int digit_count = 0;
    if (value == 0) {
        if (precision != 0) digits[digit_count++] = '0';
    } else {
        while (value != 0) {
            unsigned digit = (unsigned)(value % base);
            value /= base;
            digits[digit_count++] = (char)(digit < 10U
                ? (unsigned)'0' + digit
                : (unsigned)(upper ? 'A' : 'a') + digit - 10U);
        }
        for (int i = 0; i < digit_count / 2; ++i) {
            char temporary = digits[i];
            digits[i] = digits[digit_count - 1 - i];
            digits[digit_count - 1 - i] = temporary;
        }
    }
    char sign = 0;
    if (negative) sign = '-';
    else if (plus) sign = '+';
    else if (space) sign = ' ';
    int sign_length = sign ? 1 : 0;
    char prefix[2];
    int prefix_length = 0;
    if (alternate && base == 16U) {
        prefix[0] = '0';
        prefix[1] = upper ? 'X' : 'x';
        prefix_length = 2;
    } else if (alternate && base == 8U) {
        if (digit_count == 0 || digits[0] != '0') {
            prefix[0] = '0';
            prefix_length = 1;
        }
    }
    int precision_zeros = precision > digit_count
        ? precision - digit_count : 0;
    int content_length = sign_length + prefix_length + precision_zeros +
        digit_count;
    int padding = width > content_length ? width - content_length : 0;
    if (left) {
        if (sign_length) ucrt_writer_write(writer, &sign, 1U);
        if (prefix_length)
            ucrt_writer_write(writer, prefix, (size_t)prefix_length);
        if (precision_zeros)
            ucrt_writer_repeat(writer, '0', precision_zeros);
        if (digit_count)
            ucrt_writer_write(writer, digits, (size_t)digit_count);
        if (padding) ucrt_writer_repeat(writer, ' ', padding);
    } else if (zero && precision < 0) {
        if (sign_length) ucrt_writer_write(writer, &sign, 1U);
        if (prefix_length)
            ucrt_writer_write(writer, prefix, (size_t)prefix_length);
        if (padding) ucrt_writer_repeat(writer, '0', padding);
        if (precision_zeros)
            ucrt_writer_repeat(writer, '0', precision_zeros);
        if (digit_count)
            ucrt_writer_write(writer, digits, (size_t)digit_count);
    } else {
        if (padding) ucrt_writer_repeat(writer, ' ', padding);
        if (sign_length) ucrt_writer_write(writer, &sign, 1U);
        if (prefix_length)
            ucrt_writer_write(writer, prefix, (size_t)prefix_length);
        if (precision_zeros)
            ucrt_writer_repeat(writer, '0', precision_zeros);
        if (digit_count)
            ucrt_writer_write(writer, digits, (size_t)digit_count);
    }
}

static void ucrt_write_string(ucrt_writer_t *writer, const char *text,
                              int left, int width, int precision) {
    if (!text) text = "(null)";
    size_t length = precision >= 0
        ? ucrt_bounded_length(text, (size_t)precision)
        : ucrt_length(text);
    int padding = length < (size_t)width
        ? width - (int)length : 0;
    if (!left && padding) ucrt_writer_repeat(writer, ' ', padding);
    ucrt_writer_write(writer, text, length);
    if (left && padding) ucrt_writer_repeat(writer, ' ', padding);
}

static void ucrt_write_wide_string(ucrt_writer_t *writer, const uint16_t *text,
                                   int left, int width, int precision) {
    static const uint16_t null_text[] = {
        '(', 'n', 'u', 'l', 'l', ')', 0
    };
    if (!text) text = null_text;
    size_t length = 0;
    while (text[length] &&
           (precision < 0 || length < (size_t)precision))
        ++length;
    int padding = length < (size_t)width
        ? width - (int)length : 0;
    if (!left && padding) ucrt_writer_repeat(writer, ' ', padding);
    ucrt_writer_write_wide(writer, text, length);
    if (left && padding) ucrt_writer_repeat(writer, ' ', padding);
}

static void ucrt_float_write_text(ucrt_writer_t *writer, const char *text,
                                  int length, char sign, int width,
                                  int left, int zero, int zero_pad_allowed) {
    int total = length + (sign ? 1 : 0);
    int padding = width > total ? width - total : 0;
    if (left) {
        if (sign) ucrt_writer_write(writer, &sign, 1U);
        ucrt_writer_write(writer, text, (size_t)length);
        if (padding) ucrt_writer_repeat(writer, ' ', padding);
    } else if (zero && zero_pad_allowed && padding) {
        if (sign) ucrt_writer_write(writer, &sign, 1U);
        ucrt_writer_repeat(writer, '0', padding);
        ucrt_writer_write(writer, text, (size_t)length);
    } else {
        if (padding) ucrt_writer_repeat(writer, ' ', padding);
        if (sign) ucrt_writer_write(writer, &sign, 1U);
        ucrt_writer_write(writer, text, (size_t)length);
    }
}

static int ucrt_uint64_decimal(char *text, uint64_t value) {
    char reversed[20];
    int count = 0;
    do {
        reversed[count++] = (char)('0' + (unsigned)(value % 10U));
        value /= 10U;
    } while (value);
    for (int i = 0; i < count; ++i) text[i] = reversed[count - 1 - i];
    return count;
}

static void ucrt_prepare_significant(double magnitude, int digit_count,
                                     char *digits, int *exponent_out) {
    if (magnitude == 0.0) {
        for (int i = 0; i < digit_count; ++i) digits[i] = 0;
        *exponent_out = 0;
        return;
    }
    int exponent = 0;
    double mantissa = magnitude;
    while (mantissa >= 10.0) {
        mantissa /= 10.0;
        ++exponent;
    }
    while (mantissa < 1.0) {
        mantissa *= 10.0;
        --exponent;
    }
    if (mantissa >= 10.0) {
        mantissa /= 10.0;
        ++exponent;
    }
    int first = (int)mantissa;
    if (first < 1) first = 1;
    else if (first > 9) first = 9;
    digits[0] = (char)first;
    double fraction = mantissa - (double)first;
    for (int i = 1; i < digit_count; ++i) {
        double scaled = fraction * 10.0;
        int digit = (int)scaled;
        if (digit < 0) {
            digit = 0;
            scaled = 0.0;
        }
        if (digit > 9) {
            digit = 9;
            scaled = 9.0;
        }
        digits[i] = (char)digit;
        fraction = scaled - (double)digit;
    }
    double scaled = fraction * 10.0;
    int round_digit = (int)scaled;
    if (round_digit < 0) {
        round_digit = 0;
        scaled = 0.0;
    }
    if (round_digit > 9) {
        round_digit = 9;
        scaled = 9.0;
    }
    double remainder = scaled - (double)round_digit;
    int round_up = 0;
    if (round_digit > 5) {
        round_up = 1;
    } else if (round_digit == 5) {
        if (remainder > 0.0) round_up = 1;
        else round_up = digits[digit_count - 1] & 1;
    }
    if (round_up) {
        int index = digit_count - 1;
        while (index >= 0 && digits[index] == 9) {
            digits[index] = 0;
            --index;
        }
        if (index < 0) {
            digits[0] = 1;
            for (int i = 1; i < digit_count; ++i) digits[i] = 0;
            ++exponent;
        } else {
            ++digits[index];
        }
    }
    *exponent_out = exponent;
}

static void ucrt_format_float(ucrt_writer_t *writer, double value,
                              char conversion, int plus, int space,
                              int alternate, int left, int zero, int width,
                              int precision) {
    union {
        double value;
        uint64_t bits;
    } parts;
    parts.value = value;
    int negative = (int)(parts.bits >> 63) & 1;
    uint64_t exponent_bits = (parts.bits >> 52) & 0x7FFU;
    uint64_t fraction_bits = parts.bits & 0x000FFFFFFFFFFFFFULL;
    int is_inf = exponent_bits == 0x7FFU && fraction_bits == 0U;
    int is_nan = exponent_bits == 0x7FFU && fraction_bits != 0U;
    int upper = conversion == 'F' || conversion == 'E' || conversion == 'G';
    char kind = conversion;
    if (upper) kind = (char)(conversion + ('a' - 'A'));
    char sign = negative ? '-' : (plus ? '+' : (space ? ' ' : 0));
    if (is_inf || is_nan) {
        const char *text = is_nan ? (upper ? "NAN" : "nan")
                                  : (upper ? "INF" : "inf");
        ucrt_float_write_text(writer, text, 3, sign, width, left, zero, 0);
        return;
    }
    double magnitude = negative ? -value : value;
    int p = precision < 0 ? 6 : precision;
    if (kind == 'g' && p == 0) p = 1;
    if (p > UCRT_FLOAT_PRECISION_MAX) p = UCRT_FLOAT_PRECISION_MAX;
    char content[UCRT_FLOAT_CONTENT_MAX];
    int length = 0;
    if (kind == 'f') {
        if (magnitude >= 18446744073709551616.0) {
            ucrt_float_write_text(writer, "<float>", 7, sign, width, left,
                                  zero, 0);
            return;
        }
        uint64_t integer_part = (uint64_t)magnitude;
        double fraction = magnitude - (double)integer_part;
        char fractional[UCRT_FLOAT_PRECISION_MAX + 2U];
        for (int i = 0; i < p; ++i) {
            double scaled = fraction * 10.0;
            int digit = (int)scaled;
            if (digit < 0) {
                digit = 0;
                scaled = 0.0;
            }
            if (digit > 9) {
                digit = 9;
                scaled = 9.0;
            }
            fractional[i] = (char)digit;
            fraction = scaled - (double)digit;
        }
        double scaled = fraction * 10.0;
        int round_digit = (int)scaled;
        if (round_digit < 0) {
            round_digit = 0;
            scaled = 0.0;
        }
        if (round_digit > 9) {
            round_digit = 9;
            scaled = 9.0;
        }
        double remainder = scaled - (double)round_digit;
        int round_up = 0;
        if (round_digit > 5) {
            round_up = 1;
        } else if (round_digit == 5) {
            if (remainder > 0.0) round_up = 1;
            else round_up = p > 0 ? (fractional[p - 1] & 1)
                                  : (int)(integer_part & 1U);
        }
        int overflow = 0;
        if (round_up) {
            if (p == 0) {
                if (integer_part == UINT64_MAX) overflow = 1;
                else ++integer_part;
            } else {
                int index = p - 1;
                while (index >= 0 && fractional[index] == 9) {
                    fractional[index] = 0;
                    --index;
                }
                if (index < 0) {
                    if (integer_part == UINT64_MAX) overflow = 1;
                    else ++integer_part;
                } else {
                    ++fractional[index];
                }
            }
        }
        if (overflow) {
            ucrt_float_write_text(writer, "<float>", 7, sign, width, left,
                                  zero, 0);
            return;
        }
        char integer_text[24];
        int integer_length = ucrt_uint64_decimal(integer_text, integer_part);
        for (int i = 0; i < integer_length; ++i)
            content[length++] = integer_text[i];
        if (p > 0 || alternate) content[length++] = '.';
        for (int i = 0; i < p; ++i)
            content[length++] = (char)('0' + fractional[i]);
        ucrt_float_write_text(writer, content, length, sign, width, left, zero,
                              1);
        return;
    }
    if (kind == 'e') {
        int significant = p + 1;
        char digits[UCRT_FLOAT_DIGIT_MAX];
        int exponent = 0;
        ucrt_prepare_significant(magnitude, significant, digits, &exponent);
        content[length++] = (char)('0' + digits[0]);
        if (p > 0 || alternate) content[length++] = '.';
        for (int i = 0; i < p; ++i)
            content[length++] = (char)('0' + digits[i + 1]);
        content[length++] = upper ? 'E' : 'e';
        content[length++] = exponent < 0 ? '-' : '+';
        int absolute_exponent = exponent < 0 ? -exponent : exponent;
        char exponent_text[8];
        int exponent_length =
            ucrt_uint64_decimal(exponent_text, (uint64_t)absolute_exponent);
        if (exponent_length < 2) content[length++] = '0';
        for (int i = 0; i < exponent_length; ++i)
            content[length++] = exponent_text[i];
        ucrt_float_write_text(writer, content, length, sign, width, left, zero,
                              1);
        return;
    }
    char digits[UCRT_FLOAT_DIGIT_MAX];
    int exponent = 0;
    ucrt_prepare_significant(magnitude, p, digits, &exponent);
    if (exponent < -4 || exponent >= p) {
        int kept = p;
        if (!alternate) {
            while (kept > 1 && digits[kept - 1] == 0) --kept;
        }
        content[length++] = (char)('0' + digits[0]);
        if (kept > 1 || alternate) content[length++] = '.';
        for (int i = 1; i < kept; ++i)
            content[length++] = (char)('0' + digits[i]);
        content[length++] = upper ? 'E' : 'e';
        content[length++] = exponent < 0 ? '-' : '+';
        int absolute_exponent = exponent < 0 ? -exponent : exponent;
        char exponent_text[8];
        int exponent_length =
            ucrt_uint64_decimal(exponent_text, (uint64_t)absolute_exponent);
        if (exponent_length < 2) content[length++] = '0';
        for (int i = 0; i < exponent_length; ++i)
            content[length++] = exponent_text[i];
        ucrt_float_write_text(writer, content, length, sign, width, left, zero,
                              1);
        return;
    }
    if (exponent >= 0) {
        for (int i = 0; i <= exponent; ++i)
            content[length++] = (char)('0' + digits[i]);
        int fraction_start = exponent + 1;
        int fraction_count = p - fraction_start;
        int kept = fraction_count;
        if (!alternate) {
            while (kept > 0 && digits[fraction_start + kept - 1] == 0) --kept;
        }
        if (kept > 0 || alternate) content[length++] = '.';
        for (int i = 0; i < kept; ++i)
            content[length++] = (char)('0' + digits[fraction_start + i]);
    } else {
        int leading_zeroes = -exponent - 1;
        int kept = p;
        if (!alternate) {
            while (kept > 1 && digits[kept - 1] == 0) --kept;
        }
        content[length++] = '0';
        if (leading_zeroes + kept > 0 || alternate)
            content[length++] = '.';
        for (int i = 0; i < leading_zeroes; ++i) content[length++] = '0';
        for (int i = 0; i < kept; ++i)
            content[length++] = (char)('0' + digits[i]);
    }
    ucrt_float_write_text(writer, content, length, sign, width, left, zero, 1);
}

static int ucrt_format(ucrt_writer_t *output, const char *format,
                       va_list arguments) {
    if (!format || !output) return -1;
    ucrt_writer_t writer = *output;
    const char *cursor = format;

    while (*cursor) {
        if (*cursor != '%') {
            const char *run = cursor;
            while (*cursor && *cursor != '%') ++cursor;
            size_t length = (size_t)(cursor - run);
            ucrt_writer_write(&writer, run, length);
            if (writer.failed) return -1;
            continue;
        }
        ++cursor;
        if (*cursor == '%') {
            ucrt_writer_write(&writer, "%", 1U);
            ++cursor;
            continue;
        }
        int left = 0, plus = 0, space = 0, alternate = 0, zero = 0;
        for (;;) {
            if (*cursor == '-') { left = 1; ++cursor; }
            else if (*cursor == '+') { plus = 1; ++cursor; }
            else if (*cursor == ' ') { space = 1; ++cursor; }
            else if (*cursor == '#') { alternate = 1; ++cursor; }
            else if (*cursor == '0') { zero = 1; ++cursor; }
            else break;
        }
        int width = 0;
        if (*cursor == '*') {
            width = va_arg(arguments, int);
            ++cursor;
            if (width < 0) {
                left = 1;
                width = -width;
            }
        } else {
            while (ucrt_digit((unsigned char)*cursor)) {
                width = width * 10 + (*cursor - '0');
                ++cursor;
            }
        }
        if (width > UCRT_FORMAT_WIDTH_MAX) width = UCRT_FORMAT_WIDTH_MAX;
        int precision = -1;
        if (*cursor == '.') {
            ++cursor;
            precision = 0;
            if (*cursor == '*') {
                precision = va_arg(arguments, int);
                ++cursor;
                if (precision < 0) precision = -1;
            } else {
                while (ucrt_digit((unsigned char)*cursor)) {
                    precision = precision * 10 + (*cursor - '0');
                    ++cursor;
                }
            }
            if (precision > UCRT_FORMAT_PRECISION_MAX)
                precision = UCRT_FORMAT_PRECISION_MAX;
        }
        int length = 0; /* 0 int, 1 long, 2 long long, 3 short, 4 char,
                           5 size_t, 6 ptrdiff_t, 7 intmax_t, 8 __int64 */
        if (*cursor == 'h') {
            ++cursor;
            if (*cursor == 'h') { length = 4; ++cursor; }
            else length = 3;
        } else if (*cursor == 'l') {
            ++cursor;
            if (*cursor == 'l') { length = 2; ++cursor; }
            else length = 1;
        } else if (*cursor == 'z') {
            length = 5;
            ++cursor;
        } else if (*cursor == 't') {
            length = 6;
            ++cursor;
        } else if (*cursor == 'j') {
            length = 7;
            ++cursor;
        } else if (*cursor == 'I') {
            ++cursor;
            if (*cursor == '6' && cursor[1] == '4') {
                length = 8;
                cursor += 2;
            }
        }
        if (!*cursor) {
            ucrt_writer_write(&writer, "%", 1U);
            break;
        }
        char conversion = *cursor++;

        if (conversion == 'd' || conversion == 'i') {
            int64_t value;
            if (length == 2 || length == 5 || length == 6 ||
                length == 7 || length == 8) {
                value = va_arg(arguments, int64_t);
            } else {
                value = (int64_t)(int32_t)va_arg(arguments, int);
                if (length == 3) value = (int16_t)value;
                else if (length == 4) value = (int8_t)value;
            }
            int negative = value < 0;
            uint64_t magnitude = negative
                ? (uint64_t)(-(value + 1)) + 1U : (uint64_t)value;
            ucrt_write_integer(&writer, magnitude, 10U, 0, negative,
                               plus, space, 0, left, zero, width, precision);
        } else if (conversion == 'u' || conversion == 'o' ||
                   conversion == 'x' || conversion == 'X') {
            uint64_t value;
            if (length == 2 || length == 5 || length == 7 ||
                length == 8) {
                value = va_arg(arguments, uint64_t);
            } else {
                value = (uint64_t)(uint32_t)va_arg(arguments, unsigned int);
                if (length == 3) value = (uint16_t)value;
                else if (length == 4) value = (uint8_t)value;
            }
            unsigned base = conversion == 'o' ? 8U
                : conversion == 'u' ? 10U : 16U;
            ucrt_write_integer(&writer, value, base, conversion == 'X',
                               0, 0, 0, alternate, left, zero, width,
                               precision);
        } else if (conversion == 'p') {
            uint64_t value = (uint64_t)(uintptr_t)va_arg(arguments, void *);
            ucrt_write_integer(&writer, value, 16U, 0, 0, 0, 0, 1,
                               left, zero, width, precision);
        } else if (conversion == 's') {
            const char *text = va_arg(arguments, const char *);
            ucrt_write_string(&writer, text, left, width, precision);
        } else if (conversion == 'c') {
            char character = (char)va_arg(arguments, int);
            int padding = width > 1 ? width - 1 : 0;
            if (!left && padding) ucrt_writer_repeat(&writer, ' ', padding);
            ucrt_writer_write(&writer, &character, 1U);
            if (left && padding) ucrt_writer_repeat(&writer, ' ', padding);
        } else if (conversion == 'f' || conversion == 'F' ||
                   conversion == 'e' || conversion == 'E' ||
                   conversion == 'g' || conversion == 'G') {
            double value = va_arg(arguments, double);
            ucrt_format_float(&writer, value, conversion, plus, space,
                              alternate, left, zero, width, precision);
        } else if (conversion == 'a' || conversion == 'A') {
            (void)va_arg(arguments, double);
            ucrt_writer_write(&writer, "<float>", 7U);
        } else if (conversion == 'S' || conversion == 'C') {
            (void)va_arg(arguments, void *);
            ucrt_writer_write(&writer, "<?>", 3U);
        } else if (conversion == 'n') {
            void *target = va_arg(arguments, void *);
            if (target) {
                if (length == 2 || length == 5 || length == 6 ||
                    length == 7 || length == 8)
                    *(int64_t *)target = (int64_t)writer.total;
                else
                    *(int *)target = (int)writer.total;
            }
        } else {
            ucrt_writer_write(&writer, "%", 1U);
            ucrt_writer_write(&writer, &conversion, 1U);
            continue;
        }
        if (writer.failed) return -1;
    }
    *output = writer;
    return writer.failed ? -1 : (int)writer.total;
}

static int ucrt_wide_format(ucrt_writer_t *output, const uint16_t *format,
                            va_list arguments) {
    if (!format || !output) return -1;
    ucrt_writer_t writer = *output;
    const uint16_t *cursor = format;

    while (*cursor) {
        if (*cursor != '%') {
            const uint16_t *run = cursor;
            while (*cursor && *cursor != '%') ++cursor;
            ucrt_writer_write_wide(&writer, run, (size_t)(cursor - run));
            if (writer.failed) return -1;
            continue;
        }
        ++cursor;
        if (*cursor == '%') {
            const uint16_t percent = '%';
            ucrt_writer_write_wide(&writer, &percent, 1U);
            ++cursor;
            continue;
        }
        int left = 0, plus = 0, space = 0, alternate = 0, zero = 0;
        for (;;) {
            if (*cursor == '-') { left = 1; ++cursor; }
            else if (*cursor == '+') { plus = 1; ++cursor; }
            else if (*cursor == ' ') { space = 1; ++cursor; }
            else if (*cursor == '#') { alternate = 1; ++cursor; }
            else if (*cursor == '0') { zero = 1; ++cursor; }
            else break;
        }
        int width = 0;
        if (*cursor == '*') {
            width = va_arg(arguments, int);
            ++cursor;
            if (width < 0) {
                left = 1;
                width = -width;
            }
        } else {
            while (ucrt_digit((unsigned char)*cursor)) {
                width = width * 10 + (*cursor - '0');
                ++cursor;
            }
        }
        if (width > UCRT_FORMAT_WIDTH_MAX) width = UCRT_FORMAT_WIDTH_MAX;
        int precision = -1;
        if (*cursor == '.') {
            ++cursor;
            precision = 0;
            if (*cursor == '*') {
                precision = va_arg(arguments, int);
                ++cursor;
                if (precision < 0) precision = -1;
            } else {
                while (ucrt_digit((unsigned char)*cursor)) {
                    precision = precision * 10 + (*cursor - '0');
                    ++cursor;
                }
            }
            if (precision > UCRT_FORMAT_PRECISION_MAX)
                precision = UCRT_FORMAT_PRECISION_MAX;
        }
        int length = 0;
        if (*cursor == 'h') {
            ++cursor;
            if (*cursor == 'h') { length = 4; ++cursor; }
            else length = 3;
        } else if (*cursor == 'l') {
            ++cursor;
            if (*cursor == 'l') { length = 2; ++cursor; }
            else length = 1;
        } else if (*cursor == 'z') {
            length = 5;
            ++cursor;
        } else if (*cursor == 't') {
            length = 6;
            ++cursor;
        } else if (*cursor == 'j') {
            length = 7;
            ++cursor;
        } else if (*cursor == 'I') {
            ++cursor;
            if (*cursor == '6' && cursor[1] == '4') {
                length = 8;
                cursor += 2;
            }
        }
        if (!*cursor) {
            const uint16_t percent = '%';
            ucrt_writer_write_wide(&writer, &percent, 1U);
            break;
        }
        uint16_t conversion = *cursor++;

        if (conversion == 'd' || conversion == 'i') {
            int64_t value;
            if (length == 2 || length == 5 || length == 6 ||
                length == 7 || length == 8) {
                value = va_arg(arguments, int64_t);
            } else {
                value = (int64_t)(int32_t)va_arg(arguments, int);
                if (length == 3) value = (int16_t)value;
                else if (length == 4) value = (int8_t)value;
            }
            int negative = value < 0;
            uint64_t magnitude = negative
                ? (uint64_t)(-(value + 1)) + 1U : (uint64_t)value;
            ucrt_write_integer(&writer, magnitude, 10U, 0, negative,
                               plus, space, 0, left, zero, width, precision);
        } else if (conversion == 'u' || conversion == 'o' ||
                   conversion == 'x' || conversion == 'X') {
            uint64_t value;
            if (length == 2 || length == 5 || length == 7 ||
                length == 8) {
                value = va_arg(arguments, uint64_t);
            } else {
                value = (uint64_t)(uint32_t)va_arg(arguments, unsigned int);
                if (length == 3) value = (uint16_t)value;
                else if (length == 4) value = (uint8_t)value;
            }
            unsigned base = conversion == 'o' ? 8U
                : conversion == 'u' ? 10U : 16U;
            ucrt_write_integer(&writer, value, base, conversion == 'X',
                               0, 0, 0, alternate, left, zero, width,
                               precision);
        } else if (conversion == 'p') {
            uint64_t value = (uint64_t)(uintptr_t)va_arg(arguments, void *);
            ucrt_write_integer(&writer, value, 16U, 0, 0, 0, 0, 1,
                               left, zero, width, precision);
        } else if (conversion == 's' || conversion == 'S') {
            int narrow = conversion == 'S' || length == 3 || length == 4;
            if (narrow) {
                const char *text = va_arg(arguments, const char *);
                ucrt_write_string(&writer, text, left, width, precision);
            } else {
                const uint16_t *text =
                    va_arg(arguments, const uint16_t *);
                ucrt_write_wide_string(&writer, text, left, width,
                                       precision);
            }
        } else if (conversion == 'c' || conversion == 'C') {
            int narrow = conversion == 'C' || length == 3 || length == 4;
            int raw = va_arg(arguments, int);
            int padding = width > 1 ? width - 1 : 0;
            if (!left && padding) ucrt_writer_repeat(&writer, ' ', padding);
            if (narrow) {
                char character = (char)raw;
                ucrt_writer_write(&writer, &character, 1U);
            } else {
                uint16_t character = (uint16_t)raw;
                ucrt_writer_write_wide(&writer, &character, 1U);
            }
            if (left && padding) ucrt_writer_repeat(&writer, ' ', padding);
        } else if (conversion == 'f' || conversion == 'F' ||
                   conversion == 'e' || conversion == 'E' ||
                   conversion == 'g' || conversion == 'G') {
            double value = va_arg(arguments, double);
            ucrt_format_float(&writer, value, (char)conversion, plus, space,
                              alternate, left, zero, width, precision);
        } else if (conversion == 'a' || conversion == 'A') {
            (void)va_arg(arguments, double);
            ucrt_writer_write(&writer, "<float>", 7U);
        } else if (conversion == 'n') {
            void *target = va_arg(arguments, void *);
            if (target) {
                if (length == 2 || length == 5 || length == 6 ||
                    length == 7 || length == 8)
                    *(int64_t *)target = (int64_t)writer.total;
                else
                    *(int *)target = (int)writer.total;
            }
        } else {
            const uint16_t percent = '%';
            ucrt_writer_write_wide(&writer, &percent, 1U);
            ucrt_writer_write_wide(&writer, &conversion, 1U);
            continue;
        }
        if (writer.failed) return -1;
    }
    *output = writer;
    return writer.failed ? -1 : (int)writer.total;
}

UCRT_API int __cdecl __stdio_common_vfprintf(
    uint64_t options, void *stream, const char *format, void *locale,
    va_list arguments) {
    (void)options;
    (void)locale;
    if (!format) return -1;
    ucrt_writer_t writer;
    ucrt_stream_t *output = ucrt_stream_resolve(stream);
    ucrt_writer_init(&writer, output);
    if (writer.failed) return -1;
    return ucrt_format(&writer, format, arguments);
}

UCRT_API int __cdecl __stdio_common_vsprintf(
    uint64_t options, char *buffer, size_t buffer_count,
    const char *format, void *locale, va_list arguments) {
    (void)options;
    (void)locale;
    if (!format) return -1;
    ucrt_writer_t writer;
    ucrt_writer_init_buffer(&writer, buffer, buffer_count);
    if (writer.failed) return -1;
    int result = ucrt_format(&writer, format, arguments);
    if (buffer_count > 0 && buffer) {
        size_t terminal = (size_t)writer.total;
        if (terminal >= buffer_count) terminal = buffer_count - 1U;
        buffer[terminal] = 0;
    }
    return result;
}

UCRT_API int __cdecl vprintf(const char *format, va_list arguments) {
    return __stdio_common_vfprintf(0, __acrt_iob_func(1), format, 0,
                                   arguments);
}

UCRT_API int __cdecl printf(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = __stdio_common_vfprintf(
        0, __acrt_iob_func(1), format, 0, arguments);
    va_end(arguments);
    return result;
}

UCRT_API int __cdecl vfprintf(void *stream, const char *format,
                              va_list arguments) {
    return __stdio_common_vfprintf(0, stream, format, 0, arguments);
}

UCRT_API int __cdecl fprintf(void *stream, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = __stdio_common_vfprintf(0, stream, format, 0, arguments);
    va_end(arguments);
    return result;
}

UCRT_API int __cdecl vsprintf(char *buffer, const char *format,
                              va_list arguments) {
    return __stdio_common_vsprintf(
        0, buffer, (size_t)-1, format, 0, arguments);
}

UCRT_API int __cdecl sprintf(char *buffer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = __stdio_common_vsprintf(
        0, buffer, (size_t)-1, format, 0, arguments);
    va_end(arguments);
    return result;
}

UCRT_API int __cdecl vsnprintf(char *buffer, size_t count,
                               const char *format, va_list arguments) {
    return __stdio_common_vsprintf(
        0, buffer, count, format, 0, arguments);
}

UCRT_API int __cdecl snprintf(char *buffer, size_t count,
                              const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = __stdio_common_vsprintf(
        0, buffer, count, format, 0, arguments);
    va_end(arguments);
    return result;
}

static int ucrt_wide_vsnprintf(wchar_t *buffer, size_t count,
                               const wchar_t *format, va_list arguments) {
    if (!format) return -1;
    ucrt_writer_t writer;
    ucrt_writer_init_wide_buffer(&writer, (uint16_t *)buffer, count);
    if (writer.failed) return -1;
    int result = ucrt_wide_format(&writer, (const uint16_t *)format,
                                  arguments);
    if (buffer && count > 0) {
        size_t terminal = (size_t)writer.total;
        if (terminal >= count) terminal = count - 1U;
        buffer[terminal] = 0;
    }
    return result;
}

UCRT_API int __cdecl __stdio_common_vswprintf(
    uint64_t options, wchar_t *buffer, size_t buffer_count,
    const wchar_t *format, void *locale, va_list arguments) {
    (void)options;
    (void)locale;
    return ucrt_wide_vsnprintf(buffer, buffer_count, format, arguments);
}

UCRT_API int __cdecl swprintf(wchar_t *buffer, size_t count,
                              const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = ucrt_wide_vsnprintf(buffer, count, format, arguments);
    va_end(arguments);
    return result;
}

UCRT_API int __cdecl vswprintf(wchar_t *buffer, size_t count,
                               const wchar_t *format, va_list arguments) {
    return ucrt_wide_vsnprintf(buffer, count, format, arguments);
}

UCRT_API int __cdecl _snwprintf(wchar_t *buffer, size_t count,
                                const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = ucrt_wide_vsnprintf(buffer, count, format, arguments);
    va_end(arguments);
    return result;
}

UCRT_API int __cdecl _vsnwprintf(wchar_t *buffer, size_t count,
                                 const wchar_t *format, va_list arguments) {
    return ucrt_wide_vsnprintf(buffer, count, format, arguments);
}

UCRT_API int __cdecl __stdio_common_vfwprintf(
    uint64_t options, void *stream, const uint16_t *format, void *locale,
    va_list arguments) {
    (void)options;
    (void)locale;
    if (!format) return -1;
    ucrt_stream_t *output = ucrt_stream_resolve(stream);
    ucrt_writer_t writer;
    ucrt_writer_init_wide_stream(&writer, output);
    if (writer.failed) return -1;
    return ucrt_wide_format(&writer, format, arguments);
}

UCRT_API int __cdecl vfwprintf(void *stream, const wchar_t *format,
                               va_list arguments) {
    return __stdio_common_vfwprintf(0, stream, (const uint16_t *)format, 0,
                                    arguments);
}

UCRT_API int __cdecl fwprintf(void *stream, const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = __stdio_common_vfwprintf(
        0, stream, (const uint16_t *)format, 0, arguments);
    va_end(arguments);
    return result;
}

UCRT_API int __cdecl vwprintf(const wchar_t *format, va_list arguments) {
    return __stdio_common_vfwprintf(
        0, __acrt_iob_func(1), (const uint16_t *)format, 0, arguments);
}

UCRT_API int __cdecl wprintf(const wchar_t *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int result = __stdio_common_vfwprintf(
        0, __acrt_iob_func(1), (const uint16_t *)format, 0, arguments);
    va_end(arguments);
    return result;
}

UCRT_API int __cdecl __C_specific_handler(void *exception_record,
                                          void *establisher_frame,
                                          void *context_record,
                                          void *dispatcher_context) {
    (void)exception_record;
    (void)establisher_frame;
    (void)context_record;
    (void)dispatcher_context;
    return 1; /* ExceptionContinueSearch; no SEH dispatch is implemented. */
}
