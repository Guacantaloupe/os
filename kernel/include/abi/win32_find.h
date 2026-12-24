#ifndef KERNEL_ABI_WIN32_FIND_H
#define KERNEL_ABI_WIN32_FIND_H

#include <stdint.h>

#include "win32_time.h"

#ifndef WIN32_FILE_ATTRIBUTE_READONLY
#define WIN32_FILE_ATTRIBUTE_READONLY 0x1U
#endif
#ifndef WIN32_FILE_ATTRIBUTE_NORMAL
#define WIN32_FILE_ATTRIBUTE_NORMAL 0x80U
#endif
#ifndef WIN32_FILE_ATTRIBUTE_DIRECTORY
#define WIN32_FILE_ATTRIBUTE_DIRECTORY 0x10U
#endif

/* Bounded search-handle table in the x86-64 kernel32 shim. */
#define WIN32_FIND_SEARCH_LIMIT 8U
#define WIN32_FIND_ENTRY_NAME_MAX 256U

/* Kernel32 -> kernel directory-enumeration record.  The path is provided by
 * the shim as an absolute ASCII UTF-16 string and the returned name is UTF-8. */
typedef struct {
    uint64_t size;
    uint32_t attributes;
    uint32_t name_length;
    char name[WIN32_FIND_ENTRY_NAME_MAX];
    win32_file_time_t ftCreationTime;
    win32_file_time_t ftLastAccessTime;
    win32_file_time_t ftLastWriteTime;
} win32_find_entry_t;

/* AMD64 WIN32_FIND_DATAW layout (592 bytes). */
typedef struct {
    uint32_t dwFileAttributes;
    win32_file_time_t ftCreationTime;
    win32_file_time_t ftLastAccessTime;
    win32_file_time_t ftLastWriteTime;
    uint32_t nFileSizeHigh;
    uint32_t nFileSizeLow;
    uint32_t dwReserved0;
    uint32_t dwReserved1;
    uint16_t cFileName[260];
    uint16_t cAlternateFileName[14];
} win32_find_data_w_t;

/* AMD64 WIN32_FIND_DATAA layout (320 bytes with trailing padding). */
typedef struct {
    uint32_t dwFileAttributes;
    win32_file_time_t ftCreationTime;
    win32_file_time_t ftLastAccessTime;
    win32_file_time_t ftLastWriteTime;
    uint32_t nFileSizeHigh;
    uint32_t nFileSizeLow;
    uint32_t dwReserved0;
    uint32_t dwReserved1;
    char cFileName[260];
    char cAlternateFileName[14];
} win32_find_data_a_t;

/* AMD64 WIN32_FILE_ATTRIBUTE_DATA layout (36 bytes). */
typedef struct {
    uint32_t dwFileAttributes;
    win32_file_time_t ftCreationTime;
    win32_file_time_t ftLastAccessTime;
    win32_file_time_t ftLastWriteTime;
    uint32_t nFileSizeHigh;
    uint32_t nFileSizeLow;
} win32_file_attribute_data_t;

/* AMD64 BY_HANDLE_FILE_INFORMATION layout (52 bytes). */
typedef struct {
    uint32_t dwFileAttributes;
    win32_file_time_t ftCreationTime;
    win32_file_time_t ftLastAccessTime;
    win32_file_time_t ftLastWriteTime;
    uint32_t dwVolumeSerialNumber;
    uint32_t nFileSizeHigh;
    uint32_t nFileSizeLow;
    uint32_t nNumberOfLinks;
    uint32_t nFileIndexHigh;
    uint32_t nFileIndexLow;
} win32_file_information_t;

#define WIN32_FILE_INFORMATION_SIZE 52U

/* AMD64 GetFileInformationByHandleEx classes/layouts. */
#define WIN32_FILE_BASIC_INFO 0U
#define WIN32_FILE_STANDARD_INFO 1U
#define WIN32_FILE_NAME_INFO 2U
#define WIN32_FILE_ATTRIBUTE_TAG_INFO 9U
#define WIN32_FILE_ID_INFO 18U

typedef struct {
    int64_t CreationTime;
    int64_t LastAccessTime;
    int64_t LastWriteTime;
    int64_t ChangeTime;
    uint32_t FileAttributes;
    uint32_t Reserved;
} win32_file_basic_info_t;

typedef struct {
    uint64_t AllocationSize;
    uint64_t EndOfFile;
    uint32_t NumberOfLinks;
    uint8_t DeletePending;
    uint8_t Directory;
    uint16_t Reserved;
} win32_file_standard_info_t;

typedef struct {
    uint64_t VolumeSerialNumber;
    uint8_t FileId[16];
} win32_file_id_info_t;

typedef struct {
    uint32_t FileAttributes;
    uint32_t ReparseTag;
} win32_file_attribute_tag_info_t;

#define WIN32_FILE_EX_INFO_STANDARD 0U
#define WIN32_FILE_EX_INFO_MAX 1U

#define WIN32_FIND_EX_INFO_STANDARD 0U
#define WIN32_FIND_EX_INFO_BASIC 1U
#define WIN32_FIND_EX_SEARCH_NAME_MATCH 0U
#define WIN32_FIND_EX_SEARCH_LIMIT_TO_DIRECTORIES 1U
#define WIN32_FIND_EX_SEARCH_LIMIT_TO_DEVICES 2U
#define WIN32_FIND_EX_FLAG_CASE_SENSITIVE 1U
#define WIN32_FIND_EX_FLAG_LARGE_FETCH 2U
#define WIN32_FIND_EX_FLAG_ON_DISK 4U

#endif
