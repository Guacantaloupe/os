#include <stdint.h>
#include <stddef.h>

#include "../include/abi/syscall.h"
#include "../include/abi/win32_memory.h"
#include "../include/abi/win32_time.h"
#include "../include/abi/win32_find.h"
#include "../include/abi/win32_system.h"
#include "../include/abi/win32_disk.h"
#include "../include/abi/win64_process.h"

#define WIN32_ERROR_MOD_NOT_FOUND 126U
#define WIN32_ERROR_PROC_NOT_FOUND 127U
#define WIN32_ERROR_INSUFFICIENT_BUFFER 122U
#define WIN32_ERROR_ENVVAR_NOT_FOUND 203U
#define WIN32_ERROR_INVALID_PARAMETER 87U
#define WIN32_ERROR_NO_UNICODE_TRANSLATION 1113U
#define WIN32_ERROR_INVALID_FLAGS 1004U
#define WIN32_ERROR_FILE_NOT_FOUND 2U
#define WIN32_ERROR_PATH_NOT_FOUND 3U
#define WIN32_ERROR_TOO_MANY_OPEN_FILES 4U
#define WIN32_ERROR_INVALID_HANDLE 6U
#define WIN32_ERROR_NOT_ENOUGH_MEMORY 8U
#define WIN32_ERROR_FILENAME_EXCED_RANGE 206U
#define WIN32_ERROR_NO_MORE_ITEMS 259U
#define WIN32_ERROR_DIRECTORY 267U
#define WIN32_ERROR_INVALID_ADDRESS 487U
#define WIN32_ERROR_NOACCESS 998U
#define WIN32_TLS_SLOT_COUNT 64U
#define WIN32_VIRTUAL_ALLOCATION_LIMIT 128U
#define WIN32_TLS_OUT_OF_INDEXES 0xFFFFFFFFU
#define WIN32_CP_ACP 0U
#define WIN32_CP_UTF8 65001U
#define WIN32_MB_ERR_INVALID_CHARS 0x00000008U
#define WIN32_WC_ERR_INVALID_CHARS 0x00000080U
#define WIN32_WC_NO_BEST_FIT_CHARS 0x00000400U
#define WIN32_STARTF_USESHOWWINDOW 0x00000001U
#define WIN32_STARTF_USESTDHANDLES 0x00000100U
#define WIN32_STARTUPINFO_SIZE 104U

__declspec(dllexport) int pe_smoke_dll_export(int value) {
    return value + 1;
}

__declspec(dllexport) void *GetStdHandle(int32_t standard_handle) {
    uint64_t result;
    uint64_t selector = (uint64_t)(int64_t)standard_handle;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_STD_HANDLE),
                       "D"(selector)
                     : "rcx", "r11", "memory");
    return (void *)(uintptr_t)result;
}

__declspec(dllexport) int WriteFile(void *handle, const void *buffer,
                                    uint32_t bytes_to_write,
                                    uint32_t *bytes_written,
                                    void *overlapped) {
    uint64_t result;
    register uint64_t r10 __asm__("r10") =
        (uint64_t)(uintptr_t)bytes_written;
    register uint64_t r8 __asm__("r8") = (uint64_t)(uintptr_t)overlapped;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_WRITE_FILE),
                       "D"((uint64_t)(uintptr_t)handle),
                       "S"((uint64_t)(uintptr_t)buffer),
                       "d"((uint64_t)bytes_to_write), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return result != 0;
}

__declspec(dllexport) __attribute__((noreturn)) void ExitProcess(
    uint32_t exit_code) {
    __asm__ volatile("syscall"
                     :
                     : "a"((uint64_t)SYS_WIN32_EXIT_PROCESS),
                       "D"((uint64_t)exit_code)
                     : "rcx", "r11", "memory");
    __builtin_unreachable();
}

__declspec(dllexport) uint32_t GetLastError(void) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_LAST_ERROR)
                     : "rcx", "r11", "memory");
    return (uint32_t)result;
}

__declspec(dllexport) void SetLastError(uint32_t error) {
    uint64_t ignored;
    __asm__ volatile("syscall"
                     : "=a"(ignored)
                     : "a"((uint64_t)SYS_WIN32_SET_LAST_ERROR),
                       "D"((uint64_t)error)
                     : "rcx", "r11", "memory");
}

__declspec(dllexport) uint32_t GetCurrentThreadId(void) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_CURRENT_THREAD_ID)
                     : "rcx", "r11", "memory");
    return (uint32_t)result;
}

__declspec(dllexport) uint32_t GetCurrentProcessId(void) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_CURRENT_PROCESS_ID)
                     : "rcx", "r11", "memory");
    return (uint32_t)result;
}

__declspec(dllexport) void *GetCurrentProcess(void) {
    return (void *)(uintptr_t)-1;
}

__declspec(dllexport) void *GetCurrentThread(void) {
    return (void *)(uintptr_t)-2;
}

__declspec(dllexport) uint32_t GetFileType(void *handle) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_FILE_TYPE),
                       "D"((uint64_t)(uintptr_t)handle)
                     : "rcx", "r11", "memory");
    return (uint32_t)result;
}

__declspec(dllexport) void Sleep(uint32_t milliseconds) {
    uint64_t ignored;
    __asm__ volatile("syscall"
                     : "=a"(ignored)
                     : "a"((uint64_t)SYS_WIN32_SLEEP),
                       "D"((uint64_t)milliseconds)
                     : "rcx", "r11", "memory");
}

__declspec(dllexport) uint64_t GetTickCount64(void) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_TICK_COUNT64)
                     : "rcx", "r11", "memory");
    return result;
}

__declspec(dllexport) int QueryPerformanceFrequency(uint64_t *value) {
    if (!value) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    *value = 1000ULL;
    return 1;
}

__declspec(dllexport) int QueryPerformanceCounter(uint64_t *value) {
    if (!value) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    *value = GetTickCount64();
    return 1;
}

__declspec(dllexport) void GetSystemTimeAsFileTime(void *file_time) {
    if (!file_time) return;
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_SYSTEM_TIME_AS_FILETIME),
                       "D"((uint64_t)(uintptr_t)file_time)
                     : "rcx", "r11", "memory");
    if (result != 0) *(volatile uint64_t *)file_time = 0;
}

__declspec(dllexport) void GetSystemTimePreciseAsFileTime(void *file_time) {
    GetSystemTimeAsFileTime(file_time);
}

/* UTC-only Win32 time conversion shim.  The OS exposes a UTC realtime clock;
 * local time therefore equals UTC and the timezone information has zero bias
 * and no daylight-saving transition. */
#define WIN32_TIME_TICKS_PER_DAY 864000000000ULL

static int win32_time_is_leap_year(uint32_t year) {
    return (year % 4U) == 0U &&
           ((year % 100U) != 0U || (year % 400U) == 0U);
}

static uint32_t win32_time_days_in_month(uint32_t year, uint32_t month) {
    switch (month) {
    case 1: case 3: case 5: case 7: case 8: case 10: case 12:
        return 31U;
    case 4: case 6: case 9: case 11:
        return 30U;
    case 2:
        return win32_time_is_leap_year(year) ? 29U : 28U;
    default:
        return 0U;
    }
}

static void win32_time_zero_system_time(win32_system_time_t *value) {
    value->wYear = 0;
    value->wMonth = 0;
    value->wDayOfWeek = 0;
    value->wDay = 0;
    value->wHour = 0;
    value->wMinute = 0;
    value->wSecond = 0;
    value->wMilliseconds = 0;
}

static int win32_time_filetime_to_systemtime(
    const win32_file_time_t *file_time, win32_system_time_t *system_time) {
    if (!file_time || !system_time) return 0;
    uint64_t ticks = ((uint64_t)file_time->dwHighDateTime << 32) |
                     (uint64_t)file_time->dwLowDateTime;
    uint64_t days = ticks / WIN32_TIME_TICKS_PER_DAY;
    uint64_t remainder = ticks % WIN32_TIME_TICKS_PER_DAY;
    uint64_t cycles = days / 146097ULL;
    uint64_t day_in_cycle = days % 146097ULL;
    uint32_t year = 1601U + (uint32_t)(cycles * 400ULL);
    if (year > 30827U) return 0;
    for (;;) {
        uint32_t year_days = 365U + (win32_time_is_leap_year(year) ? 1U : 0U);
        if (day_in_cycle < year_days) break;
        day_in_cycle -= year_days;
        ++year;
        if (year > 30827U) return 0;
    }
    uint32_t month = 1U;
    while (month <= 12U) {
        uint32_t month_days = win32_time_days_in_month(year, month);
        if (day_in_cycle < month_days) break;
        day_in_cycle -= month_days;
        ++month;
    }
    if (month > 12U) return 0;
    uint64_t total_ms = remainder / 10000ULL;
    uint64_t total_seconds = total_ms / 1000ULL;
    uint64_t total_minutes = total_seconds / 60ULL;
    system_time->wYear = (uint16_t)year;
    system_time->wMonth = (uint16_t)month;
    system_time->wDayOfWeek = (uint16_t)((days + 1ULL) % 7ULL);
    system_time->wDay = (uint16_t)(day_in_cycle + 1ULL);
    system_time->wHour = (uint16_t)((total_minutes / 60ULL) % 24ULL);
    system_time->wMinute = (uint16_t)(total_minutes % 60ULL);
    system_time->wSecond = (uint16_t)(total_seconds % 60ULL);
    system_time->wMilliseconds = (uint16_t)(total_ms % 1000ULL);
    return 1;
}

static int win32_time_systemtime_to_filetime(
    const win32_system_time_t *system_time, win32_file_time_t *file_time) {
    if (!system_time || !file_time) return 0;
    uint32_t year = system_time->wYear;
    if (year < 1601U || year > 30827U ||
        system_time->wMonth < 1U || system_time->wMonth > 12U ||
        system_time->wHour > 23U || system_time->wMinute > 59U ||
        system_time->wSecond > 59U || system_time->wMilliseconds > 999U)
        return 0;
    uint32_t month = system_time->wMonth;
    uint32_t month_days = win32_time_days_in_month(year, month);
    if (system_time->wDay < 1U || system_time->wDay > month_days) return 0;
    uint32_t years_since_1601 = year - 1601U;
    uint64_t cycles = years_since_1601 / 400U;
    uint32_t year_in_cycle = years_since_1601 % 400U;
    uint32_t base_year = year - year_in_cycle;
    uint64_t days = cycles * 146097ULL;
    for (uint32_t y = base_year; y < year; ++y)
        days += 365U + (win32_time_is_leap_year(y) ? 1U : 0U);
    for (uint32_t m = 1U; m < month; ++m)
        days += win32_time_days_in_month(year, m);
    days += (uint64_t)(system_time->wDay - 1U);
    uint64_t total_ms = ((uint64_t)system_time->wHour * 3600ULL +
                         (uint64_t)system_time->wMinute * 60ULL +
                         (uint64_t)system_time->wSecond) * 1000ULL +
                        (uint64_t)system_time->wMilliseconds;
    uint64_t ticks = days * WIN32_TIME_TICKS_PER_DAY + total_ms * 10000ULL;
    file_time->dwLowDateTime = (uint32_t)(ticks & 0xFFFFFFFFULL);
    file_time->dwHighDateTime = (uint32_t)(ticks >> 32);
    return 1;
}

__declspec(dllexport) void GetSystemTime(win32_system_time_t *system_time) {
    if (!system_time) return;
    win32_file_time_t file_time;
    GetSystemTimeAsFileTime(&file_time);
    if (!win32_time_filetime_to_systemtime(&file_time, system_time))
        win32_time_zero_system_time(system_time);
}

__declspec(dllexport) void GetLocalTime(win32_system_time_t *system_time) {
    GetSystemTime(system_time);
}

__declspec(dllexport) int FileTimeToSystemTime(
    const win32_file_time_t *file_time, win32_system_time_t *system_time) {
    if (!file_time || !system_time) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (!win32_time_filetime_to_systemtime(file_time, system_time)) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    return 1;
}

__declspec(dllexport) int SystemTimeToFileTime(
    const win32_system_time_t *system_time, win32_file_time_t *file_time) {
    if (!system_time || !file_time) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (!win32_time_systemtime_to_filetime(system_time, file_time)) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    return 1;
}

__declspec(dllexport) int FileTimeToLocalFileTime(
    const win32_file_time_t *file_time, win32_file_time_t *local_file_time) {
    if (!file_time || !local_file_time) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    local_file_time->dwLowDateTime = file_time->dwLowDateTime;
    local_file_time->dwHighDateTime = file_time->dwHighDateTime;
    return 1;
}

__declspec(dllexport) int LocalFileTimeToFileTime(
    const win32_file_time_t *local_file_time, win32_file_time_t *file_time) {
    if (!local_file_time || !file_time) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    file_time->dwLowDateTime = local_file_time->dwLowDateTime;
    file_time->dwHighDateTime = local_file_time->dwHighDateTime;
    return 1;
}

__declspec(dllexport) uint32_t GetTimeZoneInformation(
    win32_time_zone_information_t *time_zone_information) {
    if (!time_zone_information) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return WIN32_TIME_ZONE_ID_INVALID;
    }
    time_zone_information->Bias = 0;
    for (uint32_t i = 0; i < 32U; ++i) {
        uint16_t c = 0;
        if (i == 0U) c = 'U';
        else if (i == 1U) c = 'T';
        else if (i == 2U) c = 'C';
        time_zone_information->StandardName[i] = c;
        time_zone_information->DaylightName[i] = c;
    }
    win32_time_zero_system_time(&time_zone_information->StandardDate);
    win32_time_zero_system_time(&time_zone_information->DaylightDate);
    time_zone_information->StandardBias = 0;
    time_zone_information->DaylightBias = 0;
    return WIN32_TIME_ZONE_ID_UNKNOWN;
}

/* Read the normalized process parameters through the standard Win64 TEB/PEB
 * chain. The kernel maps these structures read/write in every Win64 process. */
static const win64_peb_prefix_t *win32_peb(void) {
    uint64_t peb = 0;
    __asm__ volatile("movq %%gs:0x60, %0" : "=r"(peb));
    if (!peb) return 0;
    return (const win64_peb_prefix_t *)(uintptr_t)peb;
}

static const win64_process_parameters_t *win32_process_parameters(void) {
    const win64_peb_prefix_t *process = win32_peb();
    if (!process || !process->process_parameters) return 0;
    return (const win64_process_parameters_t *)(uintptr_t)
        process->process_parameters;
}

static const win64_ldr_data_table_entry_t *win32_find_module(
    uint64_t module_base);

static uint16_t win32_fold_ascii(uint16_t ch) {
    return ch >= 'A' && ch <= 'Z' ? (uint16_t)(ch + ('a' - 'A')) : ch;
}

__declspec(dllexport) void *GetModuleHandleW(const uint16_t *module_name) {
    const win64_peb_prefix_t *peb = win32_peb();
    if (!peb) return 0;
    if (!module_name) return (void *)(uintptr_t)peb->image_base_address;

    uint32_t name_length = 0;
    while (name_length < 260U && module_name[name_length]) ++name_length;
    if (!name_length || name_length == 260U) {
        SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
        return 0;
    }
    uint32_t requested_base = 0;
    for (uint32_t i = 0; i < name_length; ++i) {
        if (module_name[i] == '/' || module_name[i] == '\\')
            requested_base = i + 1U;
    }
    uint32_t requested_length = name_length - requested_base;
    if (requested_length && peb->loader_data) {
        const win64_ldr_data_t *loader =
            (const win64_ldr_data_t *)(uintptr_t)peb->loader_data;
        const win64_list_entry_t *head =
            &loader->in_load_order_module_list;
        uint64_t head_address = peb->loader_data +
            offsetof(win64_ldr_data_t, in_load_order_module_list);
        uint64_t link_address = head->flink;
        for (uint32_t visited = 0;
             visited < WIN64_LOADER_MODULE_LIMIT &&
                 link_address != head_address;
             ++visited) {
            const win64_ldr_data_table_entry_t *entry =
                (const win64_ldr_data_table_entry_t *)(uintptr_t)link_address;
            const win64_unicode_string_t *base_name = &entry->base_dll_name;
            if (base_name->buffer && !(base_name->length & 1U)) {
                const uint16_t *candidate =
                    (const uint16_t *)(uintptr_t)base_name->buffer;
                uint32_t candidate_length = base_name->length / 2U;
                uint32_t candidate_base = 0;
                for (uint32_t i = 0; i < candidate_length; ++i) {
                    if (candidate[i] == '/' || candidate[i] == '\\')
                        candidate_base = i + 1U;
                }
                candidate_length -= candidate_base;
                if (candidate_length == requested_length) {
                    uint32_t i = 0;
                    for (; i < requested_length; ++i) {
                        if (win32_fold_ascii(
                                module_name[requested_base + i]) !=
                            win32_fold_ascii(candidate[candidate_base + i]))
                            break;
                    }
                    if (i == requested_length)
                        return (void *)(uintptr_t)entry->dll_base;
                }
            }
            link_address = entry->in_load_order_links.flink;
        }
    }
    SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
    return 0;
}

__declspec(dllexport) uint32_t GetModuleFileNameW(
    void *module, uint16_t *filename, uint32_t size) {
    if (!filename || !size) {
        SetLastError(87U); /* ERROR_INVALID_PARAMETER */
        return 0;
    }
    const win64_unicode_string_t *source = 0;
    const win64_peb_prefix_t *peb = win32_peb();
    if (!peb) {
        SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
        return 0;
    }
    uint64_t requested_base = (uint64_t)(uintptr_t)module;
    if (!requested_base || requested_base == peb->image_base_address) {
        const win64_process_parameters_t *parameters =
            win32_process_parameters();
        if (parameters) source = &parameters->image_path_name;
    } else {
        const win64_ldr_data_table_entry_t *entry =
            win32_find_module(requested_base);
        if (entry) source = &entry->full_dll_name;
    }
    if (!source || !source->buffer || (source->length & 1U)) {
        SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
        return 0;
    }
    uint32_t length = source->length / sizeof(uint16_t);
    if (!length) {
        SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
        return 0;
    }
    const uint16_t *path = (const uint16_t *)(uintptr_t)source->buffer;
    uint32_t copied = length;
    if (copied >= size) copied = size - 1U;
    for (uint32_t i = 0; i < copied; ++i) filename[i] = path[i];
    filename[copied] = 0;
    if (length >= size) {
        SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    return length;
}

static int win32_ascii_module_name_to_wide(const char *source,
                                            uint16_t *destination,
                                            uint32_t capacity) {
    if (!source || !destination || !capacity) return -1;
    for (uint32_t i = 0; i < capacity; ++i) {
        unsigned char ch = (unsigned char)source[i];
        if (!ch) {
            if (!i) return -1;
            destination[i] = 0;
            return 0;
        }
        if (ch >= 0x80U) return -1;
        destination[i] = ch;
    }
    return -1;
}

__declspec(dllexport) void *GetModuleHandleA(const char *module_name) {
    if (!module_name) return GetModuleHandleW(0);
    uint16_t wide_name[260];
    if (win32_ascii_module_name_to_wide(
            module_name, wide_name,
            (uint32_t)(sizeof(wide_name) / sizeof(wide_name[0]))) != 0) {
        SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
        return 0;
    }
    return GetModuleHandleW(wide_name);
}

static int win32_module_reference_adjust(
    win64_ldr_data_table_entry_t *entry, int acquire) {
    if (!entry) return 0;
    uint16_t current = __atomic_load_n(&entry->load_count, __ATOMIC_ACQUIRE);
    for (;;) {
        if (!current || (acquire && current == UINT16_MAX)) return 0;
        uint16_t next = acquire ? (uint16_t)(current + 1U)
                                : (current > 1U
                                       ? (uint16_t)(current - 1U)
                                       : current);
        if (next == current) return 1; /* Keep the startup graph pinned. */
        if (__atomic_compare_exchange_n(&entry->load_count, &current, next,
                                        0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            return 1;
    }
}

/* The boot loader maps the executable's complete import graph before entry.
 * These APIs reference modules in that graph; they do not load a new file. */
__declspec(dllexport) void *LoadLibraryW(const uint16_t *module_name) {
    if (!module_name) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    void *module = GetModuleHandleW(module_name);
    if (!module) {
        SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
        return 0;
    }
    const win64_peb_prefix_t *peb = win32_peb();
    if (peb && (uint64_t)(uintptr_t)module == peb->image_base_address) {
        SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
        return 0;
    }
    win64_ldr_data_table_entry_t *entry =
        (win64_ldr_data_table_entry_t *)win32_find_module(
            (uint64_t)(uintptr_t)module);
    if (!win32_module_reference_adjust(entry, 1)) {
        SetLastError(WIN32_ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    return module;
}

__declspec(dllexport) void *LoadLibraryA(const char *module_name) {
    uint16_t wide_name[260];
    if (win32_ascii_module_name_to_wide(
            module_name, wide_name,
            (uint32_t)(sizeof(wide_name) / sizeof(wide_name[0]))) != 0) {
        SetLastError(module_name ? WIN32_ERROR_NO_UNICODE_TRANSLATION
                                 : WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    return LoadLibraryW(wide_name);
}

__declspec(dllexport) int FreeLibrary(void *module) {
    if (!module) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    const win64_peb_prefix_t *peb = win32_peb();
    uint64_t base = (uint64_t)(uintptr_t)module;
    if (peb && base == peb->image_base_address) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    win64_ldr_data_table_entry_t *entry =
        (win64_ldr_data_table_entry_t *)win32_find_module(base);
    if (entry && win32_module_reference_adjust(entry, 0)) return 1;
    SetLastError(WIN32_ERROR_MOD_NOT_FOUND);
    return 0;
}

__declspec(dllexport) uint32_t GetModuleFileNameA(
    void *module, char *filename, uint32_t size) {
    enum { WIDE_PATH_CAPACITY = 1024 };
    if (!filename || !size) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint16_t wide_path[WIDE_PATH_CAPACITY];
    uint32_t wide_length = GetModuleFileNameW(
        module, wide_path, WIDE_PATH_CAPACITY);
    if (!wide_length) return 0;
    int truncated = wide_length >= WIDE_PATH_CAPACITY;
    if (truncated) wide_length = WIDE_PATH_CAPACITY - 1U;
    uint32_t copied = wide_length < size - 1U ? wide_length : size - 1U;
    if (copied < wide_length) truncated = 1;
    for (uint32_t i = 0; i < copied; ++i) {
        if (wide_path[i] > 0x7FU) {
            SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
            return 0;
        }
    }
    for (uint32_t i = 0; i < copied; ++i)
        filename[i] = (char)wide_path[i];
    filename[copied] = '\0';
    if (truncated) {
        SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    return copied;
}

static uint16_t win32_pe_u16(const uint8_t *image, uint32_t offset) {
    return (uint16_t)image[offset] | (uint16_t)((uint16_t)image[offset + 1U] << 8);
}

static uint32_t win32_pe_u32(const uint8_t *image, uint32_t offset) {
    return (uint32_t)image[offset] |
           ((uint32_t)image[offset + 1U] << 8) |
           ((uint32_t)image[offset + 2U] << 16) |
           ((uint32_t)image[offset + 3U] << 24);
}

static int win32_pe_range(uint32_t image_size, uint32_t rva, uint64_t length) {
    return rva <= image_size && length <= (uint64_t)image_size - rva;
}

static const win64_ldr_data_table_entry_t *win32_find_module(
    uint64_t module_base) {
    const win64_peb_prefix_t *peb = win32_peb();
    if (!peb || !peb->loader_data || !module_base) return 0;
    const win64_ldr_data_t *loader =
        (const win64_ldr_data_t *)(uintptr_t)peb->loader_data;
    const win64_list_entry_t *head = &loader->in_load_order_module_list;
    uint64_t head_address = peb->loader_data +
        offsetof(win64_ldr_data_t, in_load_order_module_list);
    uint64_t link_address = head->flink;
    for (uint32_t visited = 0;
         visited < WIN64_LOADER_MODULE_LIMIT && link_address != head_address;
         ++visited) {
        const win64_ldr_data_table_entry_t *entry =
            (const win64_ldr_data_table_entry_t *)(uintptr_t)link_address;
        if (entry->dll_base == module_base) return entry;
        link_address = entry->in_load_order_links.flink;
    }
    return 0;
}

static int win32_export_name_equal(const uint8_t *image, uint32_t image_size,
                                   uint32_t rva, const char *requested) {
    for (uint32_t i = 0; i < 512U; ++i) {
        if (!win32_pe_range(image_size, rva, (uint64_t)i + 1U)) return 0;
        char current = (char)image[rva + i];
        if (current != requested[i]) return 0;
        if (!current) return i != 0;
    }
    return 0;
}

static uint64_t win32_get_proc_address_depth(uint64_t module_base,
                                             const char *name,
                                             uint16_t ordinal,
                                             int by_ordinal,
                                             uint32_t depth) {
    if (depth >= 16U) return 0;
    const win64_ldr_data_table_entry_t *module =
        win32_find_module(module_base);
    if (!module || !module->size_of_image) return 0;
    const uint8_t *image = (const uint8_t *)(uintptr_t)module_base;
    uint32_t image_size = module->size_of_image;
    if (!win32_pe_range(image_size, 0, 64U) ||
        win32_pe_u16(image, 0) != 0x5A4DU) return 0;
    uint32_t nt_offset = win32_pe_u32(image, 0x3CU);
    if (!win32_pe_range(image_size, nt_offset, 24U) ||
        win32_pe_u32(image, nt_offset) != 0x00004550U) return 0;
    uint16_t optional_size = win32_pe_u16(image, nt_offset + 20U);
    uint32_t optional = nt_offset + 24U;
    if (!win32_pe_range(image_size, optional, optional_size) ||
        optional_size < 120U || win32_pe_u16(image, optional) != 0x020BU ||
        win32_pe_u32(image, optional + 56U) != image_size ||
        win32_pe_u32(image, optional + 108U) == 0) return 0;

    uint32_t export_rva = win32_pe_u32(image, optional + 112U);
    uint32_t export_size = win32_pe_u32(image, optional + 116U);
    if (!export_rva || export_size < 40U ||
        !win32_pe_range(image_size, export_rva, export_size)) return 0;
    uint32_t ordinal_base = win32_pe_u32(image, export_rva + 16U);
    uint32_t function_count = win32_pe_u32(image, export_rva + 20U);
    uint32_t name_count = win32_pe_u32(image, export_rva + 24U);
    uint32_t functions_rva = win32_pe_u32(image, export_rva + 28U);
    uint32_t names_rva = win32_pe_u32(image, export_rva + 32U);
    uint32_t ordinals_rva = win32_pe_u32(image, export_rva + 36U);
    if (!function_count ||
        !win32_pe_range(image_size, functions_rva,
                        (uint64_t)function_count * 4U)) return 0;

    uint32_t function_index = UINT32_MAX;
    if (by_ordinal) {
        if (ordinal < ordinal_base ||
            (uint32_t)ordinal - ordinal_base >= function_count) return 0;
        function_index = (uint32_t)ordinal - ordinal_base;
    } else {
        uint32_t requested_length = 0;
        while (requested_length < 512U && name[requested_length])
            ++requested_length;
        if (!requested_length || requested_length == 512U ||
            !win32_pe_range(image_size, names_rva,
                            (uint64_t)name_count * 4U) ||
            !win32_pe_range(image_size, ordinals_rva,
                            (uint64_t)name_count * 2U)) return 0;
        for (uint32_t i = 0; i < name_count; ++i) {
            uint32_t name_rva = win32_pe_u32(image, names_rva + i * 4U);
            if (!win32_export_name_equal(image, image_size, name_rva,
                                             name)) continue;
            function_index = win32_pe_u16(image, ordinals_rva + i * 2U);
            break;
        }
        if (function_index == UINT32_MAX || function_index >= function_count)
            return 0;
    }

    uint32_t function_rva =
        win32_pe_u32(image, functions_rva + function_index * 4U);
    if (!function_rva || function_rva >= image_size) return 0;
    uint64_t export_end = (uint64_t)export_rva + export_size;
    if (function_rva >= export_rva && function_rva < export_end) {
        char forwarder[512];
        uint32_t length = 0;
        while (length < sizeof(forwarder) - 1U &&
               (uint64_t)function_rva + length < export_end &&
               image[function_rva + length]) {
            forwarder[length] = (char)image[function_rva + length];
            ++length;
        }
        if (!length || length == sizeof(forwarder) - 1U ||
            (uint64_t)function_rva + length >= export_end ||
            image[function_rva + length] != 0) return 0;
        forwarder[length] = 0;
        uint32_t separator = UINT32_MAX;
        for (uint32_t i = 0; i < length; ++i)
            if (forwarder[i] == '.') separator = i;
        if (separator == UINT32_MAX || !separator || separator + 1U >= length)
            return 0;

        uint16_t module_name[260];
        uint32_t module_length = separator;
        if (module_length >= 256U) return 0;
        int has_extension = 0;
        for (uint32_t i = 0; i < module_length; ++i) {
            unsigned char ch = (unsigned char)forwarder[i];
            if (ch < 0x21U || ch > 0x7EU) return 0;
            if (ch == '.') has_extension = 1;
            module_name[i] = ch;
        }
        if (!has_extension) {
            module_name[module_length++] = '.';
            module_name[module_length++] = 'd';
            module_name[module_length++] = 'l';
            module_name[module_length++] = 'l';
        }
        module_name[module_length] = 0;
        void *forwarded_module = GetModuleHandleW(module_name);
        if (!forwarded_module) return 0;

        const char *forwarded_name = &forwarder[separator + 1U];
        if (forwarded_name[0] == '#') {
            uint32_t forwarded_ordinal = 0;
            if (!forwarded_name[1]) return 0;
            for (uint32_t i = 1; forwarded_name[i]; ++i) {
                if (forwarded_name[i] < '0' || forwarded_name[i] > '9')
                    return 0;
                uint32_t digit = (uint32_t)(forwarded_name[i] - '0');
                if (forwarded_ordinal > (UINT16_MAX - digit) / 10U)
                    return 0;
                forwarded_ordinal = forwarded_ordinal * 10U + digit;
            }
            return win32_get_proc_address_depth(
                (uint64_t)(uintptr_t)forwarded_module, 0,
                (uint16_t)forwarded_ordinal, 1, depth + 1U);
        }
        return win32_get_proc_address_depth(
            (uint64_t)(uintptr_t)forwarded_module, forwarded_name, 0, 0,
            depth + 1U);
    }
    if (!win32_pe_range(image_size, function_rva, 1U) ||
        module_base > UINT64_MAX - function_rva) return 0;
    return module_base + function_rva;
}

__declspec(dllexport) void (*GetProcAddress(void *module,
                                             const char *name_or_ordinal))(void) {
    uint64_t raw_name = (uint64_t)(uintptr_t)name_or_ordinal;
    uint64_t address = 0;
    if (module && name_or_ordinal) {
        if ((raw_name >> 16) == 0) {
            address = win32_get_proc_address_depth(
                (uint64_t)(uintptr_t)module, 0, (uint16_t)raw_name, 1, 0);
        } else {
            address = win32_get_proc_address_depth(
                (uint64_t)(uintptr_t)module, name_or_ordinal, 0, 0, 0);
        }
    }
    if (!address) {
        SetLastError(module ? WIN32_ERROR_PROC_NOT_FOUND
                            : WIN32_ERROR_MOD_NOT_FOUND);
        return 0;
    }
    return (void (*)(void))(uintptr_t)address;
}

__declspec(dllexport) const uint16_t *GetCommandLineW(void) {
    const win64_process_parameters_t *parameters = win32_process_parameters();
    if (!parameters) return 0;
    return (const uint16_t *)(uintptr_t)parameters->command_line.buffer;
}

static char win32_ansi_command_line[1024];

__declspec(dllexport) const char *GetCommandLineA(void) {
    const uint16_t *wide = GetCommandLineW();
    if (!wide) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint32_t i = 0;
    for (; wide[i] && i + 1U < (uint32_t)sizeof(win32_ansi_command_line); ++i) {
        if (wide[i] > 0x7FU) {
            SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
            return 0;
        }
        win32_ansi_command_line[i] = (char)wide[i];
    }
    if (wide[i]) SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
    win32_ansi_command_line[i] = '\0';
    return win32_ansi_command_line;
}

typedef struct __attribute__((packed)) {
    uint32_t cb;
    uint32_t reserved0;
    uint64_t lp_reserved;
    uint64_t lp_desktop;
    uint64_t lp_title;
    uint32_t dw_x;
    uint32_t dw_y;
    uint32_t dw_x_size;
    uint32_t dw_y_size;
    uint32_t dw_x_count_chars;
    uint32_t dw_y_count_chars;
    uint32_t dw_fill_attribute;
    uint32_t dw_flags;
    uint16_t w_show_window;
    uint16_t cb_reserved2;
    uint32_t reserved1;
    uint64_t lp_reserved2;
    uint64_t h_std_input;
    uint64_t h_std_output;
    uint64_t h_std_error;
} win32_startup_info_x64_t;

_Static_assert(sizeof(win32_startup_info_x64_t) == WIN32_STARTUPINFO_SIZE,
               "STARTUPINFO AMD64 layout");

static void win32_startup_info_fill(void *startup_info) {
    if (!startup_info) return;
    win32_startup_info_x64_t *info =
        (win32_startup_info_x64_t *)startup_info;
    info->cb = WIN32_STARTUPINFO_SIZE;
    info->reserved0 = 0;
    info->lp_reserved = 0;
    info->lp_desktop = 0;
    info->lp_title = 0;
    info->dw_x = 0;
    info->dw_y = 0;
    info->dw_x_size = 0;
    info->dw_y_size = 0;
    info->dw_x_count_chars = 0;
    info->dw_y_count_chars = 0;
    info->dw_fill_attribute = 0;
    info->dw_flags = WIN32_STARTF_USESHOWWINDOW |
                     WIN32_STARTF_USESTDHANDLES;
    info->w_show_window = 10U;
    info->cb_reserved2 = 0;
    info->reserved1 = 0;
    info->lp_reserved2 = 0;
    info->h_std_input = (uint64_t)(uintptr_t)GetStdHandle(-10);
    info->h_std_output = (uint64_t)(uintptr_t)GetStdHandle(-11);
    info->h_std_error = (uint64_t)(uintptr_t)GetStdHandle(-12);
}

__declspec(dllexport) void GetStartupInfoW(void *startup_info) {
    win32_startup_info_fill(startup_info);
}

__declspec(dllexport) void GetStartupInfoA(void *startup_info) {
    win32_startup_info_fill(startup_info);
}

__declspec(dllexport) uint16_t *GetEnvironmentStringsW(void) {
    const win64_process_parameters_t *parameters = win32_process_parameters();
    if (!parameters) return 0;
    return (uint16_t *)(uintptr_t)parameters->environment;
}

__declspec(dllexport) int FreeEnvironmentStringsW(uint16_t *environment) {
    uint16_t *current = GetEnvironmentStringsW();
    if (current && environment == current) return 1;
    SetLastError(87U); /* ERROR_INVALID_PARAMETER */
    return 0;
}

/* Bounded Win32 path resolution.  The kernel VFS bridge accepts only
 * absolute ASCII paths; this user-mode layer supplies a process-local current
 * directory and collapses . and .. before the kernel sees the path. */
#define WIN32_PATH_CHARS 260U
static uint16_t win32_current_directory[WIN32_PATH_CHARS] = {
    '/', 'e', 'x', 't', 0
};
static uint16_t win32_path_scratch_a[WIN32_PATH_CHARS];
static uint16_t win32_path_scratch_b[WIN32_PATH_CHARS];

static int win32_path_is_separator(uint16_t c) {
    return c == '/' || c == '\\';
}

static int win32_resolve_path_w(const uint16_t *input, uint16_t *output) {
    if (!input || !output) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return -1;
    }
    uint32_t input_length = 0;
    while (input_length < WIN32_PATH_CHARS && input[input_length])
        ++input_length;
    if (input_length == 0U) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return -1;
    }
    if (input_length >= WIN32_PATH_CHARS) {
        SetLastError(WIN32_ERROR_FILENAME_EXCED_RANGE);
        return -1;
    }
    if (input_length >= 2U && win32_path_is_separator(input[0]) &&
        win32_path_is_separator(input[1])) {
        /* Preserve device/UNC-shaped paths for the kernel's existing bounded
         * handling (notably \\.\NUL); they are not resolved against the cwd. */
        for (uint32_t i = 0; i <= input_length; ++i) output[i] = input[i];
        return 0;
    }
    for (uint32_t i = 0; i < input_length; ++i) {
        if (input[i] == ':') {
            SetLastError(WIN32_ERROR_PATH_NOT_FOUND);
            return -1;
        }
    }
    int absolute = win32_path_is_separator(input[0]);
    uint32_t out = 0;
    if (absolute) {
        output[0] = '/';
        out = 1;
    } else {
        uint32_t cwd_length = 0;
        while (cwd_length < WIN32_PATH_CHARS &&
               win32_current_directory[cwd_length])
            ++cwd_length;
        if (cwd_length == 0U || cwd_length >= WIN32_PATH_CHARS ||
            win32_current_directory[0] != '/') {
            SetLastError(WIN32_ERROR_INVALID_PARAMETER);
            return -1;
        }
        for (uint32_t i = 0; i < cwd_length; ++i)
            output[i] = win32_current_directory[i];
        out = cwd_length;
    }
    uint32_t i = absolute ? 1U : 0U;
    while (i < input_length) {
        while (i < input_length && win32_path_is_separator(input[i])) ++i;
        if (i >= input_length) break;
        uint32_t component_start = i;
        while (i < input_length && !win32_path_is_separator(input[i])) ++i;
        uint32_t component_length = i - component_start;
        if (component_length == 1U && input[component_start] == '.') continue;
        if (component_length == 2U && input[component_start] == '.' &&
            input[component_start + 1U] == '.') {
            if (out > 1U) {
                uint32_t scan = out;
                while (scan > 1U && output[scan - 1U] != '/') --scan;
                out = scan > 1U ? scan - 1U : 1U;
            }
            continue;
        }
        uint32_t separator = out == 1U ? 0U : 1U;
        uint64_t needed = (uint64_t)out + separator +
                           component_length + 1U;
        if (needed > WIN32_PATH_CHARS) {
            SetLastError(WIN32_ERROR_FILENAME_EXCED_RANGE);
            return -1;
        }
        if (separator) output[out++] = '/';
        for (uint32_t j = 0; j < component_length; ++j)
            output[out++] = input[component_start + j];
    }
    output[out] = 0;
    return 0;
}

__declspec(dllexport) uint32_t GetFileAttributesW(const uint16_t *path) {
    if (win32_resolve_path_w(path, win32_path_scratch_a) != 0)
        return 0xFFFFFFFFU;
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_FILE_ATTRIBUTES_W),
                       "D"((uint64_t)(uintptr_t)win32_path_scratch_a)
                     : "rcx", "r11", "memory");
    return (uint32_t)result;
}

__declspec(dllexport) int DeleteFileW(const uint16_t *path) {
    if (win32_resolve_path_w(path, win32_path_scratch_a) != 0) return 0;
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_DELETE_FILE_W),
                       "D"((uint64_t)(uintptr_t)win32_path_scratch_a)
                     : "rcx", "r11", "memory");
    return result != 0;
}

__declspec(dllexport) int MoveFileW(const uint16_t *existing_path,
                                    const uint16_t *new_path) {
    if (win32_resolve_path_w(existing_path, win32_path_scratch_a) != 0 ||
        win32_resolve_path_w(new_path, win32_path_scratch_b) != 0)
        return 0;
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_MOVE_FILE_W),
                       "D"((uint64_t)(uintptr_t)win32_path_scratch_a),
                       "S"((uint64_t)(uintptr_t)win32_path_scratch_b)
                     : "rcx", "r11", "memory");
    return result != 0;
}

__declspec(dllexport) int CreateDirectoryW(const uint16_t *path,
                                           void *security_attributes) {
    (void)security_attributes;
    if (win32_resolve_path_w(path, win32_path_scratch_a) != 0) return 0;
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_CREATE_DIRECTORY_W),
                       "D"((uint64_t)(uintptr_t)win32_path_scratch_a)
                     : "rcx", "r11", "memory");
    return result != 0;
}

__declspec(dllexport) int RemoveDirectoryW(const uint16_t *path) {
    if (win32_resolve_path_w(path, win32_path_scratch_a) != 0) return 0;
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_REMOVE_DIRECTORY_W),
                       "D"((uint64_t)(uintptr_t)win32_path_scratch_a)
                     : "rcx", "r11", "memory");
    return result != 0;
}

__declspec(dllexport) void *CreateFileW(
    const uint16_t *path, uint32_t desired_access, uint32_t share_mode,
    void *security_attributes, uint32_t creation_disposition,
    uint32_t flags_and_attributes, void *template_file) {
    if (win32_resolve_path_w(path, win32_path_scratch_a) != 0)
        return (void *)(intptr_t)-1;
    uint64_t result;
    register uint64_t r10 __asm__("r10") =
        (uint64_t)(uintptr_t)security_attributes;
    register uint64_t r8 __asm__("r8") =
        (uint64_t)creation_disposition;
    register uint64_t r9 __asm__("r9") =
        (uint64_t)flags_and_attributes |
        (template_file ? (1ULL << 63) : 0ULL);
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_CREATE_FILE_W),
                       "D"((uint64_t)(uintptr_t)win32_path_scratch_a),
                       "S"((uint64_t)desired_access),
                       "d"((uint64_t)share_mode), "r"(r10), "r"(r8),
                       "r"(r9)
                     : "rcx", "r11", "memory");
    return (void *)(uintptr_t)result;
}

static int win32_ansi_path_to_wide(const char *path, uint16_t *wide,
                                   uint32_t capacity) {
    if (!path) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return -1;
    }
    if (win32_ascii_module_name_to_wide(path, wide, capacity) != 0) {
        SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
        return -1;
    }
    return 0;
}

__declspec(dllexport) uint32_t GetFileAttributesA(const char *path) {
    uint16_t wide_path[260];
    if (win32_ansi_path_to_wide(
            path, wide_path,
            (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) != 0)
        return 0xFFFFFFFFU;
    return GetFileAttributesW(wide_path);
}

__declspec(dllexport) int SetFileAttributesW(const uint16_t *path,
                                             uint32_t attributes) {
    if (win32_resolve_path_w(path, win32_path_scratch_a) != 0) return 0;
    uint64_t result = syscall2(
        SYS_WIN32_SET_FILE_ATTRIBUTES_W,
        (uint64_t)(uintptr_t)win32_path_scratch_a, attributes);
    return result != 0;
}

__declspec(dllexport) int SetFileAttributesA(const char *path,
                                             uint32_t attributes) {
    uint16_t wide_path[260];
    if (win32_ansi_path_to_wide(
            path, wide_path,
            (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) != 0)
        return 0;
    return SetFileAttributesW(wide_path, attributes);
}

__declspec(dllexport) int DeleteFileA(const char *path) {
    uint16_t wide_path[260];
    if (win32_ansi_path_to_wide(
            path, wide_path,
            (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) != 0)
        return 0;
    return DeleteFileW(wide_path);
}

__declspec(dllexport) int MoveFileA(const char *existing_path,
                                    const char *new_path) {
    uint16_t wide_existing[260];
    uint16_t wide_new[260];
    if (win32_ansi_path_to_wide(
            existing_path, wide_existing,
            (uint32_t)(sizeof(wide_existing) / sizeof(wide_existing[0]))) != 0 ||
        win32_ansi_path_to_wide(
            new_path, wide_new,
            (uint32_t)(sizeof(wide_new) / sizeof(wide_new[0]))) != 0)
        return 0;
    return MoveFileW(wide_existing, wide_new);
}

__declspec(dllexport) int CreateDirectoryA(const char *path,
                                           void *security_attributes) {
    uint16_t wide_path[260];
    if (win32_ansi_path_to_wide(
            path, wide_path,
            (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) != 0)
        return 0;
    return CreateDirectoryW(wide_path, security_attributes);
}

__declspec(dllexport) int RemoveDirectoryA(const char *path) {
    uint16_t wide_path[260];
    if (win32_ansi_path_to_wide(
            path, wide_path,
            (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) != 0)
        return 0;
    return RemoveDirectoryW(wide_path);
}

__declspec(dllexport) void *CreateFileA(
    const char *path, uint32_t desired_access, uint32_t share_mode,
    void *security_attributes, uint32_t creation_disposition,
    uint32_t flags_and_attributes, void *template_file) {
    uint16_t wide_path[260];
    if (win32_ansi_path_to_wide(
            path, wide_path,
            (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) != 0)
        return (void *)(intptr_t)-1;
    return CreateFileW(wide_path, desired_access, share_mode,
                       security_attributes, creation_disposition,
                       flags_and_attributes, template_file);
}

static int win32_environment_char_equal(uint16_t left, uint16_t right) {
    if (left >= 'a' && left <= 'z') left = (uint16_t)(left - 32U);
    if (right >= 'a' && right <= 'z') right = (uint16_t)(right - 32U);
    return left == right;
}

static int win32_environment_name_equals(const uint16_t *entry,
                                         const uint16_t *name) {
    for (uint32_t i = 0;; ++i) {
        if (!name[i]) return entry[i] == '=';
        if (!entry[i]) return 0;
        if (!win32_environment_char_equal(entry[i], name[i])) return 0;
    }
}

__declspec(dllexport) uint32_t GetEnvironmentVariableW(
    const uint16_t *name, uint16_t *buffer, uint32_t size) {
    if (!name || !name[0]) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint16_t *environment = GetEnvironmentStringsW();
    if (!environment) {
        SetLastError(WIN32_ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    uint16_t *entry = environment;
    while (*entry) {
        if (win32_environment_name_equals(entry, name)) {
            uint16_t *value = entry;
            while (*value != '=') ++value;
            ++value;
            uint32_t length = 0;
            while (value[length]) ++length;
            if (!buffer || !size) return length;
            if (size <= length) {
                SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
                return length;
            }
            for (uint32_t i = 0; i < length; ++i) buffer[i] = value[i];
            buffer[length] = 0;
            return length;
        }
        while (*entry) ++entry;
        ++entry;
    }
    SetLastError(WIN32_ERROR_ENVVAR_NOT_FOUND);
    return 0;
}

__declspec(dllexport) uint32_t GetEnvironmentVariableA(
    const char *name, char *buffer, uint32_t size) {
    uint16_t wide_name[260];
    uint16_t wide_value[1024];
    if (win32_ansi_path_to_wide(
            name, wide_name,
            (uint32_t)(sizeof(wide_name) / sizeof(wide_name[0]))) != 0)
        return 0;
    uint32_t length = GetEnvironmentVariableW(
        wide_name, wide_value,
        (uint32_t)(sizeof(wide_value) / sizeof(wide_value[0])));
    if (!length) return 0;
    if (length >= (uint32_t)(sizeof(wide_value) / sizeof(wide_value[0]))) {
        SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
        return length;
    }
    if (!buffer || !size) return length;
    if (size <= length) {
        SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
        return length;
    }
    for (uint32_t i = 0; i < length; ++i) {
        if (wide_value[i] > 0x7FU) {
            SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
            return 0;
        }
        buffer[i] = (char)wide_value[i];
    }
    buffer[length] = 0;
    return length;
}

__declspec(dllexport) int ReadFile(void *handle, void *buffer,
                                   uint32_t bytes_to_read,
                                   uint32_t *bytes_read, void *overlapped) {
    uint64_t result;
    register uint64_t r10 __asm__("r10") =
        (uint64_t)(uintptr_t)bytes_read;
    register uint64_t r8 __asm__("r8") = (uint64_t)(uintptr_t)overlapped;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_READ_FILE),
                       "D"((uint64_t)(uintptr_t)handle),
                       "S"((uint64_t)(uintptr_t)buffer),
                       "d"((uint64_t)bytes_to_read), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return result != 0;
}

__declspec(dllexport) int CloseHandle(void *handle) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_CLOSE_HANDLE),
                       "D"((uint64_t)(uintptr_t)handle)
                     : "rcx", "r11", "memory");
    return result != 0;
}

__declspec(dllexport) int GetFileSizeEx(void *handle, int64_t *size_out) {
    uint64_t result = syscall2(SYS_WIN32_GET_FILE_SIZE_EX,
                               (uint64_t)(uintptr_t)handle,
                               (uint64_t)(uintptr_t)size_out);
    return result != 0;
}

__declspec(dllexport) int SetFilePointerEx(void *handle,
                                           const int64_t *distance,
                                           int64_t *new_position,
                                           uint32_t move_method) {
    if (!distance) return 0;
    uint64_t result = syscall4(SYS_WIN32_SET_FILE_POINTER_EX,
                               (uint64_t)(uintptr_t)handle,
                               (uint64_t)*distance,
                               (uint64_t)(uintptr_t)new_position,
                               (uint64_t)move_method);
    return result != 0;
}

__declspec(dllexport) uint32_t GetFileSize(void *handle,
                                           uint32_t *size_high) {
    int64_t size = 0;
    if (!GetFileSizeEx(handle, &size) || size < 0) {
        if (size < 0) SetLastError(87U);
        return 0xFFFFFFFFU;
    }
    uint64_t value = (uint64_t)size;
    if (size_high) *size_high = (uint32_t)(value >> 32);
    return (uint32_t)value;
}

__declspec(dllexport) uint32_t SetFilePointer(void *handle,
                                              int32_t distance_low,
                                              int32_t *distance_high,
                                              uint32_t move_method) {
    int64_t distance = distance_high
        ? (int64_t)((((uint64_t)(uint32_t)*distance_high) << 32) |
                    (uint64_t)(uint32_t)distance_low)
        : (int64_t)distance_low;
    int64_t new_position = 0;
    if (!SetFilePointerEx(handle, &distance, &new_position, move_method))
        return 0xFFFFFFFFU;
    if (distance_high)
        *distance_high = (int32_t)(uint32_t)((uint64_t)new_position >> 32);
    return (uint32_t)(uint64_t)new_position;
}

__declspec(dllexport) int GetFileInformationByHandle(
    void *handle, win32_file_information_t *information) {
    if (!information) {
        SetLastError(87U);
        return 0;
    }
    uint64_t result = syscall2(SYS_WIN32_GET_FILE_INFORMATION,
                               (uint64_t)(uintptr_t)handle,
                               (uint64_t)(uintptr_t)information);
    return result != 0;
}

__declspec(dllexport) int GetFileTime(void *handle,
                                      win32_file_time_t *creation,
                                      win32_file_time_t *access,
                                      win32_file_time_t *write) {
    win32_file_information_t information;
    if (!GetFileInformationByHandle(handle, &information)) return 0;
    if (creation) *creation = information.ftCreationTime;
    if (access) *access = information.ftLastAccessTime;
    if (write) *write = information.ftLastWriteTime;
    return 1;
}

__declspec(dllexport) int SetFileTime(void *handle,
                                      const win32_file_time_t *creation,
                                      const win32_file_time_t *access,
                                      const win32_file_time_t *write) {
    return syscall4(SYS_WIN32_SET_FILE_TIME,
                    (uint64_t)(uintptr_t)handle,
                    (uint64_t)(uintptr_t)creation,
                    (uint64_t)(uintptr_t)access,
                    (uint64_t)(uintptr_t)write) != 0;
}

static void win32_copy_user_bytes(void *destination, const void *source,
                                  size_t size) {
    uint8_t *out = (uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    for (size_t i = 0; i < size; ++i) out[i] = in[i];
}

__declspec(dllexport) uint32_t GetFinalPathNameByHandleW(
    void *handle, uint16_t *buffer, uint32_t capacity, uint32_t flags);

__declspec(dllexport) int GetFileInformationByHandleEx(
    void *handle, uint32_t information_class, void *buffer,
    uint32_t buffer_size) {
    if (information_class == WIN32_FILE_NAME_INFO) {
        uint16_t wide_path[512];
        uint32_t length = GetFinalPathNameByHandleW(
            handle, wide_path, (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0])),
            0U);
        if (length == 0U) return 0;
        if (length >= (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) {
            SetLastError(206U);
            return 0;
        }
        uint32_t name_bytes = length * 2U;
        if (!buffer || buffer_size < (uint32_t)sizeof(uint32_t)) {
            SetLastError(24U);
            return 0;
        }
        if (buffer_size < (uint32_t)sizeof(uint32_t) + name_bytes) {
            win32_copy_user_bytes(buffer, &name_bytes,
                                  sizeof(name_bytes));
            SetLastError(234U);
            return 0;
        }
        win32_copy_user_bytes(buffer, &name_bytes, sizeof(name_bytes));
        win32_copy_user_bytes((uint8_t *)buffer + sizeof(uint32_t),
                              wide_path, name_bytes);
        SetLastError(0);
        return 1;
    }
    size_t required = 0;
    if (information_class == WIN32_FILE_BASIC_INFO)
        required = sizeof(win32_file_basic_info_t);
    else if (information_class == WIN32_FILE_STANDARD_INFO)
        required = sizeof(win32_file_standard_info_t);
    else if (information_class == WIN32_FILE_ATTRIBUTE_TAG_INFO)
        required = sizeof(win32_file_attribute_tag_info_t);
    else if (information_class == WIN32_FILE_ID_INFO)
        required = sizeof(win32_file_id_info_t);
    else {
        SetLastError(87U);
        return 0;
    }
    if (!buffer || buffer_size < required) {
        SetLastError(24U);
        return 0;
    }
    win32_file_information_t info;
    if (!GetFileInformationByHandle(handle, &info)) return 0;
    if (information_class == WIN32_FILE_BASIC_INFO) {
        win32_file_basic_info_t basic = {0};
        basic.FileAttributes = info.dwFileAttributes;
        basic.CreationTime = (int64_t)(((uint64_t)info.ftCreationTime.dwHighDateTime << 32) |
                                       info.ftCreationTime.dwLowDateTime);
        basic.LastAccessTime = (int64_t)(((uint64_t)info.ftLastAccessTime.dwHighDateTime << 32) |
                                         info.ftLastAccessTime.dwLowDateTime);
        basic.LastWriteTime = (int64_t)(((uint64_t)info.ftLastWriteTime.dwHighDateTime << 32) |
                                        info.ftLastWriteTime.dwLowDateTime);
        win32_copy_user_bytes(buffer, &basic, sizeof(basic));
    } else if (information_class == WIN32_FILE_STANDARD_INFO) {
        win32_file_standard_info_t standard = {0};
        uint64_t size = ((uint64_t)info.nFileSizeHigh << 32) |
                        info.nFileSizeLow;
        standard.AllocationSize = size;
        standard.EndOfFile = size;
        standard.NumberOfLinks = info.nNumberOfLinks;
        standard.DeletePending = 0;
        standard.Directory =
            (info.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY) ? 1U : 0U;
        win32_copy_user_bytes(buffer, &standard, sizeof(standard));
    } else if (information_class == WIN32_FILE_ATTRIBUTE_TAG_INFO) {
        win32_file_attribute_tag_info_t tag = {0};
        tag.FileAttributes = info.dwFileAttributes;
        win32_copy_user_bytes(buffer, &tag, sizeof(tag));
    } else {
        win32_file_id_info_t identity = {0};
        identity.VolumeSerialNumber = info.dwVolumeSerialNumber;
        identity.FileId[0] = (uint8_t)(info.nFileIndexLow & 0xFFU);
        identity.FileId[1] = (uint8_t)((info.nFileIndexLow >> 8) & 0xFFU);
        identity.FileId[2] = (uint8_t)((info.nFileIndexLow >> 16) & 0xFFU);
        identity.FileId[3] = (uint8_t)((info.nFileIndexLow >> 24) & 0xFFU);
        identity.FileId[4] = (uint8_t)(info.nFileIndexHigh & 0xFFU);
        identity.FileId[5] = (uint8_t)((info.nFileIndexHigh >> 8) & 0xFFU);
        identity.FileId[6] = (uint8_t)((info.nFileIndexHigh >> 16) & 0xFFU);
        identity.FileId[7] = (uint8_t)((info.nFileIndexHigh >> 24) & 0xFFU);
        win32_copy_user_bytes(buffer, &identity, sizeof(identity));
    }
    return 1;
}

__declspec(dllexport) int FlushFileBuffers(void *handle) {
    return syscall1(SYS_WIN32_FLUSH_FILE,
                    (uint64_t)(uintptr_t)handle) != 0;
}

__declspec(dllexport) int SetEndOfFile(void *handle) {
    return syscall1(SYS_WIN32_SET_END_OF_FILE,
                    (uint64_t)(uintptr_t)handle) != 0;
}

static uint64_t win32_final_path_name(void *handle, char *path,
                                      uint32_t capacity) {
    return syscall3(SYS_WIN32_GET_FILE_PATH, (uint64_t)(uintptr_t)handle,
                    (uint64_t)(uintptr_t)path, capacity);
}

__declspec(dllexport) uint32_t GetFinalPathNameByHandleW(
    void *handle, uint16_t *buffer, uint32_t capacity, uint32_t flags) {
    (void)flags;
    char path[1024];
    uint64_t result = win32_final_path_name(handle, path, sizeof(path));
    if (result == UINT64_MAX) return 0;
    if (result >= sizeof(path)) {
        SetLastError(206U);
        return 0;
    }
    uint32_t length = (uint32_t)result;
    uint32_t required = length + 1U;
    if (!buffer || capacity < required) return required;
    for (uint32_t i = 0; i <= length; ++i)
        buffer[i] = (uint16_t)(unsigned char)path[i];
    return length;
}

__declspec(dllexport) uint32_t GetFinalPathNameByHandleA(
    void *handle, char *buffer, uint32_t capacity, uint32_t flags) {
    (void)flags;
    char path[1024];
    uint64_t result = win32_final_path_name(handle, path, sizeof(path));
    if (result == UINT64_MAX) return 0;
    if (result >= sizeof(path)) {
        SetLastError(206U);
        return 0;
    }
    uint32_t length = (uint32_t)result;
    uint32_t required = length + 1U;
    if (!buffer || capacity < required) return required;
    for (uint32_t i = 0; i <= length; ++i) buffer[i] = path[i];
    return length;
}

__declspec(dllexport) int pe_smoke_dll_export_twice(int value) {
    return value * 2;
}

int pe_smoke_dll_export_ordinal(int value) {
    return value + 1;
}

#define WIN32_HEAP_BYTES (4U * 1024U * 1024U)
#define WIN32_HEAP_MAGIC 0x57494E4845415031ULL
#define WIN32_HEAP_ZERO_MEMORY 0x00000008U
#define WIN32_HEAP_NO_SERIALIZE 0x00000001U

typedef struct __declspec(align(16)) windows_heap_block {
    uint64_t size;
    struct windows_heap_block *next;
    uint64_t magic;
    uint32_t busy;
    uint32_t reserved;
} windows_heap_block_t;

static unsigned char windows_heap_storage[WIN32_HEAP_BYTES]
    __attribute__((aligned(16)));
static windows_heap_block_t *windows_heap_first;
static uint32_t windows_heap_lock;

static void windows_heap_lock_acquire(void) {
    while (__atomic_exchange_n(&windows_heap_lock, 1U, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}

static void windows_heap_lock_release(void) {
    __atomic_store_n(&windows_heap_lock, 0U, __ATOMIC_RELEASE);
}

static void windows_heap_initialize(void) {
    if (windows_heap_first) return;
    windows_heap_first = (windows_heap_block_t *)windows_heap_storage;
    *windows_heap_first = (windows_heap_block_t){
        .size = WIN32_HEAP_BYTES - sizeof(windows_heap_block_t),
        .magic = WIN32_HEAP_MAGIC,
    };
}

static void *windows_heap_alloc_locked(uint64_t size, int zero) {
    if (size == 0) size = 1;
    if (size > UINT64_MAX - 15U) return NULL;
    size = (size + 15U) & ~15ULL;
    windows_heap_initialize();
    for (windows_heap_block_t *block = windows_heap_first; block;
         block = block->next) {
        if (block->magic != WIN32_HEAP_MAGIC) return NULL;
        if (block->busy || block->size < size) continue;
        uint64_t remainder = block->size - size;
        if (remainder >= sizeof(windows_heap_block_t) + 16U) {
            windows_heap_block_t *split = (windows_heap_block_t *)
                ((unsigned char *)(block + 1) + size);
            *split = (windows_heap_block_t){
                .size = remainder - sizeof(windows_heap_block_t),
                .next = block->next,
                .magic = WIN32_HEAP_MAGIC,
            };
            block->next = split;
            block->size = size;
        }
        block->busy = 1;
        void *result = block + 1;
        if (zero) {
            unsigned char *bytes = result;
            for (uint64_t i = 0; i < block->size; ++i) bytes[i] = 0;
        }
        return result;
    }
    return NULL;
}

static windows_heap_block_t *windows_heap_find_locked(void *pointer,
                                                       windows_heap_block_t **
                                                           previous_out) {
    windows_heap_block_t *previous = NULL;
    for (windows_heap_block_t *block = windows_heap_first; block;
         block = block->next) {
        if (block->magic != WIN32_HEAP_MAGIC) return NULL;
        if ((void *)(block + 1) == pointer && block->busy) {
            if (previous_out) *previous_out = previous;
            return block;
        }
        previous = block;
    }
    return NULL;
}

static int windows_heap_free_locked(void *pointer) {
    windows_heap_block_t *previous = NULL;
    windows_heap_block_t *block =
        windows_heap_find_locked(pointer, &previous);
    if (!block) return 0;
    block->busy = 0;
    if (block->next && !block->next->busy) {
        windows_heap_block_t *next = block->next;
        if (next->magic != WIN32_HEAP_MAGIC) return 0;
        block->size += sizeof(*next) + next->size;
        block->next = next->next;
        next->magic = 0;
    }
    if (previous && !previous->busy) {
        previous->size += sizeof(*block) + block->size;
        previous->next = block->next;
        block->magic = 0;
    }
    return 1;
}

__declspec(dllexport) void *GetProcessHeap(void) {
    return (void *)(uintptr_t)1U;
}

__declspec(dllexport) void *HeapAlloc(void *heap, uint32_t flags,
                                      uint64_t bytes) {
    if (heap != (void *)(uintptr_t)1U ||
        (flags & ~(WIN32_HEAP_ZERO_MEMORY | WIN32_HEAP_NO_SERIALIZE))) {
        SetLastError(87U);
        return NULL;
    }
    windows_heap_lock_acquire();
    void *result = windows_heap_alloc_locked(
        bytes, (flags & WIN32_HEAP_ZERO_MEMORY) != 0);
    windows_heap_lock_release();
    if (!result) SetLastError(8U);
    return result;
}

__declspec(dllexport) int HeapFree(void *heap, uint32_t flags, void *memory) {
    if (heap != (void *)(uintptr_t)1U ||
        (flags & ~WIN32_HEAP_NO_SERIALIZE) || !memory) {
        SetLastError(87U);
        return 0;
    }
    windows_heap_lock_acquire();
    int freed = windows_heap_free_locked(memory);
    windows_heap_lock_release();
    if (!freed) SetLastError(87U);
    return freed;
}

__declspec(dllexport) void *HeapReAlloc(void *heap, uint32_t flags,
                                        void *memory, uint64_t new_size) {
    if (heap != (void *)(uintptr_t)1U || !memory ||
        (flags & ~(WIN32_HEAP_ZERO_MEMORY | WIN32_HEAP_NO_SERIALIZE))) {
        SetLastError(87U);
        return NULL;
    }
    windows_heap_lock_acquire();
    windows_heap_block_t *block =
        windows_heap_find_locked(memory, NULL);
    if (!block) {
        windows_heap_lock_release();
        SetLastError(87U);
        return NULL;
    }
    if (!new_size) new_size = 1;
    if (new_size <= block->size) {
        windows_heap_lock_release();
        return memory;
    }
    uint64_t old_size = block->size;
    void *replacement = windows_heap_alloc_locked(
        new_size, (flags & WIN32_HEAP_ZERO_MEMORY) != 0);
    if (!replacement) {
        windows_heap_lock_release();
        SetLastError(8U);
        return NULL;
    }
    unsigned char *source = memory;
    unsigned char *destination = replacement;
    for (uint64_t i = 0; i < old_size; ++i) destination[i] = source[i];
    if (!windows_heap_free_locked(memory)) {
        (void)windows_heap_free_locked(replacement);
        windows_heap_lock_release();
        SetLastError(87U);
        return NULL;
    }
    windows_heap_lock_release();
    return replacement;
}

__declspec(dllexport) uint64_t HeapSize(void *heap, uint32_t flags,
                                       const void *memory) {
    if (heap != (void *)(uintptr_t)1U ||
        (flags & ~WIN32_HEAP_NO_SERIALIZE) || !memory) {
        SetLastError(87U);
        return UINT64_MAX;
    }
    windows_heap_lock_acquire();
    windows_heap_block_t *block =
        windows_heap_find_locked((void *)memory, NULL);
    uint64_t size = block ? block->size : UINT64_MAX;
    windows_heap_lock_release();
    if (size == UINT64_MAX) SetLastError(87U);
    return size;
}

__declspec(dllexport) char *GetEnvironmentStringsA(void) {
    const uint16_t *wide = GetEnvironmentStringsW();
    if (!wide) return 0;
    uint64_t bytes = 0;
    for (uint64_t i = 0;; ++i) {
        uint16_t character = wide[i];
        if (character > 0x7FU) {
            SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
            return 0;
        }
        ++bytes;
        if (!character && !wide[i + 1U]) {
            ++bytes;
            break;
        }
    }
    char *ansi = (char *)HeapAlloc(GetProcessHeap(), 0, bytes);
    if (!ansi) return 0;
    for (uint64_t i = 0; i < bytes; ++i)
        ansi[i] = (char)wide[i];
    return ansi;
}

__declspec(dllexport) int FreeEnvironmentStringsA(char *environment) {
    if (!environment) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    return HeapFree(GetProcessHeap(), 0, environment);
}

/* User-mode-compatible replacements for common kernel32 primitives. The
 * interlocked helpers use the guest CPU's atomic instructions; the string
 * helpers implement the Windows ASCII/UTF-16 case-folding subset directly. */
__declspec(dllexport) uint32_t GetTickCount(void) {
    return (uint32_t)GetTickCount64();
}

__declspec(dllexport) int AreFileApisANSI(void) {
    return 1;
}

__declspec(dllexport) int IsDebuggerPresent(void) {
    return 0;
}

__declspec(dllexport) int32_t InterlockedIncrement(volatile int32_t *addend) {
    return __atomic_add_fetch(addend, 1, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int32_t InterlockedDecrement(volatile int32_t *addend) {
    return __atomic_sub_fetch(addend, 1, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int32_t InterlockedExchange(volatile int32_t *target,
                                                  int32_t value) {
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int32_t InterlockedExchangeAdd(volatile int32_t *addend,
                                                     int32_t value) {
    return __atomic_fetch_add(addend, value, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int32_t InterlockedCompareExchange(
    volatile int32_t *destination, int32_t exchange, int32_t comparand) {
    int32_t expected = comparand;
    (void)__atomic_compare_exchange_n(
        destination, &expected, exchange, 0, __ATOMIC_SEQ_CST,
        __ATOMIC_SEQ_CST);
    return expected;
}

__declspec(dllexport) int64_t InterlockedIncrement64(
    volatile int64_t *addend) {
    return __atomic_add_fetch(addend, 1, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int64_t InterlockedDecrement64(
    volatile int64_t *addend) {
    return __atomic_sub_fetch(addend, 1, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int64_t InterlockedExchange64(
    volatile int64_t *target, int64_t value) {
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int64_t InterlockedExchangeAdd64(
    volatile int64_t *addend, int64_t value) {
    return __atomic_fetch_add(addend, value, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) int64_t InterlockedCompareExchange64(
    volatile int64_t *destination, int64_t exchange, int64_t comparand) {
    int64_t expected = comparand;
    (void)__atomic_compare_exchange_n(
        destination, &expected, exchange, 0, __ATOMIC_SEQ_CST,
        __ATOMIC_SEQ_CST);
    return expected;
}

__declspec(dllexport) void *InterlockedExchangePointer(
    void *volatile *target, void *value) {
    return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST);
}

__declspec(dllexport) void *InterlockedCompareExchangePointer(
    void *volatile *destination, void *exchange, void *comparand) {
    void *expected = comparand;
    (void)__atomic_compare_exchange_n(
        destination, &expected, exchange, 0, __ATOMIC_SEQ_CST,
        __ATOMIC_SEQ_CST);
    return expected;
}

__declspec(dllexport) int32_t lstrlenA(const char *string) {
    int32_t length = 0;
    while (string[length]) ++length;
    return length;
}

__declspec(dllexport) int32_t lstrlenW(const uint16_t *string) {
    int32_t length = 0;
    while (string[length]) ++length;
    return length;
}

__declspec(dllexport) char *lstrcpyA(char *destination,
                                     const char *source) {
    char *result = destination;
    while ((*destination++ = *source++) != 0) {
    }
    return result;
}

__declspec(dllexport) uint16_t *lstrcpyW(uint16_t *destination,
                                          const uint16_t *source) {
    uint16_t *result = destination;
    while ((*destination++ = *source++) != 0) {
    }
    return result;
}

__declspec(dllexport) char *lstrcatA(char *destination,
                                     const char *source) {
    char *end = destination;
    while (*end) ++end;
    while ((*end++ = *source++) != 0) {
    }
    return destination;
}

__declspec(dllexport) uint16_t *lstrcatW(uint16_t *destination,
                                          const uint16_t *source) {
    uint16_t *end = destination;
    while (*end) ++end;
    while ((*end++ = *source++) != 0) {
    }
    return destination;
}

__declspec(dllexport) int32_t lstrcmpA(const char *left, const char *right) {
    for (;; ++left, ++right) {
        unsigned char a = (unsigned char)*left;
        unsigned char b = (unsigned char)*right;
        if (a != b) return (int32_t)a - (int32_t)b;
        if (!a) return 0;
    }
}

__declspec(dllexport) int32_t lstrcmpW(const uint16_t *left,
                                        const uint16_t *right) {
    for (;; ++left, ++right) {
        uint16_t a = *left;
        uint16_t b = *right;
        if (a != b) return (int32_t)(a - b);
        if (!a) return 0;
    }
}

__declspec(dllexport) int32_t lstrcmpiA(const char *left, const char *right) {
    for (;; ++left, ++right) {
        unsigned char a = (unsigned char)win32_fold_ascii(
            (uint16_t)(unsigned char)*left);
        unsigned char b = (unsigned char)win32_fold_ascii(
            (uint16_t)(unsigned char)*right);
        if (a != b) return (int32_t)a - (int32_t)b;
        if (!a) return 0;
    }
}

__declspec(dllexport) int32_t lstrcmpiW(const uint16_t *left,
                                         const uint16_t *right) {
    for (;; ++left, ++right) {
        uint16_t a = win32_fold_ascii(*left);
        uint16_t b = win32_fold_ascii(*right);
        if (a != b) return (int32_t)(a - b);
        if (!a) return 0;
    }
}

/* Win32 code-page conversion subset: valid UTF-8 (including surrogate pairs)
 * and 7-bit ASCII CP_ACP. CP_ACP wide output uses the default character for
 * unrepresentable code points. Other code pages and best-fit mappings are not
 * implemented. */
static int win32_utf8_decode_one(const unsigned char *source,
                                 int32_t length, uint32_t *codepoint_out,
                                 int32_t *consumed_out) {
    if (!source || !codepoint_out || !consumed_out || length <= 0) return -1;
    unsigned char first = source[0];
    if (first < 0x80U) {
        *codepoint_out = first;
        *consumed_out = 1;
        return 0;
    }
    if (first >= 0xC2U && first <= 0xDFU) {
        if (length < 2) return -1;
        unsigned char second = source[1];
        if ((second & 0xC0U) != 0x80U) return -1;
        *codepoint_out = ((uint32_t)(first & 0x1FU) << 6) |
                         (uint32_t)(second & 0x3FU);
        *consumed_out = 2;
        return 0;
    }
    if (first >= 0xE0U && first <= 0xEFU) {
        if (length < 3) return -1;
        unsigned char second = source[1];
        unsigned char third = source[2];
        if ((second & 0xC0U) != 0x80U || (third & 0xC0U) != 0x80U)
            return -1;
        if (first == 0xE0U && second < 0xA0U) return -1;
        if (first == 0xEDU && second >= 0xA0U) return -1;
        uint32_t codepoint = ((uint32_t)(first & 0x0FU) << 12) |
                             ((uint32_t)(second & 0x3FU) << 6) |
                             (uint32_t)(third & 0x3FU);
        if (codepoint >= 0xD800U && codepoint <= 0xDFFFU) return -1;
        *codepoint_out = codepoint;
        *consumed_out = 3;
        return 0;
    }
    if (first >= 0xF0U && first <= 0xF4U) {
        if (length < 4) return -1;
        unsigned char second = source[1];
        unsigned char third = source[2];
        unsigned char fourth = source[3];
        if ((second & 0xC0U) != 0x80U || (third & 0xC0U) != 0x80U ||
            (fourth & 0xC0U) != 0x80U)
            return -1;
        if (first == 0xF0U && second < 0x90U) return -1;
        if (first == 0xF4U && second >= 0x90U) return -1;
        uint32_t codepoint = ((uint32_t)(first & 0x07U) << 18) |
                             ((uint32_t)(second & 0x3FU) << 12) |
                             ((uint32_t)(third & 0x3FU) << 6) |
                             (uint32_t)(fourth & 0x3FU);
        if (codepoint < 0x10000U || codepoint > 0x10FFFFU) return -1;
        *codepoint_out = codepoint;
        *consumed_out = 4;
        return 0;
    }
    return -1;
}

static int32_t win32_utf8_width(uint32_t codepoint) {
    if (codepoint < 0x80U) return 1;
    if (codepoint < 0x800U) return 2;
    if (codepoint < 0x10000U) return 3;
    if (codepoint <= 0x10FFFFU) return 4;
    return 0;
}

static void win32_utf8_encode(uint32_t codepoint, unsigned char *out) {
    if (codepoint < 0x80U) {
        out[0] = (unsigned char)codepoint;
    } else if (codepoint < 0x800U) {
        out[0] = (unsigned char)(0xC0U | (codepoint >> 6));
        out[1] = (unsigned char)(0x80U | (codepoint & 0x3FU));
    } else if (codepoint < 0x10000U) {
        out[0] = (unsigned char)(0xE0U | (codepoint >> 12));
        out[1] = (unsigned char)(0x80U | ((codepoint >> 6) & 0x3FU));
        out[2] = (unsigned char)(0x80U | (codepoint & 0x3FU));
    } else {
        out[0] = (unsigned char)(0xF0U | (codepoint >> 18));
        out[1] = (unsigned char)(0x80U | ((codepoint >> 12) & 0x3FU));
        out[2] = (unsigned char)(0x80U | ((codepoint >> 6) & 0x3FU));
        out[3] = (unsigned char)(0x80U | (codepoint & 0x3FU));
    }
}

__declspec(dllexport) int32_t MultiByteToWideChar(
    uint32_t code_page, uint32_t flags, const char *multi_byte,
    int32_t multi_byte_length, uint16_t *wide_char,
    int32_t wide_char_length) {
    const unsigned char *source = (const unsigned char *)multi_byte;
    if (!multi_byte || multi_byte_length < -1 || wide_char_length < 0) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (code_page != WIN32_CP_ACP && code_page != WIN32_CP_UTF8) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if ((flags & ~WIN32_MB_ERR_INVALID_CHARS) != 0U) {
        SetLastError(WIN32_ERROR_INVALID_FLAGS);
        return 0;
    }
    int32_t source_length = multi_byte_length;
    if (source_length == -1) {
        source_length = 0;
        while (source[source_length]) ++source_length;
        ++source_length;
    }
    int32_t required = 0;
    for (int32_t index = 0; index < source_length;) {
        uint32_t codepoint = 0;
        int32_t consumed = 1;
        if (code_page == WIN32_CP_UTF8) {
            if (win32_utf8_decode_one(
                    source + index, source_length - index,
                    &codepoint, &consumed) != 0) {
                if ((flags & WIN32_MB_ERR_INVALID_CHARS) != 0U) {
                    SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
                    return 0;
                }
                codepoint = 0xFFFDU;
                consumed = 1;
            }
        } else {
            unsigned char byte = source[index];
            if (byte < 0x80U) {
                codepoint = byte;
            } else {
                if ((flags & WIN32_MB_ERR_INVALID_CHARS) != 0U) {
                    SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
                    return 0;
                }
                codepoint = 0xFFFDU;
            }
            consumed = 1;
        }
        required += codepoint > 0xFFFFU ? 2 : 1;
        index += consumed;
    }
    if (!wide_char || wide_char_length == 0) return required;
    if (required > wide_char_length) {
        SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    int32_t out = 0;
    for (int32_t index = 0; index < source_length;) {
        uint32_t codepoint = 0;
        int32_t consumed = 1;
        if (code_page == WIN32_CP_UTF8) {
            if (win32_utf8_decode_one(
                    source + index, source_length - index,
                    &codepoint, &consumed) != 0) {
                codepoint = 0xFFFDU;
                consumed = 1;
            }
        } else {
            unsigned char byte = source[index];
            codepoint = byte < 0x80U ? byte : 0xFFFDU;
        }
        if (codepoint > 0xFFFFU) {
            uint32_t value = codepoint - 0x10000U;
            wide_char[out++] = (uint16_t)(0xD800U + (value >> 10));
            wide_char[out++] = (uint16_t)(0xDC00U + (value & 0x3FFU));
        } else {
            wide_char[out++] = (uint16_t)codepoint;
        }
        index += consumed;
    }
    return required;
}

__declspec(dllexport) int32_t WideCharToMultiByte(
    uint32_t code_page, uint32_t flags, const uint16_t *wide_char,
    int32_t wide_char_length, char *multi_byte, int32_t multi_byte_length,
    const char *default_char, int32_t *used_default_char) {
    if (!wide_char || wide_char_length < -1 || multi_byte_length < 0) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (code_page != WIN32_CP_ACP && code_page != WIN32_CP_UTF8) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (code_page == WIN32_CP_UTF8) {
        if ((flags & ~WIN32_WC_ERR_INVALID_CHARS) != 0U) {
            SetLastError(WIN32_ERROR_INVALID_FLAGS);
            return 0;
        }
        if (default_char || used_default_char) {
            SetLastError(WIN32_ERROR_INVALID_PARAMETER);
            return 0;
        }
    } else if ((flags & ~(WIN32_WC_ERR_INVALID_CHARS |
                          WIN32_WC_NO_BEST_FIT_CHARS)) != 0U) {
        SetLastError(WIN32_ERROR_INVALID_FLAGS);
        return 0;
    }
    int32_t source_length = wide_char_length;
    if (source_length == -1) {
        source_length = 0;
        while (wide_char[source_length]) ++source_length;
        ++source_length;
    }
    if (used_default_char) *used_default_char = 0;
    int32_t required = 0;
    int used_default = 0;
    for (int32_t index = 0; index < source_length;) {
        uint16_t unit = wide_char[index];
        uint32_t codepoint = unit;
        int32_t consumed = 1;
        int invalid = 0;
        if (unit >= 0xD800U && unit <= 0xDBFFU) {
            if (index + 1 < source_length) {
                uint16_t low = wide_char[index + 1];
                if (low >= 0xDC00U && low <= 0xDFFFU) {
                    codepoint = 0x10000U +
                                (((uint32_t)(unit - 0xD800U)) << 10) +
                                (uint32_t)(low - 0xDC00U);
                    consumed = 2;
                } else {
                    invalid = 1;
                }
            } else {
                invalid = 1;
            }
        } else if (unit >= 0xDC00U && unit <= 0xDFFFU) {
            invalid = 1;
        }
        if (invalid) {
            if ((flags & WIN32_WC_ERR_INVALID_CHARS) != 0U) {
                SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
                return 0;
            }
            if (code_page == WIN32_CP_UTF8) {
                codepoint = 0xFFFDU;
            } else {
                used_default = 1;
                codepoint = 0;
            }
        }
        if (code_page == WIN32_CP_UTF8) {
            required += win32_utf8_width(codepoint);
        } else {
            required += 1;
            if (!invalid && codepoint > 0x7FU) used_default = 1;
        }
        index += consumed;
    }
    if (used_default_char)
        *used_default_char = used_default ? 1 : 0;
    if (!multi_byte || multi_byte_length == 0) return required;
    if (required > multi_byte_length) {
        SetLastError(WIN32_ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    unsigned char fallback = default_char
        ? (unsigned char)default_char[0] : (unsigned char)'?';
    int32_t out = 0;
    for (int32_t index = 0; index < source_length;) {
        uint16_t unit = wide_char[index];
        uint32_t codepoint = unit;
        int32_t consumed = 1;
        int invalid = 0;
        if (unit >= 0xD800U && unit <= 0xDBFFU) {
            if (index + 1 < source_length) {
                uint16_t low = wide_char[index + 1];
                if (low >= 0xDC00U && low <= 0xDFFFU) {
                    codepoint = 0x10000U +
                                (((uint32_t)(unit - 0xD800U)) << 10) +
                                (uint32_t)(low - 0xDC00U);
                    consumed = 2;
                } else {
                    invalid = 1;
                }
            } else {
                invalid = 1;
            }
        } else if (unit >= 0xDC00U && unit <= 0xDFFFU) {
            invalid = 1;
        }
        if (code_page == WIN32_CP_UTF8) {
            if (invalid) codepoint = 0xFFFDU;
            int32_t width = win32_utf8_width(codepoint);
            win32_utf8_encode(codepoint, (unsigned char *)multi_byte + out);
            out += width;
        } else {
            if (invalid || codepoint > 0x7FU)
                multi_byte[out++] = (char)fallback;
            else
                multi_byte[out++] = (char)codepoint;
        }
        index += consumed;
    }
    return required;
}

/* Lock states use the first 40 bytes of the caller-provided x64
 * CRITICAL_SECTION storage. DebugInfo and LockSemaphore are intentionally not
 * modeled; callers use the public enter/leave/try APIs. */
typedef struct {
    volatile int32_t lock;
    int32_t recursion;
    volatile uint32_t owner;
    uint32_t spin_count;
    uint32_t reserved[6];
} win32_critical_section_state_t;

_Static_assert(sizeof(win32_critical_section_state_t) == 40U,
               "Win32 x64 CRITICAL_SECTION storage size");

static void win32_critical_section_initialize(void *critical_section,
                                               uint32_t spin_count) {
    win32_critical_section_state_t *state =
        (win32_critical_section_state_t *)critical_section;
    state->lock = 0;
    state->recursion = 0;
    __atomic_store_n(&state->owner, 0U, __ATOMIC_RELAXED);
    state->spin_count = spin_count;
    for (uint32_t i = 0;
         i < sizeof(state->reserved) / sizeof(state->reserved[0]); ++i)
        state->reserved[i] = 0U;
}

__declspec(dllexport) void InitializeCriticalSection(void *critical_section) {
    if (!critical_section) return;
    win32_critical_section_initialize(critical_section, 0U);
}

__declspec(dllexport) int InitializeCriticalSectionAndSpinCount(
    void *critical_section, uint32_t spin_count) {
    if (!critical_section) return 0;
    win32_critical_section_initialize(critical_section, spin_count);
    return 1;
}

__declspec(dllexport) int InitializeCriticalSectionEx(
    void *critical_section, uint32_t spin_count, uint32_t flags) {
    (void)flags;
    if (!critical_section) return 0;
    win32_critical_section_initialize(critical_section, spin_count);
    return 1;
}

__declspec(dllexport) uint32_t SetCriticalSectionSpinCount(
    void *critical_section, uint32_t spin_count) {
    win32_critical_section_state_t *state =
        (win32_critical_section_state_t *)critical_section;
    if (!state) return 0U;
    uint32_t previous = state->spin_count;
    state->spin_count = spin_count;
    return previous;
}

__declspec(dllexport) void EnterCriticalSection(void *critical_section) {
    win32_critical_section_state_t *state =
        (win32_critical_section_state_t *)critical_section;
    if (!state) return;
    uint32_t self = GetCurrentThreadId();
    if (__atomic_load_n(&state->lock, __ATOMIC_ACQUIRE) != 0 &&
        __atomic_load_n(&state->owner, __ATOMIC_RELAXED) == self) {
        state->recursion++;
        return;
    }
    for (;;) {
        int32_t expected = 0;
        if (__atomic_compare_exchange_n(
                &state->lock, &expected, 1, 0, __ATOMIC_ACQUIRE,
                __ATOMIC_RELAXED)) {
            __atomic_store_n(&state->owner, self, __ATOMIC_RELAXED);
            state->recursion = 1;
            return;
        }
        Sleep(0);
    }
}

__declspec(dllexport) int TryEnterCriticalSection(void *critical_section) {
    win32_critical_section_state_t *state =
        (win32_critical_section_state_t *)critical_section;
    if (!state) return 0;
    uint32_t self = GetCurrentThreadId();
    if (__atomic_load_n(&state->lock, __ATOMIC_ACQUIRE) != 0) {
        if (__atomic_load_n(&state->owner, __ATOMIC_RELAXED) == self) {
            state->recursion++;
            return 1;
        }
        return 0;
    }
    int32_t expected = 0;
    if (!__atomic_compare_exchange_n(
            &state->lock, &expected, 1, 0, __ATOMIC_ACQUIRE,
            __ATOMIC_RELAXED))
        return 0;
    __atomic_store_n(&state->owner, self, __ATOMIC_RELAXED);
    state->recursion = 1;
    return 1;
}

__declspec(dllexport) void LeaveCriticalSection(void *critical_section) {
    win32_critical_section_state_t *state =
        (win32_critical_section_state_t *)critical_section;
    if (!state) return;
    uint32_t self = GetCurrentThreadId();
    if (__atomic_load_n(&state->owner, __ATOMIC_RELAXED) != self) return;
    if (state->recursion > 1) {
        state->recursion--;
        return;
    }
    if (state->recursion <= 0) return;
    state->recursion = 0;
    __atomic_store_n(&state->owner, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&state->lock, 0, __ATOMIC_RELEASE);
}

__declspec(dllexport) void DeleteCriticalSection(void *critical_section) {
    if (!critical_section) return;
    win32_critical_section_initialize(critical_section, 0U);
}

/* Process-wide TLS slot table. Win32 thread creation is not implemented, so
 * one process has one kernel32 TLS view; per-thread arrays would become
 * necessary once multiple Win32 threads can share a process. */
static uint64_t win32_tls_used;
static void *win32_tls_values[WIN32_TLS_SLOT_COUNT];
static void *win32_unhandled_exception_filter;

_Static_assert(WIN32_TLS_SLOT_COUNT <= 64U,
               "Win32 TLS shim tracks allocated slots in a 64-bit mask");

static int win32_tls_slot_is_used(uint32_t index) {
    return index < WIN32_TLS_SLOT_COUNT &&
           (win32_tls_used & (UINT64_C(1) << index)) != 0;
}

__declspec(dllexport) uint32_t TlsAlloc(void) {
    for (uint32_t index = 0; index < WIN32_TLS_SLOT_COUNT; ++index) {
        uint64_t bit = UINT64_C(1) << index;
        if ((win32_tls_used & bit) == 0) {
            win32_tls_used |= bit;
            win32_tls_values[index] = NULL;
            return index;
        }
    }
    SetLastError(WIN32_ERROR_NO_MORE_ITEMS);
    return WIN32_TLS_OUT_OF_INDEXES;
}

__declspec(dllexport) int TlsFree(uint32_t index) {
    if (!win32_tls_slot_is_used(index)) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    win32_tls_used &= ~(UINT64_C(1) << index);
    win32_tls_values[index] = NULL;
    return 1;
}

__declspec(dllexport) void *TlsGetValue(uint32_t index) {
    if (!win32_tls_slot_is_used(index)) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return NULL;
    }
    void *value = win32_tls_values[index];
    SetLastError(0U);
    return value;
}

__declspec(dllexport) int TlsSetValue(uint32_t index, void *value) {
    if (!win32_tls_slot_is_used(index)) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    win32_tls_values[index] = value;
    return 1;
}

__declspec(dllexport) void *SetUnhandledExceptionFilter(void *filter) {
    void *previous = win32_unhandled_exception_filter;
    win32_unhandled_exception_filter = filter;
    return previous;
}

__declspec(dllexport) uint64_t VirtualQuery(
    const void *address, win32_memory_basic_information_t *buffer,
    uint64_t length) {
    return syscall3(SYS_WIN32_VIRTUAL_QUERY,
                    (uint64_t)(uintptr_t)address,
                    (uint64_t)(uintptr_t)buffer, length);
}

__declspec(dllexport) int VirtualProtect(void *address, uint64_t size,
                                         uint32_t new_protect,
                                         uint32_t *old_protect) {
    return (int)syscall4(SYS_WIN32_VIRTUAL_PROTECT,
                         (uint64_t)(uintptr_t)address, size,
                         (uint64_t)new_protect,
                         (uint64_t)(uintptr_t)old_protect);
}

typedef struct {
    uintptr_t base;
    uint64_t size;
} windows_virtual_allocation_t;

static windows_virtual_allocation_t
    windows_virtual_allocations[WIN32_VIRTUAL_ALLOCATION_LIMIT];

__declspec(dllexport) void *VirtualAlloc(void *address, uint64_t size,
                                         uint32_t allocation_type,
                                         uint32_t protect) {
    if (!size || size > UINT64_MAX - (4096U - 1U)) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint32_t slot = WIN32_VIRTUAL_ALLOCATION_LIMIT;
    for (uint32_t i = 0; i < WIN32_VIRTUAL_ALLOCATION_LIMIT; ++i) {
        if (!windows_virtual_allocations[i].base) {
            slot = i;
            break;
        }
    }
    if (slot == WIN32_VIRTUAL_ALLOCATION_LIMIT) {
        SetLastError(WIN32_ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    uint64_t base = syscall4(SYS_WIN32_VIRTUAL_ALLOC,
                             (uint64_t)(uintptr_t)address, size,
                             allocation_type, protect);
    if (!base) return 0;
    windows_virtual_allocations[slot].base = (uintptr_t)base;
    windows_virtual_allocations[slot].size =
        ((size + (4096U - 1U)) / 4096U) * 4096U;
    return (void *)(uintptr_t)base;
}

__declspec(dllexport) int VirtualFree(void *address, uint64_t size,
                                      uint32_t free_type) {
    if (!address || size != 0 || free_type != WIN32_MEM_RELEASE) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint32_t slot = WIN32_VIRTUAL_ALLOCATION_LIMIT;
    for (uint32_t i = 0; i < WIN32_VIRTUAL_ALLOCATION_LIMIT; ++i) {
        if (windows_virtual_allocations[i].base == (uintptr_t)address) {
            slot = i;
            break;
        }
    }
    if (slot == WIN32_VIRTUAL_ALLOCATION_LIMIT) {
        SetLastError(WIN32_ERROR_INVALID_ADDRESS);
        return 0;
    }
    uint64_t mapped_size = windows_virtual_allocations[slot].size;
    int result = (int)syscall3(SYS_WIN32_VIRTUAL_FREE,
                                (uint64_t)(uintptr_t)address, mapped_size,
                                free_type);
    if (!result) return 0;
    windows_virtual_allocations[slot].base = 0;
    windows_virtual_allocations[slot].size = 0;
    return 1;
}

/* Bounded FindFirstFile/FindNextFile/FindClose support.  The kernel enumerates
 * one entry per index for an absolute ASCII directory path; this shim stores
 * the directory and wildcard pattern in a small fixed search table, widens the
 * returned UTF-8 name, and applies Windows-like '*'/'?' matching. */
#define WIN32_FIND_PATH_CHARS 260U

typedef struct {
    uint32_t used;
    uint32_t next_index;
    uint16_t directory[WIN32_FIND_PATH_CHARS];
    uint16_t pattern[WIN32_FIND_PATH_CHARS];
} win32_find_search_t;

static win32_find_search_t win32_find_searches[WIN32_FIND_SEARCH_LIMIT];

static void win32_find_zero(void *destination, uint32_t length) {
    volatile unsigned char *bytes = (volatile unsigned char *)destination;
    for (uint32_t i = 0; i < length; ++i) bytes[i] = 0;
}

static int win32_find_char_equal(uint16_t left, uint16_t right) {
    if (left >= 'A' && left <= 'Z') left = (uint16_t)(left + ('a' - 'A'));
    if (right >= 'A' && right <= 'Z') right = (uint16_t)(right + ('a' - 'A'));
    return left == right;
}

static int win32_find_pattern_match(const uint16_t *pattern,
                                    const uint16_t *name) {
    if (pattern[0] == '*' && pattern[1] == '.' && pattern[2] == '*' &&
        pattern[3] == 0)
        return 1;
    const uint16_t *p = pattern;
    const uint16_t *n = name;
    const uint16_t *star = 0;
    const uint16_t *star_name = 0;
    while (*n) {
        if (*p == '*') {
            star = p++;
            star_name = n;
        } else if (*p == '?' || win32_find_char_equal(*p, *n)) {
            ++p;
            ++n;
        } else if (star) {
            p = star + 1;
            n = ++star_name;
        } else {
            return 0;
        }
    }
    while (*p == '*') ++p;
    return *p == 0;
}

static uint64_t win32_find_enum_syscall(const uint16_t *directory,
                                        uint32_t index, void *record,
                                        uint32_t record_size) {
    uint64_t result;
    register uint64_t r10 __asm__("r10") = (uint64_t)record_size;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_ENUM_DIRECTORY_W),
                       "D"((uint64_t)(uintptr_t)directory),
                       "S"((uint64_t)index),
                       "d"((uint64_t)(uintptr_t)record),
                       "r"(r10)
                     : "rcx", "r11", "memory");
    return result;
}

static int win32_find_slot(void * handle) {
    uintptr_t raw = (uintptr_t)handle;
    if (raw < 1U || raw > WIN32_FIND_SEARCH_LIMIT) return -1;
    uint32_t slot = (uint32_t)(raw - 1U);
    return win32_find_searches[slot].used ? (int)slot : -1;
}

static void win32_find_fill_data_w(const win32_find_entry_t *entry,
                                   const uint16_t *name,
                                   win32_find_data_w_t *data) {
    win32_find_zero(data, (uint32_t)sizeof(*data));
    data->dwFileAttributes = entry->attributes;
    data->ftCreationTime = entry->ftCreationTime;
    data->ftLastAccessTime = entry->ftLastAccessTime;
    data->ftLastWriteTime = entry->ftLastWriteTime;
    data->nFileSizeHigh = (uint32_t)(entry->size >> 32);
    data->nFileSizeLow = (uint32_t)entry->size;
    uint32_t i = 0;
    while (i + 1U < 260U && name[i]) {
        data->cFileName[i] = name[i];
        ++i;
    }
    data->cFileName[i] = 0;
    data->cAlternateFileName[0] = 0;
}

static int win32_find_advance(uint32_t slot, win32_find_data_w_t *data) {
    win32_find_search_t *search = &win32_find_searches[slot];
    for (;;) {
        win32_find_entry_t record;
        uint64_t result = win32_find_enum_syscall(
            search->directory, search->next_index, &record,
            (uint32_t)sizeof(record));
        if (result == 0) {
            SetLastError(WIN32_ERROR_NO_MORE_ITEMS);
            return 0;
        }
        if (result != 1) return -1;
        ++search->next_index;
        uint16_t name[WIN32_FIND_PATH_CHARS];
        int32_t converted = MultiByteToWideChar(
            WIN32_CP_UTF8, 0, record.name, -1, name,
            (int32_t)WIN32_FIND_PATH_CHARS);
        if (converted <= 0) {
            SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
            return -1;
        }
        if (!win32_find_pattern_match(search->pattern, name)) continue;
        win32_find_fill_data_w(&record, name, data);
        return 1;
    }
}

static int win32_find_convert_w_to_a(const win32_find_data_w_t *source,
                                     win32_find_data_a_t *destination) {
    win32_find_zero(destination, (uint32_t)sizeof(*destination));
    destination->dwFileAttributes = source->dwFileAttributes;
    destination->ftCreationTime.dwLowDateTime =
        source->ftCreationTime.dwLowDateTime;
    destination->ftCreationTime.dwHighDateTime =
        source->ftCreationTime.dwHighDateTime;
    destination->ftLastAccessTime.dwLowDateTime =
        source->ftLastAccessTime.dwLowDateTime;
    destination->ftLastAccessTime.dwHighDateTime =
        source->ftLastAccessTime.dwHighDateTime;
    destination->ftLastWriteTime.dwLowDateTime =
        source->ftLastWriteTime.dwLowDateTime;
    destination->ftLastWriteTime.dwHighDateTime =
        source->ftLastWriteTime.dwHighDateTime;
    destination->nFileSizeHigh = source->nFileSizeHigh;
    destination->nFileSizeLow = source->nFileSizeLow;
    destination->dwReserved0 = source->dwReserved0;
    destination->dwReserved1 = source->dwReserved1;
    if (WideCharToMultiByte(WIN32_CP_ACP, 0, source->cFileName, -1,
                            destination->cFileName, 260, 0, 0) <= 0)
        return 0;
    if (source->cAlternateFileName[0] != 0 &&
        WideCharToMultiByte(WIN32_CP_ACP, 0, source->cAlternateFileName, -1,
                            destination->cAlternateFileName, 14, 0, 0) <= 0)
        return 0;
    return 1;
}

__declspec(dllexport) void * FindFirstFileW(
    const uint16_t *path, win32_find_data_w_t *data) {
    if (!path || !data) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return (void *)(intptr_t)-1;
    }
    uint16_t normalized[WIN32_FIND_PATH_CHARS];
    if (win32_resolve_path_w(path, normalized) != 0)
        return (void *)(intptr_t)-1;
    uint32_t length = 0;
    while (length < WIN32_FIND_PATH_CHARS && normalized[length]) ++length;
    while (length > 1U && normalized[length - 1U] == '/')
        normalized[--length] = 0;
    if (length == 0U || normalized[0] != '/') {
        SetLastError(WIN32_ERROR_PATH_NOT_FOUND);
        return (void *)(intptr_t)-1;
    }
    uint32_t last_separator = 0U;
    for (uint32_t i = 1U; i < length; ++i)
        if (normalized[i] == '/') last_separator = i;
    if (last_separator + 1U >= length) {
        SetLastError(WIN32_ERROR_FILE_NOT_FOUND);
        return (void *)(intptr_t)-1;
    }
    uint32_t slot = WIN32_FIND_SEARCH_LIMIT;
    for (uint32_t i = 0; i < WIN32_FIND_SEARCH_LIMIT; ++i) {
        if (!win32_find_searches[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == WIN32_FIND_SEARCH_LIMIT) {
        SetLastError(WIN32_ERROR_TOO_MANY_OPEN_FILES);
        return (void *)(intptr_t)-1;
    }
    win32_find_search_t *search = &win32_find_searches[slot];
    search->next_index = 0;
    search->used = 1;
    if (last_separator == 0U) {
        search->directory[0] = '/';
        search->directory[1] = 0;
    } else {
        for (uint32_t i = 0; i < last_separator; ++i)
            search->directory[i] = normalized[i];
        search->directory[last_separator] = 0;
    }
    for (uint32_t i = 0; last_separator + 1U + i < length; ++i)
        search->pattern[i] = normalized[last_separator + 1U + i];
    search->pattern[length - last_separator - 1U] = 0;
    int result = win32_find_advance(slot, data);
    if (result == 1) return (void *)(uintptr_t)(slot + 1U);
    search->used = 0;
    if (result == 0) SetLastError(WIN32_ERROR_FILE_NOT_FOUND);
    return (void *)(intptr_t)-1;
}

__declspec(dllexport) int FindClose(void *handle);

__declspec(dllexport) void * FindFirstFileA(
    const char *path, win32_find_data_a_t *data) {
    if (!path || !data) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return (void *)(intptr_t)-1;
    }
    uint16_t wide_path[WIN32_FIND_PATH_CHARS];
    if (win32_ansi_path_to_wide(path, wide_path, WIN32_FIND_PATH_CHARS) != 0)
        return (void *)(intptr_t)-1;
    win32_find_data_w_t wide_data;
    void * handle = FindFirstFileW(wide_path, &wide_data);
    if (handle == (void *)(intptr_t)-1) return handle;
    if (!win32_find_convert_w_to_a(&wide_data, data)) {
        (void)FindClose(handle);
        SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
        return (void *)(intptr_t)-1;
    }
    return handle;
}

__declspec(dllexport) void * FindFirstFileExW(
    const uint16_t *path, uint32_t info_level, win32_find_data_w_t *data,
    uint32_t search_op, void *search_filter, uint32_t flags) {
    if (!path || !data ||
        (info_level != WIN32_FIND_EX_INFO_STANDARD &&
         info_level != WIN32_FIND_EX_INFO_BASIC) ||
        search_op != WIN32_FIND_EX_SEARCH_NAME_MATCH || search_filter ||
        (flags & ~(WIN32_FIND_EX_FLAG_CASE_SENSITIVE |
                   WIN32_FIND_EX_FLAG_LARGE_FETCH |
                   WIN32_FIND_EX_FLAG_ON_DISK))) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return (void *)(intptr_t)-1;
    }
    return FindFirstFileW(path, data);
}

__declspec(dllexport) void * FindFirstFileExA(
    const char *path, uint32_t info_level, win32_find_data_a_t *data,
    uint32_t search_op, void *search_filter, uint32_t flags) {
    if (!path || !data ||
        (info_level != WIN32_FIND_EX_INFO_STANDARD &&
         info_level != WIN32_FIND_EX_INFO_BASIC) ||
        search_op != WIN32_FIND_EX_SEARCH_NAME_MATCH || search_filter ||
        (flags & ~(WIN32_FIND_EX_FLAG_CASE_SENSITIVE |
                   WIN32_FIND_EX_FLAG_LARGE_FETCH |
                   WIN32_FIND_EX_FLAG_ON_DISK))) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return (void *)(intptr_t)-1;
    }
    return FindFirstFileA(path, data);
}

__declspec(dllexport) int FindNextFileW(
    void * handle, win32_find_data_w_t *data) {
    if (!data) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    int slot = win32_find_slot(handle);
    if (slot < 0) {
        SetLastError(WIN32_ERROR_INVALID_HANDLE);
        return 0;
    }
    return win32_find_advance((uint32_t)slot, data) == 1 ? 1 : 0;
}

__declspec(dllexport) int FindNextFileA(
    void * handle, win32_find_data_a_t *data) {
    if (!data) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    win32_find_data_w_t wide_data;
    if (!FindNextFileW(handle, &wide_data)) return 0;
    if (!win32_find_convert_w_to_a(&wide_data, data)) {
        SetLastError(WIN32_ERROR_NO_UNICODE_TRANSLATION);
        return 0;
    }
    return 1;
}

__declspec(dllexport) int FindClose(void * handle) {
    int slot = win32_find_slot(handle);
    if (slot < 0) {
        SetLastError(WIN32_ERROR_INVALID_HANDLE);
        return 0;
    }
    win32_find_searches[slot].used = 0;
    return 1;
}

__declspec(dllexport) int GetFileAttributesExW(
    const uint16_t *path, uint32_t info_level,
    win32_file_attribute_data_t *data) {
    if (!path || !data || info_level != WIN32_FILE_EX_INFO_STANDARD) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    win32_find_data_w_t find_data;
    void *handle = FindFirstFileW(path, &find_data);
    if (handle == (void *)(intptr_t)-1) return 0;
    data->dwFileAttributes = find_data.dwFileAttributes;
    data->ftCreationTime = find_data.ftCreationTime;
    data->ftLastAccessTime = find_data.ftLastAccessTime;
    data->ftLastWriteTime = find_data.ftLastWriteTime;
    data->nFileSizeHigh = find_data.nFileSizeHigh;
    data->nFileSizeLow = find_data.nFileSizeLow;
    if (!FindClose(handle)) return 0;
    return 1;
}

__declspec(dllexport) int GetFileAttributesExA(
    const char *path, uint32_t info_level,
    win32_file_attribute_data_t *data) {
    if (!path || !data) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint16_t wide_path[260];
    if (win32_ansi_path_to_wide(
            path, wide_path,
            (uint32_t)(sizeof(wide_path) / sizeof(wide_path[0]))) != 0)
        return 0;
    return GetFileAttributesExW(wide_path, info_level, data);
}

__declspec(dllexport) uint32_t GetCurrentDirectoryW(
    uint32_t buffer_length, uint16_t *buffer) {
    uint32_t length = 0;
    while (length < WIN32_PATH_CHARS && win32_current_directory[length])
        ++length;
    uint32_t required = length + 1U;
    if (!buffer || buffer_length < required) return required;
    for (uint32_t i = 0; i <= length; ++i)
        buffer[i] = win32_current_directory[i];
    return length;
}

__declspec(dllexport) uint32_t GetCurrentDirectoryA(
    uint32_t buffer_length, char *buffer) {
    int32_t required = WideCharToMultiByte(
        WIN32_CP_ACP, 0, win32_current_directory, -1, 0, 0, 0, 0);
    if (required <= 0) return 0;
    if (!buffer || buffer_length < (uint32_t)required)
        return (uint32_t)required;
    int32_t capacity = buffer_length > 0x7FFFFFFFU
                           ? 0x7FFFFFFF
                           : (int32_t)buffer_length;
    int32_t converted = WideCharToMultiByte(
        WIN32_CP_ACP, 0, win32_current_directory, -1, buffer, capacity, 0, 0);
    if (converted <= 0) return 0;
    return (uint32_t)(converted - 1);
}

__declspec(dllexport) int SetCurrentDirectoryW(const uint16_t *path) {
    uint16_t resolved[WIN32_PATH_CHARS];
    if (win32_resolve_path_w(path, resolved) != 0) return 0;
    uint32_t attributes = GetFileAttributesW(resolved);
    if (attributes == 0xFFFFFFFFU) return 0;
    if (!(attributes & WIN32_FILE_ATTRIBUTE_DIRECTORY)) {
        SetLastError(WIN32_ERROR_DIRECTORY);
        return 0;
    }
    uint32_t length = 0;
    while (length < WIN32_PATH_CHARS && resolved[length]) ++length;
    if (length == 0U || length >= WIN32_PATH_CHARS) {
        SetLastError(WIN32_ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }
    for (uint32_t i = 0; i <= length; ++i)
        win32_current_directory[i] = resolved[i];
    return 1;
}

__declspec(dllexport) int SetCurrentDirectoryA(const char *path) {
    uint16_t wide_path[WIN32_PATH_CHARS];
    if (win32_ansi_path_to_wide(path, wide_path, WIN32_PATH_CHARS) != 0)
        return 0;
    return SetCurrentDirectoryW(wide_path);
}

static uint64_t win32_cpu_info(void) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_CPU_INFO)
                     : "rcx", "r11", "memory");
    return result;
}

static void win32_cpuid_leaf(uint32_t leaf, uint32_t *eax, uint32_t *ebx,
                             uint32_t *ecx, uint32_t *edx) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid"
                     : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(leaf));
    *eax = a;
    *ebx = b;
    *ecx = c;
    *edx = d;
}

static void win32_fill_system_info(win32_system_info_t *info) {
    uint64_t cpu_info = win32_cpu_info();
    uint32_t count = cpu_info != UINT64_MAX
                         ? (uint32_t)(cpu_info >> 32)
                         : 0U;
    uint32_t family = 0U, model = 0U, stepping = 0U;
    uint32_t eax = 0U, ebx = 0U, ecx = 0U, edx = 0U;
    win32_cpuid_leaf(1U, &eax, &ebx, &ecx, &edx);
    uint32_t base_family = (eax >> 8U) & 0x0FU;
    uint32_t extended_family = (eax >> 20U) & 0xFFU;
    uint32_t base_model = (eax >> 4U) & 0x0FU;
    uint32_t extended_model = (eax >> 16U) & 0x0FU;
    family = base_family == 0x0FU
                 ? base_family + extended_family
                 : base_family;
    model = (base_family == 0x06U || base_family == 0x0FU)
                ? base_model + (extended_model << 4U)
                : base_model;
    stepping = eax & 0x0FU;
    info->dwOemId = 9U; /* PROCESSOR_ARCHITECTURE_AMD64, higher half reserved */
    info->dwPageSize = 4096U;
    info->lpMinimumApplicationAddress = (void *)(uintptr_t)0x10000ULL;
    info->lpMaximumApplicationAddress =
        (void *)(uintptr_t)0x00007FFFFFFEFFFFULL;
    info->dwActiveProcessorMask =
        count >= 64U ? ~0ULL : (count ? ((1ULL << count) - 1ULL) : 0ULL);
    info->dwNumberOfProcessors = count;
    info->dwProcessorType = 8664U; /* PROCESSOR_AMD_X8664 */
    info->dwAllocationGranularity = 0x10000U;
    info->wProcessorLevel = (uint16_t)family;
    info->wProcessorRevision =
        (uint16_t)(((model & 0xFFU) << 8U) | (stepping & 0x0FU));
}

__declspec(dllexport) void GetSystemInfo(win32_system_info_t *info) {
    if (!info) return;
    win32_fill_system_info(info);
}

__declspec(dllexport) void GetNativeSystemInfo(win32_system_info_t *info) {
    GetSystemInfo(info);
}

static uint32_t win32_full_path_name_wide(const uint16_t *file_name,
                                          uint16_t *resolved) {
    if (win32_resolve_path_w(file_name, resolved) != 0) return 0;
    uint32_t length = 0;
    while (length < WIN32_PATH_CHARS && resolved[length]) ++length;
    if (length >= WIN32_PATH_CHARS) {
        SetLastError(WIN32_ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }
    return length + 1U;
}

static uint16_t *win32_last_component_w(uint16_t *path) {
    uint16_t *part = path;
    for (uint16_t *cursor = path; *cursor; ++cursor) {
        if (*cursor == '/' || *cursor == '\\') part = cursor + 1;
    }
    return part;
}

static char *win32_last_component_a(char *path) {
    char *part = path;
    for (char *cursor = path; *cursor; ++cursor) {
        if (*cursor == '/' || *cursor == '\\') part = cursor + 1;
    }
    return part;
}

__declspec(dllexport) uint32_t GetFullPathNameW(
    const uint16_t *file_name, uint32_t buffer_length, uint16_t *buffer,
    uint16_t **file_part) {
    if (!file_name) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint16_t resolved[WIN32_PATH_CHARS];
    uint32_t required = win32_full_path_name_wide(file_name, resolved);
    if (required == 0) return 0;
    if (!buffer || buffer_length < required) return required;
    for (uint32_t i = 0; i < required; ++i) buffer[i] = resolved[i];
    if (file_part) *file_part = win32_last_component_w(buffer);
    return required - 1U;
}

__declspec(dllexport) uint32_t GetFullPathNameA(
    const char *file_name, uint32_t buffer_length, char *buffer,
    char **file_part) {
    if (!file_name) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint16_t wide_name[WIN32_PATH_CHARS];
    uint16_t resolved[WIN32_PATH_CHARS];
    if (win32_ansi_path_to_wide(file_name, wide_name, WIN32_PATH_CHARS) != 0)
        return 0;
    if (win32_full_path_name_wide(wide_name, resolved) == 0) return 0;
    int32_t required = WideCharToMultiByte(
        WIN32_CP_ACP, 0, resolved, -1, 0, 0, 0, 0);
    if (required <= 0) return 0;
    if (!buffer || buffer_length < (uint32_t)required)
        return (uint32_t)required;
    int32_t capacity = buffer_length > 0x7FFFFFFFU
                           ? 0x7FFFFFFF
                           : (int32_t)buffer_length;
    int32_t converted = WideCharToMultiByte(
        WIN32_CP_ACP, 0, resolved, -1, buffer, capacity, 0, 0);
    if (converted <= 0) return 0;
    if (file_part) *file_part = win32_last_component_a(buffer);
    return (uint32_t)(converted - 1);
}

static uint32_t win32_temp_path_wide(uint16_t *path) {
    static const uint16_t tmp_name[] = {'T', 'M', 'P', 0};
    static const uint16_t temp_name[] = {'T', 'E', 'M', 'P', 0};
    static const uint16_t profile_name[] = {
        'U', 'S', 'E', 'R', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0
    };
    const uint16_t *names[3] = {tmp_name, temp_name, profile_name};
    for (uint32_t name_index = 0; name_index < 3U; ++name_index) {
        uint16_t candidate[WIN32_PATH_CHARS];
        uint32_t length = GetEnvironmentVariableW(
            names[name_index], candidate, WIN32_PATH_CHARS);
        if (length == 0U || length >= WIN32_PATH_CHARS) continue;
        if (candidate[0] != '/' && candidate[0] != '\\') continue;
        uint32_t last = length - 1U;
        uint32_t required = length;
        if (candidate[last] != '/' && candidate[last] != '\\')
            required = length + 1U;
        if (required >= WIN32_PATH_CHARS) continue;
        for (uint32_t i = 0; i < length; ++i) path[i] = candidate[i];
        if (required > length) path[length] = '/';
        path[required] = 0;
        return required + 1U;
    }
    path[0] = '/';
    path[1] = 'e';
    path[2] = 'x';
    path[3] = 't';
    path[4] = '/';
    path[5] = 0;
    return 6U;
}

__declspec(dllexport) uint32_t GetTempPathW(uint32_t buffer_length,
                                             uint16_t *buffer) {
    uint16_t path[WIN32_PATH_CHARS];
    uint32_t required = win32_temp_path_wide(path);
    if (!buffer || buffer_length < required) return required;
    for (uint32_t i = 0; i < required; ++i) buffer[i] = path[i];
    return required - 1U;
}

__declspec(dllexport) uint32_t GetTempPathA(uint32_t buffer_length,
                                             char *buffer) {
    uint16_t path[WIN32_PATH_CHARS];
    (void)win32_temp_path_wide(path);
    int32_t required = WideCharToMultiByte(
        WIN32_CP_ACP, 0, path, -1, 0, 0, 0, 0);
    if (required <= 0) return 0;
    if (!buffer || buffer_length < (uint32_t)required)
        return (uint32_t)required;
    int32_t capacity = buffer_length > 0x7FFFFFFFU
                           ? 0x7FFFFFFF
                           : (int32_t)buffer_length;
    int32_t converted = WideCharToMultiByte(
        WIN32_CP_ACP, 0, path, -1, buffer, capacity, 0, 0);
    if (converted <= 0) return 0;
    return (uint32_t)(converted - 1);
}

__declspec(dllexport) int GetDiskFreeSpaceExW(
    const uint16_t *path, uint64_t *available_bytes, uint64_t *total_bytes,
    uint64_t *total_free_bytes) {
    if (!path) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (win32_resolve_path_w(path, win32_path_scratch_a) != 0) return 0;
    win32_disk_space_info_t info;
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((uint64_t)SYS_WIN32_GET_DISK_SPACE_W),
                       "D"((uint64_t)(uintptr_t)win32_path_scratch_a),
                       "S"((uint64_t)(uintptr_t)&info)
                     : "rcx", "r11", "memory");
    if (result != 0) return 0;
    if (available_bytes) *available_bytes = info.available_bytes;
    if (total_bytes) *total_bytes = info.total_bytes;
    if (total_free_bytes) *total_free_bytes = info.total_free_bytes;
    return 1;
}

__declspec(dllexport) int GetDiskFreeSpaceExA(
    const char *path, uint64_t *available_bytes, uint64_t *total_bytes,
    uint64_t *total_free_bytes) {
    if (!path) {
        SetLastError(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint16_t wide_path[WIN32_PATH_CHARS];
    if (win32_ansi_path_to_wide(path, wide_path, WIN32_PATH_CHARS) != 0)
        return 0;
    return GetDiskFreeSpaceExW(wide_path, available_bytes, total_bytes,
                               total_free_bytes);
}
