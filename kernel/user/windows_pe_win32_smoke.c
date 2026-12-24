#include <stdint.h>

#include "../include/abi/win32_subset.h"

__declspec(align(2)) __declspec(dllexport) const uint16_t readme_path[] = {
    '/', 'e', 'x', 't', '/', 'R', 'E', 'A', 'D', 'M', 'E', '.', 'T', 'X', 'T', 0
};
__declspec(dllexport) const char readme_path_ansi[] = "/ext/README.TXT";
__declspec(align(2)) __declspec(dllexport) const uint16_t denied_write_path[] = {
    '/', 'R', 'E', 'A', 'D', 'M', 'E', '.', 'T', 'X', 'T', 0
};
__declspec(dllexport) const char env_name_ansi[] = "TEMP";
__declspec(align(2)) __declspec(dllexport) const uint16_t env_name_wide[] = {
    'T', 'E', 'M', 'P', 0
};
__declspec(dllexport) char env_value_ansi[8];
__declspec(align(2)) __declspec(dllexport) uint16_t env_value_wide[8];
__declspec(align(8)) __declspec(dllexport)
    unsigned char startup_info_w[WIN32_STARTUPINFO_SIZE];
__declspec(align(8)) __declspec(dllexport)
    unsigned char startup_info_a[WIN32_STARTUPINFO_SIZE];
__declspec(dllexport) const char ansi_dir_path[] = "/ext/win32-ansi-dir";
__declspec(align(2)) __declspec(dllexport) const uint16_t wide_dir_path[] = {
    '/', 'e', 'x', 't', '/', 'w', 'i', 'n', '3', '2', '-', 'w', 'i', 'd', 'e',
    '-', 'd', 'i', 'r', 0
};
__declspec(align(2)) __declspec(dllexport) const uint16_t null_device_path[] = {
    '\\', '\\', '.', '\\', 'N', 'U', 'L', 0
};
__declspec(dllexport) volatile uint32_t null_bytes_written;
__declspec(dllexport) volatile uint32_t null_bytes_read;
__declspec(dllexport) volatile int64_t null_file_size;
__declspec(dllexport) char null_read_buffer[4];
__declspec(dllexport) volatile uint32_t file_bytes_read;
__declspec(dllexport) char file_prefix[4];

__declspec(dllexport) const char message[] =
    "Win32 WriteFile import bridge PASS\n";
__declspec(dllexport) const char denied_probe[] = "must-not-log";
__declspec(dllexport) volatile uint32_t bytes_written;
__declspec(dllexport) volatile uint64_t win32_smoke_result;
__declspec(align(8)) __declspec(dllexport)
    volatile uint64_t perf_frequency_value;
__declspec(align(8)) __declspec(dllexport)
    volatile uint64_t perf_counter_before;
__declspec(align(8)) __declspec(dllexport)
    volatile uint64_t perf_counter_after;
__declspec(align(8)) __declspec(dllexport)
    volatile uint64_t file_time_value;
__declspec(align(8)) __declspec(dllexport)
    volatile uint64_t file_time_later;
__declspec(align(8)) __declspec(dllexport)
    volatile uint64_t precise_time_value;
__declspec(align(8)) __declspec(dllexport)
    volatile uint64_t precise_time_later;

static char extension_ansi_buffer[16];
static const char extension_ansi_alpha[] = "Abc";
static const char extension_ansi_lower[] = "abc";
static const char extension_ansi_later[] = "abd";
static const char extension_ansi_append[] = "d";
static const char extension_ansi_joined[] = "Abcd";
static uint16_t extension_wide_buffer[8];
static const uint16_t extension_wide_alpha[] = {'A', 'b', 'c', 0};
static const uint16_t extension_wide_lower[] = {'a', 'b', 'c', 0};
static const uint16_t extension_wide_later[] = {'a', 'b', 'd', 0};
static const uint16_t extension_wide_append[] = {'d', 0};
static const uint16_t extension_wide_joined[] = {'A', 'b', 'c', 'd', 0};
static const char extension_pass_message[] =
    "Win32 atomic and string API bridge PASS\n";

static const unsigned char codepage_utf8_text[] = {
    'A', 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80, 0
};
static const uint16_t codepage_utf16_text[] = {
    'A', 0x00E9, 0x20AC, 0xD83D, 0xDE00, 0
};
static const unsigned char codepage_utf8_invalid[] = {
    0xF0, 0x28, 0x8C, 0x28, 0
};
static const uint16_t codepage_utf16_unpaired[] = {0xD800, 'A', 0};
static const char codepage_ansi_ascii[] = "Hi";
static const uint16_t codepage_utf16_ascii[] = {'H', 'i', 0};
static const uint16_t codepage_utf16_accented[] = {0x00E9, 0};
static const char codepage_default_char[] = "?";
static const char codepage_pass_message[] =
    "Win32 UTF-8/ANSI conversion API bridge PASS\n";
static uint16_t codepage_wide_buffer[8];
static char codepage_byte_buffer[16];

__attribute__((used)) int win32_codepage_test(void) {
    int32_t count;
    int32_t used = -1;
    uint32_t written = 0;

    count = MultiByteToWideChar(
        WIN32_CP_UTF8, WIN32_MB_ERR_INVALID_CHARS,
        (const char *)codepage_utf8_text, -1, 0, 0);
    if (count != 6) return 0;
    if (MultiByteToWideChar(
            WIN32_CP_UTF8, WIN32_MB_ERR_INVALID_CHARS,
            (const char *)codepage_utf8_text, -1,
            codepage_wide_buffer, 5) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_INSUFFICIENT_BUFFER) return 0;
    count = MultiByteToWideChar(
        WIN32_CP_UTF8, WIN32_MB_ERR_INVALID_CHARS,
        (const char *)codepage_utf8_text, -1,
        codepage_wide_buffer, 8);
    if (count != 6) return 0;
    for (int32_t i = 0; i < 6; ++i)
        if (codepage_wide_buffer[i] != codepage_utf16_text[i]) return 0;
    count = MultiByteToWideChar(
        WIN32_CP_UTF8, WIN32_MB_ERR_INVALID_CHARS,
        (const char *)codepage_utf8_text, 10,
        codepage_wide_buffer, 8);
    if (count != 5) return 0;

    count = MultiByteToWideChar(
        WIN32_CP_ACP, 0, codepage_ansi_ascii, -1,
        codepage_wide_buffer, 8);
    if (count != 3) return 0;
    if (codepage_wide_buffer[0] != 'H' ||
        codepage_wide_buffer[1] != 'i' ||
        codepage_wide_buffer[2] != 0)
        return 0;

    if (MultiByteToWideChar(
            WIN32_CP_UTF8, WIN32_MB_ERR_INVALID_CHARS,
            (const char *)codepage_utf8_invalid, -1,
            codepage_wide_buffer, 8) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_NO_UNICODE_TRANSLATION) return 0;

    count = WideCharToMultiByte(
        WIN32_CP_UTF8, 0, codepage_utf16_text, -1, 0, 0, 0, 0);
    if (count != 11) return 0;
    if (WideCharToMultiByte(
            WIN32_CP_UTF8, 0, codepage_utf16_text, -1,
            codepage_byte_buffer, 10, 0, 0) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_INSUFFICIENT_BUFFER) return 0;
    count = WideCharToMultiByte(
        WIN32_CP_UTF8, 0, codepage_utf16_text, -1,
        codepage_byte_buffer, 16, 0, 0);
    if (count != 11) return 0;
    for (int32_t i = 0; i < 11; ++i)
        if ((unsigned char)codepage_byte_buffer[i] !=
            codepage_utf8_text[i])
            return 0;

    count = WideCharToMultiByte(
        WIN32_CP_ACP, 0, codepage_utf16_ascii, -1,
        codepage_byte_buffer, 16, 0, 0);
    if (count != 3) return 0;
    if (codepage_byte_buffer[0] != 'H' ||
        codepage_byte_buffer[1] != 'i' ||
        codepage_byte_buffer[2] != 0)
        return 0;

    count = WideCharToMultiByte(
        WIN32_CP_ACP, 0, codepage_utf16_accented, -1,
        codepage_byte_buffer, 16, codepage_default_char, &used);
    if (count != 2 || !used) return 0;
    if (codepage_byte_buffer[0] != '?' ||
        codepage_byte_buffer[1] != 0)
        return 0;

    if (WideCharToMultiByte(
            WIN32_CP_UTF8, WIN32_WC_ERR_INVALID_CHARS,
            codepage_utf16_unpaired, -1,
            codepage_byte_buffer, 16, 0, 0) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_NO_UNICODE_TRANSLATION) return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), codepage_pass_message,
                   (uint32_t)(sizeof(codepage_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(codepage_pass_message) - 1U))
        return 0;
    return 1;
}

static unsigned char critical_section_storage[WIN32_CRITICAL_SECTION_SIZE]
    __attribute__((aligned(16)));
static const char critical_section_pass_message[] =
    "Win32 critical-section API bridge PASS\n";

__attribute__((used)) int win32_critical_section_test(void) {
    void *critical_section = critical_section_storage;
    uint32_t written = 0;

    if (!InitializeCriticalSectionAndSpinCount(critical_section, 100U))
        return 0;
    if (SetCriticalSectionSpinCount(critical_section, 200U) != 100U)
        return 0;
    if (SetCriticalSectionSpinCount(critical_section, 300U) != 200U)
        return 0;
    EnterCriticalSection(critical_section);
    if (!TryEnterCriticalSection(critical_section)) return 0;
    LeaveCriticalSection(critical_section);
    LeaveCriticalSection(critical_section);
    if (!TryEnterCriticalSection(critical_section)) return 0;
    LeaveCriticalSection(critical_section);
    DeleteCriticalSection(critical_section);

    if (!InitializeCriticalSectionEx(critical_section, 400U, 0U)) return 0;
    if (SetCriticalSectionSpinCount(critical_section, 500U) != 400U)
        return 0;
    EnterCriticalSection(critical_section);
    LeaveCriticalSection(critical_section);
    DeleteCriticalSection(critical_section);

    InitializeCriticalSection(critical_section);
    EnterCriticalSection(critical_section);
    LeaveCriticalSection(critical_section);
    DeleteCriticalSection(critical_section);

    if (!WriteFile(GetStdHandle((uint32_t)-11), critical_section_pass_message,
                   (uint32_t)(sizeof(critical_section_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written !=
        (uint32_t)(sizeof(critical_section_pass_message) - 1U))
        return 0;
    return 1;
}

static const char tls_exception_pass_message[] =
    "Win32 TLS and exception-filter API bridge PASS\n";

__attribute__((used)) int win32_tls_exception_test(void) {
    uint32_t written = 0;
    uint32_t slot_a = TlsAlloc();
    uint32_t slot_b = TlsAlloc();
    uint32_t allocated_slots[WIN32_TLS_SLOT_COUNT];
    uint32_t allocated_count = 0;
    void *value_a = (void *)(uintptr_t)0x1111U;
    void *value_b = (void *)(uintptr_t)0x2222U;
    void *previous_filter;

    if (slot_a == WIN32_TLS_OUT_OF_INDEXES ||
        slot_b == WIN32_TLS_OUT_OF_INDEXES)
        return 0;
    if (slot_a == slot_b) return 0;
    if (TlsGetValue(slot_a) != 0 || TlsGetValue(slot_b) != 0) return 0;
    if (!TlsSetValue(slot_a, value_a)) return 0;
    if (!TlsSetValue(slot_b, value_b)) return 0;
    if (TlsGetValue(slot_a) != value_a ||
        TlsGetValue(slot_b) != value_b)
        return 0;
    if (!TlsSetValue(slot_a, 0)) return 0;
    if (TlsGetValue(slot_a) != 0) return 0;
    if (GetLastError() != 0) return 0;
    if (TlsGetValue(WIN32_TLS_SLOT_COUNT) != 0) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (TlsGetValue(slot_a) != 0) return 0;
    if (GetLastError() != 0) return 0;
    if (TlsGetValue(slot_b) != value_b) return 0;
    if (GetLastError() != 0) return 0;
    if (!TlsFree(slot_a)) return 0;
    if (TlsSetValue(slot_a, value_a)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (TlsGetValue(slot_a) != 0) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (TlsFree(slot_a)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (TlsGetValue(WIN32_TLS_SLOT_COUNT) != 0) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (TlsSetValue(WIN32_TLS_SLOT_COUNT, value_a)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (TlsFree(WIN32_TLS_SLOT_COUNT)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (!TlsFree(slot_b)) return 0;

    for (;;) {
        uint32_t slot = TlsAlloc();
        if (slot == WIN32_TLS_OUT_OF_INDEXES) break;
        if (slot >= WIN32_TLS_SLOT_COUNT ||
            allocated_count >= WIN32_TLS_SLOT_COUNT)
            return 0;
        allocated_slots[allocated_count++] = slot;
    }
    if (allocated_count != WIN32_TLS_SLOT_COUNT) return 0;
    if (GetLastError() != WIN32_ERROR_NO_MORE_ITEMS) return 0;
    for (uint32_t i = 0; i < allocated_count; ++i)
        if (!TlsFree(allocated_slots[i])) return 0;

    previous_filter = SetUnhandledExceptionFilter(value_a);
    if (SetUnhandledExceptionFilter(value_b) != value_a) return 0;
    if (SetUnhandledExceptionFilter(previous_filter) != value_b) return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), tls_exception_pass_message,
                   (uint32_t)(sizeof(tls_exception_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written !=
        (uint32_t)(sizeof(tls_exception_pass_message) - 1U))
        return 0;
    return 1;
}

static unsigned char virtual_memory_probe[4096] __attribute__((aligned(4096)));
static __attribute__((used, noinline)) int virtual_memory_code_probe(void) {
    return 7;
}
static const char virtual_memory_pass_message[] =
    "Win32 VirtualProtect/VirtualQuery API bridge PASS\n";

__attribute__((used)) int win32_virtual_memory_test(void) {
    uint32_t written = 0;
    uint32_t old_protect = 0;
    win32_memory_basic_information_t info;
    uintptr_t probe = (uintptr_t)virtual_memory_probe;
    uintptr_t code = (uintptr_t)&virtual_memory_code_probe;

    if (probe & 4095U) return 0;
    if (VirtualQuery((const void *)probe, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.state != WIN32_MEM_COMMIT ||
        info.protect != WIN32_PAGE_READWRITE)
        return 0;
    if ((uintptr_t)info.base_address > probe ||
        (uintptr_t)info.base_address + info.region_size <= probe ||
        info.region_size < 4096U)
        return 0;

    if (VirtualQuery((const void *)code, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.state != WIN32_MEM_COMMIT ||
        info.protect != WIN32_PAGE_EXECUTE_READ)
        return 0;

    if (VirtualQuery((const void *)(uintptr_t)0x10000U, &info, sizeof(info)) !=
        sizeof(info))
        return 0;
    if (info.state != WIN32_MEM_FREE ||
        info.protect != WIN32_PAGE_NOACCESS ||
        info.type != 0U || info.allocation_base != 0 ||
        info.allocation_protect != 0U || info.region_size == 0U)
        return 0;

    if (!VirtualProtect((void *)probe, 4096U, WIN32_PAGE_READONLY,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_READWRITE) return 0;
    if (VirtualQuery((const void *)probe, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.protect != WIN32_PAGE_READONLY ||
        (uintptr_t)info.base_address != probe ||
        info.region_size != 4096U)
        return 0;

    if (!VirtualProtect((void *)probe, 4096U, WIN32_PAGE_NOACCESS,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_READONLY) return 0;
    if (VirtualQuery((const void *)probe, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.state != WIN32_MEM_COMMIT ||
        info.protect != WIN32_PAGE_NOACCESS)
        return 0;

    if (!VirtualProtect((void *)probe, 4096U, WIN32_PAGE_EXECUTE_READWRITE,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_NOACCESS) return 0;
    if (VirtualQuery((const void *)probe, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.protect != WIN32_PAGE_EXECUTE_READWRITE) return 0;
    if (!VirtualProtect((void *)probe, 4096U, WIN32_PAGE_READWRITE,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_EXECUTE_READWRITE) return 0;

    if (!VirtualProtect((void *)(probe + 100U), 100U, WIN32_PAGE_READONLY,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_READWRITE) return 0;
    if (VirtualQuery((const void *)probe, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.protect != WIN32_PAGE_READONLY) return 0;
    if (!VirtualProtect((void *)probe, 4096U, WIN32_PAGE_READWRITE,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_READONLY) return 0;

    if (VirtualProtect((void *)probe, 4096U, 0U, &old_protect)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (VirtualProtect((void *)probe, 4096U, WIN32_PAGE_READONLY, 0)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (VirtualQuery((const void *)probe, &info,
                     (win32_size_t)sizeof(info) - 1U) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (VirtualQuery((const void *)probe, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.protect != WIN32_PAGE_READWRITE) return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), virtual_memory_pass_message,
                   (uint32_t)(sizeof(virtual_memory_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written !=
        (uint32_t)(sizeof(virtual_memory_pass_message) - 1U))
        return 0;
    return 1;
}

static const char virtual_allocation_pass_message[] =
    "Win32 VirtualAlloc/VirtualFree API bridge PASS\n";

__attribute__((used)) int win32_virtual_allocation_test(void) {
    uint32_t written = 0;
    uint32_t old_protect = 0;
    win32_memory_basic_information_t info;
    void *allocation = VirtualAlloc(
        0, 8192U, WIN32_MEM_RESERVE | WIN32_MEM_COMMIT,
        WIN32_PAGE_READWRITE);
    if (!allocation) return 0;
    uintptr_t base = (uintptr_t)allocation;
    if (base & (0x10000U - 1U)) return 0;
    volatile unsigned char *bytes = (volatile unsigned char *)allocation;
    if (bytes[0] != 0 || bytes[4096] != 0) return 0;
    bytes[0] = 0x5A;
    bytes[4096] = 0xA5;
    if (bytes[0] != 0x5A || bytes[4096] != 0xA5) return 0;

    if (VirtualQuery(allocation, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.state != WIN32_MEM_COMMIT ||
        info.protect != WIN32_PAGE_READWRITE)
        return 0;
    if ((uintptr_t)info.base_address > base ||
        (uintptr_t)info.base_address + info.region_size < base + 8192U)
        return 0;

    if (!VirtualProtect(allocation, 8192U, WIN32_PAGE_READONLY,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_READWRITE) return 0;
    if (VirtualQuery(allocation, &info, sizeof(info)) != sizeof(info))
        return 0;
    if (info.protect != WIN32_PAGE_READONLY) return 0;
    if (!VirtualProtect(allocation, 8192U, WIN32_PAGE_READWRITE,
                        &old_protect))
        return 0;
    if (old_protect != WIN32_PAGE_READONLY) return 0;

    if (!VirtualFree(allocation, 0, WIN32_MEM_RELEASE)) return 0;
    void *reused = VirtualAlloc((void *)base, 8192U,
                                WIN32_MEM_RESERVE | WIN32_MEM_COMMIT,
                                WIN32_PAGE_READWRITE);
    if (reused != (void *)base) return 0;

    if (VirtualAlloc((void *)base, 8192U,
                     WIN32_MEM_RESERVE | WIN32_MEM_COMMIT,
                     WIN32_PAGE_READWRITE) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_ADDRESS) return 0;

    if (VirtualAlloc(0, 4096U, WIN32_MEM_COMMIT, WIN32_PAGE_READWRITE) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (VirtualAlloc(0, 4096U, WIN32_MEM_RESERVE | WIN32_MEM_COMMIT, 0U) != 0)
        return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;

    void *noaccess = VirtualAlloc(
        0, 4096U, WIN32_MEM_RESERVE | WIN32_MEM_COMMIT,
        WIN32_PAGE_NOACCESS);
    if (!noaccess) return 0;
    if (VirtualQuery(noaccess, &info, sizeof(info)) != sizeof(info)) return 0;
    if (info.state != WIN32_MEM_COMMIT ||
        info.protect != WIN32_PAGE_NOACCESS)
        return 0;
    if (!VirtualFree(noaccess, 0, WIN32_MEM_RELEASE)) return 0;

    if (VirtualFree(reused, 4096U, WIN32_MEM_RELEASE)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (VirtualFree(reused, 0, WIN32_MEM_DECOMMIT)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    if (!VirtualFree(reused, 0, WIN32_MEM_RELEASE)) return 0;
    if (VirtualFree((void *)base, 0, WIN32_MEM_RELEASE)) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_ADDRESS) return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11),
                   virtual_allocation_pass_message,
                   (uint32_t)(sizeof(virtual_allocation_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written !=
        (uint32_t)(sizeof(virtual_allocation_pass_message) - 1U))
        return 0;
    return 1;
}

static int win32_system_time_fields_equal(const win32_system_time_t *left,
                                          const win32_system_time_t *right) {
    return left->wYear == right->wYear &&
           left->wMonth == right->wMonth &&
           left->wDayOfWeek == right->wDayOfWeek &&
           left->wDay == right->wDay &&
           left->wHour == right->wHour &&
           left->wMinute == right->wMinute &&
           left->wSecond == right->wSecond &&
           left->wMilliseconds == right->wMilliseconds;
}

__attribute__((used)) int win32_time_conversion_test(void) {
    static const char time_conversion_pass_message[] =
        "Win32 time conversion API bridge PASS\n";
    uint32_t written = 0;
    uint32_t index = 0;
    win32_system_time_t current_time;
    win32_system_time_t current_back;
    win32_system_time_t local_time;
    win32_system_time_t fixed_time;
    win32_system_time_t fixed_back;
    win32_system_time_t epoch_time;
    win32_system_time_t invalid_time;
    win32_file_time_t file_time;
    win32_file_time_t later_file_time;
    win32_file_time_t round_trip;
    win32_file_time_t invalid_file_time;
    win32_time_zone_information_t zone;

    if (sizeof(win32_system_time_t) != 16U ||
        sizeof(win32_file_time_t) != 8U ||
        sizeof(win32_time_zone_information_t) != 172U)
        return 0;

    GetSystemTime(&current_time);
    if (current_time.wYear < 2020U || current_time.wYear > 30827U ||
        current_time.wMonth < 1U || current_time.wMonth > 12U ||
        current_time.wDay < 1U || current_time.wDay > 31U ||
        current_time.wDayOfWeek > 6U || current_time.wHour > 23U ||
        current_time.wMinute > 59U || current_time.wSecond > 59U ||
        current_time.wMilliseconds > 999U)
        return 0;
    if (!SystemTimeToFileTime(&current_time, &file_time)) return 0;
    if (!FileTimeToSystemTime(&file_time, &current_back)) return 0;
    if (!win32_system_time_fields_equal(&current_time, &current_back))
        return 0;

    GetLocalTime(&local_time);
    if (local_time.wYear < 2020U || local_time.wYear > 30827U ||
        local_time.wMonth < 1U || local_time.wMonth > 12U ||
        local_time.wDay < 1U || local_time.wHour > 23U ||
        local_time.wMinute > 59U || local_time.wSecond > 59U ||
        local_time.wMilliseconds > 999U)
        return 0;
    if (!SystemTimeToFileTime(&local_time, &file_time)) return 0;

    /* 1970-01-01T00:00:00Z is 0x019DB1DED53E8000 in FILETIME ticks and was
     * a Thursday (wDayOfWeek == 4, with Sunday == 0). */
    epoch_time.wYear = 1970U;
    epoch_time.wMonth = 1U;
    epoch_time.wDayOfWeek = 0U;
    epoch_time.wDay = 1U;
    epoch_time.wHour = 0U;
    epoch_time.wMinute = 0U;
    epoch_time.wSecond = 0U;
    epoch_time.wMilliseconds = 0U;
    invalid_file_time.dwLowDateTime = 0xD53E8000U;
    invalid_file_time.dwHighDateTime = 0x019DB1DEU;
    if (!FileTimeToSystemTime(&invalid_file_time, &epoch_time)) return 0;
    if (epoch_time.wYear != 1970U || epoch_time.wMonth != 1U ||
        epoch_time.wDay != 1U || epoch_time.wHour != 0U ||
        epoch_time.wMinute != 0U || epoch_time.wSecond != 0U ||
        epoch_time.wMilliseconds != 0U || epoch_time.wDayOfWeek != 4U)
        return 0;
    if (!SystemTimeToFileTime(&epoch_time, &round_trip)) return 0;
    if (round_trip.dwLowDateTime != 0xD53E8000U ||
        round_trip.dwHighDateTime != 0x019DB1DEU)
        return 0;

    fixed_time.wYear = 2024U;
    fixed_time.wMonth = 2U;
    fixed_time.wDayOfWeek = 0U;
    fixed_time.wDay = 29U;
    fixed_time.wHour = 12U;
    fixed_time.wMinute = 34U;
    fixed_time.wSecond = 56U;
    fixed_time.wMilliseconds = 789U;
    if (!SystemTimeToFileTime(&fixed_time, &file_time)) return 0;
    if (!FileTimeToSystemTime(&file_time, &fixed_back)) return 0;
    if (fixed_back.wYear != 2024U || fixed_back.wMonth != 2U ||
        fixed_back.wDay != 29U || fixed_back.wHour != 12U ||
        fixed_back.wMinute != 34U || fixed_back.wSecond != 56U ||
        fixed_back.wMilliseconds != 789U || fixed_back.wDayOfWeek != 4U)
        return 0;

    if (!FileTimeToLocalFileTime(&file_time, &later_file_time)) return 0;
    if (later_file_time.dwLowDateTime != file_time.dwLowDateTime ||
        later_file_time.dwHighDateTime != file_time.dwHighDateTime)
        return 0;
    if (!LocalFileTimeToFileTime(&later_file_time, &round_trip)) return 0;
    if (round_trip.dwLowDateTime != file_time.dwLowDateTime ||
        round_trip.dwHighDateTime != file_time.dwHighDateTime)
        return 0;

    if (GetTimeZoneInformation(&zone) != 0U) return 0;
    if (zone.Bias != 0 || zone.StandardBias != 0 || zone.DaylightBias != 0)
        return 0;
    for (index = 0; index < 32U; ++index) {
        uint16_t expected = 0;
        if (index == 0U) expected = 'U';
        else if (index == 1U) expected = 'T';
        else if (index == 2U) expected = 'C';
        if (zone.StandardName[index] != expected ||
            zone.DaylightName[index] != expected)
            return 0;
    }
    if (zone.StandardDate.wYear != 0 ||
        zone.StandardDate.wMonth != 0 ||
        zone.DaylightDate.wYear != 0 ||
        zone.DaylightDate.wMonth != 0)
        return 0;

    invalid_file_time.dwLowDateTime = 0xFFFFFFFFU;
    invalid_file_time.dwHighDateTime = 0xFFFFFFFFU;
    if (FileTimeToSystemTime(&invalid_file_time, &current_back)) return 0;

    invalid_time.wYear = 1600U;
    invalid_time.wMonth = 1U;
    invalid_time.wDayOfWeek = 0U;
    invalid_time.wDay = 1U;
    invalid_time.wHour = 0U;
    invalid_time.wMinute = 0U;
    invalid_time.wSecond = 0U;
    invalid_time.wMilliseconds = 0U;
    if (SystemTimeToFileTime(&invalid_time, &file_time)) return 0;
    invalid_time.wYear = 2024U;
    invalid_time.wMonth = 2U;
    invalid_time.wDay = 30U;
    if (SystemTimeToFileTime(&invalid_time, &file_time)) return 0;

    if (FileTimeToSystemTime(0, &current_back) ||
        FileTimeToSystemTime(&file_time, 0) ||
        SystemTimeToFileTime(0, &file_time) ||
        SystemTimeToFileTime(&fixed_time, 0) ||
        FileTimeToLocalFileTime(0, &later_file_time) ||
        LocalFileTimeToFileTime(&later_file_time, 0))
        return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), time_conversion_pass_message,
                   (uint32_t)(sizeof(time_conversion_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written !=
        (uint32_t)(sizeof(time_conversion_pass_message) - 1U))
        return 0;
    return 1;
}

static int win32_find_test_make_file(const uint16_t *path) {
    void *handle = CreateFileW(
        path, WIN32_GENERIC_WRITE, 0, 0, WIN32_CREATE_ALWAYS,
        WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    uint32_t written = 0;
    int ok = WriteFile(handle, "hello", 5U, &written, 0) && written == 5U;
    if (!CloseHandle(handle)) ok = 0;
    return ok;
}

__attribute__((used)) int win32_find_file_test(void) {
    static const char find_pass_message[] =
        "Win32 FindFirstFile/FindNextFile/FindClose bridge PASS\n";
    static const char attributes_pass_message[] =
        "Win32 GetFileAttributesEx bridge PASS\n";
    uint32_t written = 0;
    win32_find_data_w_t data;
    win32_find_data_a_t ansi_data;
    win32_file_attribute_data_t attribute_data;

    if (sizeof(win32_find_data_w_t) != 592U ||
        sizeof(win32_find_data_a_t) != 320U ||
        sizeof(win32_find_entry_t) != 296U ||
        sizeof(win32_file_attribute_data_t) != 36U)
        return 0;

    if (!CreateDirectoryW((const uint16_t *)L"/ext/win32-find", 0) &&
        GetLastError() != WIN32_ERROR_ALREADY_EXISTS)
        return 0;
    if (!CreateDirectoryW((const uint16_t *)L"/ext/win32-find/sub", 0) &&
        GetLastError() != WIN32_ERROR_ALREADY_EXISTS)
        return 0;
    if (!win32_find_test_make_file(
            (const uint16_t *)L"/ext/win32-find/alpha.txt"))
        return 0;
    if (!win32_find_test_make_file(
            (const uint16_t *)L"/ext/win32-find/beta.log"))
        return 0;

    void *handle = FindFirstFileW(
        (const uint16_t *)L"/ext/win32-find/*.*", &data);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    int saw_alpha = 0, saw_beta = 0, saw_sub = 0, done = 0;
    for (uint32_t iteration = 0; iteration < 32U; ++iteration) {
        if (lstrcmpiW(data.cFileName, (const uint16_t *)L"alpha.txt") == 0) {
            saw_alpha = 1;
            if (data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY)
                return 0;
            if (data.nFileSizeHigh != 0U || data.nFileSizeLow != 5U)
                return 0;
            if ((data.ftCreationTime.dwLowDateTime == 0U &&
                 data.ftCreationTime.dwHighDateTime == 0U) ||
                (data.ftLastAccessTime.dwLowDateTime == 0U &&
                 data.ftLastAccessTime.dwHighDateTime == 0U) ||
                (data.ftLastWriteTime.dwLowDateTime == 0U &&
                 data.ftLastWriteTime.dwHighDateTime == 0U))
                return 0;
        } else if (lstrcmpiW(data.cFileName,
                             (const uint16_t *)L"beta.log") == 0) {
            saw_beta = 1;
            if (data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY)
                return 0;
        } else if (lstrcmpiW(data.cFileName,
                             (const uint16_t *)L"sub") == 0) {
            saw_sub = 1;
            if (!(data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY))
                return 0;
        } else if (lstrcmpiW(data.cFileName, (const uint16_t *)L".") == 0 ||
                   lstrcmpiW(data.cFileName, (const uint16_t *)L"..") == 0) {
            return 0;
        }
        if (!FindNextFileW(handle, &data)) {
            if (GetLastError() != WIN32_ERROR_NO_MORE_FILES) return 0;
            done = 1;
            break;
        }
    }
    if (!done) return 0;
    if (!FindClose(handle)) return 0;
    if (!saw_alpha || !saw_beta || !saw_sub) return 0;

    handle = FindFirstFileW(
        (const uint16_t *)L"/ext/win32-find/*.txt", &data);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (lstrcmpiW(data.cFileName, (const uint16_t *)L"alpha.txt") != 0)
        return 0;
    if (data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY) return 0;
    if (data.nFileSizeLow != 5U) return 0;
    if (FindNextFileW(handle, &data)) return 0;
    if (GetLastError() != WIN32_ERROR_NO_MORE_FILES) return 0;
    if (!FindClose(handle)) return 0;

    handle = FindFirstFileW(
        (const uint16_t *)L"/ext/win32-find/alpha.txt", &data);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (lstrcmpiW(data.cFileName, (const uint16_t *)L"alpha.txt") != 0)
        return 0;
    if (!FindClose(handle)) return 0;

    if (!GetFileAttributesExW(
            (const uint16_t *)L"/ext/win32-find/alpha.txt",
            WIN32_FILE_EX_INFO_STANDARD, &attribute_data))
        return 0;
    if ((attribute_data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY) ||
        attribute_data.nFileSizeHigh != 0U ||
        attribute_data.nFileSizeLow != 5U)
        return 0;
    if ((attribute_data.ftCreationTime.dwLowDateTime == 0U &&
         attribute_data.ftCreationTime.dwHighDateTime == 0U) ||
        (attribute_data.ftLastAccessTime.dwLowDateTime == 0U &&
         attribute_data.ftLastAccessTime.dwHighDateTime == 0U) ||
        (attribute_data.ftLastWriteTime.dwLowDateTime == 0U &&
         attribute_data.ftLastWriteTime.dwHighDateTime == 0U))
        return 0;
    if (!GetFileAttributesExW(
            (const uint16_t *)L"/ext/win32-find/sub",
            WIN32_FILE_EX_INFO_STANDARD, &attribute_data))
        return 0;
    if (!(attribute_data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    if (!GetFileAttributesExA(
            "/ext/win32-find/alpha.txt", WIN32_FILE_EX_INFO_STANDARD,
            &attribute_data))
        return 0;
    if ((attribute_data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY) ||
        attribute_data.nFileSizeLow != 5U)
        return 0;
    SetLastError(0);
    if (GetFileAttributesExW(
            (const uint16_t *)L"/ext/win32-find/missing.txt",
            WIN32_FILE_EX_INFO_STANDARD, &attribute_data))
        return 0;
    if (GetLastError() != WIN32_ERROR_FILE_NOT_FOUND) return 0;
    SetLastError(0);
    if (GetFileAttributesExW(
            (const uint16_t *)L"/ext/win32-find/alpha.txt",
            WIN32_FILE_EX_INFO_MAX, &attribute_data))
        return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    SetLastError(0);
    if (GetFileAttributesExW(
            (const uint16_t *)L"/ext/win32-find/alpha.txt",
            WIN32_FILE_EX_INFO_STANDARD, 0))
        return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    SetLastError(0);
    if (GetFileAttributesExW(
            0, WIN32_FILE_EX_INFO_STANDARD, &attribute_data))
        return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    handle = FindFirstFileW(
        (const uint16_t *)L"/ext/win32-find/missing*", &data);
    if (handle != WIN32_INVALID_HANDLE_VALUE) return 0;
    if (GetLastError() != WIN32_ERROR_FILE_NOT_FOUND) return 0;

    handle = FindFirstFileA("/ext/win32-find/alpha*", &ansi_data);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (lstrcmpiA(ansi_data.cFileName, "alpha.txt") != 0) return 0;
    if (FindNextFileA(handle, &ansi_data)) return 0;
    if (GetLastError() != WIN32_ERROR_NO_MORE_FILES) return 0;
    if (!FindClose(handle)) return 0;

    SetLastError(0);
    if (FindClose((void *)0) != 0) return 0;
    if (GetLastError() != WIN32_ERROR_INVALID_HANDLE) return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), find_pass_message,
                   (uint32_t)(sizeof(find_pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(find_pass_message) - 1U)) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), attributes_pass_message,
                   (uint32_t)(sizeof(attributes_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(attributes_pass_message) - 1U))
        return 0;
    return 1;
}

__attribute__((used)) int win32_current_directory_test(void) {
    static const char pass_message[] =
        "Win32 current-directory and relative path bridge PASS\n";
    uint32_t written = 0;
    uint16_t buffer[260];
    char ansi_buffer[260];
    win32_find_data_w_t data;

    if (GetCurrentDirectoryW(260U, buffer) != 4U ||
        lstrcmpW(buffer, (const uint16_t *)L"/ext") != 0)
        return 0;
    if (GetCurrentDirectoryW(0U, 0) != 5U) return 0;
    if (GetCurrentDirectoryW(4U, buffer) != 5U) return 0;

    if (!CreateDirectoryW((const uint16_t *)L"/ext/win32-cwd", 0) &&
        GetLastError() != WIN32_ERROR_ALREADY_EXISTS)
        return 0;
    if (!SetCurrentDirectoryW((const uint16_t *)L"/ext/win32-cwd")) return 0;
    if (GetCurrentDirectoryW(260U, buffer) != 14U ||
        lstrcmpW(buffer, (const uint16_t *)L"/ext/win32-cwd") != 0)
        return 0;
    if (GetCurrentDirectoryW(0U, 0) != 15U) return 0;

    if (!win32_find_test_make_file((const uint16_t *)L"plain.txt")) return 0;
    uint32_t attributes = GetFileAttributesW((const uint16_t *)L"plain.txt");
    if (attributes == 0xFFFFFFFFU ||
        (attributes & WIN32_FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    if (SetCurrentDirectoryW((const uint16_t *)L"plain.txt")) return 0;
    if (GetCurrentDirectoryW(260U, buffer) != 14U ||
        lstrcmpW(buffer, (const uint16_t *)L"/ext/win32-cwd") != 0)
        return 0;
    if (SetCurrentDirectoryW((const uint16_t *)L"does-not-exist")) return 0;
    if (GetCurrentDirectoryW(260U, buffer) != 14U ||
        lstrcmpW(buffer, (const uint16_t *)L"/ext/win32-cwd") != 0)
        return 0;

    if (!CreateDirectoryW((const uint16_t *)L"sub", 0) &&
        GetLastError() != WIN32_ERROR_ALREADY_EXISTS)
        return 0;
    attributes = GetFileAttributesW((const uint16_t *)L"sub");
    if (attributes == 0xFFFFFFFFU ||
        !(attributes & WIN32_FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    if (!SetCurrentDirectoryW((const uint16_t *)L"sub")) return 0;
    if (GetCurrentDirectoryW(260U, buffer) != 18U ||
        lstrcmpW(buffer, (const uint16_t *)L"/ext/win32-cwd/sub") != 0)
        return 0;
    if (!SetCurrentDirectoryW((const uint16_t *)L"..")) return 0;

    void *handle = FindFirstFileW((const uint16_t *)L"plain.txt", &data);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (lstrcmpiW(data.cFileName, (const uint16_t *)L"plain.txt") != 0 ||
        (data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_DIRECTORY) ||
        data.nFileSizeLow != 5U) {
        (void)FindClose(handle);
        return 0;
    }
    if (!FindClose(handle)) return 0;
    handle = FindFirstFileW((const uint16_t *)L"*.txt", &data);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (!FindClose(handle)) return 0;

    if (!MoveFileW((const uint16_t *)L"plain.txt",
                   (const uint16_t *)L"moved.txt"))
        return 0;
    if (GetFileAttributesW((const uint16_t *)L"plain.txt") != 0xFFFFFFFFU)
        return 0;
    attributes = GetFileAttributesW((const uint16_t *)L"moved.txt");
    if (attributes == 0xFFFFFFFFU ||
        (attributes & WIN32_FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    if (!DeleteFileW((const uint16_t *)L"moved.txt")) return 0;
    if (!RemoveDirectoryW((const uint16_t *)L"sub")) return 0;

    if (!SetCurrentDirectoryA("/ext/win32-cwd")) return 0;
    if (GetCurrentDirectoryA(260U, ansi_buffer) != 14U ||
        lstrcmpA(ansi_buffer, "/ext/win32-cwd") != 0)
        return 0;
    if (GetCurrentDirectoryA(0U, 0) != 15U) return 0;
    if (!SetCurrentDirectoryA("/ext")) return 0;
    if (GetCurrentDirectoryW(260U, buffer) != 4U ||
        lstrcmpW(buffer, (const uint16_t *)L"/ext") != 0)
        return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_system_info_test(void) {
    static const char pass_message[] =
        "Win32 system-information API bridge PASS\n";
    uint32_t written = 0;
    win32_system_info_t info;
    win32_system_info_t native;

    if (sizeof(win32_system_info_t) != 48U) return 0;
    GetSystemInfo(&info);
    if ((info.dwOemId & 0xFFFFU) != 9U || (info.dwOemId >> 16) != 0U)
        return 0;
    if (info.dwPageSize != 4096U) return 0;
    if ((uintptr_t)info.lpMinimumApplicationAddress != 0x10000ULL) return 0;
    if ((uintptr_t)info.lpMaximumApplicationAddress !=
        0x00007FFFFFFEFFFFULL)
        return 0;
    if (info.dwNumberOfProcessors == 0U ||
        info.dwNumberOfProcessors > 64U)
        return 0;
    uint64_t expected_mask = info.dwNumberOfProcessors == 64U
        ? ~0ULL
        : ((1ULL << info.dwNumberOfProcessors) - 1ULL);
    if (info.dwActiveProcessorMask != expected_mask) return 0;
    if (info.dwProcessorType != 8664U) return 0;
    if (info.dwAllocationGranularity != 0x10000U) return 0;
    if (info.wProcessorLevel < 6U || info.wProcessorLevel > 15U) return 0;

    GetNativeSystemInfo(&native);
    if (native.dwOemId != info.dwOemId ||
        native.dwPageSize != info.dwPageSize ||
        native.lpMinimumApplicationAddress != info.lpMinimumApplicationAddress ||
        native.lpMaximumApplicationAddress != info.lpMaximumApplicationAddress ||
        native.dwActiveProcessorMask != info.dwActiveProcessorMask ||
        native.dwNumberOfProcessors != info.dwNumberOfProcessors ||
        native.dwProcessorType != info.dwProcessorType ||
        native.dwAllocationGranularity != info.dwAllocationGranularity ||
        native.wProcessorLevel != info.wProcessorLevel ||
        native.wProcessorRevision != info.wProcessorRevision)
        return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_fullpath_temp_test(void) {
    static const char pass_message[] =
        "Win32 full-path and temp-path API bridge PASS\n";
    uint32_t written = 0;
    uint16_t wide_buffer[260];
    char ansi_buffer[260];
    uint16_t *wide_part = 0;
    char *ansi_part = 0;

    if (!SetCurrentDirectoryW((const uint16_t *)L"/ext")) return 0;
    uint32_t length = GetFullPathNameW(
        (const uint16_t *)L"relative/../README.TXT", 260U, wide_buffer,
        &wide_part);
    if (length != 15U ||
        lstrcmpW(wide_buffer, (const uint16_t *)L"/ext/README.TXT") != 0)
        return 0;
    if (!wide_part ||
        lstrcmpW(wide_part, (const uint16_t *)L"README.TXT") != 0)
        return 0;

    length = GetFullPathNameW(
        (const uint16_t *)L"/ext/./README.TXT", 260U, wide_buffer,
        &wide_part);
    if (length != 15U ||
        lstrcmpW(wide_buffer, (const uint16_t *)L"/ext/README.TXT") != 0)
        return 0;
    if (GetFullPathNameW((const uint16_t *)L"README.TXT", 4U, wide_buffer,
                         &wide_part) != 16U)
        return 0;
    if (GetFullPathNameW((const uint16_t *)L"README.TXT", 0U, 0, 0) != 16U)
        return 0;

    length = GetFullPathNameA("relative/../README.TXT", 260U, ansi_buffer,
                              &ansi_part);
    if (length != 15U ||
        lstrcmpA(ansi_buffer, "/ext/README.TXT") != 0)
        return 0;
    if (!ansi_part || lstrcmpA(ansi_part, "README.TXT") != 0) return 0;
    if (GetFullPathNameA("README.TXT", 4U, ansi_buffer, &ansi_part) != 16U)
        return 0;
    if (GetFullPathNameA("README.TXT", 0U, 0, 0) != 16U) return 0;

    if (GetTempPathW(260U, wide_buffer) != 5U ||
        lstrcmpW(wide_buffer, (const uint16_t *)L"/ext/") != 0)
        return 0;
    if (GetTempPathW(0U, 0) != 6U) return 0;
    if (GetTempPathW(3U, wide_buffer) != 6U) return 0;
    if (GetTempPathA(260U, ansi_buffer) != 5U ||
        lstrcmpA(ansi_buffer, "/ext/") != 0)
        return 0;
    if (GetTempPathA(0U, 0) != 6U) return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_disk_space_test(void) {
    static const char pass_message[] =
        "Win32 disk-space API bridge PASS\n";
    uint32_t written = 0;
    uint64_t available = 0, total = 0, total_free = 0;

    if (!SetCurrentDirectoryW((const uint16_t *)L"/ext")) return 0;
    if (!GetDiskFreeSpaceExW((const uint16_t *)L"/ext", &available, &total,
                             &total_free))
        return 0;
    if (total == 0U || available > total || total_free > total) return 0;

    uint64_t relative_available = 0, relative_total = 0, relative_free = 0;
    if (!GetDiskFreeSpaceExW((const uint16_t *)L".", &relative_available,
                             &relative_total, &relative_free))
        return 0;
    if (relative_available != available || relative_total != total ||
        relative_free != total_free)
        return 0;

    uint64_t ansi_total = 0;
    if (!GetDiskFreeSpaceExA("/ext", 0, &ansi_total, 0) || ansi_total != total)
        return 0;
    if (!GetDiskFreeSpaceExW((const uint16_t *)L"/ext", 0, 0, 0)) return 0;
    if (GetDiskFreeSpaceExW((const uint16_t *)L"/ext/does-not-exist",
                            &available, &total, &total_free))
        return 0;

    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_legacy_file_test(void) {
    static const char pass_message[] =
        "Win32 GetFileSize/SetFilePointer bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-legacy-file.txt";
    void *handle = WIN32_INVALID_HANDLE_VALUE;
    uint32_t written = 0;
    uint32_t high = 0xFFFFFFFFU;
    char bytes[2] = {0, 0};
    int ok = 0;

    handle = CreateFileW(path, WIN32_GENERIC_READ | WIN32_GENERIC_WRITE, 0, 0,
                         WIN32_CREATE_ALWAYS, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (!WriteFile(handle, "legacy", 6U, &written, 0) || written != 6U)
        goto cleanup;
    if (!CloseHandle(handle)) { handle = WIN32_INVALID_HANDLE_VALUE; return 0; }
    handle = WIN32_INVALID_HANDLE_VALUE;

    handle = CreateFileW(path, WIN32_GENERIC_READ, 0, 0, WIN32_OPEN_EXISTING,
                         WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (GetFileSize(handle, &high) != 6U || high != 0U) goto cleanup;
    if (GetFileSize(handle, 0) != 6U) goto cleanup;

    if (SetFilePointer(handle, 2, 0, 0) != 2U) goto cleanup;
    if (!ReadFile(handle, bytes, 2U, &written, 0) || written != 2U ||
        bytes[0] != 'g' || bytes[1] != 'a')
        goto cleanup;
    if (SetFilePointer(handle, -1, 0, 2) != 5U) goto cleanup;
    if (!ReadFile(handle, bytes, 1U, &written, 0) || written != 1U ||
        bytes[0] != 'y')
        goto cleanup;
    int32_t high_pointer = 0;
    if (SetFilePointer(handle, 0, &high_pointer, 0) != 0U ||
        high_pointer != 0)
        goto cleanup;

    SetLastError(0);
    if (SetFilePointer(handle, 0, 0, 3) != 0xFFFFFFFFU) goto cleanup;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) goto cleanup;
    SetLastError(0);
    if (GetFileSize((void *)(intptr_t)-1, &high) != 0xFFFFFFFFU)
        goto cleanup;
    if (GetLastError() != WIN32_ERROR_INVALID_HANDLE) goto cleanup;
    SetLastError(0);
    if (SetFilePointer((void *)(intptr_t)-1, 0, 0, 0) != 0xFFFFFFFFU)
        goto cleanup;
    if (GetLastError() != WIN32_ERROR_INVALID_HANDLE) goto cleanup;
    ok = 1;

cleanup:
    if (handle != WIN32_INVALID_HANDLE_VALUE) (void)CloseHandle(handle);
    if (!ok) return 0;
    (void)DeleteFileW(path);
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_file_information_test(void) {
    static const char pass_message[] =
        "Win32 GetFileInformationByHandle bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-file-information.txt";
    win32_file_information_t info;
    uint32_t written = 0;
    int ok = 0;

    if (sizeof(win32_file_information_t) != WIN32_FILE_INFORMATION_SIZE ||
        WIN32_FILE_INFORMATION_SIZE != 52U)
        return 0;
    if (!win32_find_test_make_file(path)) return 0;
    void *handle = CreateFileW(path, WIN32_GENERIC_READ, 0, 0,
                               WIN32_OPEN_EXISTING, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;

    SetLastError(0);
    if (GetFileInformationByHandle(handle, &info)) {
        ok = info.nFileSizeHigh == 0U && info.nFileSizeLow == 5U &&
             info.dwFileAttributes == 0x20U &&
             (info.ftCreationTime.dwLowDateTime != 0U ||
              info.ftCreationTime.dwHighDateTime != 0U) &&
             (info.ftLastAccessTime.dwLowDateTime != 0U ||
              info.ftLastAccessTime.dwHighDateTime != 0U) &&
             (info.ftLastWriteTime.dwLowDateTime != 0U ||
              info.ftLastWriteTime.dwHighDateTime != 0U) &&
             info.dwVolumeSerialNumber == 0U &&
             info.nNumberOfLinks == 1U &&
             (info.nFileIndexHigh != 0U || info.nFileIndexLow != 0U) &&
             GetLastError() == 0U;
    }
    SetLastError(0);
    if (GetFileInformationByHandle(handle, 0)) ok = 0;
    if (GetLastError() != WIN32_ERROR_INVALID_PARAMETER) ok = 0;
    SetLastError(0);
    if (GetFileInformationByHandle((void *)(intptr_t)-1, &info)) ok = 0;
    if (GetLastError() != WIN32_ERROR_INVALID_HANDLE) ok = 0;

    (void)CloseHandle(handle);
    (void)DeleteFileW(path);
    if (!ok) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_flush_end_of_file_test(void) {
    static const char pass_message[] =
        "Win32 FlushFileBuffers/SetEndOfFile bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-flush-end.txt";
    void *handle = WIN32_INVALID_HANDLE_VALUE;
    uint32_t written = 0;
    int ok = 0;

    if (!win32_find_test_make_file(path)) return 0;
    handle = CreateFileW(path, WIN32_GENERIC_READ | WIN32_GENERIC_WRITE, 0, 0,
                         WIN32_OPEN_EXISTING, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    SetLastError(0);
    if (!FlushFileBuffers(handle) || GetLastError() != 0U) goto cleanup;
    if (SetFilePointer(handle, 2, 0, 0) != 2U) goto cleanup;
    if (!SetEndOfFile(handle) || GetLastError() != 0U) goto cleanup;
    if (GetFileSize(handle, 0) != 2U) goto cleanup;
    if (!CloseHandle(handle)) {
        handle = WIN32_INVALID_HANDLE_VALUE;
        return 0;
    }
    handle = WIN32_INVALID_HANDLE_VALUE;

    handle = CreateFileW(path, WIN32_GENERIC_READ, 0, 0, WIN32_OPEN_EXISTING,
                         WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    SetLastError(0);
    if (FlushFileBuffers(handle)) goto cleanup;
    if (GetLastError() != WIN32_ERROR_ACCESS_DENIED) goto cleanup;
    SetLastError(0);
    if (SetEndOfFile(handle)) goto cleanup;
    if (GetLastError() != WIN32_ERROR_ACCESS_DENIED) goto cleanup;
    SetLastError(0);
    if (FlushFileBuffers((void *)(intptr_t)-1)) goto cleanup;
    if (GetLastError() != WIN32_ERROR_INVALID_HANDLE) goto cleanup;
    SetLastError(0);
    if (SetEndOfFile((void *)(intptr_t)-1)) goto cleanup;
    if (GetLastError() != WIN32_ERROR_INVALID_HANDLE) goto cleanup;
    ok = 1;

cleanup:
    if (handle != WIN32_INVALID_HANDLE_VALUE) (void)CloseHandle(handle);
    if (!ok) return 0;
    (void)DeleteFileW(path);
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_final_path_test(void) {
    static const char pass_message[] =
        "Win32 GetFinalPathNameByHandle bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-final-path.txt";
    static const uint16_t expected_wide[] = u"/ext/win32-final-path.txt";
    static const char expected_ansi[] = "/ext/win32-final-path.txt";
    static const uint32_t expected_length =
        (uint32_t)(sizeof(expected_wide) / sizeof(expected_wide[0]) - 1U);
    uint16_t wide_buffer[128] = {0};
    char ansi_buffer[128] = {0};
    char tiny_buffer[4] = {'x', 'x', 'x', 'x'};
    uint32_t written = 0;
    int ok = 0;

    if (!win32_find_test_make_file(path)) return 0;
    void *handle = CreateFileW(path, WIN32_GENERIC_READ, 0, 0,
                               WIN32_OPEN_EXISTING, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;

    SetLastError(0);
    if (GetFinalPathNameByHandleW(handle, wide_buffer, 128, 0) !=
            expected_length ||
        lstrcmpW(wide_buffer, expected_wide) != 0 ||
        GetLastError() != 0U)
        goto cleanup;
    if (GetFinalPathNameByHandleA(handle, ansi_buffer, 128, 0) !=
            expected_length ||
        lstrcmpA(ansi_buffer, expected_ansi) != 0)
        goto cleanup;
    if (GetFinalPathNameByHandleA(handle, tiny_buffer, sizeof(tiny_buffer), 0) !=
            expected_length + 1U)
        goto cleanup;
    if (GetFinalPathNameByHandleW(handle, 0, 0, 0) != expected_length + 1U)
        goto cleanup;
    SetLastError(0);
    if (GetFinalPathNameByHandleW((void *)(intptr_t)-1, wide_buffer, 128, 0) !=
            0U ||
        GetLastError() != WIN32_ERROR_INVALID_HANDLE)
        goto cleanup;
    ok = 1;

cleanup:
    (void)CloseHandle(handle);
    (void)DeleteFileW(path);
    if (!ok) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_file_information_ex_test(void) {
    static const char pass_message[] =
        "Win32 GetFileInformationByHandleEx bridge PASS\n";
    static const char extended_pass_message[] =
        "Win32 GetFileInformationByHandleEx FileNameInfo/AttributeTag PASS\n";
    static const uint16_t path[] = L"/ext/win32-file-info-ex.txt";
    win32_file_basic_info_t basic;
    win32_file_standard_info_t standard;
    win32_file_id_info_t identity;
    win32_file_attribute_tag_info_t tag;
    struct {
        uint32_t length;
        uint16_t name[256];
    } name_info;
    uint16_t expected_name[128];
    uint8_t small_name[8];
    uint8_t tiny_name[3];
    uint32_t written = 0;
    int ok = 0;

    if (sizeof(win32_file_basic_info_t) != 40U ||
        sizeof(win32_file_standard_info_t) != 24U ||
        sizeof(win32_file_id_info_t) != 24U ||
        sizeof(win32_file_attribute_tag_info_t) != 8U)
        return 0;
    if (!win32_find_test_make_file(path)) return 0;
    void *handle = CreateFileW(path, WIN32_GENERIC_READ, 0, 0,
                               WIN32_OPEN_EXISTING, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;

    SetLastError(0);
    if (!GetFileInformationByHandleEx(handle, WIN32_FILE_BASIC_INFO,
                                      &basic, sizeof(basic)) ||
        basic.FileAttributes != 0x20U ||
        basic.CreationTime == 0 || basic.LastAccessTime == 0 ||
        basic.LastWriteTime == 0 || basic.ChangeTime != 0)
        goto cleanup;
    if (!GetFileInformationByHandleEx(handle, WIN32_FILE_STANDARD_INFO,
                                      &standard, sizeof(standard)) ||
        standard.AllocationSize != 5U || standard.EndOfFile != 5U ||
        standard.NumberOfLinks != 1U || standard.DeletePending != 0U ||
        standard.Directory != 0U)
        goto cleanup;
    if (!GetFileInformationByHandleEx(handle, WIN32_FILE_ID_INFO,
                                      &identity, sizeof(identity)) ||
        identity.VolumeSerialNumber != 0U ||
        (identity.FileId[0] == 0U && identity.FileId[1] == 0U &&
         identity.FileId[2] == 0U && identity.FileId[3] == 0U))
        goto cleanup;
    if (!GetFileInformationByHandleEx(handle, WIN32_FILE_ATTRIBUTE_TAG_INFO,
                                      &tag, sizeof(tag)) ||
        tag.FileAttributes != 0x20U || tag.ReparseTag != 0U)
        goto cleanup;
    uint32_t expected_length = GetFinalPathNameByHandleW(
        handle, expected_name, 128U, 0U);
    if (expected_length == 0U || expected_length >= 128U)
        goto cleanup;
    SetLastError(0);
    if (!GetFileInformationByHandleEx(handle, WIN32_FILE_NAME_INFO,
                                      &name_info, sizeof(name_info)) ||
        name_info.length != expected_length * 2U)
        goto cleanup;
    for (uint32_t i = 0; i < expected_length; ++i) {
        if (name_info.name[i] != expected_name[i]) goto cleanup;
    }
    SetLastError(0);
    if (GetFileInformationByHandleEx(handle, WIN32_FILE_NAME_INFO,
                                     small_name, sizeof(small_name)) ||
        GetLastError() != WIN32_ERROR_MORE_DATA)
        goto cleanup;
    uint32_t reported_bytes = (uint32_t)small_name[0] |
                              ((uint32_t)small_name[1] << 8) |
                              ((uint32_t)small_name[2] << 16) |
                              ((uint32_t)small_name[3] << 24);
    if (reported_bytes != expected_length * 2U) goto cleanup;
    SetLastError(0);
    if (GetFileInformationByHandleEx(handle, WIN32_FILE_NAME_INFO,
                                     tiny_name, sizeof(tiny_name)) ||
        GetLastError() != WIN32_ERROR_BAD_LENGTH)
        goto cleanup;
    SetLastError(0);
    if (GetFileInformationByHandleEx(handle, WIN32_FILE_NAME_INFO, 0, 512U) ||
        GetLastError() != WIN32_ERROR_BAD_LENGTH)
        goto cleanup;
    SetLastError(0);
    if (GetFileInformationByHandleEx(handle, WIN32_FILE_STANDARD_INFO,
                                     &standard, sizeof(standard) - 1U) ||
        GetLastError() != WIN32_ERROR_BAD_LENGTH)
        goto cleanup;
    SetLastError(0);
    if (GetFileInformationByHandleEx(handle, 3U,
                                     &standard, sizeof(standard)) ||
        GetLastError() != WIN32_ERROR_INVALID_PARAMETER)
        goto cleanup;
    SetLastError(0);
    if (GetFileInformationByHandleEx((void *)(intptr_t)-1,
                                     WIN32_FILE_NAME_INFO,
                                     &name_info, sizeof(name_info)) ||
        GetLastError() != WIN32_ERROR_INVALID_HANDLE)
        goto cleanup;
    SetLastError(0);
    if (GetFileInformationByHandleEx(handle, WIN32_FILE_STANDARD_INFO, 0,
                                     sizeof(standard)) ||
        GetLastError() != WIN32_ERROR_BAD_LENGTH)
        goto cleanup;
    SetLastError(0);
    if (GetFileInformationByHandleEx((void *)(intptr_t)-1,
                                     WIN32_FILE_STANDARD_INFO,
                                     &standard, sizeof(standard)) ||
        GetLastError() != WIN32_ERROR_INVALID_HANDLE)
        goto cleanup;
    ok = 1;

cleanup:
    (void)CloseHandle(handle);
    (void)DeleteFileW(path);
    if (!ok) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), extended_pass_message,
                   (uint32_t)(sizeof(extended_pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(extended_pass_message) - 1U)) return 0;
    return 1;
}

static uint64_t win32_test_filetime_pack(const win32_file_time_t *value) {
    return ((uint64_t)value->dwHighDateTime << 32) | value->dwLowDateTime;
}

static win32_file_time_t win32_test_filetime_unpack(uint64_t value) {
    win32_file_time_t result;
    result.dwLowDateTime = (uint32_t)value;
    result.dwHighDateTime = (uint32_t)(value >> 32);
    return result;
}

__attribute__((used)) int win32_set_file_time_test(void) {
    static const char pass_message[] = "Win32 SetFileTime bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-set-file-time.txt";
    win32_file_time_t creation = {0, 0};
    win32_file_time_t access = {0, 0};
    win32_file_time_t write = {0, 0};
    win32_file_time_t expected_creation = {0, 0};
    win32_file_time_t expected_access = {0, 0};
    win32_file_time_t expected_write = {0, 0};
    uint32_t written = 0;
    int ok = 0;

    if (!win32_find_test_make_file(path)) return 0;
    void *handle = CreateFileW(path, WIN32_GENERIC_WRITE, 0, 0,
                               WIN32_OPEN_EXISTING, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (!GetFileTime(handle, &creation, &access, &write)) goto cleanup;
    uint64_t creation_value = win32_test_filetime_pack(&creation);
    uint64_t access_value = win32_test_filetime_pack(&access);
    uint64_t write_value = win32_test_filetime_pack(&write);
    if (creation_value < 30000000ULL || access_value < 20000000ULL ||
        write_value < 10000000ULL)
        goto cleanup;
    expected_creation = win32_test_filetime_unpack(creation_value - 30000000ULL);
    expected_access = win32_test_filetime_unpack(access_value - 20000000ULL);
    expected_write = win32_test_filetime_unpack(write_value - 10000000ULL);
    SetLastError(0);
    if (!SetFileTime(handle, &expected_creation, &expected_access,
                     &expected_write) ||
        GetLastError() != 0U)
        goto cleanup;
    if (!GetFileTime(handle, &creation, &access, &write) ||
        win32_test_filetime_pack(&creation) !=
            win32_test_filetime_pack(&expected_creation) ||
        win32_test_filetime_pack(&access) !=
            win32_test_filetime_pack(&expected_access) ||
        win32_test_filetime_pack(&write) !=
            win32_test_filetime_pack(&expected_write))
        goto cleanup;
    win32_file_time_t partial_write =
        win32_test_filetime_unpack(win32_test_filetime_pack(&expected_write) +
                                   10000000ULL);
    SetLastError(0);
    if (!SetFileTime(handle, 0, 0, &partial_write) || GetLastError() != 0U)
        goto cleanup;
    if (!GetFileTime(handle, &creation, &access, &write) ||
        win32_test_filetime_pack(&creation) !=
            win32_test_filetime_pack(&expected_creation) ||
        win32_test_filetime_pack(&access) !=
            win32_test_filetime_pack(&expected_access) ||
        win32_test_filetime_pack(&write) !=
            win32_test_filetime_pack(&partial_write))
        goto cleanup;
    SetLastError(0);
    if (SetFileTime((void *)(intptr_t)-1, &expected_creation, &expected_access,
                    &expected_write) ||
        GetLastError() != WIN32_ERROR_INVALID_HANDLE)
        goto cleanup;
    ok = 1;

cleanup:
    (void)CloseHandle(handle);
    (void)DeleteFileW(path);
    if (!ok) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_get_file_time_test(void) {
    static const char pass_message[] = "Win32 GetFileTime bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-get-file-time.txt";
    win32_file_information_t info;
    win32_file_time_t creation = {0, 0};
    win32_file_time_t access = {0, 0};
    win32_file_time_t write = {0, 0};
    uint32_t written = 0;
    int ok = 0;

    if (!win32_find_test_make_file(path)) return 0;
    void *handle = CreateFileW(path, WIN32_GENERIC_READ, 0, 0,
                               WIN32_OPEN_EXISTING, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) return 0;
    if (GetFileInformationByHandle(handle, &info)) {
        SetLastError(0);
        if (GetFileTime(handle, &creation, &access, &write) &&
            GetLastError() == 0U &&
            (creation.dwLowDateTime != 0U || creation.dwHighDateTime != 0U) &&
            (access.dwLowDateTime != 0U || access.dwHighDateTime != 0U) &&
            (write.dwLowDateTime != 0U || write.dwHighDateTime != 0U) &&
            creation.dwLowDateTime == info.ftCreationTime.dwLowDateTime &&
            creation.dwHighDateTime == info.ftCreationTime.dwHighDateTime &&
            access.dwLowDateTime == info.ftLastAccessTime.dwLowDateTime &&
            access.dwHighDateTime == info.ftLastAccessTime.dwHighDateTime &&
            write.dwLowDateTime == info.ftLastWriteTime.dwLowDateTime &&
            write.dwHighDateTime == info.ftLastWriteTime.dwHighDateTime) {
            SetLastError(0);
            if (GetFileTime(handle, 0, 0, 0) && GetLastError() == 0U) {
                SetLastError(0);
                if (!GetFileTime((void *)(intptr_t)-1, &creation, &access,
                                 &write) &&
                    GetLastError() == WIN32_ERROR_INVALID_HANDLE)
                    ok = 1;
            }
        }
    }
    (void)CloseHandle(handle);
    (void)DeleteFileW(path);
    if (!ok) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_set_attributes_test(void) {
    static const char pass_message[] =
        "Win32 SetFileAttributes bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-set-attrs.txt";
    static const char ansi_path[] = "/ext/win32-set-attrs.txt";
    uint32_t written = 0;
    int ok = 0;

    if (!win32_find_test_make_file(path)) return 0;
    if (GetFileAttributesW(path) != 0x20U) goto cleanup;
    SetLastError(0);
    if (!SetFileAttributesW(path, WIN32_FILE_ATTRIBUTE_READONLY) ||
        GetLastError() != 0U ||
        GetFileAttributesW(path) != WIN32_FILE_ATTRIBUTE_READONLY)
        goto cleanup;
    SetLastError(0);
    if (!SetFileAttributesA(ansi_path, WIN32_FILE_ATTRIBUTE_NORMAL) ||
        GetLastError() != 0U ||
        GetFileAttributesA(ansi_path) != 0x20U)
        goto cleanup;
    SetLastError(0);
    if (SetFileAttributesW(L"/ext/win32-set-attrs-missing.txt",
                           WIN32_FILE_ATTRIBUTE_NORMAL) ||
        GetLastError() != WIN32_ERROR_FILE_NOT_FOUND)
        goto cleanup;
    ok = 1;

cleanup:
    (void)SetFileAttributesW(path, WIN32_FILE_ATTRIBUTE_NORMAL);
    (void)DeleteFileW(path);
    if (!ok) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_fat_metadata_test(void) {
    static const char pass_message[] = "Win32 FAT metadata bridge PASS\n";
    static const uint16_t path[] = L"/ext/fat/win32-fat-metadata.txt";
    static const uint64_t expected_write_value = 133444736000000000ULL;
    win32_file_time_t creation = {0, 0};
    win32_file_time_t access = {0, 0};
    win32_file_time_t write = {0, 0};
    win32_file_time_t expected_write =
        win32_test_filetime_unpack(expected_write_value);
    win32_find_data_w_t find_data;
    uint32_t written = 0;
    int ok = 0;

    if (!win32_find_test_make_file(path)) return 0;
    void *handle = CreateFileW(path, WIN32_GENERIC_WRITE, 0, 0,
                               WIN32_OPEN_EXISTING, WIN32_FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE) goto cleanup;
    if (!GetFileTime(handle, &creation, &access, &write) ||
        (creation.dwLowDateTime == 0U && creation.dwHighDateTime == 0U) ||
        (access.dwLowDateTime == 0U && access.dwHighDateTime == 0U) ||
        (write.dwLowDateTime == 0U && write.dwHighDateTime == 0U))
        goto cleanup;
    SetLastError(0);
    if (!SetFileTime(handle, 0, 0, &expected_write) || GetLastError() != 0U)
        goto cleanup;
    if (!GetFileTime(handle, &creation, &access, &write) ||
        win32_test_filetime_pack(&write) != expected_write_value)
        goto cleanup;
    SetLastError(0);
    if (!SetFileAttributesW(path, WIN32_FILE_ATTRIBUTE_READONLY) ||
        GetLastError() != 0U ||
        GetFileAttributesW(path) != WIN32_FILE_ATTRIBUTE_READONLY)
        goto cleanup;
    void *find_handle = FindFirstFileW(path, &find_data);
    if (find_handle == WIN32_INVALID_HANDLE_VALUE ||
        (find_data.dwFileAttributes & WIN32_FILE_ATTRIBUTE_READONLY) == 0U ||
        win32_test_filetime_pack(&find_data.ftLastWriteTime) !=
            expected_write_value) {
        if (find_handle != WIN32_INVALID_HANDLE_VALUE)
            (void)FindClose(find_handle);
        goto cleanup;
    }
    if (!FindClose(find_handle)) goto cleanup;
    SetLastError(0);
    if (!SetFileAttributesW(path, WIN32_FILE_ATTRIBUTE_NORMAL) ||
        GetLastError() != 0U || GetFileAttributesW(path) != 0x20U)
        goto cleanup;
    find_handle = FindFirstFileW(path, &find_data);
    if (find_handle == WIN32_INVALID_HANDLE_VALUE ||
        find_data.dwFileAttributes != WIN32_FILE_ATTRIBUTE_NORMAL ||
        win32_test_filetime_pack(&find_data.ftLastWriteTime) !=
            expected_write_value) {
        if (find_handle != WIN32_INVALID_HANDLE_VALUE)
            (void)FindClose(find_handle);
        goto cleanup;
    }
    if (!FindClose(find_handle)) goto cleanup;
    ok = 1;

cleanup:
    if (handle != WIN32_INVALID_HANDLE_VALUE) (void)CloseHandle(handle);
    (void)SetFileAttributesW(path, WIN32_FILE_ATTRIBUTE_NORMAL);
    (void)DeleteFileW(path);
    if (!ok) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_find_ex_test(void) {
    static const char pass_message[] = "Win32 FindFirstFileEx bridge PASS\n";
    static const uint16_t path[] = L"/ext/win32-findex.txt";
    win32_find_data_w_t data;
    win32_find_data_a_t ansi_data;
    uint32_t written = 0;

    if (!win32_find_test_make_file(path)) return 0;
    void *handle = FindFirstFileExW(
        path, WIN32_FIND_EX_INFO_STANDARD, &data,
        WIN32_FIND_EX_SEARCH_NAME_MATCH, 0, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE ||
        lstrcmpiW(data.cFileName, (const uint16_t *)L"win32-findex.txt") != 0) {
        if (handle != WIN32_INVALID_HANDLE_VALUE) (void)FindClose(handle);
        return 0;
    }
    if (!FindClose(handle)) return 0;
    handle = FindFirstFileExW(
        path, WIN32_FIND_EX_INFO_BASIC, &data,
        WIN32_FIND_EX_SEARCH_NAME_MATCH, 0, WIN32_FIND_EX_FLAG_LARGE_FETCH);
    if (handle == WIN32_INVALID_HANDLE_VALUE ||
        lstrcmpiW(data.cFileName, (const uint16_t *)L"win32-findex.txt") != 0) {
        if (handle != WIN32_INVALID_HANDLE_VALUE) (void)FindClose(handle);
        return 0;
    }
    if (!FindClose(handle)) return 0;
    handle = FindFirstFileExA(
        "/ext/win32-findex.txt", WIN32_FIND_EX_INFO_STANDARD, &ansi_data,
        WIN32_FIND_EX_SEARCH_NAME_MATCH, 0, 0);
    if (handle == WIN32_INVALID_HANDLE_VALUE ||
        lstrcmpiA(ansi_data.cFileName, "win32-findex.txt") != 0) {
        if (handle != WIN32_INVALID_HANDLE_VALUE) (void)FindClose(handle);
        return 0;
    }
    if (!FindClose(handle)) return 0;

    SetLastError(0);
    handle = FindFirstFileExW(path, 2U, &data,
                              WIN32_FIND_EX_SEARCH_NAME_MATCH, 0, 0);
    if (handle != WIN32_INVALID_HANDLE_VALUE ||
        GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    SetLastError(0);
    handle = FindFirstFileExW(path, WIN32_FIND_EX_INFO_STANDARD, &data,
                              1U, 0, 0);
    if (handle != WIN32_INVALID_HANDLE_VALUE ||
        GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    SetLastError(0);
    handle = FindFirstFileExW(path, WIN32_FIND_EX_INFO_STANDARD, &data,
                              WIN32_FIND_EX_SEARCH_NAME_MATCH, &data, 0);
    if (handle != WIN32_INVALID_HANDLE_VALUE ||
        GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;
    SetLastError(0);
    handle = FindFirstFileExW(path, WIN32_FIND_EX_INFO_STANDARD, &data,
                              WIN32_FIND_EX_SEARCH_NAME_MATCH, 0, 8U);
    if (handle != WIN32_INVALID_HANDLE_VALUE ||
        GetLastError() != WIN32_ERROR_INVALID_PARAMETER) return 0;

    (void)DeleteFileW(path);
    if (!WriteFile(GetStdHandle((uint32_t)-11), pass_message,
                   (uint32_t)(sizeof(pass_message) - 1U), &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(pass_message) - 1U)) return 0;
    return 1;
}

__attribute__((used)) int win32_extensions_test(void) {
    volatile int32_t value32 = 0;
    volatile int64_t value64 = 0;
    int slot_a = 0, slot_b = 0, slot_c = 0;
    void *volatile pointer = &slot_a;
    uint32_t tick_before, tick_after, written = 0;

    if (InterlockedIncrement(&value32) != 1) return 0;
    if (InterlockedIncrement(&value32) != 2) return 0;
    if (InterlockedDecrement(&value32) != 1) return 0;
    if (InterlockedExchangeAdd(&value32, 4) != 1) return 0;
    if (value32 != 5) return 0;
    if (InterlockedExchange(&value32, 3) != 5) return 0;
    if (InterlockedCompareExchange(&value32, 7, 3) != 3) return 0;
    if (value32 != 7) return 0;
    if (InterlockedCompareExchange(&value32, 11, 3) != 7) return 0;
    if (value32 != 7) return 0;

    if (InterlockedIncrement64(&value64) != 1) return 0;
    if (InterlockedIncrement64(&value64) != 2) return 0;
    if (InterlockedDecrement64(&value64) != 1) return 0;
    if (InterlockedExchangeAdd64(&value64, 5) != 1) return 0;
    if (value64 != 6) return 0;
    if (InterlockedExchange64(&value64, 9) != 6) return 0;
    if (InterlockedCompareExchange64(&value64, 11, 9) != 9) return 0;
    if (value64 != 11) return 0;
    if (InterlockedCompareExchange64(&value64, 13, 9) != 11) return 0;
    if (value64 != 11) return 0;

    if (InterlockedCompareExchangePointer(
            &pointer, &slot_b, &slot_a) != &slot_a)
        return 0;
    if (pointer != &slot_b) return 0;
    if (InterlockedExchangePointer(&pointer, &slot_c) != &slot_b) return 0;
    if (pointer != &slot_c) return 0;

    if (lstrlenA(extension_ansi_alpha) != 3) return 0;
    if (lstrcpyA(extension_ansi_buffer, extension_ansi_alpha) !=
        extension_ansi_buffer)
        return 0;
    if (lstrcmpA(extension_ansi_buffer, extension_ansi_alpha) != 0) return 0;
    if (lstrcmpiA(extension_ansi_alpha, extension_ansi_lower) != 0) return 0;
    if (lstrcmpA(extension_ansi_alpha, extension_ansi_later) >= 0) return 0;
    if (lstrcatA(extension_ansi_buffer, extension_ansi_append) !=
        extension_ansi_buffer)
        return 0;
    if (lstrcmpA(extension_ansi_buffer, extension_ansi_joined) != 0) return 0;

    if (lstrlenW(extension_wide_alpha) != 3) return 0;
    if (lstrcpyW(extension_wide_buffer, extension_wide_alpha) !=
        extension_wide_buffer)
        return 0;
    if (lstrcmpW(extension_wide_buffer, extension_wide_alpha) != 0) return 0;
    if (lstrcmpiW(extension_wide_alpha, extension_wide_lower) != 0) return 0;
    if (lstrcmpW(extension_wide_alpha, extension_wide_later) >= 0) return 0;
    if (lstrcatW(extension_wide_buffer, extension_wide_append) !=
        extension_wide_buffer)
        return 0;
    if (lstrcmpW(extension_wide_buffer, extension_wide_joined) != 0) return 0;

    tick_before = GetTickCount();
    Sleep(30);
    tick_after = GetTickCount();
    if (tick_after <= tick_before) return 0;
    if (!AreFileApisANSI()) return 0;
    if (IsDebuggerPresent()) return 0;

    if (!win32_tls_exception_test()) return 0;
    if (!win32_virtual_memory_test()) return 0;
    if (!win32_virtual_allocation_test()) return 0;
    if (!win32_critical_section_test()) return 0;
    if (!win32_codepage_test()) return 0;
    if (!WriteFile(GetStdHandle((uint32_t)-11), extension_pass_message,
                   (uint32_t)(sizeof(extension_pass_message) - 1U),
                   &written, 0))
        return 0;
    if (written != (uint32_t)(sizeof(extension_pass_message) - 1U)) return 0;
    if (!win32_time_conversion_test()) return 0;
    if (!win32_find_file_test()) return 0;
    if (!win32_find_ex_test()) return 0;
    if (!win32_current_directory_test()) return 0;
    if (!win32_system_info_test()) return 0;
    if (!win32_fullpath_temp_test()) return 0;
    if (!win32_disk_space_test()) return 0;
    if (!win32_legacy_file_test()) return 0;
    if (!win32_file_information_test()) return 0;
    if (!win32_flush_end_of_file_test()) return 0;
    if (!win32_final_path_test()) return 0;
    if (!win32_file_information_ex_test()) return 0;
    if (!win32_get_file_time_test()) return 0;
    if (!win32_set_file_time_test()) return 0;
    if (!win32_set_attributes_test()) return 0;
    if (!win32_fat_metadata_test()) return 0;
    return 1;
}

__attribute__((naked)) void pe_win32_smoke_entry(void) {
    __asm__ volatile(
        "subq $72, %rsp\n\t"
        "movl $-11, %ecx\n\t"
        "callq GetStdHandle\n\t"
        "movq %rax, %rcx\n\t"
        "leaq message(%rip), %rdx\n\t"
        "movl $35, %r8d\n\t"
        "leaq bytes_written(%rip), %r9\n\t"
        "movq $0, 32(%rsp)\n\t"
        "callq WriteFile\n\t"
        "movl %eax, %r12d\n\t"
        "movl $0x1234, %ecx\n\t"
        "callq SetLastError\n\t"
        "callq GetLastError\n\t"
        "cmpl $0x1234, %eax\n\t"
        "sete %r14b\n\t"
        "movzbl %r14b, %r14d\n\t"
        "shll $2, %r14d\n\t"
        "orl %r14d, %r12d\n\t"
        "callq GetCurrentThreadId\n\t"
        "testl %eax, %eax\n\t"
        "setne %r15b\n\t"
        "movzbl %r15b, %r15d\n\t"
        "shll $3, %r15d\n\t"
        "orl %r15d, %r12d\n\t"
        "callq GetCurrentProcessId\n\t"
        "testl %eax, %eax\n\t"
        "setne %r14b\n\t"
        "movzbl %r14b, %r14d\n\t"
        "shll $4, %r14d\n\t"
        "orl %r14d, %r12d\n\t"
        "leaq readme_path(%rip), %rcx\n\t"
        "callq GetFileAttributesW\n\t"
        "cmpl $0x20, %eax\n\t"
        "sete %r14b\n\t"
        "movzbl %r14b, %r14d\n\t"
        "shll $5, %r14d\n\t"
        "orl %r14d, %r12d\n\t"
        "leaq readme_path(%rip), %rcx\n\t"
        "movl $0x80000000, %edx\n\t"
        "xorl %r8d, %r8d\n\t"
        "xorl %r9d, %r9d\n\t"
        "movl $3, 32(%rsp)\n\t"
        "movl $0, 40(%rsp)\n\t"
        "movq $0, 48(%rsp)\n\t"
        "callq CreateFileW\n\t"
        "cmpq $-1, %rax\n\t"
        "je 1f\n\t"
        "movq %rax, %rbx\n\t"
        "movq %rbx, %rcx\n\t"
        "leaq file_prefix(%rip), %rdx\n\t"
        "movl $4, %r8d\n\t"
        "leaq file_bytes_read(%rip), %r9\n\t"
        "movq $0, 32(%rsp)\n\t"
        "callq ReadFile\n\t"
        "testl %eax, %eax\n\t"
        "jz 2f\n\t"
        "cmpl $4, file_bytes_read(%rip)\n\t"
        "jne 2f\n\t"
        "cmpl $0x73696854, file_prefix(%rip)\n\t"
        "jne 2f\n\t"
        "movq %rbx, %rcx\n\t"
        "callq CloseHandle\n\t"
        "testl %eax, %eax\n\t"
        "jz 3f\n\t"
        "orl $64, %r12d\n\t"
        "jmp 3f\n\t"
        "1: movl $0, file_bytes_read(%rip)\n\t"
        "jmp 3f\n\t"
        "2: movq %rbx, %rcx\n\t"
        "callq CloseHandle\n\t"
        "3:\n\t"
        "leaq denied_write_path(%rip), %rcx\n\t"
        "movl $0x40000000, %edx\n\t"
        "xorl %r8d, %r8d\n\t"
        "xorl %r9d, %r9d\n\t"
        "movl $3, 32(%rsp)\n\t"
        "movl $0, 40(%rsp)\n\t"
        "movq $0, 48(%rsp)\n\t"
        "callq CreateFileW\n\t"
        "cmpq $-1, %rax\n\t"
        "jne 4f\n\t"
        "callq GetLastError\n\t"
        "cmpl $5, %eax\n\t"
        "sete %r14b\n\t"
        "movzbl %r14b, %r14d\n\t"
        "shll $7, %r14d\n\t"
        "orl %r14d, %r12d\n\t"
        "4:\n\t"
        "leaq null_device_path(%rip), %rcx\n\t"
        "movl $0xC0000000, %edx\n\t"
        "xorl %r8d, %r8d\n\t"
        "xorl %r9d, %r9d\n\t"
        "movl $3, 32(%rsp)\n\t"
        "movl $0, 40(%rsp)\n\t"
        "movq $0, 48(%rsp)\n\t"
        "callq CreateFileW\n\t"
        "cmpq $-1, %rax\n\t"
        "je 7f\n\t"
        "movq %rax, %rbx\n\t"
        "movq %rbx, %rcx\n\t"
        "leaq message(%rip), %rdx\n\t"
        "movl $35, %r8d\n\t"
        "leaq null_bytes_written(%rip), %r9\n\t"
        "movq $0, 32(%rsp)\n\t"
        "callq WriteFile\n\t"
        "testl %eax, %eax\n\t"
        "jz 6f\n\t"
        "cmpl $35, null_bytes_written(%rip)\n\t"
        "jne 6f\n\t"
        "orl $256, %r12d\n\t"
        "movq %rbx, %rcx\n\t"
        "leaq null_read_buffer(%rip), %rdx\n\t"
        "movl $4, %r8d\n\t"
        "leaq null_bytes_read(%rip), %r9\n\t"
        "movq $0, 32(%rsp)\n\t"
        "callq ReadFile\n\t"
        "testl %eax, %eax\n\t"
        "jnz 6f\n\t"
        "callq GetLastError\n\t"
        "cmpl $38, %eax\n\t"
        "jne 6f\n\t"
        "cmpl $0, null_bytes_read(%rip)\n\t"
        "jne 6f\n\t"
        "orl $512, %r12d\n\t"
        "movq %rbx, %rcx\n\t"
        "callq GetFileType\n\t"
        "cmpl $2, %eax\n\t"
        "jne 6f\n\t"
        "orl $1024, %r12d\n\t"
        "movq %rbx, %rcx\n\t"
        "leaq null_file_size(%rip), %rdx\n\t"
        "callq GetFileSizeEx\n\t"
        "testl %eax, %eax\n\t"
        "jz 6f\n\t"
        "cmpq $0, null_file_size(%rip)\n\t"
        "jne 6f\n\t"
        "orl $4096, %r12d\n\t"
        "movq %rbx, %rcx\n\t"
        "callq CloseHandle\n\t"
        "testl %eax, %eax\n\t"
        "jz 7f\n\t"
        "orl $2048, %r12d\n\t"
        "jmp 7f\n\t"
        "6: movq %rbx, %rcx\n\t"
        "callq CloseHandle\n\t"
        "7:\n\t"
        "leaq readme_path_ansi(%rip), %rcx\n\t"
        "callq GetFileAttributesA\n\t"
        "cmpl $0x20, %eax\n\t"
        "sete %r14b\n\t"
        "movzbl %r14b, %r14d\n\t"
        "shll $13, %r14d\n\t"
        "orl %r14d, %r12d\n\t"
        "leaq readme_path_ansi(%rip), %rcx\n\t"
        "movl $0x80000000, %edx\n\t"
        "xorl %r8d, %r8d\n\t"
        "xorl %r9d, %r9d\n\t"
        "movl $3, 32(%rsp)\n\t"
        "movl $0, 40(%rsp)\n\t"
        "movq $0, 48(%rsp)\n\t"
        "callq CreateFileA\n\t"
        "cmpq $-1, %rax\n\t"
        "je 8f\n\t"
        "movq %rax, %rbx\n\t"
        "movq %rbx, %rcx\n\t"
        "callq CloseHandle\n\t"
        "testl %eax, %eax\n\t"
        "jz 8f\n\t"
        "orl $16384, %r12d\n\t"
        "8:\n\t"
        "callq GetCommandLineA\n\t"
        "testq %rax, %rax\n\t"
        "jz 9f\n\t"
        "cmpl $0x646e6977, (%rax)\n\t"
        "jne 9f\n\t"
        "orl $32768, %r12d\n\t"
        "9:\n\t"
        "leaq env_name_ansi(%rip), %rcx\n\t"
        "leaq env_value_ansi(%rip), %rdx\n\t"
        "movl $8, %r8d\n\t"
        "callq GetEnvironmentVariableA\n\t"
        "cmpl $4, %eax\n\t"
        "jne 10f\n\t"
        "cmpl $0x7478652f, env_value_ansi(%rip)\n\t"
        "jne 10f\n\t"
        "orl $65536, %r12d\n\t"
        "10:\n\t"
        "leaq env_name_wide(%rip), %rcx\n\t"
        "leaq env_value_wide(%rip), %rdx\n\t"
        "movl $8, %r8d\n\t"
        "callq GetEnvironmentVariableW\n\t"
        "cmpl $4, %eax\n\t"
        "jne 11f\n\t"
        "cmpl $0x0065002f, env_value_wide(%rip)\n\t"
        "jne 11f\n\t"
        "cmpl $0x00740078, env_value_wide+4(%rip)\n\t"
        "jne 11f\n\t"
        "orl $131072, %r12d\n\t"
        "11:\n\t"
        "leaq ansi_dir_path(%rip), %rcx\n\t"
        "xorl %edx, %edx\n\t"
        "callq CreateDirectoryA\n\t"
        "testl %eax, %eax\n\t"
        "jz 14f\n\t"
        "leaq ansi_dir_path(%rip), %rcx\n\t"
        "callq GetFileAttributesA\n\t"
        "cmpl $0x10, %eax\n\t"
        "jne 14f\n\t"
        "leaq ansi_dir_path(%rip), %rcx\n\t"
        "callq RemoveDirectoryA\n\t"
        "testl %eax, %eax\n\t"
        "jz 14f\n\t"
        "leaq ansi_dir_path(%rip), %rcx\n\t"
        "callq GetFileAttributesA\n\t"
        "cmpl $-1, %eax\n\t"
        "jne 14f\n\t"
        "orl $262144, %r12d\n\t"
        "14:\n\t"
        "leaq wide_dir_path(%rip), %rcx\n\t"
        "xorl %edx, %edx\n\t"
        "callq CreateDirectoryW\n\t"
        "testl %eax, %eax\n\t"
        "jz 15f\n\t"
        "leaq wide_dir_path(%rip), %rcx\n\t"
        "callq GetFileAttributesW\n\t"
        "cmpl $0x10, %eax\n\t"
        "jne 15f\n\t"
        "leaq wide_dir_path(%rip), %rcx\n\t"
        "callq RemoveDirectoryW\n\t"
        "testl %eax, %eax\n\t"
        "jz 15f\n\t"
        "leaq wide_dir_path(%rip), %rcx\n\t"
        "callq GetFileAttributesW\n\t"
        "cmpl $-1, %eax\n\t"
        "jne 15f\n\t"
        "orl $524288, %r12d\n\t"
        "15:\n\t"
        "leaq startup_info_w(%rip), %rcx\n\t"
        "callq GetStartupInfoW\n\t"
        "cmpl $104, startup_info_w(%rip)\n\t"
        "jne 16f\n\t"
        "cmpl $0x101, startup_info_w+60(%rip)\n\t"
        "jne 16f\n\t"
        "cmpq $0, startup_info_w+80(%rip)\n\t"
        "je 16f\n\t"
        "cmpq $0, startup_info_w+88(%rip)\n\t"
        "je 16f\n\t"
        "cmpq $0, startup_info_w+96(%rip)\n\t"
        "je 16f\n\t"
        "orl $0x100000, %r12d\n\t"
        "16:\n\t"
        "leaq startup_info_a(%rip), %rcx\n\t"
        "callq GetStartupInfoA\n\t"
        "cmpl $104, startup_info_a(%rip)\n\t"
        "jne 17f\n\t"
        "cmpl $0x101, startup_info_a+60(%rip)\n\t"
        "jne 17f\n\t"
        "orl $0x200000, %r12d\n\t"
        "17:\n\t"
        "callq GetEnvironmentStringsA\n\t"
        "testq %rax, %rax\n\t"
        "jz 19f\n\t"
        "movq %rax, %rbx\n\t"
        "cmpl $0x48544150, (%rbx)\n\t"
        "jne 18f\n\t"
        "cmpl $0x78652f3d, 4(%rbx)\n\t"
        "jne 18f\n\t"
        "cmpb $0x74, 8(%rbx)\n\t"
        "jne 18f\n\t"
        "cmpb $0, 9(%rbx)\n\t"
        "jne 18f\n\t"
        "orl $0x400000, %r12d\n\t"
        "18:\n\t"
        "movq %rbx, %rcx\n\t"
        "callq FreeEnvironmentStringsA\n\t"
        "testl %eax, %eax\n\t"
        "jz 19f\n\t"
        "orl $0x800000, %r12d\n\t"
        "19:\n\t"
        "leaq perf_frequency_value(%rip), %rcx\n\t"
        "callq QueryPerformanceFrequency\n\t"
        "testl %eax, %eax\n\t"
        "jz 20f\n\t"
        "cmpq $0, perf_frequency_value(%rip)\n\t"
        "je 20f\n\t"
        "leaq perf_counter_before(%rip), %rcx\n\t"
        "callq QueryPerformanceCounter\n\t"
        "testl %eax, %eax\n\t"
        "jz 20f\n\t"
        "movl $60, %ecx\n\t"
        "callq Sleep\n\t"
        "leaq perf_counter_after(%rip), %rcx\n\t"
        "callq QueryPerformanceCounter\n\t"
        "testl %eax, %eax\n\t"
        "jz 20f\n\t"
        "movq perf_counter_after(%rip), %rax\n\t"
        "cmpq perf_counter_before(%rip), %rax\n\t"
        "jbe 20f\n\t"
        "orl $0x1000000, %r12d\n\t"
        "20:\n\t"
        "leaq file_time_value(%rip), %rcx\n\t"
        "callq GetSystemTimeAsFileTime\n\t"
        "leaq precise_time_value(%rip), %rcx\n\t"
        "callq GetSystemTimePreciseAsFileTime\n\t"
        "movl $60, %ecx\n\t"
        "callq Sleep\n\t"
        "leaq file_time_later(%rip), %rcx\n\t"
        "callq GetSystemTimeAsFileTime\n\t"
        "leaq precise_time_later(%rip), %rcx\n\t"
        "callq GetSystemTimePreciseAsFileTime\n\t"
        "cmpq $0, file_time_value(%rip)\n\t"
        "je 21f\n\t"
        "movq file_time_value(%rip), %rax\n\t"
        "shrq $32, %rax\n\t"
        "cmpq $0x01D5C036, %rax\n\t"
        "jb 21f\n\t"
        "movq file_time_later(%rip), %rax\n\t"
        "cmpq file_time_value(%rip), %rax\n\t"
        "jbe 21f\n\t"
        "orl $0x2000000, %r12d\n\t"
        "21:\n\t"
        "cmpq $0, precise_time_value(%rip)\n\t"
        "je 22f\n\t"
        "movq precise_time_value(%rip), %rax\n\t"
        "shrq $32, %rax\n\t"
        "cmpq $0x01D5C036, %rax\n\t"
        "jb 22f\n\t"
        "movq precise_time_later(%rip), %rax\n\t"
        "cmpq precise_time_value(%rip), %rax\n\t"
        "jbe 22f\n\t"
        "orl $0x4000000, %r12d\n\t"
        "22:\n\t"
        "leaq denied_probe(%rip), %rdi\n\t"
        "xorl %eax, %eax\n\t" /* native SYS_DEBUG_LOG is not Win32 ABI */
        "syscall\n\t"
        "cmpq $-1, %rax\n\t"
        "sete %r13b\n\t"
        "movzbl %r13b, %r13d\n\t"
        "shll $1, %r13d\n\t"
        "orl %r13d, %r12d\n\t"
        "callq win32_extensions_test\n\t"
        "testl %eax, %eax\n\t"
        "jnz 23f\n\t"
        "xorl %r12d, %r12d\n\t"
        "23:\n\t"
        "movl %r12d, win32_smoke_result(%rip)\n\t"
        "movl bytes_written(%rip), %edx\n\t"
        "movl %edx, win32_smoke_result+4(%rip)\n\t"
        "addq $72, %rsp\n\t"
        "xorl %ecx, %ecx\n\t"
        "callq ExitProcess\n\t"
        "ud2\n\t");
}

