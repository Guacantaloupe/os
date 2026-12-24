#ifndef KERNEL_ABI_WIN32_SUBSET_H
#define KERNEL_ABI_WIN32_SUBSET_H

#include <stdint.h>

#include "win32_memory.h"
#include "win32_time.h"
#include "win32_find.h"
#include "win32_system.h"

#if defined(_WIN32) && !defined(KERNEL_WIN32_SHIM_BUILD)
#define KERNEL_WIN32_IMPORT __declspec(dllimport)
#else
#define KERNEL_WIN32_IMPORT
#endif

typedef void *win32_handle_t;
typedef int32_t win32_bool_t;
typedef uint32_t win32_dword_t;
typedef uint64_t win32_size_t;
typedef int64_t win32_large_integer_t;
typedef int32_t win32_long_t;
typedef int64_t win32_long64_t;

#define WIN32_INVALID_HANDLE_VALUE ((win32_handle_t)(intptr_t)-1)
#define WIN32_STD_INPUT_HANDLE ((win32_dword_t)-10)
#define WIN32_STD_OUTPUT_HANDLE ((win32_dword_t)-11)
#define WIN32_STD_ERROR_HANDLE ((win32_dword_t)-12)
#define WIN32_GENERIC_READ 0x80000000U
#define WIN32_GENERIC_WRITE 0x40000000U
#define WIN32_CREATE_NEW 1U
#define WIN32_CREATE_ALWAYS 2U
#define WIN32_OPEN_EXISTING 3U
#define WIN32_OPEN_ALWAYS 4U
#define WIN32_TRUNCATE_EXISTING 5U
#define WIN32_FILE_ATTRIBUTE_NORMAL 0x80U
#define WIN32_FILE_BEGIN 0U
#define WIN32_FILE_TYPE_UNKNOWN 0U
#define WIN32_FILE_TYPE_DISK 1U
#define WIN32_FILE_TYPE_CHAR 2U
#define WIN32_HEAP_NO_SERIALIZE 0x00000001U
#define WIN32_HEAP_ZERO_MEMORY 0x00000008U
#define WIN32_ERROR_INVALID_PARAMETER 87U
#define WIN32_ERROR_BAD_LENGTH 24U
#define WIN32_ERROR_MORE_DATA 234U
#define WIN32_ERROR_ACCESS_DENIED 5U
#define WIN32_ERROR_FILE_NOT_FOUND 2U
#define WIN32_ERROR_PATH_NOT_FOUND 3U
#define WIN32_ERROR_TOO_MANY_OPEN_FILES 4U
#define WIN32_ERROR_INVALID_HANDLE 6U
#define WIN32_ERROR_DIRECTORY 267U
#define WIN32_ERROR_FILENAME_EXCED_RANGE 206U
#define WIN32_ERROR_NOT_SAME_DEVICE 17U
#define WIN32_ERROR_ALREADY_EXISTS 183U
#define WIN32_ERROR_NOT_ENOUGH_MEMORY 8U
#define WIN32_ERROR_NO_MORE_ITEMS 259U
#define WIN32_ERROR_NO_MORE_FILES WIN32_ERROR_NO_MORE_ITEMS
#define WIN32_ERROR_INVALID_ADDRESS 487U
#define WIN32_ERROR_NOACCESS 998U
#define WIN32_ERROR_MOD_NOT_FOUND 126U
#define WIN32_ERROR_PROC_NOT_FOUND 127U
#define WIN32_ERROR_INSUFFICIENT_BUFFER 122U
#define WIN32_ERROR_NO_UNICODE_TRANSLATION 1113U
#define WIN32_ERROR_INVALID_FLAGS 1004U
#define WIN32_CP_ACP 0U
#define WIN32_CP_UTF8 65001U
#define WIN32_MB_ERR_INVALID_CHARS 0x00000008U
#define WIN32_WC_ERR_INVALID_CHARS 0x00000080U
#define WIN32_WC_NO_BEST_FIT_CHARS 0x00000400U
#define WIN32_STARTF_USESHOWWINDOW 0x00000001U
#define WIN32_STARTF_USESTDHANDLES 0x00000100U
/* STARTUPINFOW/A layout size on AMD64. */
#define WIN32_STARTUPINFO_SIZE 104U
/* TLS shim: one process-wide slot table; Win32 thread creation is absent. */
#define WIN32_TLS_OUT_OF_INDEXES 0xFFFFFFFFU
#define WIN32_TLS_SLOT_COUNT 64U

typedef void (*win32_proc_address_t)(void);

KERNEL_WIN32_IMPORT win32_handle_t GetStdHandle(win32_dword_t selector);
KERNEL_WIN32_IMPORT win32_bool_t WriteFile(
    win32_handle_t handle, const void *buffer, win32_dword_t bytes_to_write,
    win32_dword_t *bytes_written, void *overlapped);
KERNEL_WIN32_IMPORT __attribute__((noreturn)) void ExitProcess(
    win32_dword_t exit_code);
KERNEL_WIN32_IMPORT win32_dword_t GetLastError(void);
KERNEL_WIN32_IMPORT void SetLastError(win32_dword_t error);
KERNEL_WIN32_IMPORT win32_dword_t GetCurrentThreadId(void);
KERNEL_WIN32_IMPORT win32_dword_t GetCurrentProcessId(void);
KERNEL_WIN32_IMPORT win32_handle_t GetCurrentProcess(void);
KERNEL_WIN32_IMPORT win32_handle_t GetCurrentThread(void);
KERNEL_WIN32_IMPORT win32_dword_t GetFileType(win32_handle_t handle);
KERNEL_WIN32_IMPORT win32_handle_t GetModuleHandleW(const uint16_t *module_name);
KERNEL_WIN32_IMPORT win32_handle_t GetModuleHandleA(const char *module_name);
KERNEL_WIN32_IMPORT win32_handle_t LoadLibraryW(const uint16_t *module_name);
KERNEL_WIN32_IMPORT win32_handle_t LoadLibraryA(const char *module_name);
KERNEL_WIN32_IMPORT win32_bool_t FreeLibrary(win32_handle_t module);
KERNEL_WIN32_IMPORT win32_dword_t GetModuleFileNameW(
    win32_handle_t module, uint16_t *filename, win32_dword_t size);
KERNEL_WIN32_IMPORT win32_dword_t GetModuleFileNameA(
    win32_handle_t module, char *filename, win32_dword_t size);
KERNEL_WIN32_IMPORT win32_proc_address_t GetProcAddress(
    win32_handle_t module, const char *procedure_name_or_ordinal);
KERNEL_WIN32_IMPORT void Sleep(win32_dword_t milliseconds);
KERNEL_WIN32_IMPORT uint64_t GetTickCount64(void);
KERNEL_WIN32_IMPORT win32_bool_t QueryPerformanceFrequency(uint64_t *value);
KERNEL_WIN32_IMPORT win32_bool_t QueryPerformanceCounter(uint64_t *value);
KERNEL_WIN32_IMPORT void GetSystemTimeAsFileTime(void *file_time);
KERNEL_WIN32_IMPORT void GetSystemTimePreciseAsFileTime(void *file_time);
/* UTC-only time conversion shim. GetLocalTime equals GetSystemTime and
 * GetTimeZoneInformation reports Bias 0 / TIME_ZONE_ID_UNKNOWN. */
KERNEL_WIN32_IMPORT void GetSystemTime(win32_system_time_t *system_time);
KERNEL_WIN32_IMPORT void GetLocalTime(win32_system_time_t *system_time);
KERNEL_WIN32_IMPORT win32_bool_t FileTimeToSystemTime(
    const win32_file_time_t *file_time, win32_system_time_t *system_time);
KERNEL_WIN32_IMPORT win32_bool_t SystemTimeToFileTime(
    const win32_system_time_t *system_time, win32_file_time_t *file_time);
KERNEL_WIN32_IMPORT win32_bool_t FileTimeToLocalFileTime(
    const win32_file_time_t *file_time, win32_file_time_t *local_file_time);
KERNEL_WIN32_IMPORT win32_bool_t LocalFileTimeToFileTime(
    const win32_file_time_t *local_file_time, win32_file_time_t *file_time);
KERNEL_WIN32_IMPORT win32_dword_t GetTimeZoneInformation(
    win32_time_zone_information_t *time_zone_information);
KERNEL_WIN32_IMPORT const uint16_t *GetCommandLineW(void);
KERNEL_WIN32_IMPORT const char *GetCommandLineA(void);
KERNEL_WIN32_IMPORT void GetStartupInfoW(void *startup_info);
KERNEL_WIN32_IMPORT void GetStartupInfoA(void *startup_info);
KERNEL_WIN32_IMPORT uint16_t *GetEnvironmentStringsW(void);
KERNEL_WIN32_IMPORT win32_bool_t FreeEnvironmentStringsW(uint16_t *environment);
KERNEL_WIN32_IMPORT char *GetEnvironmentStringsA(void);
KERNEL_WIN32_IMPORT win32_bool_t FreeEnvironmentStringsA(char *environment);
KERNEL_WIN32_IMPORT win32_dword_t GetEnvironmentVariableW(
    const uint16_t *name, uint16_t *buffer, win32_dword_t size);
KERNEL_WIN32_IMPORT win32_dword_t GetEnvironmentVariableA(
    const char *name, char *buffer, win32_dword_t size);
KERNEL_WIN32_IMPORT win32_dword_t GetFileAttributesW(const uint16_t *path);
KERNEL_WIN32_IMPORT win32_dword_t GetFileAttributesA(const char *path);
KERNEL_WIN32_IMPORT win32_bool_t SetFileAttributesW(
    const uint16_t *path, win32_dword_t attributes);
KERNEL_WIN32_IMPORT win32_bool_t SetFileAttributesA(
    const char *path, win32_dword_t attributes);
KERNEL_WIN32_IMPORT win32_bool_t GetFileAttributesExW(
    const uint16_t *path, win32_dword_t info_level,
    win32_file_attribute_data_t *data);
KERNEL_WIN32_IMPORT win32_bool_t GetFileAttributesExA(
    const char *path, win32_dword_t info_level,
    win32_file_attribute_data_t *data);
KERNEL_WIN32_IMPORT win32_bool_t DeleteFileW(const uint16_t *path);
KERNEL_WIN32_IMPORT win32_bool_t DeleteFileA(const char *path);
KERNEL_WIN32_IMPORT win32_bool_t MoveFileW(const uint16_t *existing_path,
                                            const uint16_t *new_path);
KERNEL_WIN32_IMPORT win32_bool_t MoveFileA(const char *existing_path,
                                            const char *new_path);
KERNEL_WIN32_IMPORT win32_bool_t CreateDirectoryW(
    const uint16_t *path, void *security_attributes);
KERNEL_WIN32_IMPORT win32_bool_t CreateDirectoryA(
    const char *path, void *security_attributes);
KERNEL_WIN32_IMPORT win32_bool_t RemoveDirectoryW(const uint16_t *path);
KERNEL_WIN32_IMPORT win32_bool_t RemoveDirectoryA(const char *path);
KERNEL_WIN32_IMPORT win32_handle_t CreateFileW(
    const uint16_t *path, win32_dword_t desired_access,
    win32_dword_t share_mode, void *security_attributes,
    win32_dword_t creation_disposition, win32_dword_t flags_and_attributes,
    void *template_file);
KERNEL_WIN32_IMPORT win32_handle_t CreateFileA(
    const char *path, win32_dword_t desired_access,
    win32_dword_t share_mode, void *security_attributes,
    win32_dword_t creation_disposition, win32_dword_t flags_and_attributes,
    void *template_file);
KERNEL_WIN32_IMPORT win32_bool_t ReadFile(
    win32_handle_t handle, void *buffer, win32_dword_t bytes_to_read,
    win32_dword_t *bytes_read, void *overlapped);
KERNEL_WIN32_IMPORT win32_bool_t WriteFile(
    win32_handle_t handle, const void *buffer, win32_dword_t bytes_to_write,
    win32_dword_t *bytes_written, void *overlapped);
KERNEL_WIN32_IMPORT win32_bool_t CloseHandle(win32_handle_t handle);
KERNEL_WIN32_IMPORT win32_handle_t FindFirstFileW(
    const uint16_t *path, win32_find_data_w_t *find_data);
KERNEL_WIN32_IMPORT win32_handle_t FindFirstFileA(
    const char *path, win32_find_data_a_t *find_data);
KERNEL_WIN32_IMPORT win32_handle_t FindFirstFileExW(
    const uint16_t *path, uint32_t info_level, win32_find_data_w_t *find_data,
    uint32_t search_op, void *search_filter, uint32_t flags);
KERNEL_WIN32_IMPORT win32_handle_t FindFirstFileExA(
    const char *path, uint32_t info_level, win32_find_data_a_t *find_data,
    uint32_t search_op, void *search_filter, uint32_t flags);
KERNEL_WIN32_IMPORT win32_bool_t FindNextFileW(
    win32_handle_t handle, win32_find_data_w_t *find_data);
KERNEL_WIN32_IMPORT win32_bool_t FindNextFileA(
    win32_handle_t handle, win32_find_data_a_t *find_data);
KERNEL_WIN32_IMPORT win32_bool_t FindClose(win32_handle_t handle);
KERNEL_WIN32_IMPORT win32_dword_t GetCurrentDirectoryW(
    win32_dword_t buffer_length, uint16_t *buffer);
KERNEL_WIN32_IMPORT win32_dword_t GetCurrentDirectoryA(
    win32_dword_t buffer_length, char *buffer);
KERNEL_WIN32_IMPORT win32_bool_t SetCurrentDirectoryW(const uint16_t *path);
KERNEL_WIN32_IMPORT win32_bool_t SetCurrentDirectoryA(const char *path);
KERNEL_WIN32_IMPORT win32_dword_t GetFullPathNameW(
    const uint16_t *file_name, win32_dword_t buffer_length,
    uint16_t *buffer, uint16_t **file_part);
KERNEL_WIN32_IMPORT win32_dword_t GetFullPathNameA(
    const char *file_name, win32_dword_t buffer_length,
    char *buffer, char **file_part);
KERNEL_WIN32_IMPORT win32_dword_t GetTempPathW(
    win32_dword_t buffer_length, uint16_t *buffer);
KERNEL_WIN32_IMPORT win32_dword_t GetTempPathA(
    win32_dword_t buffer_length, char *buffer);
KERNEL_WIN32_IMPORT win32_bool_t GetDiskFreeSpaceExW(
    const uint16_t *path, uint64_t *available_bytes,
    uint64_t *total_bytes, uint64_t *total_free_bytes);
KERNEL_WIN32_IMPORT win32_bool_t GetDiskFreeSpaceExA(
    const char *path, uint64_t *available_bytes,
    uint64_t *total_bytes, uint64_t *total_free_bytes);
KERNEL_WIN32_IMPORT void GetSystemInfo(win32_system_info_t *system_info);
KERNEL_WIN32_IMPORT void GetNativeSystemInfo(win32_system_info_t *system_info);
KERNEL_WIN32_IMPORT win32_bool_t GetFileSizeEx(
    win32_handle_t handle, win32_large_integer_t *size_out);
KERNEL_WIN32_IMPORT win32_bool_t SetFilePointerEx(
    win32_handle_t handle, const win32_large_integer_t *distance,
    win32_large_integer_t *new_position, win32_dword_t move_method);
KERNEL_WIN32_IMPORT win32_dword_t GetFileSize(
    win32_handle_t handle, win32_dword_t *size_high);
KERNEL_WIN32_IMPORT win32_dword_t SetFilePointer(
    win32_handle_t handle, int32_t distance_low,
    int32_t *distance_high, win32_dword_t move_method);
KERNEL_WIN32_IMPORT win32_bool_t GetFileInformationByHandle(
    win32_handle_t handle, win32_file_information_t *information);
KERNEL_WIN32_IMPORT win32_bool_t GetFileTime(
    win32_handle_t handle, win32_file_time_t *creation,
    win32_file_time_t *access, win32_file_time_t *write);
KERNEL_WIN32_IMPORT win32_bool_t SetFileTime(
    win32_handle_t handle, const win32_file_time_t *creation,
    const win32_file_time_t *access, const win32_file_time_t *write);
KERNEL_WIN32_IMPORT win32_bool_t GetFileInformationByHandleEx(
    win32_handle_t handle, uint32_t information_class, void *buffer,
    win32_dword_t buffer_size);
KERNEL_WIN32_IMPORT win32_bool_t FlushFileBuffers(win32_handle_t handle);
KERNEL_WIN32_IMPORT win32_bool_t SetEndOfFile(win32_handle_t handle);
KERNEL_WIN32_IMPORT win32_dword_t GetFinalPathNameByHandleW(
    win32_handle_t handle, uint16_t *buffer, win32_dword_t capacity,
    win32_dword_t flags);
KERNEL_WIN32_IMPORT win32_dword_t GetFinalPathNameByHandleA(
    win32_handle_t handle, char *buffer, win32_dword_t capacity,
    win32_dword_t flags);
KERNEL_WIN32_IMPORT win32_handle_t GetProcessHeap(void);
KERNEL_WIN32_IMPORT void *HeapAlloc(win32_handle_t heap, win32_dword_t flags,
                                    win32_size_t bytes);
KERNEL_WIN32_IMPORT win32_bool_t HeapFree(win32_handle_t heap,
                                          win32_dword_t flags, void *memory);
KERNEL_WIN32_IMPORT void *HeapReAlloc(win32_handle_t heap,
                                      win32_dword_t flags, void *memory,
                                      win32_size_t new_size);
KERNEL_WIN32_IMPORT win32_size_t HeapSize(win32_handle_t heap,
                                          win32_dword_t flags,
                                          const void *memory);

/* User-mode atomic, string, and trivial query helpers. */
KERNEL_WIN32_IMPORT win32_long_t InterlockedIncrement(
    volatile win32_long_t *addend);
KERNEL_WIN32_IMPORT win32_long_t InterlockedDecrement(
    volatile win32_long_t *addend);
KERNEL_WIN32_IMPORT win32_long_t InterlockedExchange(
    volatile win32_long_t *target, win32_long_t value);
KERNEL_WIN32_IMPORT win32_long_t InterlockedExchangeAdd(
    volatile win32_long_t *addend, win32_long_t value);
KERNEL_WIN32_IMPORT win32_long_t InterlockedCompareExchange(
    volatile win32_long_t *destination, win32_long_t exchange,
    win32_long_t comparand);
KERNEL_WIN32_IMPORT win32_long64_t InterlockedIncrement64(
    volatile win32_long64_t *addend);
KERNEL_WIN32_IMPORT win32_long64_t InterlockedDecrement64(
    volatile win32_long64_t *addend);
KERNEL_WIN32_IMPORT win32_long64_t InterlockedExchange64(
    volatile win32_long64_t *target, win32_long64_t value);
KERNEL_WIN32_IMPORT win32_long64_t InterlockedExchangeAdd64(
    volatile win32_long64_t *addend, win32_long64_t value);
KERNEL_WIN32_IMPORT win32_long64_t InterlockedCompareExchange64(
    volatile win32_long64_t *destination, win32_long64_t exchange,
    win32_long64_t comparand);
KERNEL_WIN32_IMPORT void *InterlockedExchangePointer(
    void *volatile *target, void *value);
KERNEL_WIN32_IMPORT void *InterlockedCompareExchangePointer(
    void *volatile *destination, void *exchange, void *comparand);
KERNEL_WIN32_IMPORT win32_dword_t GetTickCount(void);
KERNEL_WIN32_IMPORT win32_bool_t AreFileApisANSI(void);
KERNEL_WIN32_IMPORT win32_bool_t IsDebuggerPresent(void);
KERNEL_WIN32_IMPORT int32_t lstrlenA(const char *string);
KERNEL_WIN32_IMPORT int32_t lstrlenW(const uint16_t *string);
KERNEL_WIN32_IMPORT char *lstrcpyA(char *destination, const char *source);
KERNEL_WIN32_IMPORT uint16_t *lstrcpyW(uint16_t *destination,
                                        const uint16_t *source);
KERNEL_WIN32_IMPORT char *lstrcatA(char *destination, const char *source);
KERNEL_WIN32_IMPORT uint16_t *lstrcatW(uint16_t *destination,
                                        const uint16_t *source);
KERNEL_WIN32_IMPORT int32_t lstrcmpA(const char *left, const char *right);
KERNEL_WIN32_IMPORT int32_t lstrcmpW(const uint16_t *left,
                                      const uint16_t *right);
KERNEL_WIN32_IMPORT int32_t lstrcmpiA(const char *left, const char *right);
KERNEL_WIN32_IMPORT int32_t lstrcmpiW(const uint16_t *left,
                                       const uint16_t *right);
/* Code-page subset: CP_UTF8, and CP_ACP limited to 7-bit ASCII. */
KERNEL_WIN32_IMPORT int32_t MultiByteToWideChar(
    win32_dword_t code_page, win32_dword_t flags,
    const char *multi_byte, int32_t multi_byte_length,
    uint16_t *wide_char, int32_t wide_char_length);
KERNEL_WIN32_IMPORT int32_t WideCharToMultiByte(
    win32_dword_t code_page, win32_dword_t flags,
    const uint16_t *wide_char, int32_t wide_char_length,
    char *multi_byte, int32_t multi_byte_length,
    const char *default_char, win32_bool_t *used_default_char);
/* Opaque x64 CRITICAL_SECTION storage; callers provide at least this size. */
#define WIN32_CRITICAL_SECTION_SIZE 40U
KERNEL_WIN32_IMPORT void InitializeCriticalSection(void *critical_section);
KERNEL_WIN32_IMPORT win32_bool_t InitializeCriticalSectionAndSpinCount(
    void *critical_section, win32_dword_t spin_count);
KERNEL_WIN32_IMPORT win32_bool_t InitializeCriticalSectionEx(
    void *critical_section, win32_dword_t spin_count, win32_dword_t flags);
KERNEL_WIN32_IMPORT win32_dword_t SetCriticalSectionSpinCount(
    void *critical_section, win32_dword_t spin_count);
KERNEL_WIN32_IMPORT void EnterCriticalSection(void *critical_section);
KERNEL_WIN32_IMPORT win32_bool_t TryEnterCriticalSection(void *critical_section);
KERNEL_WIN32_IMPORT void LeaveCriticalSection(void *critical_section);
KERNEL_WIN32_IMPORT void DeleteCriticalSection(void *critical_section);
/* Process-wide TLS shim; per-thread isolation requires Win32 thread support. */
KERNEL_WIN32_IMPORT win32_dword_t TlsAlloc(void);
KERNEL_WIN32_IMPORT win32_bool_t TlsFree(win32_dword_t index);
KERNEL_WIN32_IMPORT void *TlsGetValue(win32_dword_t index);
KERNEL_WIN32_IMPORT win32_bool_t TlsSetValue(win32_dword_t index, void *value);
/* Stores the filter for future exception dispatch; no exception delivery yet. */
KERNEL_WIN32_IMPORT void *SetUnhandledExceptionFilter(void *filter);
/* x86-64 page-table-backed memory query/protection. VirtualQuery requires a
 * full 48-byte MEMORY_BASIC_INFORMATION buffer. */
KERNEL_WIN32_IMPORT win32_size_t VirtualQuery(
    const void *address, win32_memory_basic_information_t *buffer,
    win32_size_t length);
KERNEL_WIN32_IMPORT win32_bool_t VirtualProtect(
    void *address, win32_size_t size, win32_dword_t new_protect,
    win32_dword_t *old_protect);
/* Bounded x86-64 VirtualAlloc/VirtualFree: reserve+commit allocations can be
 * released as a whole; reserve-only and decommit operations are unsupported. */
KERNEL_WIN32_IMPORT void *VirtualAlloc(
    void *address, win32_size_t size, win32_dword_t allocation_type,
    win32_dword_t protect);
KERNEL_WIN32_IMPORT win32_bool_t VirtualFree(
    void *address, win32_size_t size, win32_dword_t free_type);

#undef KERNEL_WIN32_IMPORT
#endif
