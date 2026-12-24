#ifndef KERNEL_ABI_WIN32_MEMORY_H
#define KERNEL_ABI_WIN32_MEMORY_H

#include <stddef.h>
#include <stdint.h>

/* Windows page protection and memory-state values used by VirtualQuery and
 * VirtualProtect. WIN32_PAGE_EXECUTE and the copy-on-write protections are
 * recognized values in Windows but are not represented by this subset. */
#define WIN32_PAGE_NOACCESS 0x00000001U
#define WIN32_PAGE_READONLY 0x00000002U
#define WIN32_PAGE_READWRITE 0x00000004U
#define WIN32_PAGE_WRITECOPY 0x00000008U
#define WIN32_PAGE_EXECUTE 0x00000010U
#define WIN32_PAGE_EXECUTE_READ 0x00000020U
#define WIN32_PAGE_EXECUTE_READWRITE 0x00000040U
#define WIN32_PAGE_EXECUTE_WRITECOPY 0x00000080U

#define WIN32_MEM_COMMIT 0x00001000U
#define WIN32_MEM_RESERVE 0x00002000U
#define WIN32_MEM_DECOMMIT 0x00004000U
#define WIN32_MEM_RELEASE 0x00008000U
#define WIN32_MEM_FREE 0x00010000U
#define WIN32_MEM_PRIVATE 0x00020000U
#define WIN32_MEM_MAPPED 0x00040000U
#define WIN32_MEM_IMAGE 0x01000000U

/* AMD64 winnt.h MEMORY_BASIC_INFORMATION: pointer-sized fields, a WORD
 * PartitionId, and explicit padding around the eight-byte RegionSize. */
typedef struct {
    void *base_address;
    void *allocation_base;
    uint32_t allocation_protect;
    uint16_t partition_id;
    uint16_t reserved0;
    uint64_t region_size;
    uint32_t state;
    uint32_t protect;
    uint32_t type;
    uint32_t reserved1;
} win32_memory_basic_information_t;

_Static_assert(sizeof(win32_memory_basic_information_t) == 48U,
               "Win32 AMD64 MEMORY_BASIC_INFORMATION size");
_Static_assert(offsetof(win32_memory_basic_information_t, partition_id) == 20U,
               "Win32 MEMORY_BASIC_INFORMATION PartitionId offset");
_Static_assert(offsetof(win32_memory_basic_information_t, region_size) == 24U,
               "Win32 MEMORY_BASIC_INFORMATION RegionSize offset");
_Static_assert(offsetof(win32_memory_basic_information_t, state) == 32U,
               "Win32 MEMORY_BASIC_INFORMATION State offset");
_Static_assert(offsetof(win32_memory_basic_information_t, protect) == 36U,
               "Win32 MEMORY_BASIC_INFORMATION Protect offset");
_Static_assert(offsetof(win32_memory_basic_information_t, type) == 40U,
               "Win32 MEMORY_BASIC_INFORMATION Type offset");

#endif
