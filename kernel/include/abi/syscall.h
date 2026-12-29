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
    SYS_WIN32_CREATE_DIRECTORY_W = 103,
    SYS_WIN32_REMOVE_DIRECTORY_W = 104,
    SYS_WIN32_GET_SYSTEM_TIME_AS_FILETIME = 105,
    /* Win32 VirtualQuery(address, writable MBI buffer, length). */
    SYS_WIN32_VIRTUAL_QUERY = 106,
    /* Win32 VirtualProtect(address, size, new protect, old protect ptr). */
    SYS_WIN32_VIRTUAL_PROTECT = 107,
    /* Win32 VirtualAlloc(hint, size, allocation_type, protect). */
    SYS_WIN32_VIRTUAL_ALLOC = 108,
    /* Win32 VirtualFree(address, actual_size, free_type); kernel32 tracks size. */
    SYS_WIN32_VIRTUAL_FREE = 109,
    /* Win32 directory enumeration: (wide directory path, entry index,
     * win32_find_entry_t buffer, buffer size); returns 1/0 or UINT64_MAX. */
    SYS_WIN32_ENUM_DIRECTORY_W = 110,
    /* Win32 volume space: (wide path, win32_disk_space_info_t buffer). */
    SYS_WIN32_GET_DISK_SPACE_W = 111,
    /* Win32 handle file information: (handle, win32_file_information_t buffer). */
    SYS_WIN32_GET_FILE_INFORMATION = 112,
    /* Win32 FlushFileBuffers(handle). */
    SYS_WIN32_FLUSH_FILE = 113,
    /* Win32 SetEndOfFile(handle), truncating at the current position. */
    SYS_WIN32_SET_END_OF_FILE = 114,
    /* Win32 handle path: (handle, buffer, capacity); returns path length. */
    SYS_WIN32_GET_FILE_PATH = 115,
    /* Win32 SetFileAttributesW(wide path, attributes). */
    SYS_WIN32_SET_FILE_ATTRIBUTES_W = 116,
    /* Win32 SetFileTime(handle, optional creation/access/write FILETIMEs). */
    SYS_WIN32_SET_FILE_TIME = 117,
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
    /* Kernel-mediated masked FORCEWAKE write for the exact Intel A7A8 GT
     * service: (device_cap, one_allowed_bit, value_subset_of_bit). */
    SYS_I915_FORCEWAKE_UPDATE = 77,
    /* SYS_FIRMWARE_BLOB_INFO(firmware_cap, writable_info_ptr, capacity). */
    SYS_FIRMWARE_BLOB_INFO = 78,
    /* Irreversibly disable CPU/device writes to a broker-backed MemoryObject:
     * (memobj_cap). Requires an active DMA lease owned by the caller's group
     * and no current writable CPU or device mapping. */
    SYS_MEMOBJ_SEAL_WRITES = 79,
    /* Read-only, fail-closed Intel ADLP GuC profile/geometry plan (no PTE
     * binding or upload):
     * (device_cap, staged_memobj_cap, output_ptr, output_capacity). */
    SYS_I915_GUC_PLAN = 80,
    /* Confirm that a live IOMMU mapping for the exact device maps the named
     * MemoryObject read-only over the exact IOVA/page range:
     * (device_cap, memobj_cap, iova, pages, permissions). */
    SYS_DEVICE_DMA_VERIFY = 81,
    /* Read one exact Navi 31 PSP mailbox/status dword through the kernel's
     * narrow BAR5 allowlist: (device_cap, selector, value_ptr). */
    SYS_AMD_PSP_MAILBOX_READ = 82,
    /* Return only the derived SEC2 ucode fuse version for the exact AD107
     * device: (device_cap, ucode_id 1..16, value_ptr). The kernel reads one
     * pinned BAR0 dword and converts it exactly as NVIDIA's GA100 HAL does.
     * After exact BAR0/MSI-X bounds checks and a Bus Master check, the kernel
     * may set only Memory Space Enable if it is clear; the caller does not
     * need CAP_WRITE and receives no PCI-write or MMIO API. */
    SYS_DEVICE_SEC2_UCODE_FUSE_VERSION = 83,
    /* Copy the exact AD107 WPR hardware observation into a versioned
     * structure: (device_cap, writable_state_ptr, capacity). The kernel reads
     * only pinned BAR0 registers for usable FB size and display/VGA workspace.
     * AD107's pinned RM HAL reports the MMU-lock query complete but absent,
     * without reading the GA100 lock registers. The kernel may enable PCI MSE
     * only; it never enables BME, writes GPU registers, or starts DMA. */
    SYS_DEVICE_NVIDIA_WPR_HW_STATE = 84,
    /* Read-only AMD Navi 31 runtime observation. Requires an exact live
     * sealed read-only DMA lease; may read the two fixed BAR5 identification
     * registers when MSE is already on and BME is off. GMC/GART geometry stays
     * blocked because this kernel has no GMC/GART owner:
     * (device_cap, memobj_cap, iova, pages, output_ptr, output_capacity). */
    SYS_AMD_GART_GEOMETRY = 86,
    /* Read decoded GuC/WOPCM state for the exact Intel A7A8 function. Requires
     * its sealed read-only staging DMA lease; the kernel takes and releases
     * only the Gen12 GT forcewake request and never starts DMA:
     * (device_cap, staged_memobj_cap, output_ptr, output_capacity). */
    SYS_I915_GUC_HW_STATE = 85,
    /* Read-only scan and persistent software reservation of an exact live
     * all-zero 84-page ADLP GGTT range:
     * (device_cap, staged_memobj_cap, output_ptr, output_capacity). */
    SYS_I915_GUC_GGTT_SCAN_RESERVE = 87,
    /* Read the fixed Navi 31 IP Discovery TMR from VRAM through the bounded
     * BAR5 MM_INDEX aperture. Requires an exact sealed read-only DMA lease;
     * the kernel writes only MM_INDEX/MM_INDEX_HI selectors and never enables
     * BME or writes MM_DATA:
     * (device_cap, memobj_cap, iova, pages, output_ptr, output_capacity). */
    SYS_AMD_IP_DISCOVERY_TMR_READ = 88,
    /* Reversibly install or remove the exact 84 reserved ADLP GuC GGTT PTEs:
     * (device_cap, staged_memobj_cap, reservation_cookie, action,
     *  output_ptr, output_capacity). The kernel revalidates the exact PCI
     * profile, live sealed read-only DMA lease, and per-device zero-range
     * reservation. It writes only those 84 PTEs and the upstream Gen12 GuC
     * TLB invalidation register. Bus Master stays off; GuC is not uploaded,
     * started, reset, or commanded. */
    SYS_I915_GUC_GGTT_PTE_UPDATE = 89,
    /* SYS_RANDOM_BYTES(output, length<=256) fills a user buffer from the
     * kernel CSPRNG and returns the number of bytes written. */
    SYS_RANDOM_BYTES = 90,
    /* SYS_DEVICE_PCI_MWI_UPDATE(device_cap, enable) updates the assigned
     * conventional PCI device's Cache Line Size when enabling MWI, then
     * changes only PCI Command Memory Write and Invalidate bit 4. */
    SYS_DEVICE_PCI_MWI_UPDATE = 91,
    /* SYS_DEVICE_PCIX_MMRBC_UPDATE(device_cap, requested_bytes): zero queries;
     * nonzero accepts only 512, 1024, 2048, or 4096. */
    SYS_DEVICE_PCIX_MMRBC_UPDATE = 92,
    /* Legacy netif binding: (device_cap, endpoint_cap, user_mac_ptr[6]). */
    SYS_NETDEV_REGISTER_ENDPOINT = 93,
    /* Tear down the calling group's endpoint binding for a Device cap. */
    SYS_NETDEV_UNREGISTER_ENDPOINT = 94,
    /* Copy the next queued Ethernet frame to user memory and lease it to this
     * thread until TX_ACK: (device_cap, endpoint_cap, frame_ptr, capacity,
     * sequence_ptr). */
    SYS_NETDEV_TX_DEQUEUE = 95,
    /* Release a successfully handled dequeue lease:
     * (device_cap, endpoint_cap, sequence). */
    SYS_NETDEV_TX_ACK = 96,
    /* Submit one received Ethernet frame to the bound lwIP netif:
     * (device_cap, endpoint_cap, user_frame_ptr, frame_length). */
    SYS_NETDEV_RX_SUBMIT = 97,
    /* Block the calling native Ring 3 thread for a bounded number of kernel
     * timer ticks; zero yields. Linux/Windows personalities use their own
     * sleep ABI instead. */
    SYS_SLEEP_TICKS = 98,
    /* Set the link-layer state of the calling group's bound endpoint:
     * (device_cap, endpoint_cap, link_up). */
    SYS_NETDEV_SET_LINK_STATE = 99,
    /* Bind a PCI Ethernet Device to data + manifest-private control endpoints:
     * (device_cap, data_ep_cap, control_ep_cap, guest_netdev_identity,
     * user_mac_ptr[6]). Control endpoint must declare NETDEV_CONTROL. */
    SYS_NETDEV_REGISTER_ENDPOINT_V2 = 100,
    /* Return (online CPU count << 32) | current CPU index, or UINT64_MAX. */
    SYS_CPU_INFO = 101,
    /* SYS_IRQ_MSI_INFO(owned_irq_cap, output_ptr, output_capacity). */
    SYS_IRQ_MSI_INFO = 102,
};

#define KERNEL_CLOCK_STALL_MAX_US 100U
#define KERNEL_CLOCK_TICK_HZ 100U
#define KERNEL_SLEEP_TICKS_MAX (60U * KERNEL_CLOCK_TICK_HZ)
#define KERNEL_CLOCK_TICK_INCREMENT_100NS \
    (10000000U / KERNEL_CLOCK_TICK_HZ)
#define KERNEL_CLOCK_TICK_INCREMENT_NS \
    (1000000000U / KERNEL_CLOCK_TICK_HZ)

/* SYS_ABI_INFO(buffer, capacity) writes this versioned prefix and returns the
 * full structure size. New kernels may append fields; older callers can pass
 * a smaller capacity and inspect the returned size. */
#define KERNEL_ABI_MAJOR 1U
#define KERNEL_ABI_MINOR 60U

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
    KERNEL_ABI_FEATURE_FIRMWARE_BLOB_METADATA = 1ULL << 33,
    KERNEL_ABI_FEATURE_MEMOBJ_WRITE_SEAL = 1ULL << 34,
    /* PCI CAP_READ|CAP_DMA can map device-read-only DMA. Device writes,
     * PCI writes and Bus Master enable still require CAP_WRITE. */
    KERNEL_ABI_FEATURE_READ_ONLY_DEVICE_DMA = 1ULL << 35,
    KERNEL_ABI_FEATURE_I915_GUC_PLAN = 1ULL << 36,
    /* SYS_DEVICE_DMA_VERIFY can prove an exact live read-only lease. */
    KERNEL_ABI_FEATURE_DEVICE_DMA_VERIFY = 1ULL << 37,
    /* SYS_AMD_PSP_MAILBOX_READ exposes only the exact Navi 31 PSP status
     * dwords; it has no MMIO write or Bus Master authority. */
    KERNEL_ABI_FEATURE_AMD_PSP_MAILBOX_READ = 1ULL << 38,
    /* SYS_DEVICE_SEC2_UCODE_FUSE_VERSION derives only the exact AD107 SEC2
     * ucode fuse version; it exposes no raw MMIO and no caller write authority.
     * The kernel may set only MSE inside the exact accessor if needed. */
    KERNEL_ABI_FEATURE_SEC2_UCODE_FUSE_VERSION = 1ULL << 39,
    KERNEL_ABI_FEATURE_NVIDIA_WPR_HW_STATE = 1ULL << 40,
    /* Exact Navi 31 query validates the live DMA lease and may read two fixed
     * BAR5 identification registers; GMC/GART fields remain blocked until the
     * kernel owns and initializes that hardware. */
    KERNEL_ABI_FEATURE_AMD_GART_GEOMETRY = 1ULL << 42,
    /* SYS_I915_GUC_HW_STATE reports decoded GuC/WOPCM state after a bounded,
     * kernel-owned GT forcewake interval; it does not authorize upload. */
    KERNEL_ABI_FEATURE_I915_GUC_HW_STATE = 1ULL << 41,
    /* SYS_I915_GUC_GGTT_SCAN_RESERVE observes zero PTEs through a supervisor
     * read-only GSM mapping and records a software-only reservation. */
    KERNEL_ABI_FEATURE_I915_GUC_GGTT_SCAN_RESERVE = 1ULL << 43,
    /* SYS_AMD_IP_DISCOVERY_TMR_READ returns the validated fixed 10 KiB Navi 31
     * table after a kernel-owned MM_INDEX read under a sealed read-only lease. */
    KERNEL_ABI_FEATURE_AMD_IP_DISCOVERY_TMR_READ = 1ULL << 44,
    /* SYS_I915_GUC_GGTT_PTE_UPDATE installs/removes only the exact reserved
     * 84 ADLP GuC stage PTEs and performs the Gen12 GuC TLB invalidation. */
    KERNEL_ABI_FEATURE_I915_GUC_GGTT_PTE_UPDATE = 1ULL << 45,
    KERNEL_ABI_FEATURE_CSPRNG = 1ULL << 46,
    /* SYS_DEVICE_PCI_MWI_UPDATE may set the Cache Line Size byte when
     * enabling, and changes only Command bit 4; it cannot enable bus master. */
    KERNEL_ABI_FEATURE_PCI_MWI_UPDATE = 1ULL << 47,
    /* Capability-scoped PCI-X maximum memory-read count query/reduction. */
    KERNEL_ABI_FEATURE_PCIX_MMRBC_UPDATE = 1ULL << 48,
    /* Manifest capability-bound lifetime-managed netdev IPC endpoint. */
    KERNEL_ABI_FEATURE_NETDEV_ENDPOINT_BINDING = 1ULL << 49,
    /* Bounded packet-copy TX queue with per-thread dequeue lease and ACK. */
    KERNEL_ABI_FEATURE_NETDEV_TX_QUEUE = 1ULL << 50,
    /* Bounded capability-scoped RX frame copy into a registered lwIP netif. */
    KERNEL_ABI_FEATURE_NETDEV_RX_SUBMIT = 1ULL << 51,
    KERNEL_ABI_FEATURE_NETDEV_LINK_STATE = 1ULL << 52,
    KERNEL_ABI_FEATURE_CPU_INFO = 1ULL << 53,
    KERNEL_ABI_FEATURE_IRQ_MSI_INFO = 1ULL << 54,
    /* DMA_DEVICE_SHARED accepts concurrent owner-group CPU and device
     * mappings. Reported only on architectures whose device DMA is coherent. */
    KERNEL_ABI_FEATURE_DMA_SHARED_MAPPING = 1ULL << 55,
    /* Native capability handles: CAP_HANDLE_LIMIT is 2048, not 32. */
    KERNEL_ABI_FEATURE_LARGER_CAP_TABLE = 1ULL << 56,
};

/* SYS_AMD_PSP_MAILBOX_READ selectors. The kernel translates each selector to
 * the pinned MP0 SMN C2PMSG dword in BAR5; callers cannot name an arbitrary
 * register or offset. */
enum {
    KERNEL_AMD_PSP_MAILBOX_C2PMSG_35 = 0,
    KERNEL_AMD_PSP_MAILBOX_C2PMSG_36 = 1,
    KERNEL_AMD_PSP_MAILBOX_C2PMSG_58 = 2,
    KERNEL_AMD_PSP_MAILBOX_C2PMSG_81 = 3,
};

enum {
    KERNEL_AMD_GART_QUERY_READY = 0U,
    KERNEL_AMD_GART_QUERY_BLOCKED = 1U,
    KERNEL_AMD_GART_VALID_EXACT_DEVICE = 1U << 0,
    KERNEL_AMD_GART_VALID_LIVE_SEALED_READ_LEASE = 1U << 1,
    KERNEL_AMD_GART_VALID_PCI_COMMAND = 1U << 2,
    KERNEL_AMD_GART_VALID_BME_OFF = 1U << 3,
    KERNEL_AMD_GART_VALID_IP_DISCOVERY_VERSION = 1U << 4,
    KERNEL_AMD_GART_VALID_RCC_CONFIG_MEMSIZE = 1U << 5,
    KERNEL_AMD_GART_VALID_GC_IP_REVISION = 1U << 6,
    KERNEL_AMD_GART_VALID_GART_APERTURE = 1U << 7,
    KERNEL_AMD_GART_VALID_MC_FRAMEBUFFER_RANGE = 1U << 8,
    KERNEL_AMD_GART_VALID_GART_RANGE_RESERVATION = 1U << 9,
    KERNEL_AMD_GART_VALID_CACHE_POLICY = 1U << 10,
    KERNEL_AMD_GART_BLOCKED_NO_KERNEL_GMC_OWNER = 1U << 0,
    KERNEL_AMD_GART_BLOCKED_NO_GC_IP_DISCOVERY = 1U << 1,
    KERNEL_AMD_GART_BLOCKED_NO_LIVE_APERTURE = 1U << 2,
    KERNEL_AMD_GART_BLOCKED_NO_GART_TABLE_OWNER = 1U << 3,
    KERNEL_AMD_GART_BLOCKED_NO_CACHE_POLICY = 1U << 4,
    KERNEL_AMD_GART_BLOCKED_NO_ENABLE_OR_FLUSH_PATH = 1U << 5,
    KERNEL_AMD_GART_BLOCKED_BME_NOT_OFF = 1U << 6,
    KERNEL_AMD_GART_BLOCKED_MSE_NOT_ON = 1U << 7,
    KERNEL_AMD_GART_BLOCKED_BAR5_UNAVAILABLE = 1U << 8,
    KERNEL_AMD_GART_BLOCKED_MSIX_OVERLAP = 1U << 9,
    KERNEL_AMD_GART_BLOCKED_MMIO_READ_FAILED = 1U << 10,
    KERNEL_AMD_GART_CACHE_UNKNOWN = 0U,
};

/* SYS_AMD_GART_GEOMETRY returns this typed, fail-closed snapshot. A zero
 * geometry field without its valid_fields bit is unknown, not a default. It
 * may read only BAR5+0x5A800 (IP discovery protocol version) and BAR5+0x378C
 * (RCC memory-size register), after fixed-range/MSI-X checks and only when
 * MSE is already on and BME is off. GC IP topology, GART and cache fields stay
 * unknown until a kernel owner can prove them. */
typedef struct {
    uint32_t size;
    uint32_t version;
    uint32_t status;
    uint32_t blockers;
    uint32_t valid_fields;
    uint32_t bar_mmio_reads;
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t pci_command;
    uint32_t gc_ip_major;
    uint32_t gc_ip_minor;
    uint32_t gc_ip_revision;
    uint32_t cache_policy;
    uint64_t gart_gpu_va_base;
    uint64_t gart_aperture_bytes;
    uint64_t lease_iova;
    uint64_t lease_pages;
    uint32_t reserved[2];
    uint32_t ip_discovery_version;
    uint32_t rcc_config_memsize;
    uint64_t mc_address_mask;
    uint64_t framebuffer_start;
    uint64_t framebuffer_end;
    uint64_t gart_reserved_offset;
} kernel_amd_gart_geometry_v1_t;

_Static_assert(sizeof(kernel_amd_gart_geometry_v1_t) == 128,
               "AMD GART geometry query v1 wire layout changed");

#define KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES 10240U
#define KERNEL_AMD_IP_DISCOVERY_TMR_HEADER_SIZE 64U
enum {
    KERNEL_AMD_IP_DISCOVERY_TMR_READY = 0U,
    KERNEL_AMD_IP_DISCOVERY_TMR_RETRY = 1U,
    KERNEL_AMD_IP_DISCOVERY_TMR_BLOCKED_C2PMSG_NOT_READY = 1U << 0,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_EXACT_DEVICE = 1U << 0,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_SEALED_READ_LEASE = 1U << 1,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_PCI_COMMAND = 1U << 2,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_MSE_ON = 1U << 3,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BME_OFF = 1U << 4,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_C2PMSG_READY = 1U << 5,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_VRAM_CAPACITY = 1U << 6,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_DEFAULT_RANGE = 1U << 7,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BINARY_HEADER = 1U << 8,
    KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BINARY_CHECKSUM = 1U << 9,
};

/* SYS_AMD_IP_DISCOVERY_TMR_READ is fixed to `VRAM bytes - 64 KiB`, 10 KiB.
 * MM_INDEX selector writes are a kernel-only controlled MMIO operation; the
 * reader never writes MM_DATA, enables BME, or starts firmware. If status is
 * RETRY, C2PMSG_33 bit 31 was clear and no TMR bytes were read. */
typedef struct {
    uint32_t size;
    uint32_t version;
    uint32_t status;
    uint32_t blockers;
    uint32_t valid_fields;
    uint32_t table_bytes;
    uint32_t binary_size_bytes;
    uint32_t c2pmsg_33;
    uint32_t rcc_config_memsize_mb;
    uint32_t pci_command;
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t reserved0;
    uint64_t tmr_offset_bytes;
    uint32_t tmr_size_bytes;
    uint32_t protocol_version;
    uint8_t table[KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES];
} kernel_amd_ip_discovery_tmr_v1_t;

_Static_assert(sizeof(kernel_amd_ip_discovery_tmr_v1_t) == 10304U,
               "AMD IP Discovery TMR query v1 wire layout changed");
_Static_assert(sizeof(kernel_amd_ip_discovery_tmr_v1_t) -
                   KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES ==
                   KERNEL_AMD_IP_DISCOVERY_TMR_HEADER_SIZE,
               "AMD IP Discovery TMR query v1 header size changed");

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

/* SYS_FIRMWARE_BLOB_INFO copies the largest prefix that fits in `capacity`.
 * `size` is the copied prefix size; version 1 contains exact byte size and the
 * SHA-256 digest of the manifest-installed firmware bytes. */
typedef struct {
    uint32_t size;
    uint16_t version;
    uint16_t reserved;
    uint32_t firmware_id;
    uint32_t reserved1;
    uint64_t byte_size;
    uint8_t sha256[32];
} kernel_firmware_blob_info_t;
#define KERNEL_FIRMWARE_BLOB_INFO_V1_SIZE 56U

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
_Static_assert(sizeof(kernel_firmware_blob_info_t) == 56,
               "firmware blob info wire layout changed");
_Static_assert(sizeof(kernel_firmware_blob_info_t) ==
                   KERNEL_FIRMWARE_BLOB_INFO_V1_SIZE,
               "firmware blob info v1 prefix changed");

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

enum {
    KERNEL_NVIDIA_WPR_HW_FB_SIZE_VALID = 1U << 0,
    KERNEL_NVIDIA_WPR_HW_VGA_OFFSET_VALID = 1U << 1,
    KERNEL_NVIDIA_WPR_HW_MMU_LOCK_QUERY_VALID = 1U << 2,
    KERNEL_NVIDIA_WPR_HW_DISPLAY_SUPPORTED = 1U << 0,
    KERNEL_NVIDIA_WPR_HW_VGA_REGISTER_VALID = 1U << 1,
    KERNEL_NVIDIA_WPR_HW_MMU_LOCK_VALID = 1U << 2,
};

typedef struct {
    uint32_t size;
    uint32_t version;
    uint32_t present_fields;
    uint32_t state_flags;
    uint64_t usable_fb_bytes;
    uint64_t vga_workspace_offset;
    /* AD107's selected upstream MMU-lock HAL reports no range; these remain
     * zero and KERNEL_NVIDIA_WPR_HW_MMU_LOCK_VALID stays clear. */
    uint64_t mmu_lock_low;
    uint64_t mmu_lock_high;
} kernel_nvidia_wpr_hw_state_v1_t;

_Static_assert(sizeof(kernel_nvidia_wpr_hw_state_v1_t) == 48,
               "NVIDIA WPR hardware state v1 wire layout changed");

/* MEMOBJ_MAP_HUGE requests x86-64 2 MiB leaves; the object and VA must be
 * aligned and sized in 2 MiB units. WRITE and EXEC are mutually exclusive. */
enum { MEMOBJ_MAP_WRITE = 1, MEMOBJ_MAP_HUGE = 2, MEMOBJ_MAP_EXEC = 4 };
enum { ADDRSPACE_MAP_WRITE = 1, ADDRSPACE_MAP_EXEC = 2,
       ADDRSPACE_MAP_HUGE = 4 };
enum { MMIO_MAP_WRITE = 1 };
/* DMA_DEVICE_SHARED opts a mapping into coherent CPU/device sharing: the
 * object's owner group may keep writable CPU mappings while the device DMA
 * mapping exists, and a new shared mapping may be accepted while such CPU
 * mappings are already present. The requesting driver is responsible for
 * cache maintenance; this bit is accepted only on coherent x86-64 today. */
enum { DMA_DEVICE_READ = 1, DMA_DEVICE_WRITE = 2, DMA_DEVICE_SHARED = 4 };
enum { DMA_SYNC_FOR_CPU = 0, DMA_SYNC_FOR_DEVICE = 1 };
#define KERNEL_DMA_SYNC_MAX_BYTES (1024U * 1024U)
/* SYS_DMA_MAP: device cap, MemoryObject cap, IOVA, object offset in pages,
 * page count, DMA_DEVICE_* permissions (six syscall arguments). */
/* SYS_DMA_MAP_AUTO: device cap, MemoryObject cap, object offset in pages,
 * page count, DMA_DEVICE_* permissions, DMA address width (32..48 bits).
 * Returns the IOVA directly or UINT64_MAX on failure. */
/* SYS_DMA_MAP_AUTO_ALIGNED has the same arguments; its final argument packs
 * address_bits in bits 0..7 and log2(alignment_pages) (0..9) in bits 8..11. */
/* CAP_READ|CAP_DMA on a Device authorizes only DMA_DEVICE_READ mappings and
 * their sync/unmap. Device-write DMA and Bus Master enable need CAP_WRITE. */
enum {
    CAP_READ = 1,
    CAP_WRITE = 2,
    CAP_GRANT = 4,
    CAP_DMA = 8,
    CAP_INPUT = 16,
};
#define CAP_HANDLE_LIMIT 2048U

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
