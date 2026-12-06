#ifndef KERNEL_ABI_SYSCALL_H
#define KERNEL_ABI_SYSCALL_H

#include <stdint.h>
#include "ipc.h"
#include "irq.h"
#include <abi/syscall_numbers.h>

/* Stable syscall numbers shared by the kernel and freestanding user programs.
 * Syscall number is in rax (x86-64) or x8 (AArch64); up to six arguments use
 * rdi/rsi/rdx/r10/r8/r9 or x0..x5, respectively. */
enum {
    SYS_DEBUG_LOG = 0,
    SYS_YIELD = 1,
    SYS_EP_SEND = 2,
    SYS_EP_RECV = 3,
    SYS_DEBUG_U64 = 4,
    SYS_THREAD_EXIT = 5,
    SYS_MEMOBJ_CREATE = 6,
    SYS_MEMOBJ_MAP = 7,
    SYS_IRQ_BIND = 8,
    SYS_IRQ_ACK = 9,
    SYS_EP_CALL = 10,
    SYS_EP_REPLY = 11,
    SYS_CAP_REVOKE = 12,
    SYS_DMA_MAP = 13,
    SYS_DMA_UNMAP = 14,
    SYS_DRIVER_RESTART = 15,
    SYS_CLOCK_TICKS = 16,
    SYS_MEMOBJ_UNMAP = 17,
    SYS_MMIO_MAP = 18,
    SYS_MMIO_UNMAP = 19,
    SYS_DEVICE_BUS_MASTER = 20,
    SYS_DRIVER_RESTART_IRQ = 21,
    SYS_ADDRSPACE_CREATE = 22,
    SYS_ADDRSPACE_MAP = 23,
    SYS_ADDRSPACE_UNMAP = 24,
    SYS_THREAD_CREATE = 25,
    SYS_THREAD_CAP_TRANSFER = 26,
    SYS_THREAD_START = 27,
    SYS_THREAD_STOP = 28,
    SYS_THREAD_IO_GRANT = 29,
    SYS_ABI_INFO = 30,
    SYS_ADDRSPACE_SELF = 31,
    SYS_THREAD_EXIT_SELF = OS_ABI_SYS_THREAD_EXIT_SELF,
    /* SYS_THREAD_EXIT_GROUP(status): terminate the caller's user group and
     * retain the signed 32-bit status for the App Manager. */
    SYS_THREAD_EXIT_GROUP = OS_ABI_SYS_THREAD_EXIT_GROUP,
    SYS_THREAD_WAIT_QUIESCED = 33,
    SYS_DEVICE_INFO = 34,
    /* SYS_IRQ_MSI(device_cap, mode) returns a Device-derived IRQ capability.
     * Modes: 0 auto (MSI-X preferred), 1 MSI, 2 MSI-X. Bind/ack as for INTx. */
    SYS_IRQ_MSI = 35,
    /* SYS_MEMOBJ_CREATE_ALIGNED(broker_cap, pages, alignment_pages). */
    SYS_MEMOBJ_CREATE_ALIGNED = 36,
    /* SYS_DMA_MAP_AUTO(device, memobj, offset_pages, pages, permissions,
     * address_bits) returns a kernel-selected IOVA or UINT64_MAX. */
    SYS_DMA_MAP_AUTO = 37,
    /* SYS_DEVICE_PCI_CONFIG_READ(device, offset, width, value_ptr). */
    SYS_DEVICE_PCI_CONFIG_READ = 38,
    /* Copy a read-capable MemoryObject into an immutable block snapshot:
     * (block_snapshot_cap, memobj_cap, sector_size, sector_count). */
    SYS_BLOCK_REGISTER_MEMOBJ = 39,
    /* Register a persistent endpoint-backed block service:
     * (block_authority_cap, endpoint_cap, sector_size, sector_count). */
    SYS_BLOCK_REGISTER_ENDPOINT = 40,
    /* Nonblocking endpoint receive: returns 0 with a message, -2 if empty. */
    SYS_EP_TRY_RECV = 41,
    /* Win64 personality: standard pseudo-handle and bounded console write. */
    SYS_WIN32_GET_STD_HANDLE = 42,
    SYS_WIN32_WRITE_FILE = 43,
    SYS_WIN32_EXIT_PROCESS = 44,
    SYS_WIN32_GET_LAST_ERROR = 45,
    SYS_WIN32_SET_LAST_ERROR = 46,
    SYS_WIN32_GET_CURRENT_THREAD_ID = 47,
    SYS_WIN32_GET_CURRENT_PROCESS_ID = 48,
    SYS_WIN32_GET_FILE_ATTRIBUTES_W = 49,
    SYS_WIN32_CREATE_FILE_W = 50,
    SYS_WIN32_READ_FILE = 51,
    SYS_WIN32_CLOSE_HANDLE = 52,
    SYS_DISPLAY_INFO = 53,
    SYS_WIN32_GET_FILE_SIZE_EX = 54,
    SYS_WIN32_SET_FILE_POINTER_EX = 55,
    SYS_WIN32_GET_FILE_TYPE = 56,
    SYS_WIN32_SLEEP = 57,
    SYS_WIN32_GET_TICK_COUNT64 = 58,
    SYS_WIN32_DELETE_FILE_W = 59,
    SYS_WIN32_MOVE_FILE_W = 60,
    /* Update only PCI Command Memory Space Enable and INTx Disable bits. */
    SYS_DEVICE_PCI_COMMAND_UPDATE = 61,
    /* SYS_DMA_MAP_AUTO_ALIGNED(..., permissions, packed_options) returns an
     * aligned IOVA. packed_options: address_bits[7:0], alignment_log2[11:8]. */
    SYS_DMA_MAP_AUTO_ALIGNED = 62,
    /* Create a private rendezvous endpoint and return a grantable capability. */
    SYS_EP_CREATE = 63,
    /* SYS_MEMOBJ_GET_PAGES(memobj_cap) returns the authorized object's size. */
    SYS_MEMOBJ_GET_PAGES = 64,
    /* Mask an acknowledged IRQ and detach its capability from the endpoint. */
    SYS_IRQ_UNBIND = 65,
    /* SYS_DRIVER_STOP(manager_cap, manifest_id). */
    SYS_DRIVER_STOP = 66,
    /* SYS_DRIVER_START(manager_cap, manifest_id). */
    SYS_DRIVER_START = 67,
    /* SYS_DRIVER_ENUM(manager_cap, index, writable_entry_info_ptr). */
    SYS_DRIVER_ENUM = 68,
    /* Busy-wait for a short, bounded interval; maximum is 100 microseconds. */
    SYS_CLOCK_STALL_US = 69,
    /* Copy a UTC-like realtime clock value to a writable user buffer. */
    SYS_CLOCK_GET_REALTIME = 70,
    /* SYS_INPUT_INJECT(device_cap, event_array, event_count) is reserved for
     * explicitly authorized physical input controllers. */
    SYS_INPUT_INJECT = 71,
    /* Synchronize a bounded byte range in a live Device DMA mapping:
     * (device_cap, mapping_iova, byte_offset, byte_length, before_device). */
    SYS_DMA_SYNC = 72,
    /* Return the stable ID of the calling thread. */
    SYS_THREAD_ID_SELF = 73,
    /* Revoke a MemoryObject capability owned by a live same-group thread:
     * (owner_thread_id, object_handle, rights). */
    SYS_GROUP_MEMOBJ_REVOKE = 74,
    /* RPC using only CAP_WRITE on the caller's request endpoint. */
    SYS_EP_CALL_WRITE = 76,
};

#define KERNEL_CLOCK_STALL_MAX_US 100U
#define KERNEL_CLOCK_TICK_HZ 100U
#define KERNEL_CLOCK_TICK_INCREMENT_100NS \
    (10000000U / KERNEL_CLOCK_TICK_HZ)
#define KERNEL_CLOCK_TICK_INCREMENT_NS \
    (1000000000U / KERNEL_CLOCK_TICK_HZ)

/* SYS_ABI_INFO(buffer, capacity) writes this versioned prefix and returns the
 * full structure size. New kernels may append fields; older callers can pass
 * a smaller capacity and inspect the returned size. */
#define KERNEL_ABI_MAJOR 1U
#define KERNEL_ABI_MINOR 35U

enum {
    KERNEL_ABI_ARCH_X86_64 = 1,
    KERNEL_ABI_ARCH_AARCH64 = 2,
};

enum {
    KERNEL_ABI_FEATURE_CAPABILITIES = 1ULL << 0,
    KERNEL_ABI_FEATURE_ADDRSPACES = 1ULL << 1,
    KERNEL_ABI_FEATURE_THREAD_GROUPS = 1ULL << 2,
    KERNEL_ABI_FEATURE_DRIVER_MANIFESTS = 1ULL << 3,
    KERNEL_ABI_FEATURE_INTERRUPT_ENDPOINTS = 1ULL << 4,
    KERNEL_ABI_FEATURE_X86_PORT_IO = 1ULL << 5,
    KERNEL_ABI_FEATURE_PCI_DEVICE_INFO = 1ULL << 6,
    KERNEL_ABI_FEATURE_PCI_MSI = 1ULL << 7,
    KERNEL_ABI_FEATURE_PCI_MESSAGE_INTERRUPTS =
        KERNEL_ABI_FEATURE_PCI_MSI,
    KERNEL_ABI_FEATURE_ALIGNED_MEMOBJ = 1ULL << 8,
    KERNEL_ABI_FEATURE_X86_HUGE_MEMOBJ_MAP = 1ULL << 9,
    KERNEL_ABI_FEATURE_DMA_IOVA_ALLOCATOR = 1ULL << 10,
    KERNEL_ABI_FEATURE_PCI_CONFIG_READ = 1ULL << 11,
    KERNEL_ABI_FEATURE_BLOCK_MEMOBJ_SNAPSHOT = 1ULL << 12,
    KERNEL_ABI_FEATURE_BLOCK_ENDPOINT_SERVICE = 1ULL << 13,
    KERNEL_ABI_FEATURE_ENDPOINT_TRY_RECV = 1ULL << 14,
    KERNEL_ABI_FEATURE_WIN32_CONSOLE = 1ULL << 15,
    KERNEL_ABI_FEATURE_FRAMEBUFFER_MEMORYOBJECT = 1ULL << 16,
    KERNEL_ABI_FEATURE_WIN32_VFS_READ = 1ULL << 17,
    KERNEL_ABI_FEATURE_PCI_COMMAND_UPDATE = 1ULL << 18,
    KERNEL_ABI_FEATURE_DMA_IOVA_ALIGNMENT = 1ULL << 19,
    KERNEL_ABI_FEATURE_ENDPOINT_CREATE = 1ULL << 20,
    KERNEL_ABI_FEATURE_EXECUTABLE_MEMOBJ_MAP = 1ULL << 21,
    KERNEL_ABI_FEATURE_IPC_SENDER_GROUP = 1ULL << 22,
    KERNEL_ABI_FEATURE_MEMOBJ_GET_PAGES = 1ULL << 23,
    KERNEL_ABI_FEATURE_IRQ_UNBIND = 1ULL << 24,
    KERNEL_ABI_FEATURE_CLOCK_STALL_US = 1ULL << 25,
    KERNEL_ABI_FEATURE_CLOCK_REALTIME = 1ULL << 26,
    KERNEL_ABI_FEATURE_CAPABILITY_INPUT = 1ULL << 27,
    KERNEL_ABI_FEATURE_THREAD_ID_SELF = 1ULL << 28,
    KERNEL_ABI_FEATURE_GROUP_MEMOBJ_REVOKE = 1ULL << 29,
    /* SYS_THREAD_EXIT_GROUP reports the OS-native int32 main() status. */
    KERNEL_ABI_FEATURE_GROUP_EXIT = 1ULL << 30,
    KERNEL_ABI_FEATURE_ENDPOINT_CALL_WRITE = 1ULL << 31,
    KERNEL_ABI_FEATURE_PCI_DEVICE_SUBSYSTEM_IDS = 1ULL << 32,
};

typedef struct {
    uint32_t size;       /* Full structure size known by the kernel. */
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t architecture;
    uint32_t reserved;   /* Must be zero. */
    uint64_t features;   /* Compiled ABI features, not device availability. */
} kernel_abi_info_t;

typedef struct {
    int64_t tv_sec;
    int64_t tv_nsec;
} kernel_timespec64_t;

typedef struct {
    uint32_t size;
    uint32_t reserved;
    uint64_t width;
    uint64_t height;
    uint64_t pitch_bytes;
    uint64_t mapping_pages;
    uint64_t mapping_offset;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
} kernel_display_info_t;

_Static_assert(sizeof(kernel_abi_info_t) == 24,
               "kernel ABI info wire layout changed");
_Static_assert(sizeof(kernel_timespec64_t) == 16,
               "kernel timespec wire layout changed");

/* SYS_DEVICE_INFO(device_cap, buffer, capacity) returns the full structure
 * size when buffer is zero. Otherwise it copies at most capacity bytes,
 * writes the copied prefix size to the structure's size field, and returns
 * the copied byte count. PCI BARs were measured before driver start with
 * decode disabled, then cached; this query never probes or modifies live
 * device configuration. */
/* SYS_DEVICE_PCI_CONFIG_READ reads one 8/16/32-bit field from that assigned
 * device only. The separate command-update syscall changes only memory decode
 * and INTx-disable bits; arbitrary config writes/BDF enumeration stay denied. */
enum {
    KERNEL_DEVICE_BAR_PRESENT = 1U << 0,
    KERNEL_DEVICE_BAR_IO = 1U << 1,
    KERNEL_DEVICE_BAR_PREFETCHABLE = 1U << 2,
    KERNEL_DEVICE_BAR_64BIT = 1U << 3,
};

typedef struct {
    uint64_t base;
    uint64_t size;
    uint32_t flags;
    uint32_t reserved;
} kernel_device_bar_info_t;

_Static_assert(sizeof(kernel_device_bar_info_t) == 24,
               "kernel device BAR wire layout changed");

typedef struct {
    uint32_t size;
    uint32_t class_code; /* PCI base class, subclass, programming interface. */
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint8_t revision;
    uint8_t programming_interface;
    uint8_t subclass;
    uint8_t base_class;
    uint8_t header_type;
    uint32_t reserved;
    kernel_device_bar_info_t bars[6];
    /* Tail fields added in ABI 1.34. Older callers can pass the 168-byte
     * prefix and continue receiving a correctly sized prefix. */
    uint16_t subsystem_vendor_id;
    uint16_t subsystem_device_id;
    uint32_t reserved1;
} kernel_device_info_t;

_Static_assert(sizeof(kernel_device_info_t) == 176,
               "kernel device info wire layout changed");
#define KERNEL_DEVICE_INFO_LEGACY_SIZE 168U
_Static_assert(__builtin_offsetof(kernel_device_info_t, subsystem_vendor_id) ==
                   KERNEL_DEVICE_INFO_LEGACY_SIZE,
               "kernel device info legacy prefix changed");

/* MEMOBJ_MAP_HUGE requests x86-64 2 MiB leaves; the object and VA must be
 * aligned and sized in 2 MiB units. WRITE and EXEC are mutually exclusive. */
enum { MEMOBJ_MAP_WRITE = 1, MEMOBJ_MAP_HUGE = 2, MEMOBJ_MAP_EXEC = 4 };
enum { ADDRSPACE_MAP_WRITE = 1, ADDRSPACE_MAP_EXEC = 2,
       ADDRSPACE_MAP_HUGE = 4 };
enum { MMIO_MAP_WRITE = 1 };
enum { DMA_DEVICE_READ = 1, DMA_DEVICE_WRITE = 2 };
enum { DMA_SYNC_FOR_CPU = 0, DMA_SYNC_FOR_DEVICE = 1 };
#define KERNEL_DMA_SYNC_MAX_BYTES (1024U * 1024U)
/* SYS_DMA_MAP: device cap, MemoryObject cap, IOVA, object offset in pages,
 * page count, DMA_DEVICE_* permissions (six syscall arguments). */
/* SYS_DMA_MAP_AUTO: device cap, MemoryObject cap, object offset in pages,
 * page count, DMA_DEVICE_* permissions, DMA address width (32..48 bits).
 * Returns the IOVA directly or UINT64_MAX on failure. */
/* SYS_DMA_MAP_AUTO_ALIGNED has the same arguments; its final argument packs
 * address_bits in bits 0..7 and log2(alignment_pages) (0..9) in bits 8..11. */
enum {
    CAP_READ = 1,
    CAP_WRITE = 2,
    CAP_GRANT = 4,
    CAP_DMA = 8,
    CAP_INPUT = 16,
};
#define CAP_HANDLE_LIMIT 32U

/* Capability fields carried by ipc_msg_t and exposed to user programs. */
enum { IPC_CAP_PRESENT = 1, IPC_CAP_MOVE = 2 };

#if defined(__x86_64__)
static inline uint64_t syscall0(uint64_t number) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number)
                     : "rcx", "r11", "memory");
    return result;
}

static inline uint64_t syscall1(uint64_t number, uint64_t a1) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1)
                     : "rcx", "r11", "memory");
    return result;
}

static inline uint64_t syscall2(uint64_t number, uint64_t a1,
                                    uint64_t a2) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2)
                     : "rcx", "r11", "memory");
    return result;
}

static inline uint64_t syscall3(uint64_t number, uint64_t a1,
                                    uint64_t a2, uint64_t a3) {
    uint64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory");
    return result;
}

static inline uint64_t syscall4(uint64_t number, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4) {
    uint64_t result;
    register uint64_t r10 __asm__("r10") = a4;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
                     : "rcx", "r11", "memory");
    return result;
}

static inline uint64_t syscall5(uint64_t number, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    uint64_t result;
    register uint64_t r10 __asm__("r10") = a4;
    register uint64_t r8 __asm__("r8") = a5;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3),
                       "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return result;
}
static inline uint64_t syscall6(uint64_t number, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5,
                                uint64_t a6) {
    uint64_t result;
    register uint64_t r10 __asm__("r10") = a4;
    register uint64_t r8 __asm__("r8") = a5;
    register uint64_t r9 __asm__("r9") = a6;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return result;
}
#elif defined(__aarch64__)
/* SVC is a compiler-visible call boundary: the AArch64 caller-saved register
 * set may be changed by the kernel. Mark every argument/result register as
 * read-write and clobber the remaining caller-saved registers so values such
 * as global-address temporaries are not kept live across a syscall. */
#define OS_AARCH64_SYSCALL_CLOBBERS \
    "x6", "x7", "x9", "x10", "x11", "x12", "x13", "x14", \
    "x15", "x16", "x17", "memory", "cc"
static inline uint64_t syscall0(uint64_t number) {
    register uint64_t x0 __asm__("x0") = 0;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x8) :
                     : OS_AARCH64_SYSCALL_CLOBBERS);
    return x0;
}

static inline uint64_t syscall1(uint64_t number, uint64_t a1) {
    register uint64_t x0 __asm__("x0") = a1;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x8) :
                     : OS_AARCH64_SYSCALL_CLOBBERS);
    return x0;
}

static inline uint64_t syscall2(uint64_t number, uint64_t a1,
                                    uint64_t a2) {
    register uint64_t x0 __asm__("x0") = a1;
    register uint64_t x1 __asm__("x1") = a2;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x8) :
                     : OS_AARCH64_SYSCALL_CLOBBERS);
    return x0;
}

static inline uint64_t syscall3(uint64_t number, uint64_t a1,
                                    uint64_t a2, uint64_t a3) {
    register uint64_t x0 __asm__("x0") = a1;
    register uint64_t x1 __asm__("x1") = a2;
    register uint64_t x2 __asm__("x2") = a3;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x8) :
                     : OS_AARCH64_SYSCALL_CLOBBERS);
    return x0;
}

static inline uint64_t syscall4(uint64_t number, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4) {
    register uint64_t x0 __asm__("x0") = a1;
    register uint64_t x1 __asm__("x1") = a2;
    register uint64_t x2 __asm__("x2") = a3;
    register uint64_t x3 __asm__("x3") = a4;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2),
                     "+r"(x3), "+r"(x8) :
                     : OS_AARCH64_SYSCALL_CLOBBERS);
    return x0;
}

static inline uint64_t syscall5(uint64_t number, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    register uint64_t x0 __asm__("x0") = a1;
    register uint64_t x1 __asm__("x1") = a2;
    register uint64_t x2 __asm__("x2") = a3;
    register uint64_t x3 __asm__("x3") = a4;
    register uint64_t x4 __asm__("x4") = a5;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2),
                     "+r"(x3), "+r"(x4), "+r"(x8) :
                     : OS_AARCH64_SYSCALL_CLOBBERS);
    return x0;
}
static inline uint64_t syscall6(uint64_t number, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5,
                                uint64_t a6) {
    register uint64_t x0 __asm__("x0") = a1;
    register uint64_t x1 __asm__("x1") = a2;
    register uint64_t x2 __asm__("x2") = a3;
    register uint64_t x3 __asm__("x3") = a4;
    register uint64_t x4 __asm__("x4") = a5;
    register uint64_t x5 __asm__("x5") = a6;
    register uint64_t x8 __asm__("x8") = number;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2),
                     "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x8) :
                     : OS_AARCH64_SYSCALL_CLOBBERS);
    return x0;
}
#undef OS_AARCH64_SYSCALL_CLOBBERS
#else
#error "No syscall ABI wrappers for this architecture"
#endif

#endif
