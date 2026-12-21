#ifndef DRIVER_COMPAT_WINDOWS_STORPORT_TOPOLOGY_H
#define DRIVER_COMPAT_WINDOWS_STORPORT_TOPOLOGY_H

#include <stddef.h>
#include <stdint.h>

/* The current scheduler exposes one processor group and one memory node. */
static inline int driver_compat_windows_storport_topology(
    uint32_t code, uint64_t cpu_info, uint64_t selector, uint32_t number,
    uint64_t value[2], size_t *size) {
    uint32_t count = (uint32_t)(cpu_info >> 32);
    uint32_t index = (uint32_t)cpu_info;
    uint64_t mask;
    if (!value || !size || !count || count > 64U || index >= count) return -1;
    if ((code == 19U && (uint16_t)selector != 0U) ||
        (code == 21U && (uint32_t)selector != 0U)) return -1;
    mask = count == 64U ? UINT64_MAX : (1ULL << count) - 1ULL;
    value[0] = 0U;
    value[1] = 0U;
    *size = 4U;
    switch (code) {
    case 17U: value[0] = (uint64_t)index << 16; break; /* PROCESSOR_NUMBER */
    case 18U: value[0] = 1U; *size = 2U; break;
    case 19U: value[0] = mask; *size = 8U; break; /* KAFFINITY */
    case 20U: value[0] = 1U; break;
    case 21U: value[0] = mask; *size = 16U; break; /* GROUP_AFFINITY */
    case 22U: break;
    case 56U:
        if ((number & 0xffffU) || ((number >> 16U) & 0xffU) >= count) return -1;
        value[0] = (number >> 16U) & 0xffU;
        break;
    case 94U: value[0] = count; break;
    default: return -1;
    }
    return 0;
}

#endif
