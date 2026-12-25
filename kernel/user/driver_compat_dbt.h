#ifndef OS_USER_DRIVER_COMPAT_DBT_H
#define OS_USER_DRIVER_COMPAT_DBT_H

#include <stdint.h>

/* First-stage, software-only x86-64 compatibility guest. Guest code and its
 * initial data are copied into this object. No device or host pointer is
 * exposed to guest state. */
#define DRIVER_COMPAT_X64_CODE_MAX (64U * 1024U)
#define DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX (64U * 1024U * 1024U)
#define DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX (32U * 1024U * 1024U)
#define DRIVER_COMPAT_X64_DATA_MAX (64U * 1024U)
#define DRIVER_COMPAT_X64_HEAP_SIZE (2U * 1024U * 1024U)
#define DRIVER_COMPAT_X64_HEAP_MAX \
    (DRIVER_COMPAT_X64_HEAP_SIZE + 16U * 1024U * 1024U + 64U * 1024U)
#define DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_X64_ZERO_SIZE_PTR 16U
#define DRIVER_COMPAT_X64_STACK_SIZE (64U * 1024U)
#define DRIVER_COMPAT_X64_MEMORY_MAX \
    (DRIVER_COMPAT_X64_CODE_MAX + DRIVER_COMPAT_X64_DATA_MAX + \
     DRIVER_COMPAT_X64_HEAP_SIZE + DRIVER_COMPAT_X64_STACK_SIZE + 15U)
#define DRIVER_COMPAT_X64_BLOCK_OP_MAX 32U
#define DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX 16384U
#define DRIVER_COMPAT_X64_FUEL_MAX (1ULL << 32)
#define DRIVER_COMPAT_X64_HOSTCALL_MAX 256U
#define DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE 7U
#define DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID UINT32_MAX
#define DRIVER_COMPAT_X64_BOUNDARY_BYTES \
    ((DRIVER_COMPAT_X64_CODE_MAX + 7U) / 8U)
#define DRIVER_COMPAT_X64_MAPPED_BOUNDARY_MAX \
    ((DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX + 7U) / 8U)
#define DRIVER_COMPAT_X64_MEMORY_REGION_MAX 128U
#define DRIVER_COMPAT_X64_MMIO_REGION_MAX 8U
#define DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX 128U
#define DRIVER_COMPAT_X64_DEBUG_AHCI_TRACE_MAX 32U
#define DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX 32U
#define DRIVER_COMPAT_X64_DEBUG_GUEST_WRITE_TRACE_MAX 128U
#define DRIVER_COMPAT_X64_DMA_REGION_MAX 8U
#define DRIVER_COMPAT_X64_ALIAS_REGION_MAX \
    DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX
#define DRIVER_COMPAT_X64_MMIO_PAGE_SIZE 4096ULL
#define DRIVER_COMPAT_X64_CODE_RANGE_MAX 128U
#define DRIVER_COMPAT_X64_INSTANCE_INIT {0}
#define DRIVER_COMPAT_X64_RFLAGS_FIXED1 (1ULL << 1)
#define DRIVER_COMPAT_X64_RFLAGS_IF (1ULL << 9)

enum {
    DRIVER_COMPAT_X64_MEMORY_READ = 1U << 0,
    DRIVER_COMPAT_X64_MEMORY_WRITE = 1U << 1,
    DRIVER_COMPAT_X64_MEMORY_EXECUTE = 1U << 2,
};

typedef enum {
    DRIVER_COMPAT_X64_EMPTY = 0,
    DRIVER_COMPAT_X64_READY,
    DRIVER_COMPAT_X64_RUNNING,
    DRIVER_COMPAT_X64_WAITING_HOSTCALL,
    DRIVER_COMPAT_X64_SERVICING_HOSTCALL,
    DRIVER_COMPAT_X64_HALTED,
    DRIVER_COMPAT_X64_FAULTED,
} driver_compat_x64_state_t;

typedef enum {
    DRIVER_COMPAT_X64_FAULT_NONE = 0,
    DRIVER_COMPAT_X64_FAULT_BAD_IMAGE,
    DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION,
    DRIVER_COMPAT_X64_FAULT_BAD_BRANCH,
    DRIVER_COMPAT_X64_FAULT_BAD_STATE,
    DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED,
    DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS,
    DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED,
    DRIVER_COMPAT_X64_FAULT_DIVIDE_ERROR,
} driver_compat_x64_fault_t;

typedef enum {
    DRIVER_COMPAT_X64_STEP_BLOCK = 0,
    DRIVER_COMPAT_X64_STEP_HALTED,
    DRIVER_COMPAT_X64_STEP_FAULTED,
    DRIVER_COMPAT_X64_STEP_HOSTCALL,
    DRIVER_COMPAT_X64_STEP_BAD_STATE,
} driver_compat_x64_step_t;

/* gpr[] uses x86-64 encoding order. The Linux SysV personality reads import
 * arguments from RDI, RSI, RDX, RCX, R8, R9; Windows x64 uses RCX, RDX, R8,
 * R9. Integer return values use RAX in both ABIs. */
typedef enum {
    DRIVER_COMPAT_X64_RAX = 0,
    DRIVER_COMPAT_X64_RCX,
    DRIVER_COMPAT_X64_RDX,
    DRIVER_COMPAT_X64_RBX,
    DRIVER_COMPAT_X64_RSP,
    DRIVER_COMPAT_X64_RBP,
    DRIVER_COMPAT_X64_RSI,
    DRIVER_COMPAT_X64_RDI,
    DRIVER_COMPAT_X64_R8,
    DRIVER_COMPAT_X64_R9,
    DRIVER_COMPAT_X64_R10,
    DRIVER_COMPAT_X64_R11,
    DRIVER_COMPAT_X64_R12,
    DRIVER_COMPAT_X64_R13,
    DRIVER_COMPAT_X64_R14,
    DRIVER_COMPAT_X64_R15,
} driver_compat_x64_register_t;

typedef struct {
    uint32_t guest_offset;
    uint32_t size;
    uint32_t allocation_tag;
} driver_compat_x64_heap_allocation_t;

typedef struct {
    uint32_t guest_offset;
    uint32_t size;
} driver_compat_x64_code_range_t;

typedef struct {
    uint32_t guest_offset;
    uint32_t size;
    uint8_t permissions;
    uint8_t reserved[3];
} driver_compat_x64_memory_region_t;

/* Trusted runner metadata for one guest-visible MMIO aperture. host_base is
 * never copied into guest memory; the interpreter dereferences it only after
 * checking the guest address and requested width against this region. */
typedef struct {
    uint64_t guest_base;
    uint64_t size;
    volatile uint8_t *host_base;
    uint8_t permissions;
    uint8_t reserved[7];
} driver_compat_x64_mmio_region_t;

/* Trusted runner metadata for a capability-backed guest DMA allocation.
 * Unlike MMIO, ordinary guest copies may access this coherent RAM range. */
typedef struct {
    uint64_t guest_base;
    uint64_t size;
    volatile uint8_t *host_base;
    uint64_t device_base;
    uint8_t permissions;
    uint8_t reserved[7];
} driver_compat_x64_dma_region_t;

/* High guest virtual aliases into allocations in the private guest heap.
 * Unlike MMIO and DMA mappings, aliases never contain host pointers and are
 * translated back into this instance's protected guest-memory buffer. */
typedef struct {
    uint64_t guest_base;
    uint64_t size;
    uint32_t backing_offset;
    uint8_t permissions;
    uint8_t reserved[3];
    /* Trusted runner backing for a cross-instance shared data segment. Zero
     * keeps the existing private-heap alias behavior. Never guest-visible. */
    uintptr_t shared_host_base;
} driver_compat_x64_alias_region_t;

typedef int (*driver_compat_x64_mmio_write_sync_hook_t)(
    void *context, uint64_t region_guest_base, uint64_t address,
    uint8_t width, uint64_t value);

/* Host-only trace captured when guest code submits AHCI commands through
 * PxCI. This diagnostic state is never visible inside guest memory. */
typedef struct {
    uint64_t mmio_address;
    uint64_t command_table_iova;
    uint64_t first_prdt_iova;
    uint32_t guest_rip;
    uint32_t ci_value;
    uint32_t command_header_flags;
    uint32_t hba_ghc;
    uint32_t port_command;
    uint32_t port_irq_status;
    uint32_t port_irq_mask;
    uint32_t port_task_file;
    uint32_t port_signature;
    uint32_t port_sstatus;
    uint32_t port_command_issue_before;
    uint32_t first_prdt_byte_count;
    uint16_t prdt_count;
    uint8_t port;
    uint8_t slot;
    uint8_t command_table_available;
    uint8_t first_prdt_available;
    uint8_t reserved[2];
    uint8_t cfis[16];
} driver_compat_x64_ahci_trace_t;

typedef struct {
    uint64_t address;
    uint64_t region_guest_base;
    uint64_t value;
    uint8_t width;
    uint8_t reserved[7];
} driver_compat_x64_mmio_write_trace_t;

typedef struct {
    uint64_t address;
    uint64_t old_value;
    uint64_t new_value;
    uint64_t guest_rip;
    uint64_t guest_return_address;
    uint32_t hostcall_id;
    uint8_t width_bytes;
    uint8_t source;
    uint8_t reserved[2];
} driver_compat_x64_guest_write_trace_t;

typedef struct {
    /* Guest virtual offsets address this private code/data/heap/stack image. */
    uint8_t guest_memory[DRIVER_COMPAT_X64_MEMORY_MAX];
    uint8_t instruction_boundaries[DRIVER_COMPAT_X64_BOUNDARY_BYTES];
    uint64_t gpr[16];
    /* Guest XMM state, stored as low/high 64-bit lanes. */
    uint64_t xmm[16][2];
    uint64_t rflags;
    uint64_t fuel_remaining;
    uint64_t instructions_executed;
    uint32_t code_size;
    uint32_t data_size;
    /* Read-only data occupies the first data_size bytes after code. */
    uint32_t readonly_data_size;
    uint32_t guest_memory_size;
    uint32_t memory_region_count;
    driver_compat_x64_memory_region_t
        memory_regions[DRIVER_COMPAT_X64_MEMORY_REGION_MAX];
    uint32_t rip;
    uint8_t state;
    uint8_t fault;
    uint8_t mapped_memory_layout;
    uint8_t reserved;
    /* Changes on every init so a JIT cache cannot survive image reuse. */
    uint64_t image_generation;
    /* Only imports authorized by the loader may reach the ABI dispatcher. */
    uint32_t hostcall_ids[DRIVER_COMPAT_X64_HOSTCALL_MAX];
    uint32_t hostcall_count;
    uint32_t hostcall_thunk_start;
    /* Set by a versioned ABI personality after it loads this image. */
    uint64_t hostcall_profile_id;
    uint32_t pending_hostcall_id;
    uint32_t pending_hostcall_next_rip;
    uint32_t heap_allocation_count;
    driver_compat_x64_heap_allocation_t
        heap_allocations[DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX];
    /* Optional caller-owned buffers for larger mapped driver images. These
     * fields are appended so the legacy inline image/JIT layout is stable. */
    uint8_t *external_guest_memory;
    uint8_t *external_instruction_boundaries;
    uint32_t external_guest_memory_capacity;
    uint32_t external_instruction_boundary_capacity;
    uint32_t mmio_region_count;
    uint8_t mmio_ever_mapped;
    uint8_t mmio_reserved[3];
    driver_compat_x64_mmio_region_t
        mmio_regions[DRIVER_COMPAT_X64_MMIO_REGION_MAX];
    uint32_t dma_region_count;
    uint8_t external_memory_ever_mapped;
    uint8_t dma_reserved[3];
    driver_compat_x64_dma_region_t
        dma_regions[DRIVER_COMPAT_X64_DMA_REGION_MAX];
    /* Synthetic logical counter exposed by guest RDTSC. It counts guest
     * instructions and persists across callback restarts in one image. */
    uint64_t virtual_tsc;
    /* Guest-local x86-64 segment bases. These are guest offsets, never host
     * virtual addresses; KERNEL_GS_BASE is exchanged by virtual SWAPGS. */
    uint64_t fs_base;
    uint64_t gs_base;
    uint64_t kernel_gs_base;
    /* Direct-map-style guest aliases are checked and translated by the DBT.
     * Once used, native blocks stay disabled for this image generation. */
    uint32_t alias_region_count;
    uint8_t alias_ever_mapped;
    uint8_t alias_reserved[3];
    driver_compat_x64_alias_region_t
        alias_regions[DRIVER_COMPAT_X64_ALIAS_REGION_MAX];
    /* Zero selects the default heap; isolated driver runners may reserve a
     * larger heap in external guest memory for bounded firmware copies. */
    uint32_t guest_heap_size;
    /* Bounded MMIO read trace for isolated driver diagnostics. The guest has
     * no direct access to these host-side observations. */
    uint64_t debug_mmio_read_count;
    uint64_t debug_mmio_first_address;
    uint64_t debug_mmio_first_value;
    uint64_t debug_mmio_last_address;
    uint64_t debug_mmio_last_value;
    uint8_t debug_mmio_first_width;
    uint8_t debug_mmio_last_width;
    uint8_t debug_mmio_reserved[2];
    uint32_t debug_mmio_trace_count;
    uint32_t debug_mmio_trace_next;
    uint64_t debug_mmio_trace_address[DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX];
    uint64_t debug_mmio_trace_value[DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX];
    uint8_t debug_mmio_trace_width[DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX];
    uint8_t debug_mmio_trace_reserved[DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX * 7U];
    uint32_t debug_ahci_trace_count;
    uint32_t debug_ahci_trace_next;
    uint32_t debug_ahci_submission_candidates;
    uint32_t debug_ahci_dma_lookup_misses;
    driver_compat_x64_ahci_trace_t
        debug_ahci_trace[DRIVER_COMPAT_X64_DEBUG_AHCI_TRACE_MAX];
    uint32_t debug_mmio_write_trace_count;
    uint32_t debug_mmio_write_trace_next;
    driver_compat_x64_mmio_write_trace_t
        debug_mmio_write_trace[DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX];
    /* Optional bounded exact-address guest RAM write trace. Source 1 is a
     * DBT guest instruction; source 2 is a trusted host-side guest copy. */
    uint64_t debug_guest_write_trace_filter_address[2];
    uint32_t debug_guest_write_trace_filter_length[2];
    uint32_t debug_guest_write_trace_count;
    uint32_t debug_guest_write_trace_dropped;
    uint32_t debug_guest_write_trace_overflow;
    uint32_t debug_guest_write_trace_hostcall_id;
    driver_compat_x64_guest_write_trace_t
        debug_guest_write_trace[DRIVER_COMPAT_X64_DEBUG_GUEST_WRITE_TRACE_MAX];
    uint64_t debug_memory_fault_address;
    uint8_t debug_memory_fault_width;
    uint8_t debug_memory_fault_write;
    uint8_t debug_memory_fault_reason;
    uint8_t debug_memory_fault_reserved[5];
    uint32_t debug_faulting_instruction_offset;
    uint32_t debug_faulting_opcode;
    uint64_t debug_faulting_base_value;
    uint64_t debug_faulting_index_value;
    int64_t debug_faulting_displacement;
    uint8_t debug_faulting_address_flags;
    uint8_t debug_faulting_address_scale;
    uint8_t debug_faulting_address_base;
    uint8_t debug_faulting_address_index;
    driver_compat_x64_mmio_write_sync_hook_t mmio_write_sync_hook;
    void *mmio_write_sync_context;
    /* Optional single-address DMA descriptor store watch, configured only by
     * a trusted driver compatibility runner. */
    uint64_t debug_dma_write_watch_guest_address;
    uint64_t debug_dma_write_watch_iova;
    uint32_t debug_dma_write_watch_count;
    uint32_t debug_dma_write_watch_reserved;
    /* While a synchronous nested callback runs on a caller-provided heap
     * stack, guest stack instructions are confined to that window instead of
     * the primary image stack. Zero size selects the primary stack. */
    uint32_t callback_stack_base;
    uint32_t callback_stack_size;
    /* Set only while the interpreter holds the shared-alias lock for one
     * instruction. Operations on one instance must be externally serialized. */
    uint8_t shared_atomic_active;
} driver_compat_x64_instance_t;

typedef int (*driver_compat_x64_hostcall_handler_t)(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value);

/* Create one sealed, same-ISA guest image. Initialize the instance with
 * DRIVER_COMPAT_X64_INSTANCE_INIT and serialize this call with all instance
 * operations. Reinitialization is rejected while running or servicing a
 * hostcall. Input spans (code, data, and hostcall_ids) must not overlap the
 * instance. Accepted reinitialization wipes the old private guest memory and
 * changes image_generation. Code is read-only at runtime; data is copied into
 * the following writable guest range, followed by a bounded 2 MiB guest heap
 * and a private 64 KiB stack. Every code byte must decode in the supported
 * subset; direct branches/calls and runtime indirect targets must land on
 * instruction boundaries. */
int driver_compat_x64_init(driver_compat_x64_instance_t *instance,
                           const uint8_t *code, uint32_t code_size,
                           const uint8_t *data, uint32_t data_size);

/* Initialize a guest image with an immutable data prefix (for example ELF
 * .rodata and relocated .data.rel.ro), followed by writable data. */
int driver_compat_x64_init_protected(
    driver_compat_x64_instance_t *instance, const uint8_t *code,
    uint32_t code_size, const uint8_t *data, uint32_t data_size,
    uint32_t readonly_data_size, const uint32_t *hostcall_ids,
    uint32_t hostcall_count);
/* Same as driver_compat_x64_init_protected, but with an explicit guest offset
 * for the hostcall thunk block. This is required when generated code places
 * further executable stubs (for example the guest return/indirect thunks)
 * after the hostcall thunks. The legacy entry point derives the block from
 * the end of the code image. */
int driver_compat_x64_init_protected_with_hostcall_start(
    driver_compat_x64_instance_t *instance, const uint8_t *code,
    uint32_t code_size, const uint8_t *data, uint32_t data_size,
    uint32_t readonly_data_size, const uint32_t *hostcall_ids,
    uint32_t hostcall_count, uint32_t hostcall_thunk_start);
int driver_compat_x64_set_guest_heap_size(
    driver_compat_x64_instance_t *instance, uint32_t heap_size);
int driver_compat_x64_set_mmio_write_sync_hook(
    driver_compat_x64_instance_t *instance,
    driver_compat_x64_mmio_write_sync_hook_t hook, void *context);
int driver_compat_x64_debug_guest_write_trace_configure(
    driver_compat_x64_instance_t *instance,
    uint64_t first_address, uint32_t first_length,
    uint64_t second_address, uint32_t second_length);

/* Initialize a sparse executable image whose code and data retain one shared
 * guest address layout (for example, a PE image indexed by RVA). This inline
 * variant is limited to DRIVER_COMPAT_X64_CODE_MAX bytes. The image
 * bytes cover [0,image_size); code_ranges select only decoded/executable
 * spans, while memory_regions grant access to mapped guest ranges. Both
 * arrays must be sorted, nonoverlapping, and wholly inside image_size.
 * Authorized import thunks are appended after image_size and receive R|X
 * access automatically. The bounded guest heap and stack follow the image.
 * Guest fetches and branches remain restricted to verified instruction
 * boundaries; a mapped image disables native JIT until it understands these
 * region permissions. */
int driver_compat_x64_init_mapped(
    driver_compat_x64_instance_t *instance, const uint8_t *image,
    uint32_t image_size, const driver_compat_x64_code_range_t *code_ranges,
    uint32_t code_range_count,
    const driver_compat_x64_memory_region_t *memory_regions,
    uint32_t memory_region_count, const uint32_t *hostcall_ids,
    uint32_t hostcall_count);

/* Variant for PE-sized images larger than the inline prototype buffers. The
 * caller owns both disjoint buffers and keeps them alive for the instance
 * lifetime. Successful init, reinit, and destroy securely clear the buffers.
 * Serialize direct access to private storage with instance execution. Use
 * shared-data regions for memory accessed by multiple running instances.
 * Capacity must cover the full guest image (including heap/stack) and one
 * boundary bit per code byte. Native JIT remains disabled for external storage. */
int driver_compat_x64_init_mapped_with_storage(
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const uint8_t *image, uint32_t image_size,
    const driver_compat_x64_code_range_t *code_ranges,
    uint32_t code_range_count,
    const driver_compat_x64_memory_region_t *memory_regions,
    uint32_t memory_region_count, const uint32_t *hostcall_ids,
    uint32_t hostcall_count);

/* Start at a verified function entry with a finite instruction budget. The
 * private stack is initialized with an x86-64 ABI-aligned sentinel return. */
int driver_compat_x64_start(driver_compat_x64_instance_t *instance,
                            uint32_t entry_offset, uint64_t fuel);

/* Start a verified Windows x64 ABI entry with RCX/RDX/R8/R9 arguments and
 * the required 32-byte caller shadow space. Pointer arguments are guest
 * virtual offsets; the caller must provision their objects inside guest
 * memory before starting the instance. */
int driver_compat_x64_start_windows_abi(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    uint64_t argument1, uint64_t argument2, uint64_t argument3,
    uint64_t argument4, uint64_t fuel);

/* Re-enter a separately verified lifecycle entry after the previous entry
 * returned to the synthetic guest sentinel. This accepts HALTED instances
 * only and resets all guest registers, stack state, and fuel. */
int driver_compat_x64_restart(driver_compat_x64_instance_t *instance,
                              uint32_t entry_offset, uint64_t fuel);

/* Re-enter a Windows x64 lifecycle entry after a prior entry halted. */
int driver_compat_x64_restart_windows_abi(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    uint64_t argument1, uint64_t argument2, uint64_t argument3,
    uint64_t argument4, uint64_t fuel);

/* Re-enter a Windows x64 entry with six arguments. The first four use RCX,
 * RDX, R8 and R9; arguments five and six are placed after the 32-byte shadow
 * space on the private guest stack. */
int driver_compat_x64_restart_windows_abi6(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    uint64_t argument1, uint64_t argument2, uint64_t argument3,
    uint64_t argument4, uint64_t argument5, uint64_t argument6,
    uint64_t fuel);

/* Return nonzero only when an address is a decoded instruction boundary in
 * this guest's executable code. Use this before scheduling guest callbacks. */
int driver_compat_x64_is_verified_entry(
    const driver_compat_x64_instance_t *instance, uint64_t entry_offset);

/* CPU state suspended at a DBT block boundary for a serialized interrupt.
 * Guest memory and device effects remain shared across the interrupt. */
typedef struct {
    uint64_t gpr[16];
    uint64_t xmm[16][2];
    uint64_t rflags, fuel_remaining, instructions_executed;
    uint64_t fs_base, gs_base, kernel_gs_base, image_generation;
    uint32_t rip, pending_hostcall_id, pending_hostcall_next_rip;
    uint32_t interrupt_return_rsp;
    uint8_t state, fault;
} driver_compat_x64_interrupt_frame_t;

/* Enter a Windows interrupt callback on the unused part of the current
 * guest stack. Resume only after its sentinel return has halted the guest. */
int driver_compat_x64_interrupt_enter(
    driver_compat_x64_instance_t *instance,
    driver_compat_x64_interrupt_frame_t *frame, uint32_t entry_offset,
    uint64_t argument1, uint64_t fuel);
int driver_compat_x64_interrupt_resume(
    driver_compat_x64_instance_t *instance,
    driver_compat_x64_interrupt_frame_t *frame);

/* Set only the emulated interrupt-enable flag. Trusted ABI shims may call
 * this while servicing a hostcall; a runner may seed it before the first
 * guest instruction of a newly started callback. */
int driver_compat_x64_set_virtual_irq_enabled(
    driver_compat_x64_instance_t *instance, int enabled);

/* Set guest FS/GS bases while the guest is quiescent. Nonzero bases must
 * resolve to readable private guest RAM; host addresses are rejected. */
int driver_compat_x64_set_segment_bases(
    driver_compat_x64_instance_t *instance, uint64_t fs_base,
    uint64_t gs_base, uint64_t kernel_gs_base);

/* Tear down an instance and erase its private guest image/state. The caller
 * must serialize this with any in-flight step operation. */
void driver_compat_x64_destroy(driver_compat_x64_instance_t *instance);

/* Translate one bounded basic block to internal operations and interpret
 * those operations. Guest loads/stores are range-checked; scalar access to an
 * installed capability-backed MMIO region is separately checked. TSC and a
 * small FS/GS MSR set use guest-local state; other privileged instructions,
 * native syscalls, port I/O on unsupported hosts, and unsafe MMIO fail closed.
 * Only the synthetic, allowlisted import trap can suspend for a hostcall. */
driver_compat_x64_step_t driver_compat_x64_step(
    driver_compat_x64_instance_t *instance);

/* Dispatch one pending import through a trusted ABI personality. The handler
 * runs in the caller's unprivileged context and must use guest-copy helpers
 * for guest pointers. A rejected call faults the guest. */
int driver_compat_x64_dispatch_hostcall(
    driver_compat_x64_instance_t *instance,
    driver_compat_x64_hostcall_handler_t handler, void *context);

/* Run a synchronous nested guest callback while an outer import is being
 * serviced. The callback gets a caller-provided writable stack inside the
 * guest heap; all CPU state and the outer pending hostcall are restored on
 * return, while callback memory and broker side effects remain visible.
 * deadline_ticks is an absolute SYS_CLOCK_TICKS deadline; zero disables the
 * wall-clock limit. Bounded calls periodically yield the runner thread. */
int driver_compat_x64_call_nested(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    const uint64_t arguments[6], uint32_t stack_guest_base,
    uint32_t stack_size, uint64_t fuel, uint64_t deadline_ticks,
    driver_compat_x64_hostcall_handler_t handler, void *context,
    uint64_t *return_value_out);

int driver_compat_x64_guest_copy_from(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    void *destination, uint32_t length);
int driver_compat_x64_guest_copy_to(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    const void *source, uint32_t length);
/* Host-owned updates for profile-resolved kernel globals placed in guest
 * read-only data. The guest never receives write permission to this region. */
int driver_compat_x64_guest_update_readonly_data(
    const driver_compat_x64_instance_t *instance, uint32_t data_offset,
    const void *source, uint32_t length);

/* Validate an entire guest span before a shim performs a multi-chunk copy.
 * required_permission must be exactly MEMORY_READ or MEMORY_WRITE. */
int driver_compat_x64_guest_range_accessible(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t length, uint8_t required_permission);
/* Excludes MMIO, DMA and shared aliases for serialized hostcall updates. */
int driver_compat_x64_guest_unaliased_range_accessible(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t length, uint8_t required_permission);

/* Map a bounded shared data segment into a quiescent DBT instance. A group
 * runner can install the same trusted backing at the same guest VA in each
 * member, preserving pointer identity for imported/exported data symbols.
 * This does not expose executable memory or enable module groups by itself.
 * Instances in the same runner process share a lock for alias accesses and
 * LOCK/XCHG instructions and CMPXCHG16B. Access the backing through the guest
 * copy APIs while instances are active. Direct host access requires all users
 * to be quiescent. CX16 requires a 16-byte-aligned, readable and writable span. */
int driver_compat_x64_shared_data_region_install(
    driver_compat_x64_instance_t *instance, uint64_t guest_base,
    uint64_t size, volatile void *host_base, uint8_t permissions);
int driver_compat_x64_shared_data_region_remove(
    driver_compat_x64_instance_t *instance, uint64_t guest_base);

/* A bounded data heap for cooperating DBT instances. The caller supplies
 * capability-owned RAM and retains it until destroy. All members see the
 * same guest addresses. The mapping covers the entire arena, so members must
 * belong to the same trust domain. This API does not enable module groups. */
#define DRIVER_COMPAT_X64_SHARED_HEAP_INIT {0}
#define DRIVER_COMPAT_X64_SHARED_HEAP_MEMBER_MAX 4U
#define DRIVER_COMPAT_X64_SHARED_HEAP_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_X64_SHARED_HEAP_SIZE_MAX (16U * 1024U * 1024U)

typedef struct {
    driver_compat_x64_instance_t *instance;
    uint64_t generation;
    uint32_t quota;
    uint32_t used;
} driver_compat_x64_shared_heap_member_t;

typedef struct {
    uint32_t offset;
    uint32_t size;
    uint32_t owner;
} driver_compat_x64_shared_heap_allocation_t;

typedef struct {
    volatile uint8_t *backing;
    uint64_t guest_base;
    uint32_t size;
    uint32_t lock;
    uint32_t allocation_count;
    driver_compat_x64_shared_heap_member_t
        members[DRIVER_COMPAT_X64_SHARED_HEAP_MEMBER_MAX];
    driver_compat_x64_shared_heap_allocation_t
        allocations[DRIVER_COMPAT_X64_SHARED_HEAP_ALLOCATION_MAX];
} driver_compat_x64_shared_heap_t;

/* Initialize with DRIVER_COMPAT_X64_SHARED_HEAP_INIT. Serialize init and
 * destroy with all other operations. Attach/detach require a quiescent
 * instance. Detach requires that all allocations have been released. */
int driver_compat_x64_shared_heap_init(
    driver_compat_x64_shared_heap_t *heap, uint64_t guest_base,
    volatile void *backing, uint32_t size);
int driver_compat_x64_shared_heap_attach(
    driver_compat_x64_shared_heap_t *heap,
    driver_compat_x64_instance_t *instance, uint32_t quota);
int driver_compat_x64_shared_heap_detach(
    driver_compat_x64_shared_heap_t *heap,
    driver_compat_x64_instance_t *instance);
int driver_compat_x64_shared_heap_destroy(
    driver_compat_x64_shared_heap_t *heap);
/* Allocation and free require a member servicing a hostcall. A member may
 * release another member's allocation. Return 1 on exhaustion, -1 on
 * invalid input, and 0 on success. */
int driver_compat_x64_shared_heap_alloc(
    driver_compat_x64_shared_heap_t *heap,
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint32_t alignment, uint64_t *guest_address_out);
int driver_compat_x64_shared_heap_free(
    driver_compat_x64_shared_heap_t *heap,
    const driver_compat_x64_instance_t *instance, uint64_t guest_address);
int driver_compat_x64_shared_heap_contains(
    const driver_compat_x64_shared_heap_t *heap, uint64_t guest_address);

/* Trusted ABI-runner setup while servicing a hostcall. The guest receives the
 * synthetic guest_base only; host_base must be a prior capability-gated OS
 * mapping. Guest copy helpers never accept MMIO addresses. Native DBT remains
 * disabled for the lifetime of this instance after the first mapping. */
int driver_compat_x64_mmio_region_install(
    driver_compat_x64_instance_t *instance, uint64_t guest_base,
    uint64_t size, volatile void *host_base, uint8_t permissions);
int driver_compat_x64_mmio_region_remove(
    driver_compat_x64_instance_t *instance, uint64_t guest_base);

/* Install/remove one coherent-RAM aperture after the trusted runner maps the
 * same MemoryObject into the CPU and the device's IOMMU domain. This path
 * permits ordinary guest copies; it remains distinct from device MMIO. */
int driver_compat_x64_dma_region_install(
    driver_compat_x64_instance_t *instance, uint64_t guest_base,
    uint64_t device_base, uint64_t size, volatile void *host_base,
    uint8_t permissions);
int driver_compat_x64_dma_region_remove(
    driver_compat_x64_instance_t *instance, uint64_t guest_base);

/* Allocate a normal bounded heap object and return a synthetic high guest
 * alias to it. alias_base is a guest virtual base supplied by the ABI profile;
 * permissions must be READ plus optional WRITE. The alias maps only the exact
 * rounded allocation, never unused heap space, and is removed by free_alias. */
int driver_compat_x64_guest_heap_alloc_alias(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t alias_base, uint8_t permissions, uint64_t *guest_address_out);
/* Variant for ABI allocators that require a stronger guest-address alignment.
 * alignment must be a power of two and at least 16 bytes. */
int driver_compat_x64_guest_heap_alloc_alias_aligned(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t alias_base, uint8_t permissions, uint32_t alignment,
    uint64_t *guest_address_out);
/* Allocate private guest-heap backing and map exactly `size` bytes at the
 * caller-selected guest VA. The allocation remains owned by free_alias. */
int driver_compat_x64_guest_heap_alloc_alias_at(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t guest_base, uint8_t permissions, uint32_t alignment,
    uint64_t *guest_address_out);
int driver_compat_x64_guest_heap_free_alias(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address);
/* Runner teardown may release an alias after its guest has halted. */
int driver_compat_x64_guest_heap_free_alias_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address);
/* Map a second guest VA alias to an ALREADY-LIVE private guest heap backing
 * block without allocating or owning the backing. backing_offset must equal
 * the exact guest_offset of a live heap_allocations entry and size must be
 * non-zero and <= that entry's size. guest_base must be a page-aligned
 * (4096-byte) canonical high guest VA (> UINT32_MAX, above guest_memory_size)
 * not overlapping MMIO/DMA/existing aliases. Allowed only while servicing a
 * hostcall or HALTED. Sets alias_ever_mapped (native/JIT blocks stay disabled
 * for this image generation, same as other private-heap aliases). */
int driver_compat_x64_guest_backing_alias_install(
    const driver_compat_x64_instance_t *instance, uint32_t backing_offset,
    uint64_t guest_base, uint32_t size, uint8_t permissions);
/* Remove ONLY the alias VMA mapping installed by backing_alias_install (or
 * another non-shared private-heap alias at this exact guest_base). Never
 * zeroes or frees backing storage, never touches heap_allocations, and leaves
 * alias_ever_mapped set. After removal, accesses to the old VA fail existing
 * guest range checks. Pair exclusively with backing_alias_install; do NOT use
 * on guest_heap_alloc_alias* aliases whose backing lifetime belongs to
 * free_alias. Allowed while servicing a hostcall or HALTED. */
int driver_compat_x64_guest_backing_alias_remove(
    const driver_compat_x64_instance_t *instance, uint64_t guest_base);
/* Trusted runner helpers may build a guest object (for example, one TX skb)
 * while the guest is halted. This is the halted-state counterpart of the
 * hostcall-gated alias allocator. */
int driver_compat_x64_guest_heap_alloc_alias_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t alias_base, uint8_t permissions, uint64_t *guest_address_out);
/* Return the exact live alias size while servicing a hostcall. */
int driver_compat_x64_guest_heap_alias_size(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint64_t *size_out);
/* Halted-state counterpart used by trusted runner helpers. */
int driver_compat_x64_guest_heap_alias_size_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint64_t *size_out);

/* Bounded per-instance heap for trusted ABI hostcalls. The default mutations
 * are accepted only while servicing a hostcall; the *_quiescent variants are
 * for trusted host-side setup while the guest is HALTED, and the *_staged
 * variants are for trusted loader staging while it is READY. Allocations are
 * 16-byte aligned, zeroed, and limited by the fixed heap region and allocation
 * table. */
int driver_compat_x64_guest_heap_alloc(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t *guest_address_out);
/* Windows pool compatibility uses a guest-local tag checked by the matching
 * tagged free operation. Tag zero is reserved for untagged guest allocations. */
int driver_compat_x64_guest_heap_alloc_tagged(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint32_t allocation_tag, uint64_t *guest_address_out);
/* Trusted host-side PnP object setup runs while the guest is halted. */
int driver_compat_x64_guest_heap_alloc_tagged_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint32_t allocation_tag, uint64_t *guest_address_out);
int driver_compat_x64_guest_heap_free(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address);
int driver_compat_x64_guest_heap_free_tagged(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t allocation_tag);
int driver_compat_x64_guest_heap_free_tagged_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t allocation_tag);

/* Trusted loader staging before execution. These variants are accepted only
 * for a READY instance, so an ABI personality can place guest-owned startup
 * objects without opening the guest heap while guest code is running. */
int driver_compat_x64_guest_heap_alloc_staged(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t *guest_address_out);
int driver_compat_x64_guest_heap_free_staged(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address);
/* Trusted runner setup/teardown while the guest is halted between calls. */
int driver_compat_x64_guest_heap_alloc_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t *guest_address_out);
int driver_compat_x64_guest_heap_free_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address);

/* Emit one bounded x86-64 host-native block for the current guest RIP. Guest
 * loads and stores use inline checked offsets into the private image; stores
 * cannot target the code region. The emitted function has the signature
 * `uint64_t block(driver_compat_x64_instance_t *)` under the x86-64 SysV ABI.
 * Unsupported operations fail closed and remain executable by the
 * interpreter. The output buffer must not overlap the instance. Output is
 * data until copied into a W^X-sealed executable mapping. */
int driver_compat_x64_compile_block(
    const driver_compat_x64_instance_t *instance, uint8_t *output,
    uint32_t output_capacity, uint32_t *output_size);

#endif
