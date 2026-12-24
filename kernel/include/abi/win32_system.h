#ifndef KERNEL_ABI_WIN32_SYSTEM_H
#define KERNEL_ABI_WIN32_SYSTEM_H

#include <stdint.h>

/* AMD64 SYSTEM_INFO layout (48 bytes).  dwOemId overlays the Windows union:
 * low 16 bits are wProcessorArchitecture, high 16 bits wReserved. */
typedef struct {
    uint32_t dwOemId;
    uint32_t dwPageSize;
    void *lpMinimumApplicationAddress;
    void *lpMaximumApplicationAddress;
    uint64_t dwActiveProcessorMask;
    uint32_t dwNumberOfProcessors;
    uint32_t dwProcessorType;
    uint32_t dwAllocationGranularity;
    uint16_t wProcessorLevel;
    uint16_t wProcessorRevision;
} win32_system_info_t;

#endif
