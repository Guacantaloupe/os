#include "driver_compat_linux_shims.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "../include/abi/syscall.h"

_Static_assert(DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX == CAP_HANDLE_LIMIT,
               "Linux DMA slots must track the capability-table limit");

static driver_compat_linux_runner_context_t *runner_context_from(
    void *context);
static int linux_x64_canonical_address(uint64_t address);

#define SHIM_COPY_CHUNK 256U
#ifdef OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET
#if (OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET > 4092U) || \
    ((OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET & 3U) != 0)
#error "Linux semaphore count offset must be 4-byte aligned and <= 4092"
#endif
#endif
#ifdef OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET
#define LINUX_SEMAPHORE_EXPORT_COUNT 6U
#else
#define LINUX_SEMAPHORE_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_SPINLOCK_X86_QSPINLOCK_V1
#define LINUX_SPINLOCK_EXPORT_COUNT 16U
#else
#define LINUX_SPINLOCK_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_RWLOCK_X86_QRWLOCK_V1
#define LINUX_RWLOCK_EXPORT_COUNT 10U
#else
#define LINUX_RWLOCK_EXPORT_COUNT 0U
#endif
#if defined(OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE) != \
    defined(OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE) || \
    defined(OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE) != \
    defined(OS_LINUX_DRIVER_DMA_ADDRESS_BITS)
#error "Linux DMA compatibility requires all DMA profile fields"
#endif
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#if !defined(OS_LINUX_DRIVER_MMIO_CAP_HANDLE) || \
    !defined(OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE) || \
    !defined(OS_LINUX_DRIVER_MMIO_PAGES)
#error "Linux PCI iomap compatibility requires an MMIO capability profile"
#endif
#endif
#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
#define LINUX_DMA_EXPORT_COUNT 30U
#else
#define LINUX_DMA_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define LINUX_PCI_MMIO_EXPORT_COUNT 21U
#else
#define LINUX_PCI_MMIO_EXPORT_COUNT 0U
#endif
#define BUILTIN_EXPORT_COUNT \
    (57U + LINUX_SEMAPHORE_EXPORT_COUNT + \
     LINUX_SPINLOCK_EXPORT_COUNT + LINUX_RWLOCK_EXPORT_COUNT + \
     LINUX_DMA_EXPORT_COUNT + LINUX_PCI_MMIO_EXPORT_COUNT)
#define LINUX_GFP_ZONE_MASK 0x7ULL
#define LINUX_SHIM_SCAN_MAX (16U * 1024U * 1024U)
#define LINUX_PRINTK_FORMAT_MAX 256U
#define LINUX_PRINTK_OUTPUT_MAX 80U
#define LINUX_PRINTK_ARGUMENT_MAX 32U
#define LINUX_IRQF_ONESHOT 0x00002000ULL
#define LINUX_PCI_BAR_MASK 0x3FU
#define LINUX_DMA_MAPPING_COHERENT 1U
#define LINUX_DMA_MAPPING_STREAMING 2U
#define LINUX_DMA_BIDIRECTIONAL 0U
#define LINUX_DMA_TO_DEVICE 1U
#define LINUX_DMA_FROM_DEVICE 2U
#define LINUX_X86_RFLAGS_RESERVED 0x2ULL
#define LINUX_X86_RFLAGS_IF DRIVER_COMPAT_X64_RFLAGS_IF
#define LINUX_SPINLOCK_IRQ_MODE_NONE 0U
#define LINUX_SPINLOCK_IRQ_MODE_SAVE 1U
#define LINUX_SPINLOCK_IRQ_MODE_ENABLE 2U

/* A single runner serializes guest hostcalls, so this private staging buffer
 * lets kmemdup handle source/destination overlap without giving guest code a
 * host pointer or overwriting a source in a free heap gap. */
static uint8_t linux_dup_scratch[DRIVER_COMPAT_X64_HEAP_SIZE];

static int bounded_string_matches(const char *a, uint32_t a_length,
                                  const char *b, uint32_t b_length) {
    if (!a || !b || a_length != b_length) return 0;
    for (uint32_t i = 0; i < a_length; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int compare_symbol_names(const char *left, uint32_t left_length,
                                const char *right, uint32_t right_length) {
    uint32_t common = left_length < right_length ? left_length : right_length;
    for (uint32_t i = 0; i < common; ++i) {
        uint8_t a = (uint8_t)left[i];
        uint8_t b = (uint8_t)right[i];
        if (a < b) return -1;
        if (a > b) return 1;
    }
    if (left_length < right_length) return -1;
    if (left_length > right_length) return 1;
    return 0;
}

static int vermagic_has_modversions(
    const driver_compat_linux_shim_profile_t *profile) {
    static const char token[] = "modversions";
    uint32_t cursor = 0;
    if (!profile || !profile->vermagic) return 0;
    while (cursor < profile->vermagic_length) {
        uint32_t start;
        while (cursor < profile->vermagic_length &&
               profile->vermagic[cursor] == ' ')
            ++cursor;
        start = cursor;
        while (cursor < profile->vermagic_length &&
               profile->vermagic[cursor] != ' ')
            ++cursor;
        if (cursor - start == sizeof(token) - 1U &&
            bounded_string_matches(profile->vermagic + start,
                                   (uint32_t)(sizeof(token) - 1U), token,
                                   (uint32_t)(sizeof(token) - 1U)))
            return 1;
    }
    return 0;
}

static const driver_compat_linux_kernel_symbol_crc_t *profile_find_symbol(
    const driver_compat_linux_shim_profile_t *profile,
    const char *name, uint32_t name_length) {
    uint32_t low = 0;
    uint32_t high;
    if (!profile || !name || !name_length) return 0;
    high = profile->kernel_symbol_crc_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2U;
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            &profile->kernel_symbol_crcs[middle];
        int comparison = compare_symbol_names(
            name, name_length, entry->name, entry->name_length);
        if (comparison == 0) return entry;
        if (comparison < 0) high = middle;
        else low = middle + 1U;
    }
    return 0;
}

static int profile_symbol_crc_entry(
    const driver_compat_linux_shim_profile_t *profile,
    const char *name, uint32_t name_length) {
    return profile_find_symbol(profile, name, name_length) != 0;
}

static int namespace_name_valid(const char *name, uint32_t length) {
    static const char module_namespace_prefix[] = "module:";
    if (!name || length >= DRIVER_COMPAT_ELF64_NAMESPACE_NAME_MAX ||
        (length >= sizeof(module_namespace_prefix) - 1U &&
         bounded_string_matches(name, sizeof(module_namespace_prefix) - 1U,
                                module_namespace_prefix,
                                sizeof(module_namespace_prefix) - 1U)))
        return 0;
    for (uint32_t i = 0; i < length; ++i)
        if ((uint8_t)name[i] < 0x20U || (uint8_t)name[i] > 0x7EU)
            return 0;
    return 1;
}

static int guest_span_ok(const driver_compat_x64_instance_t *guest,
                         uint64_t address, uint64_t length,
                         int write_access) {
    uint64_t readonly_end;
    if (!guest || length > UINT32_MAX) return 0;
    readonly_end = (uint64_t)guest->code_size + guest->readonly_data_size;
    if (write_access && length && address < readonly_end) return 0;
    return driver_compat_x64_guest_range_accessible(
        guest, address, (uint32_t)length,
        write_access ? DRIVER_COMPAT_X64_MEMORY_WRITE
                     : DRIVER_COMPAT_X64_MEMORY_READ);
}

static int shim_memcpy(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    uint64_t destination;
    uint64_t source;
    uint64_t length;
    uint8_t scratch[SHIM_COPY_CHUNK];
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    destination = guest->gpr[DRIVER_COMPAT_X64_RDI];
    source = guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!guest_span_ok(guest, source, length, 0) ||
        !guest_span_ok(guest, destination, length, 1))
        return -1;
    for (uint64_t offset = 0; offset < length;) {
        uint32_t chunk = (uint32_t)(length - offset);
        if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
        if (driver_compat_x64_guest_copy_from(
                guest, source + offset, scratch, chunk) != 0 ||
            driver_compat_x64_guest_copy_to(
                guest, destination + offset, scratch, chunk) != 0)
            return -1;
        offset += chunk;
    }
    *return_value = destination;
    return 0;
}

static int shim_memmove(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    uint64_t destination;
    uint64_t source;
    uint64_t length;
    uint8_t scratch[SHIM_COPY_CHUNK];
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    destination = guest->gpr[DRIVER_COMPAT_X64_RDI];
    source = guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!guest_span_ok(guest, source, length, 0) ||
        !guest_span_ok(guest, destination, length, 1))
        return -1;
    if (destination > source && destination - source < length) {
        uint64_t remaining = length;
        while (remaining) {
            uint32_t chunk = remaining > sizeof(scratch)
                ? sizeof(scratch) : (uint32_t)remaining;
            uint64_t offset = remaining - chunk;
            if (driver_compat_x64_guest_copy_from(
                    guest, source + offset, scratch, chunk) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, destination + offset, scratch, chunk) != 0)
                return -1;
            remaining = offset;
        }
    } else {
        for (uint64_t offset = 0; offset < length;) {
            uint32_t chunk = (uint32_t)(length - offset);
            if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
            if (driver_compat_x64_guest_copy_from(
                    guest, source + offset, scratch, chunk) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, destination + offset, scratch, chunk) != 0)
                return -1;
            offset += chunk;
        }
    }
    *return_value = destination;
    return 0;
}

static int shim_memset(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    uint64_t destination;
    uint64_t length;
    uint8_t value;
    uint8_t scratch[SHIM_COPY_CHUNK];
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    destination = guest->gpr[DRIVER_COMPAT_X64_RDI];
    value = (uint8_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!guest_span_ok(guest, destination, length, 1)) return -1;
    for (uint32_t i = 0; i < sizeof(scratch); ++i) scratch[i] = value;
    for (uint64_t offset = 0; offset < length;) {
        uint32_t chunk = (uint32_t)(length - offset);
        if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
        if (driver_compat_x64_guest_copy_to(
                guest, destination + offset, scratch, chunk) != 0)
            return -1;
        offset += chunk;
    }
    *return_value = destination;
    return 0;
}

static int shim_memcmp(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    uint64_t left;
    uint64_t right;
    uint64_t length;
    uint8_t left_scratch[SHIM_COPY_CHUNK];
    uint8_t right_scratch[SHIM_COPY_CHUNK];
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    left = guest->gpr[DRIVER_COMPAT_X64_RDI];
    right = guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!guest_span_ok(guest, left, length, 0) ||
        !guest_span_ok(guest, right, length, 0))
        return -1;
    for (uint64_t offset = 0; offset < length;) {
        uint32_t chunk = (uint32_t)(length - offset);
        if (chunk > sizeof(left_scratch)) chunk = sizeof(left_scratch);
        if (driver_compat_x64_guest_copy_from(
                guest, left + offset, left_scratch, chunk) != 0 ||
            driver_compat_x64_guest_copy_from(
                guest, right + offset, right_scratch, chunk) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk; ++i) {
            if (left_scratch[i] != right_scratch[i]) {
                int difference = (int)left_scratch[i] -
                                 (int)right_scratch[i];
                *return_value = (uint64_t)(int64_t)difference;
                return 0;
            }
        }
        offset += chunk;
    }
    *return_value = 0;
    return 0;
}

static int shim_kmalloc(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    uint64_t address = 0;
    uint64_t size;
    uint64_t gfp_flags;
    int allocation_result;
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    (void)shim_id;
    if (!runner || !runner->guest_page_offset_base || !guest ||
        !return_value) return -1;
    size = guest->gpr[DRIVER_COMPAT_X64_RDI];
    gfp_flags = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (size == 0) {
        *return_value = DRIVER_COMPAT_X64_ZERO_SIZE_PTR;
        return 0;
    }
    /* DMA/high-memory allocation zones still require the DMA broker. */
    if (gfp_flags & LINUX_GFP_ZONE_MASK) {
        *return_value = 0;
        return 0;
    }
    allocation_result = driver_compat_x64_guest_heap_alloc_alias(
        guest, size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &address);
    if (allocation_result < 0) return -1;
    *return_value = allocation_result == 0 ? address : 0;
    return 0;
}

static uint32_t linux_page_allocation_find(
    const driver_compat_linux_runner_context_t *runner,
    uint64_t guest_address) {
    if (!runner) return UINT32_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX; ++i)
        if (runner->page_allocations[i].active == 1U &&
            runner->page_allocations[i].guest_address == guest_address)
            return i;
    return UINT32_MAX;
}

static uint32_t linux_page_allocation_find_handle(
    const driver_compat_linux_runner_context_t *runner,
    uint64_t guest_page_handle) {
    if (!runner || !guest_page_handle) return UINT32_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX; ++i)
        if (runner->page_allocations[i].active == 1U &&
            runner->page_allocations[i].guest_page_handle ==
                guest_page_handle)
            return i;
    return UINT32_MAX;
}

static int linux_page_handle_for_address(
    const driver_compat_linux_runner_context_t *runner,
    uint64_t guest_address, uint64_t *guest_page_handle_out) {
    uint64_t physical_offset, pfn, vmemmap_offset, page_handle;
    if (!runner || !guest_page_handle_out || !runner->guest_page_size ||
        !runner->guest_struct_page_size || !runner->guest_vmemmap_base ||
        guest_address < runner->guest_page_offset_base)
        return -1;
    physical_offset = guest_address - runner->guest_page_offset_base;
    if (physical_offset % runner->guest_page_size) return -1;
    pfn = physical_offset / runner->guest_page_size;
    if (pfn > UINT64_MAX / runner->guest_struct_page_size) return -1;
    vmemmap_offset = pfn * runner->guest_struct_page_size;
    if (vmemmap_offset > UINT64_MAX - runner->guest_vmemmap_base) return -1;
    page_handle = runner->guest_vmemmap_base + vmemmap_offset;
    if (page_handle < runner->guest_vmemmap_base ||
        !linux_x64_canonical_address(page_handle))
        return -1;
    *guest_page_handle_out = page_handle;
    return 0;
}

static int linux_page_descriptor_layout_ready(
    const driver_compat_linux_runner_context_t *runner) {
    return runner && runner->guest_struct_page_size >= 8U &&
        runner->guest_struct_page_flags_offset != UINT32_MAX &&
        runner->guest_struct_page_mapcount_offset != UINT32_MAX &&
        runner->guest_struct_page_refcount_offset != UINT32_MAX;
}

static int linux_page_descriptor_initialize(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t page_handle) {
    uint64_t flags = 0;
    int32_t mapcount = -1;
    int32_t refcount = 1;
    if (!linux_page_descriptor_layout_ready(runner) || !guest ||
        page_handle > UINT64_MAX -
            runner->guest_struct_page_flags_offset ||
        page_handle > UINT64_MAX -
            runner->guest_struct_page_mapcount_offset ||
        page_handle > UINT64_MAX -
            runner->guest_struct_page_refcount_offset ||
        driver_compat_x64_guest_copy_to(
            guest, page_handle + runner->guest_struct_page_flags_offset,
            &flags, sizeof(flags)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, page_handle + runner->guest_struct_page_mapcount_offset,
            &mapcount, sizeof(mapcount)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, page_handle + runner->guest_struct_page_refcount_offset,
            &refcount, sizeof(refcount)) != 0)
        return -1;
    return 0;
}

static int linux_page_order_size(
    const driver_compat_linux_runner_context_t *runner, uint64_t order,
    uint64_t *size_out) {
    uint64_t pages;
    if (!runner || !size_out || !runner->guest_page_size ||
        (runner->guest_page_size & (runner->guest_page_size - 1U)) != 0)
        return -1;
    if (order >= 32U) return 1;
    pages = 1ULL << order;
    if (pages > DRIVER_COMPAT_X64_HEAP_SIZE / runner->guest_page_size)
        return 1;
    *size_out = pages * runner->guest_page_size;
    return 0;
}

static int shim_get_free_pages_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t gfp_flags, uint64_t order, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t size = 0;
    uint64_t address = 0;
    uint32_t slot = UINT32_MAX;
    int result;
    if (!runner || !guest || !return_value ||
        !runner->guest_page_offset_base)
        return -1;
    *return_value = 0;
    if (gfp_flags & LINUX_GFP_ZONE_MASK) return 0;
    result = linux_page_order_size(runner, order, &size);
    if (result != 0) return result < 0 ? -1 : 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX; ++i) {
        if (runner->page_allocations[i].active == 0U) {
            slot = i;
            break;
        }
        if (runner->page_allocations[i].active != 1U) return -1;
    }
    if (slot == UINT32_MAX) return 0;
    result = driver_compat_x64_guest_heap_alloc_alias_aligned(
        guest, size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        runner->guest_page_size, &address);
    if (result < 0) return -1;
    if (result > 0) return 0;
    if ((address & (runner->guest_page_size - 1U)) != 0) {
        if (driver_compat_x64_guest_heap_free_alias(guest, address) != 0)
            return -1;
        return -1;
    }
    runner->page_allocations[slot] = (driver_compat_linux_page_allocation_t){
        .guest_address = address,
        .size = size,
        .order = (uint32_t)order,
        .active = 1U,
    };
    *return_value = address;
    return 0;
}

static int shim_get_free_pages(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest) return -1;
    return shim_get_free_pages_common(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI], return_value);
}

static int shim_get_zeroed_page(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest) return -1;
    return shim_get_free_pages_common(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI], 0U,
        return_value);
}

static int shim_alloc_pages(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t guest_address = 0;
    uint64_t guest_page_handle = 0;
    uint32_t slot;
    int result;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0;
    /* Compound pages require Linux's head/tail encoding and are not exposed
     * until that target-specific state is modeled. */
    if (guest->gpr[DRIVER_COMPAT_X64_RSI] != 0U) return 0;
    if (!runner->guest_vmemmap_base ||
        !linux_page_descriptor_layout_ready(runner))
        return -1;
    result = shim_get_free_pages_common(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI], &guest_address);
    if (result != 0 || !guest_address) return result;
    slot = linux_page_allocation_find(runner, guest_address);
    if (slot == UINT32_MAX ||
        linux_page_handle_for_address(
            runner, guest_address, &guest_page_handle) != 0 ||
        linux_page_allocation_find_handle(runner, guest_page_handle) !=
            UINT32_MAX ||
        driver_compat_x64_guest_heap_alloc_alias_at(
            guest, runner->guest_struct_page_size, guest_page_handle,
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
            16U, &guest_page_handle) != 0) {
        if (driver_compat_x64_guest_heap_free_alias(
                guest, guest_address) != 0)
            return -1;
        if (slot != UINT32_MAX)
            runner->page_allocations[slot] =
                (driver_compat_linux_page_allocation_t){0};
        return -1;
    }
    /* The allocator above returns the selected guest base. Resolve it again
     * from the direct-map address before initializing profile-pinned fields. */
    if (linux_page_handle_for_address(
            runner, guest_address, &guest_page_handle) != 0 ||
        linux_page_descriptor_initialize(
            runner, guest, guest_page_handle) != 0) {
        if (driver_compat_x64_guest_heap_free_alias(
                guest, guest_page_handle) != 0 ||
            driver_compat_x64_guest_heap_free_alias(
                guest, guest_address) != 0) {
            runner->page_allocations[slot].active = 2U;
            return -1;
        }
        runner->page_allocations[slot] =
            (driver_compat_linux_page_allocation_t){0};
        return -1;
    }
    runner->page_allocations[slot].guest_page_handle = guest_page_handle;
    *return_value = guest_page_handle;
    return 0;
}

static int shim_free_pages_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t guest_address, uint64_t order, int page_handle_free,
    uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t expected_size = 0;
    uint64_t alias_size = 0;
    uint64_t page_alias_size = 0;
    uint32_t slot;
    int result;
    if (!runner || !guest || !return_value ||
        !runner->guest_page_offset_base || !runner->guest_page_size ||
        guest_address < runner->guest_page_offset_base ||
        ((guest_address - runner->guest_page_offset_base) %
         runner->guest_page_size) != 0)
        return -1;
    result = linux_page_order_size(runner, order, &expected_size);
    if (result != 0) return -1;
    slot = linux_page_allocation_find(runner, guest_address);
    if (slot == UINT32_MAX ||
        (page_handle_free != 0 && page_handle_free != 1) ||
        ((runner->page_allocations[slot].guest_page_handle != 0U) !=
         (page_handle_free != 0)) ||
        runner->page_allocations[slot].order != (uint32_t)order ||
        runner->page_allocations[slot].size != expected_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, guest_address, &alias_size) != 0 ||
        alias_size != expected_size ||
        (page_handle_free &&
         (driver_compat_x64_guest_heap_alias_size(
              guest, runner->page_allocations[slot].guest_page_handle,
              &page_alias_size) != 0 ||
          page_alias_size != runner->guest_struct_page_size)) ||
        (page_handle_free &&
         driver_compat_x64_guest_heap_free_alias(
             guest, runner->page_allocations[slot].guest_page_handle) != 0) ||
        driver_compat_x64_guest_heap_free_alias(guest, guest_address) != 0)
        return -1;
    runner->page_allocations[slot] =
        (driver_compat_linux_page_allocation_t){0};
    *return_value = 0;
    return 0;
}

static int shim_free_pages(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest) return -1;
    return shim_free_pages_common(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI], 0, return_value);
}

static int shim_free_page(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest) return -1;
    return shim_free_pages_common(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI], 0U, 0,
        return_value);
}

static int shim_free_pages_struct(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t page_handle, order;
    uint32_t slot;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    page_handle = guest->gpr[DRIVER_COMPAT_X64_RDI];
    order = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    slot = linux_page_allocation_find_handle(runner, page_handle);
    if (slot == UINT32_MAX) return -1;
    return shim_free_pages_common(
        context, guest, runner->page_allocations[slot].guest_address,
        order, 1, return_value);
}

static int shim_kfree(void *context, uint32_t shim_id,
                      const driver_compat_x64_instance_t *guest,
                      uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        (guest->gpr[DRIVER_COMPAT_X64_RDI] > UINT32_MAX &&
         linux_page_allocation_find(
             runner, guest->gpr[DRIVER_COMPAT_X64_RDI]) != UINT32_MAX) ||
        driver_compat_x64_guest_heap_free_alias(
            guest, guest->gpr[DRIVER_COMPAT_X64_RDI]) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_kmalloc_array(void *context, uint32_t shim_id,
                              const driver_compat_x64_instance_t *guest,
                              uint64_t *return_value) {
    uint64_t count;
    uint64_t element_size;
    uint64_t gfp_flags;
    uint64_t address = 0;
    uint64_t size;
    int allocation_result;
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    (void)shim_id;
    if (!runner || !runner->guest_page_offset_base || !guest ||
        !return_value) return -1;
    count = guest->gpr[DRIVER_COMPAT_X64_RDI];
    element_size = guest->gpr[DRIVER_COMPAT_X64_RSI];
    gfp_flags = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!count || !element_size) {
        *return_value = DRIVER_COMPAT_X64_ZERO_SIZE_PTR;
        return 0;
    }
    if (count > UINT64_MAX / element_size ||
        (gfp_flags & LINUX_GFP_ZONE_MASK)) {
        *return_value = 0;
        return 0;
    }
    size = count * element_size;
    allocation_result = driver_compat_x64_guest_heap_alloc_alias(
        guest, size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &address);
    if (allocation_result < 0) return -1;
    *return_value = allocation_result == 0 ? address : 0;
    return 0;
}

static int shim_kfree_sensitive(void *context, uint32_t shim_id,
                                const driver_compat_x64_instance_t *guest,
                                uint64_t *return_value) {
    /* Guest heap frees always clear the complete allocation before reuse. */
    return shim_kfree(context, shim_id, guest, return_value);
}

static void shim_clear_scratch(uint64_t length) {
    volatile uint8_t *bytes = linux_dup_scratch;
    if (length > sizeof(linux_dup_scratch))
        length = sizeof(linux_dup_scratch);
    for (uint64_t i = 0; i < length; ++i) bytes[i] = 0;
}

static int shim_duplicate_bytes(
    void *context, const driver_compat_x64_instance_t *guest, uint64_t source,
    uint64_t length, int append_terminator, uint64_t gfp_flags,
    uint64_t *address_out) {
    uint64_t address = 0;
    uint64_t allocation_size;
    int allocation_result;
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);

    if (!runner || !runner->guest_page_offset_base || !guest || !address_out ||
        (append_terminator != 0 &&
                                   append_terminator != 1)) return -1;
    *address_out = 0;
    if (!length && !append_terminator) {
        *address_out = DRIVER_COMPAT_X64_ZERO_SIZE_PTR;
        return 0;
    }
    if ((gfp_flags & LINUX_GFP_ZONE_MASK) ||
        length > DRIVER_COMPAT_X64_HEAP_SIZE -
                     (uint32_t)append_terminator)
        return 0;
    if (length && (!source || !guest_span_ok(guest, source, length, 0)))
        return -1;
    allocation_size = length + (uint32_t)append_terminator;

    uint64_t copied = 0;
    while (copied < length) {
        uint32_t chunk = (uint32_t)(length - copied);
        if (chunk > SHIM_COPY_CHUNK) chunk = SHIM_COPY_CHUNK;
        if (driver_compat_x64_guest_copy_from(
                guest, source + copied, linux_dup_scratch + copied,
                chunk) != 0) {
            shim_clear_scratch(copied);
            return -1;
        }
        copied += chunk;
    }

    allocation_result = driver_compat_x64_guest_heap_alloc_alias(
        guest, allocation_size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &address);
    if (allocation_result != 0) {
        shim_clear_scratch(length);
        return allocation_result < 0 ? -1 : 0;
    }

    copied = 0;
    while (copied < length) {
        uint32_t chunk = (uint32_t)(length - copied);
        if (chunk > SHIM_COPY_CHUNK) chunk = SHIM_COPY_CHUNK;
        if (driver_compat_x64_guest_copy_to(
                guest, address + copied, linux_dup_scratch + copied,
                chunk) != 0) {
            shim_clear_scratch(length);
            (void)driver_compat_x64_guest_heap_free_alias(guest, address);
            return -1;
        }
        copied += chunk;
    }
    if (append_terminator) {
        const uint8_t terminator = 0;
        if (driver_compat_x64_guest_copy_to(
                guest, address + length, &terminator,
                sizeof(terminator)) != 0) {
            shim_clear_scratch(length);
            (void)driver_compat_x64_guest_heap_free_alias(guest, address);
            return -1;
        }
    }
    shim_clear_scratch(length);
    *address_out = address;
    return 0;
}

static int shim_kmemdup(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    uint64_t address = 0;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    if (shim_duplicate_bytes(
            context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
            guest->gpr[DRIVER_COMPAT_X64_RSI],
            0, guest->gpr[DRIVER_COMPAT_X64_RDX], &address) != 0)
        return -1;
    *return_value = address;
    return 0;
}

static int shim_guest_string_length(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint64_t requested, int require_terminator, uint64_t *length_out) {
    uint8_t scratch[SHIM_COPY_CHUNK];
    uint64_t available;
    uint64_t scan_limit;

    if (!guest || !length_out) return -1;
    *length_out = 0;
    if (!requested) return require_terminator ? -1 : 0;
    if (!address || address >= guest->guest_memory_size) return -1;
    available = (uint64_t)guest->guest_memory_size - address;
    scan_limit = requested;
    if (scan_limit > available) scan_limit = available;
    if (scan_limit > LINUX_SHIM_SCAN_MAX)
        scan_limit = LINUX_SHIM_SCAN_MAX;

    for (uint64_t offset = 0; offset < scan_limit;) {
        uint32_t chunk = (uint32_t)(scan_limit - offset);
        if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
        if (!guest_span_ok(guest, address + offset, chunk, 0) ||
            driver_compat_x64_guest_copy_from(
                guest, address + offset, scratch, chunk) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk; ++i) {
            if (!scratch[i]) {
                *length_out = offset + i;
                return 0;
            }
        }
        offset += chunk;
    }

    if (require_terminator || requested > scan_limit || requested > available)
        return -1;
    *length_out = requested;
    return 0;
}

static int shim_strscpy(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    uint8_t scratch[SHIM_COPY_CHUNK];
    uint8_t terminator = 0;
    uint64_t destination;
    uint64_t source;
    uint64_t count;
    uint64_t source_length;
    uint64_t copied_length;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    destination = guest->gpr[DRIVER_COMPAT_X64_RDI];
    source = guest->gpr[DRIVER_COMPAT_X64_RSI];
    count = guest->gpr[DRIVER_COMPAT_X64_RDX];

    /* Linux strscpy returns -E2BIG without touching either buffer when the
     * destination has zero capacity. */
    if (!count) {
        *return_value = (uint64_t)(int64_t)-7;
        return 0;
    }
    if (count > LINUX_SHIM_SCAN_MAX ||
        !guest_span_ok(guest, destination, count, 1) ||
        shim_guest_string_length(
            guest, source, count, 0, &source_length) != 0)
        return -1;

    copied_length = source_length < count ? source_length : count - 1U;
    /* The kernel API leaves overlapping source/destination behavior
     * undefined. This implementation safely gives it memmove semantics. */
    if (destination > source && destination - source < copied_length) {
        uint64_t remaining = copied_length;
        while (remaining) {
            uint32_t chunk = remaining > sizeof(scratch)
                ? (uint32_t)sizeof(scratch) : (uint32_t)remaining;
            uint64_t offset = remaining - chunk;
            if (driver_compat_x64_guest_copy_from(
                    guest, source + offset, scratch, chunk) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, destination + offset, scratch, chunk) != 0)
                return -1;
            remaining = offset;
        }
    } else {
        for (uint64_t offset = 0; offset < copied_length;) {
            uint32_t chunk = (uint32_t)(copied_length - offset);
            if (chunk > sizeof(scratch)) chunk = (uint32_t)sizeof(scratch);
            if (driver_compat_x64_guest_copy_from(
                    guest, source + offset, scratch, chunk) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, destination + offset, scratch, chunk) != 0)
                return -1;
            offset += chunk;
        }
    }

    if (driver_compat_x64_guest_copy_to(
            guest, destination + copied_length, &terminator,
            sizeof(terminator)) != 0)
        return -1;
    *return_value = source_length >= count
        ? (uint64_t)(int64_t)-7 : copied_length;
    return 0;
}

static int shim_strlen(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    uint64_t available;
    uint64_t length;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value || !guest->guest_memory_size) return -1;
    uint64_t address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!address || address >= guest->guest_memory_size) return -1;
    available = (uint64_t)guest->guest_memory_size - address;
    if (shim_guest_string_length(guest, address, available, 1, &length) != 0)
        return -1;
    *return_value = length;
    return 0;
}

static int shim_kstrdup(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    uint64_t source;
    uint64_t available;
    uint64_t length;
    uint64_t address = 0;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    source = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!source || source >= guest->guest_memory_size) return -1;
    available = (uint64_t)guest->guest_memory_size - source;
    if (available > DRIVER_COMPAT_X64_HEAP_SIZE)
        available = DRIVER_COMPAT_X64_HEAP_SIZE;
    if (shim_guest_string_length(guest, source, available, 1, &length) != 0)
        return -1;
    if (length >= DRIVER_COMPAT_X64_HEAP_SIZE) {
        *return_value = 0;
        return 0;
    }
    if (shim_duplicate_bytes(
            context, guest, source, length, 1,
            guest->gpr[DRIVER_COMPAT_X64_RSI], &address) != 0)
        return -1;
    *return_value = address;
    return 0;
}

static int shim_kstrndup(void *context, uint32_t shim_id,
                         const driver_compat_x64_instance_t *guest,
                         uint64_t *return_value) {
    uint64_t source;
    uint64_t maximum;
    uint64_t length;
    uint64_t address = 0;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    source = guest->gpr[DRIVER_COMPAT_X64_RDI];
    maximum = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (shim_guest_string_length(guest, source, maximum, 0, &length) != 0)
        return -1;
    if (shim_duplicate_bytes(
            context, guest, source, length, 1,
            guest->gpr[DRIVER_COMPAT_X64_RDX], &address) != 0)
        return -1;
    *return_value = address;
    return 0;
}

static int shim_strnlen(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    uint64_t length;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    uint64_t maximum = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!maximum) {
        *return_value = 0;
        return 0;
    }
    if (shim_guest_string_length(
            guest, guest->gpr[DRIVER_COMPAT_X64_RDI], maximum, 0,
            &length) != 0)
        return -1;
    *return_value = length;
    return 0;
}

static int shim_string_compare(
    const driver_compat_x64_instance_t *guest, uint64_t left,
    uint64_t right, uint64_t maximum, int bounded, uint64_t *result_out) {
    uint8_t left_scratch[SHIM_COPY_CHUNK];
    uint8_t right_scratch[SHIM_COPY_CHUNK];
    uint64_t offset = 0;
    uint64_t limit = maximum;

    if (!guest || !result_out || (bounded != 0 && bounded != 1)) return -1;
    if (bounded && !limit) {
        *result_out = 0;
        return 0;
    }
    if (!left || !right) return -1;
    if (!bounded || limit > LINUX_SHIM_SCAN_MAX)
        limit = LINUX_SHIM_SCAN_MAX;

    while (offset < limit) {
        uint64_t left_available;
        uint64_t right_available;
        if (left > guest->guest_memory_size ||
            right > guest->guest_memory_size ||
            offset > (uint64_t)guest->guest_memory_size - left ||
            offset > (uint64_t)guest->guest_memory_size - right)
            return -1;
        left_available = (uint64_t)guest->guest_memory_size - left - offset;
        right_available =
            (uint64_t)guest->guest_memory_size - right - offset;
        uint64_t chunk64 = limit - offset;
        if (chunk64 > sizeof(left_scratch)) chunk64 = sizeof(left_scratch);
        if (chunk64 > left_available) chunk64 = left_available;
        if (chunk64 > right_available) chunk64 = right_available;
        if (!chunk64) return -1;
        uint32_t chunk = (uint32_t)chunk64;
        if (!guest_span_ok(guest, left + offset, chunk, 0) ||
            !guest_span_ok(guest, right + offset, chunk, 0) ||
            driver_compat_x64_guest_copy_from(
                guest, left + offset, left_scratch, chunk) != 0 ||
            driver_compat_x64_guest_copy_from(
                guest, right + offset, right_scratch, chunk) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk; ++i) {
            if (left_scratch[i] != right_scratch[i]) {
                *result_out = (uint64_t)(int64_t)(
                    left_scratch[i] < right_scratch[i] ? -1 : 1);
                return 0;
            }
            if (!left_scratch[i]) {
                *result_out = 0;
                return 0;
            }
        }
        offset += chunk;
    }
    if (maximum > limit) return -1;
    if (!bounded) return -1;
    *result_out = 0;
    return 0;
}

static int shim_strcmp(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_string_compare(
        guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        guest->gpr[DRIVER_COMPAT_X64_RSI], UINT64_MAX, 0, return_value);
}

static int shim_strncmp(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_string_compare(
        guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        guest->gpr[DRIVER_COMPAT_X64_RSI],
        guest->gpr[DRIVER_COMPAT_X64_RDX], 1, return_value);
}

static int shim_strchr_common(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint8_t target, int search_last, uint64_t *result_out) {
    uint8_t scratch[SHIM_COPY_CHUNK];
    uint64_t available;
    uint64_t limit;
    uint64_t last_match = 0;

    if (!guest || !result_out || !address ||
        address >= guest->guest_memory_size)
        return -1;
    available = (uint64_t)guest->guest_memory_size - address;
    limit = available < LINUX_SHIM_SCAN_MAX
        ? available : LINUX_SHIM_SCAN_MAX;
    for (uint64_t offset = 0; offset < limit;) {
        uint32_t chunk = (uint32_t)(limit - offset);
        if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
        if (!guest_span_ok(guest, address + offset, chunk, 0) ||
            driver_compat_x64_guest_copy_from(
                guest, address + offset, scratch, chunk) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk; ++i) {
            uint64_t current = address + offset + i;
            if (scratch[i] == target) {
                if (!search_last) {
                    *result_out = current;
                    return 0;
                }
                last_match = current;
            }
            if (!scratch[i]) {
                *result_out = last_match;
                return 0;
            }
        }
        offset += chunk;
    }
    return -1;
}

static int shim_strchr(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_strchr_common(
        guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        (uint8_t)guest->gpr[DRIVER_COMPAT_X64_RSI], 0, return_value);
}

static int shim_strrchr(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_strchr_common(
        guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        (uint8_t)guest->gpr[DRIVER_COMPAT_X64_RSI], 1, return_value);
}

static int shim_memchr_common(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    int search_for_different_byte) {
    uint8_t scratch[SHIM_COPY_CHUNK];
    uint64_t address;
    uint64_t length;
    uint8_t target;

    if (!guest || !return_value) return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    target = (uint8_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!length) {
        *return_value = 0;
        return 0;
    }
    if (!address || length > LINUX_SHIM_SCAN_MAX ||
        !guest_span_ok(guest, address, length, 0))
        return -1;

    for (uint64_t offset = 0; offset < length;) {
        uint32_t chunk = (uint32_t)(length - offset);
        if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
        if (driver_compat_x64_guest_copy_from(
                guest, address + offset, scratch, chunk) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk; ++i) {
            int matches = scratch[i] == target;
            if (matches != search_for_different_byte) {
                *return_value = address + offset + i;
                return 0;
            }
        }
        offset += chunk;
    }
    *return_value = 0;
    return 0;
}

static int shim_memchr(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    return shim_memchr_common(guest, return_value, 0);
}

static int shim_memchr_inv(void *context, uint32_t shim_id,
                           const driver_compat_x64_instance_t *guest,
                           uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    return shim_memchr_common(guest, return_value, 1);
}

static int printk_append(char output[LINUX_PRINTK_OUTPUT_MAX],
                         uint32_t *length, char value) {
    if (!output || !length) return -1;
    if (*length < LINUX_PRINTK_OUTPUT_MAX - 1U)
        output[(*length)++] = value;
    return 0;
}

static int printk_append_repeat(char output[LINUX_PRINTK_OUTPUT_MAX],
                                uint32_t *length, char value,
                                uint32_t count) {
    for (uint32_t i = 0; i < count; ++i)
        if (printk_append(output, length, value) != 0) return -1;
    return 0;
}

static int printk_next_argument(
    const driver_compat_x64_instance_t *guest, uint32_t argument_index,
    uint64_t *value_out) {
    static const uint8_t argument_registers[] = {
        DRIVER_COMPAT_X64_RSI, DRIVER_COMPAT_X64_RDX,
        DRIVER_COMPAT_X64_RCX, DRIVER_COMPAT_X64_R8,
        DRIVER_COMPAT_X64_R9,
    };
    if (!guest || !value_out ||
        argument_index >= LINUX_PRINTK_ARGUMENT_MAX)
        return -1;
    if (argument_index < sizeof(argument_registers)) {
        *value_out = guest->gpr[argument_registers[argument_index]];
        return 0;
    }

    uint64_t stack = guest->gpr[DRIVER_COMPAT_X64_RSP];
    uint64_t stack_index = argument_index - sizeof(argument_registers);
    if (!stack || stack > UINT64_MAX - sizeof(uint64_t) ||
        stack_index > (UINT64_MAX - stack - sizeof(uint64_t)) /
                          sizeof(uint64_t))
        return -1;
    uint64_t address = stack + sizeof(uint64_t) +
                       stack_index * sizeof(uint64_t);
    if (!guest_span_ok(guest, address, sizeof(*value_out), 0) ||
        driver_compat_x64_guest_copy_from(
            guest, address, value_out, sizeof(*value_out)) != 0)
        return -1;
    return 0;
}

static int printk_append_guest_string(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    char output[LINUX_PRINTK_OUTPUT_MAX], uint32_t *output_length,
    uint32_t width, int precision, int left_align) {
    static const char null_string[] = "(null)";
    char text[LINUX_PRINTK_OUTPUT_MAX - 1U];
    uint32_t length = 0;
    uint32_t limit = precision >= 0
        ? (uint32_t)precision : (uint32_t)sizeof(text);
    int terminated = 0;
    if (!guest || !output || !output_length) return -1;
    if (!address) {
        limit = limit < sizeof(null_string) - 1U
            ? limit : (uint32_t)sizeof(null_string) - 1U;
        for (; length < limit; ++length) text[length] = null_string[length];
    } else {
        for (; length < limit; ++length) {
            uint8_t value;
            if (!guest_span_ok(guest, address + length, 1U, 0) ||
                driver_compat_x64_guest_copy_from(
                    guest, address + length, &value, 1U) != 0)
                return -1;
            if (!value) {
                terminated = 1;
                break;
            }
            text[length] = (char)value;
        }
        if (precision < 0 && !terminated) return -1;
    }
    uint32_t padding = width > length ? width - length : 0U;
    if (!left_align && printk_append_repeat(
            output, output_length, ' ', padding) != 0)
        return -1;
    for (uint32_t i = 0; i < length; ++i)
        if (printk_append(output, output_length, text[i]) != 0) return -1;
    if (left_align && printk_append_repeat(
            output, output_length, ' ', padding) != 0)
        return -1;
    return 0;
}

static int printk_format_integer(
    const driver_compat_x64_instance_t *guest, uint32_t *argument_index,
    char output[LINUX_PRINTK_OUTPUT_MAX], uint32_t *output_length,
    uint32_t width, int precision, uint32_t bits, uint32_t base,
    int is_signed, int uppercase, int alternate, int zero_pad,
    int left_align, int plus_sign, int space_sign, int force_pointer) {
    char reverse_digits[64];
    char prefix[3];
    uint32_t prefix_length = 0;
    uint32_t digit_count = 0;
    uint64_t raw;
    uint64_t magnitude;
    int negative = 0;
    uint64_t argument;
    if (!guest || !argument_index || !output || !output_length ||
        (bits != 8U && bits != 16U && bits != 32U && bits != 64U) ||
        (base != 8U && base != 10U && base != 16U) ||
        printk_next_argument(guest, (*argument_index)++, &argument) != 0)
        return -1;

    raw = bits == 64U ? argument : argument & ((1ULL << bits) - 1ULL);
    if (is_signed) {
        int64_t signed_value;
        if (bits == 64U) {
            signed_value = (int64_t)raw;
        } else if (raw & (1ULL << (bits - 1U))) {
            signed_value = (int64_t)(raw | ~((1ULL << bits) - 1ULL));
        } else {
            signed_value = (int64_t)raw;
        }
        negative = signed_value < 0;
        magnitude = negative
            ? (uint64_t)(-(signed_value + 1)) + 1U
            : (uint64_t)signed_value;
        if (negative) prefix[prefix_length++] = '-';
        else if (plus_sign) prefix[prefix_length++] = '+';
        else if (space_sign) prefix[prefix_length++] = ' ';
    } else {
        magnitude = raw;
    }

    if (force_pointer || (alternate && base == 16U && magnitude)) {
        prefix[prefix_length++] = '0';
        prefix[prefix_length++] = uppercase ? 'X' : 'x';
    }

    if (magnitude || precision != 0) {
        do {
            uint32_t digit = (uint32_t)(magnitude % base);
            reverse_digits[digit_count++] = (char)(digit < 10U
                ? '0' + digit
                : (uppercase ? 'A' : 'a') + digit - 10U);
            magnitude /= base;
        } while (magnitude && digit_count < sizeof(reverse_digits));
    }
    uint32_t precision_zeroes = precision > (int)digit_count
        ? (uint32_t)precision - digit_count : 0U;
    if (alternate && base == 8U && !prefix_length &&
        ((!digit_count && precision_zeroes == 0U) ||
         (precision_zeroes == 0U &&
          reverse_digits[digit_count - 1U] != '0')))
        prefix[prefix_length++] = '0';
    uint32_t core_length = prefix_length + precision_zeroes + digit_count;
    uint32_t padding = width > core_length ? width - core_length : 0U;
    if (!left_align && !(zero_pad && precision < 0) &&
        printk_append_repeat(output, output_length, ' ', padding) != 0)
        return -1;
    for (uint32_t i = 0; i < prefix_length; ++i)
        if (printk_append(output, output_length, prefix[i]) != 0) return -1;
    if (!left_align && zero_pad && precision < 0 &&
        printk_append_repeat(output, output_length, '0', padding) != 0)
        return -1;
    if (printk_append_repeat(
            output, output_length, '0', precision_zeroes) != 0)
        return -1;
    while (digit_count)
        if (printk_append(output, output_length,
                          reverse_digits[--digit_count]) != 0)
            return -1;
    if (left_align && printk_append_repeat(
            output, output_length, ' ', padding) != 0)
        return -1;
    return 0;
}

static int shim_printk(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    char format[LINUX_PRINTK_FORMAT_MAX];
    char output[LINUX_PRINTK_OUTPUT_MAX] = {0};
    uint32_t format_length = 0;
    uint32_t output_length = 0;
    uint32_t argument_index = 0;
    uint64_t format_address;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    format_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!format_address) return -1;
    for (; format_length < sizeof(format); ++format_length) {
        uint8_t value;
        if (!guest_span_ok(guest, format_address + format_length, 1U, 0) ||
            driver_compat_x64_guest_copy_from(
                guest, format_address + format_length, &value, 1U) != 0)
            return -1;
        if (!value) break;
        format[format_length] = (char)value;
    }
    if (format_length == sizeof(format)) return -1;

    uint32_t cursor = 0;
    if (format_length >= 2U && (uint8_t)format[0] == 1U &&
        ((format[1] >= '0' && format[1] <= '7') || format[1] == 'c'))
        cursor = 2U;
    while (cursor < format_length) {
        char current = format[cursor++];
        if (current != '%') {
            if (printk_append(output, &output_length, current) != 0)
                return -1;
            continue;
        }

        int left_align = 0, plus_sign = 0, space_sign = 0;
        int alternate = 0, zero_pad = 0;
        while (cursor < format_length) {
            char flag = format[cursor];
            if (flag == '-') left_align = 1;
            else if (flag == '+') plus_sign = 1;
            else if (flag == ' ') space_sign = 1;
            else if (flag == '#') alternate = 1;
            else if (flag == '0') zero_pad = 1;
            else break;
            cursor++;
        }
        uint32_t width = 0;
        while (cursor < format_length && format[cursor] >= '0' &&
               format[cursor] <= '9') {
            uint32_t digit = (uint32_t)(format[cursor++] - '0');
            if (width > (LINUX_PRINTK_OUTPUT_MAX - 1U - digit) / 10U)
                return -1;
            width = width * 10U + digit;
        }
        int precision = -1;
        if (cursor < format_length && format[cursor] == '.') {
            cursor++;
            precision = 0;
            while (cursor < format_length && format[cursor] >= '0' &&
                   format[cursor] <= '9') {
                precision = precision * 10 + (format[cursor++] - '0');
                if (precision > (int)LINUX_PRINTK_OUTPUT_MAX - 1) return -1;
            }
        }

        enum { PRINTK_LEN_DEFAULT, PRINTK_LEN_HH, PRINTK_LEN_H,
               PRINTK_LEN_L, PRINTK_LEN_LL, PRINTK_LEN_Z } length_kind =
                   PRINTK_LEN_DEFAULT;
        if (cursor < format_length && format[cursor] == 'h') {
            cursor++;
            if (cursor < format_length && format[cursor] == 'h') {
                cursor++;
                length_kind = PRINTK_LEN_HH;
            } else {
                length_kind = PRINTK_LEN_H;
            }
        } else if (cursor < format_length && format[cursor] == 'l') {
            cursor++;
            if (cursor < format_length && format[cursor] == 'l') {
                cursor++;
                length_kind = PRINTK_LEN_LL;
            } else {
                length_kind = PRINTK_LEN_L;
            }
        } else if (cursor < format_length && format[cursor] == 'z') {
            cursor++;
            length_kind = PRINTK_LEN_Z;
        }
        if (cursor >= format_length) return -1;

        char conversion = format[cursor++];
        if (conversion == '%') {
            if (printk_append(output, &output_length, '%') != 0) return -1;
            continue;
        }
        if (conversion == 's') {
            uint64_t argument;
            if (length_kind != PRINTK_LEN_DEFAULT ||
                printk_next_argument(guest, argument_index++, &argument) != 0 ||
                printk_append_guest_string(
                    guest, argument, output, &output_length, width,
                    precision, left_align) != 0)
                return -1;
            continue;
        }
        if (conversion == 'c') {
            uint64_t argument;
            if (length_kind != PRINTK_LEN_DEFAULT || precision >= 0 ||
                printk_next_argument(guest, argument_index++, &argument) != 0)
                return -1;
            char value = (char)(uint8_t)argument;
            uint32_t value_length = value ? 1U : 2U;
            uint32_t padding = width > value_length
                ? width - value_length : 0U;
            if (!left_align && printk_append_repeat(
                    output, &output_length, ' ', padding) != 0)
                return -1;
            if (!value) {
                if (printk_append(output, &output_length, '\\') != 0 ||
                    printk_append(output, &output_length, '0') != 0)
                    return -1;
            } else if (printk_append(output, &output_length, value) != 0) {
                return -1;
            }
            if (left_align && printk_append_repeat(
                    output, &output_length, ' ', padding) != 0)
                return -1;
            continue;
        }

        uint32_t base;
        int is_signed = 0, uppercase = 0, force_pointer = 0;
        if (conversion == 'd' || conversion == 'i') {
            base = 10U;
            is_signed = 1;
        } else if (conversion == 'u') {
            base = 10U;
        } else if (conversion == 'x' || conversion == 'X') {
            base = 16U;
            uppercase = conversion == 'X';
        } else if (conversion == 'o') {
            base = 8U;
        } else if (conversion == 'p') {
            if (length_kind != PRINTK_LEN_DEFAULT) return -1;
            if (cursor < format_length &&
                ((format[cursor] >= 'A' && format[cursor] <= 'Z') ||
                 (format[cursor] >= 'a' && format[cursor] <= 'z')))
                return -1;
            base = 16U;
            force_pointer = 1;
        } else {
            return -1;
        }
        uint32_t bits = force_pointer ? 64U :
            length_kind == PRINTK_LEN_HH ? 8U :
            length_kind == PRINTK_LEN_H ? 16U :
            length_kind == PRINTK_LEN_DEFAULT ? 32U : 64U;
        if (printk_format_integer(
                guest, &argument_index, output, &output_length,
                width, precision, bits, base, is_signed, uppercase,
                alternate, zero_pad, left_align, plus_sign, space_sign,
                force_pointer) != 0)
            return -1;
    }

    (void)syscall1(SYS_DEBUG_LOG, (uint64_t)(uintptr_t)output);
    *return_value = output_length;
    return 0;
}

static driver_compat_linux_runner_context_t *runner_context_from(
    void *context) {
    driver_compat_linux_runner_context_t *runner =
        (driver_compat_linux_runner_context_t *)context;
    if (!runner || runner->abi_version !=
                       DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION)
        return 0;
    return runner;
}

static int mutex_guest_address_valid(
    const driver_compat_x64_instance_t *guest, uint64_t address) {
    return address && !(address & (sizeof(uint64_t) - 1U)) &&
           guest_span_ok(guest, address, sizeof(uint64_t), 1);
}

static driver_compat_linux_mutex_state_t *mutex_state_find(
    driver_compat_linux_runner_context_t *runner, uint64_t address) {
    if (!runner || !address) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i)
        if (runner->mutexes[i].guest_address == address)
            return &runner->mutexes[i];
    return 0;
}

static driver_compat_linux_mutex_state_t *mutex_state_get(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t address,
    int create) {
    driver_compat_linux_mutex_state_t *free_state = 0;
    if (!runner_context_from(runner) ||
        !mutex_guest_address_valid(guest, address))
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i) {
        driver_compat_linux_mutex_state_t *state = &runner->mutexes[i];
        if (state->guest_address == address) return state;
        if (!state->guest_address && !free_state) free_state = state;
    }
    if (!create || !free_state) return 0;
    *free_state = (driver_compat_linux_mutex_state_t){
        .guest_address = address,
    };
    return free_state;
}

static int shim_mutex_init_common(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t address, name_length;
    int named = shim_id == DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT;
    if (!runner || !guest || !return_value) return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (named) {
        uint64_t name = guest->gpr[DRIVER_COMPAT_X64_RSI];
        uint64_t key = guest->gpr[DRIVER_COMPAT_X64_RDX];
        if (shim_guest_string_length(guest, name, 128U, 1,
                                     &name_length) != 0 ||
            (key && !guest_span_ok(guest, key, 1U, 0)))
            return -1;
    }
    driver_compat_linux_mutex_state_t *state =
        mutex_state_get(runner, guest, address, 1);
    if (!state || state->locked) return -1;
    *return_value = 0;
    return 0;
}

static int shim_mutex_acquire(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    int try_only = shim_id == DRIVER_COMPAT_LINUX_SHIM_MUTEX_TRYLOCK;
    if (!runner || !guest || !return_value) return -1;
    driver_compat_linux_mutex_state_t *state = mutex_state_get(
        runner, guest, guest->gpr[DRIVER_COMPAT_X64_RDI], 1);
    if (!state) return -1;
    if (state->locked) {
        if (!try_only) return -1;
        *return_value = 0;
        return 0;
    }
    state->locked = 1;
    *return_value = try_only ? 1U : 0U;
    return 0;
}

static int shim_mutex_unlock(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    driver_compat_linux_mutex_state_t *state = mutex_state_get(
        runner, guest, guest->gpr[DRIVER_COMPAT_X64_RDI], 0);
    if (!state || !state->locked) return -1;
    state->locked = 0;
    *return_value = 0;
    return 0;
}

static int shim_mutex_is_locked(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t address;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!mutex_guest_address_valid(guest, address)) return -1;
    driver_compat_linux_mutex_state_t *state =
        mutex_state_find(runner, address);
    *return_value = state && state->locked ? 1U : 0U;
    return 0;
}

static int shim_mutex_destroy(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t address;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!mutex_guest_address_valid(guest, address)) return -1;
    driver_compat_linux_mutex_state_t *state =
        mutex_state_find(runner, address);
    if (state && state->locked) return -1;
    if (state) *state = (driver_compat_linux_mutex_state_t){0};
    *return_value = 0;
    return 0;
}

#ifdef OS_LINUX_DRIVER_SPINLOCK_X86_QSPINLOCK_V1
static int spinlock_guest_address_valid(
    const driver_compat_x64_instance_t *guest, uint64_t address) {
    return address && !(address & (sizeof(uint32_t) - 1U)) &&
           guest_span_ok(guest, address, sizeof(uint32_t), 1);
}

static driver_compat_linux_spinlock_state_t *spinlock_state_find(
    driver_compat_linux_runner_context_t *runner, uint64_t address) {
    if (!runner || !address) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SPINLOCK_MAX; ++i)
        if (runner->spinlocks[i].guest_address == address)
            return &runner->spinlocks[i];
    return 0;
}

static driver_compat_linux_spinlock_state_t *spinlock_state_get(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t address,
    int create) {
    driver_compat_linux_spinlock_state_t *free_state = 0;
    if (!runner_context_from(runner) ||
        !spinlock_guest_address_valid(guest, address))
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SPINLOCK_MAX; ++i) {
        driver_compat_linux_spinlock_state_t *state = &runner->spinlocks[i];
        if (state->guest_address == address) return state;
        if (!state->guest_address && !free_state) free_state = state;
    }
    if (!create || !free_state) return 0;
    *free_state = (driver_compat_linux_spinlock_state_t){
        .guest_address = address,
    };
    return free_state;
}

static int spinlock_guest_word_read(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint32_t *word) {
    return !word || !spinlock_guest_address_valid(guest, address) ||
           driver_compat_x64_guest_copy_from(
               guest, address, word, sizeof(*word)) != 0 ? -1 : 0;
}

static int spinlock_guest_word_write(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint32_t word) {
    return !spinlock_guest_address_valid(guest, address) ||
           driver_compat_x64_guest_copy_to(
               (driver_compat_x64_instance_t *)(uintptr_t)guest,
               address, &word, sizeof(word)) != 0 ? -1 : 0;
}

static int shim_spinlock_operation(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    driver_compat_linux_spinlock_state_t *state;
    uint64_t address, flags = 0;
    uint32_t lock_word;
    int try_only = 0;
    uint32_t irq_mode = LINUX_SPINLOCK_IRQ_MODE_NONE;
    if (!runner || !guest || !return_value) return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];

    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_IS_LOCKED) {
        if (spinlock_guest_word_read(guest, address, &lock_word) != 0)
            return -1;
        state = spinlock_state_find(runner, address);
        *return_value = (state && state->locked) || lock_word ? 1U : 0U;
        return 0;
    }

    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK ||
        shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_BH ||
        shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE ||
        shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQ) {
        uint32_t expected_mode = LINUX_SPINLOCK_IRQ_MODE_NONE;
        if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE)
            expected_mode = LINUX_SPINLOCK_IRQ_MODE_SAVE;
        else if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQ)
            expected_mode = LINUX_SPINLOCK_IRQ_MODE_ENABLE;
        state = spinlock_state_get(runner, guest, address, 0);
        if (!state || !state->locked || state->irq_mode != expected_mode)
            return -1;
        if (expected_mode == LINUX_SPINLOCK_IRQ_MODE_SAVE) {
            flags = guest->gpr[DRIVER_COMPAT_X64_RSI];
            if (flags != state->irq_flags ||
                (flags != LINUX_X86_RFLAGS_RESERVED &&
                 flags != (LINUX_X86_RFLAGS_RESERVED |
                           LINUX_X86_RFLAGS_IF)))
                return -1;
        }
        if (spinlock_guest_word_write(guest, address, 0U) != 0)
            return -1;
        if (expected_mode == LINUX_SPINLOCK_IRQ_MODE_SAVE) {
            runner->virtual_irq_enabled =
                (uint32_t)((flags & LINUX_X86_RFLAGS_IF) != 0);
            if (driver_compat_x64_set_virtual_irq_enabled(
                    (driver_compat_x64_instance_t *)(uintptr_t)guest,
                    (int)runner->virtual_irq_enabled) != 0)
                return -1;
        } else if (expected_mode == LINUX_SPINLOCK_IRQ_MODE_ENABLE) {
            runner->virtual_irq_enabled = 1U;
            if (driver_compat_x64_set_virtual_irq_enabled(
                    (driver_compat_x64_instance_t *)(uintptr_t)guest, 1) != 0)
                return -1;
        }
        state->locked = 0;
        state->irq_flags = 0;
        state->irq_mode = LINUX_SPINLOCK_IRQ_MODE_NONE;
        *return_value = 0;
        return 0;
    }

    switch (shim_id) {
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_BH:
        try_only = 1;
        break;
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQ:
        try_only = 1;
        irq_mode = LINUX_SPINLOCK_IRQ_MODE_ENABLE;
        break;
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQSAVE:
        try_only = 1;
        irq_mode = LINUX_SPINLOCK_IRQ_MODE_SAVE;
        break;
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE_NESTED:
        irq_mode = LINUX_SPINLOCK_IRQ_MODE_SAVE;
        break;
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQ:
        irq_mode = LINUX_SPINLOCK_IRQ_MODE_ENABLE;
        break;
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NESTED:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NEST_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_BH:
        break;
    default:
        return -1;
    }

    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NEST_LOCK) {
        uint64_t nest_lock = guest->gpr[DRIVER_COMPAT_X64_RSI];
        if (!nest_lock || !guest_span_ok(guest, nest_lock, 1U, 0))
            return -1;
    }

    state = spinlock_state_get(runner, guest, address, 1);
    if (!state) return -1;
    flags = (guest->rflags & LINUX_X86_RFLAGS_IF)
        ? (LINUX_X86_RFLAGS_RESERVED | LINUX_X86_RFLAGS_IF)
        : LINUX_X86_RFLAGS_RESERVED;
    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQSAVE) {
        uint64_t flags_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
        if (!flags_address || (flags_address & 7U) ||
            !guest_span_ok(guest, flags_address, sizeof(flags), 1) ||
            driver_compat_x64_guest_copy_to(
                (driver_compat_x64_instance_t *)(uintptr_t)guest,
                flags_address, &flags, sizeof(flags)) != 0)
            return -1;
    }
    if (spinlock_guest_word_read(guest, address, &lock_word) != 0)
        return -1;
    if (state->locked || lock_word) {
        if (!try_only) return -1;
        if (irq_mode == LINUX_SPINLOCK_IRQ_MODE_SAVE) {
            runner->virtual_irq_enabled = 0U;
            if (driver_compat_x64_set_virtual_irq_enabled(
                    (driver_compat_x64_instance_t *)(uintptr_t)guest, 0) != 0)
                return -1;
        }
        *return_value = 0;
        return 0;
    }
    if (spinlock_guest_word_write(guest, address, 1U) != 0)
        return -1;
    state->locked = 1U;
    state->irq_mode = irq_mode;
    state->irq_flags = irq_mode == LINUX_SPINLOCK_IRQ_MODE_SAVE ? flags : 0;
    if (irq_mode != LINUX_SPINLOCK_IRQ_MODE_NONE) {
        runner->virtual_irq_enabled = 0U;
        if (driver_compat_x64_set_virtual_irq_enabled(
                (driver_compat_x64_instance_t *)(uintptr_t)guest, 0) != 0)
            return -1;
    }
    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE ||
        shim_id == DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE_NESTED)
        *return_value = flags;
    else
        *return_value = try_only ? 1U : 0U;
    return 0;
}
#endif

#ifdef OS_LINUX_DRIVER_RWLOCK_X86_QRWLOCK_V1
#define LINUX_QRWLOCK_WRITER_WAITING 0x100U
#define LINUX_QRWLOCK_WRITER_LOCKED 0x0FFU
#define LINUX_QRWLOCK_WRITER_MASK 0x1FFU
#define LINUX_QRWLOCK_READER_SHIFT 9U

static int rwlock_guest_address_valid(
    const driver_compat_x64_instance_t *guest, uint64_t address) {
    return address && !(address & (sizeof(uint32_t) - 1U)) &&
           guest_span_ok(guest, address, 2U * sizeof(uint32_t), 1);
}

static driver_compat_linux_rwlock_state_t *rwlock_state_get(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t address,
    int create) {
    driver_compat_linux_rwlock_state_t *free_state = 0;
    if (!runner_context_from(runner) ||
        !rwlock_guest_address_valid(guest, address))
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_RWLOCK_MAX; ++i) {
        driver_compat_linux_rwlock_state_t *state = &runner->rwlocks[i];
        if (state->guest_address == address) return state;
        if (!state->guest_address && !free_state) free_state = state;
    }
    if (!create || !free_state) return 0;
    *free_state = (driver_compat_linux_rwlock_state_t){
        .guest_address = address,
    };
    return free_state;
}

static int rwlock_guest_word_read(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint32_t *word) {
    return !word || !rwlock_guest_address_valid(guest, address) ||
           driver_compat_x64_guest_copy_from(
               guest, address, word, sizeof(*word)) != 0 ? -1 : 0;
}

static int rwlock_guest_word_write(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint32_t word) {
    return !rwlock_guest_address_valid(guest, address) ||
           driver_compat_x64_guest_copy_to(
               (driver_compat_x64_instance_t *)(uintptr_t)guest,
               address, &word, sizeof(word)) != 0 ? -1 : 0;
}

static int shim_rwlock_operation(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    driver_compat_linux_rwlock_state_t *state;
    uint64_t address;
    uint32_t lock_word, writer_bits, reader_count;
    int is_read, is_try, is_unlock;
    if (!runner || !guest || !return_value) return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    switch (shim_id) {
    case DRIVER_COMPAT_LINUX_SHIM_READ_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_READ_LOCK_BH:
        is_read = 1; is_try = 0; is_unlock = 0; break;
    case DRIVER_COMPAT_LINUX_SHIM_READ_TRYLOCK:
        is_read = 1; is_try = 1; is_unlock = 0; break;
    case DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK_BH:
        is_read = 1; is_try = 0; is_unlock = 1; break;
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK_BH:
        is_read = 0; is_try = 0; is_unlock = 0; break;
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_TRYLOCK:
        is_read = 0; is_try = 1; is_unlock = 0; break;
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK_BH:
        is_read = 0; is_try = 0; is_unlock = 1; break;
    default:
        return -1;
    }
    state = rwlock_state_get(runner, guest, address, !is_unlock);
    if (!state || rwlock_guest_word_read(guest, address, &lock_word) != 0)
        return -1;
    writer_bits = lock_word & LINUX_QRWLOCK_WRITER_MASK;
    reader_count = lock_word >> LINUX_QRWLOCK_READER_SHIFT;
    if ((writer_bits != 0U &&
         writer_bits != LINUX_QRWLOCK_WRITER_LOCKED &&
         writer_bits != LINUX_QRWLOCK_WRITER_WAITING) ||
        (writer_bits == LINUX_QRWLOCK_WRITER_LOCKED && reader_count))
        return -1;
    state->reader_count = reader_count;
    state->writer_locked = writer_bits == LINUX_QRWLOCK_WRITER_LOCKED;

    if (is_unlock) {
        if (writer_bits == LINUX_QRWLOCK_WRITER_WAITING) return -1;
        if (is_read) {
            if (state->writer_locked || !state->reader_count) return -1;
            --state->reader_count;
            lock_word = state->reader_count << LINUX_QRWLOCK_READER_SHIFT;
        } else {
            if (!state->writer_locked) return -1;
            state->writer_locked = 0U;
            lock_word = 0U;
        }
        if (rwlock_guest_word_write(guest, address, lock_word) != 0)
            return -1;
        *return_value = 0;
        return 0;
    }

    if (is_read) {
        if (state->writer_locked || writer_bits == LINUX_QRWLOCK_WRITER_WAITING) {
            if (is_try) {
                *return_value = 0;
                return 0;
            }
            return -1;
        }
        if (state->reader_count >= (UINT32_MAX >> LINUX_QRWLOCK_READER_SHIFT))
            return -1;
        ++state->reader_count;
        lock_word = state->reader_count << LINUX_QRWLOCK_READER_SHIFT;
    } else {
        if (state->writer_locked || state->reader_count || writer_bits) {
            if (is_try) {
                *return_value = 0;
                return 0;
            }
            return -1;
        }
        state->writer_locked = 1U;
        lock_word = LINUX_QRWLOCK_WRITER_LOCKED;
    }
    if (rwlock_guest_word_write(guest, address, lock_word) != 0) return -1;
    *return_value = is_try ? 1U : 0U;
    return 0;
}
#endif

#ifdef OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET
static int shim_semaphore_operation(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t semaphore_address, count_address;
    uint32_t count;
    int decrement = 0;
    if (!runner || !guest || !return_value ||
        runner->semaphore_count_offset !=
            OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET)
        return -1;
    semaphore_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!semaphore_address ||
        semaphore_address > UINT64_MAX - runner->semaphore_count_offset)
        return -1;
    count_address = semaphore_address + runner->semaphore_count_offset;
    if ((count_address & 3U) || !guest_span_ok(
            guest, count_address, sizeof(count), 1) ||
        driver_compat_x64_guest_copy_from(
            guest, count_address, &count, sizeof(count)) != 0 ||
        count > INT32_MAX)
        return -1;

    switch (shim_id) {
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_INTERRUPTIBLE:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_KILLABLE:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TRYLOCK:
        decrement = 1;
        if (!count) {
            if (shim_id == DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TRYLOCK) {
                *return_value = 1U;
                return 0;
            }
            /* There is no guest waiter queue or scheduler in this runner. */
            return -1;
        }
        break;
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TIMEOUT: {
        int64_t timeout = (int64_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
        decrement = 1;
        if (!count) {
            if (timeout <= 0) {
                *return_value = (uint64_t)(int64_t)-62; /* -ETIME */
                return 0;
            }
            /* Positive timeouts need a scheduler and guest timer model. */
            return -1;
        }
        break;
    }
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_UP:
        if (count == INT32_MAX) return -1;
        ++count;
        break;
    default:
        return -1;
    }

    if (decrement) --count;
    if (driver_compat_x64_guest_copy_to(
            (driver_compat_x64_instance_t *)(uintptr_t)guest,
            count_address, &count, sizeof(count)) != 0)
        return -1;
    *return_value = 0;
    return 0;
}
#endif

static int shim_request_irq_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t *return_value, int threaded_api) {
    driver_compat_linux_runner_context_t *irq = runner_context_from(context);
    uint64_t irq_number, handler, thread_handler, flags, name, dev_id;
    uint64_t name_length;
    if (!guest || !return_value) return -1;
    irq_number = guest->gpr[DRIVER_COMPAT_X64_RDI];
    handler = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (threaded_api) {
        thread_handler = guest->gpr[DRIVER_COMPAT_X64_RDX];
        flags = guest->gpr[DRIVER_COMPAT_X64_RCX];
        name = guest->gpr[DRIVER_COMPAT_X64_R8];
        dev_id = guest->gpr[DRIVER_COMPAT_X64_R9];
    } else {
        thread_handler = 0;
        flags = guest->gpr[DRIVER_COMPAT_X64_RDX];
        name = guest->gpr[DRIVER_COMPAT_X64_RCX];
        dev_id = guest->gpr[DRIVER_COMPAT_X64_R8];
    }
    if (!irq || irq->irq_cap_handle >= CAP_HANDLE_LIMIT ||
        irq->linux_irq_number == UINT32_MAX) {
        *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
        return 0;
    }
    int default_primary = threaded_api && !handler && thread_handler;
    int threaded_pair = threaded_api && handler && thread_handler;
    int bad_thread_flags = threaded_api && thread_handler &&
        ((flags != 0 && flags != LINUX_IRQF_ONESHOT) ||
         (handler && flags != LINUX_IRQF_ONESHOT));
    if (irq_number > UINT32_MAX ||
        irq_number != irq->linux_irq_number ||
        (!handler && !default_primary) ||
        (!threaded_api && (flags || thread_handler)) ||
        (threaded_api && !thread_handler && flags) || bad_thread_flags ||
        (handler &&
         (handler > UINT32_MAX ||
          !driver_compat_x64_is_verified_entry(guest, handler) ||
          (guest->hostcall_count && handler >= guest->hostcall_thunk_start))) ||
        (thread_handler &&
         (thread_handler > UINT32_MAX ||
          !driver_compat_x64_is_verified_entry(guest, thread_handler) ||
          (guest->hostcall_count &&
           thread_handler >= guest->hostcall_thunk_start))) ||
        !name ||
        shim_guest_string_length(guest, name, 128U, 1, &name_length) != 0 ||
        (threaded_api && threaded_pair && !(flags & LINUX_IRQF_ONESHOT))) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    if (irq->registered) {
        *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
        return 0;
    }
    if (irq->endpoint_cap_handle < 0) {
        int64_t endpoint = (int64_t)syscall0(SYS_EP_CREATE);
        if (endpoint < 0 || endpoint >= (int64_t)CAP_HANDLE_LIMIT) {
            *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
            return 0;
        }
        irq->endpoint_cap_handle = (int32_t)endpoint;
    }
    if ((int64_t)syscall2(SYS_IRQ_BIND, irq->irq_cap_handle,
                          (uint32_t)irq->endpoint_cap_handle) != 0) {
        (void)syscall2(SYS_CAP_REVOKE,
                       (uint32_t)irq->endpoint_cap_handle,
                       CAP_READ | CAP_WRITE | CAP_GRANT);
        irq->endpoint_cap_handle = -1;
        *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
        return 0;
    }
    irq->handler_offset = (uint32_t)handler;
    irq->thread_handler_offset = (uint32_t)thread_handler;
    irq->dev_id = dev_id;
    irq->registered = 1;
    *return_value = 0;
    return 0;
}

static int shim_request_irq(void *context, uint32_t shim_id,
                            const driver_compat_x64_instance_t *guest,
                            uint64_t *return_value) {
    (void)shim_id;
    return shim_request_irq_common(context, guest, return_value, 0);
}

static int shim_request_threaded_irq(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_request_irq_common(context, guest, return_value, 1);
}

static int shim_free_irq(void *context, uint32_t shim_id,
                         const driver_compat_x64_instance_t *guest,
                         uint64_t *return_value) {
    driver_compat_linux_runner_context_t *irq = runner_context_from(context);
    uint64_t irq_number, dev_id;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    irq_number = guest->gpr[DRIVER_COMPAT_X64_RDI];
    dev_id = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!irq || irq->irq_cap_handle >= CAP_HANDLE_LIMIT ||
        irq_number != irq->linux_irq_number || irq->callback_active)
        return -1;
    if (!irq->registered) {
        *return_value = 0;
        return 0;
    }
    if (irq->dev_id != dev_id ||
        (int64_t)syscall1(SYS_IRQ_UNBIND, irq->irq_cap_handle) != 0)
        return -1;
    irq->registered = 0;
    irq->handler_offset = 0;
    irq->thread_handler_offset = 0;
    irq->dev_id = 0;
    *return_value = 0;
    return 0;
}

#define LINUX_MMIO_MAPPING_FREE 0U
#define LINUX_MMIO_MAPPING_ACTIVE 1U
#define LINUX_MMIO_MAPPING_REVOKE_PENDING 2U

static uint64_t linux_mmio_host_slot_base(uint32_t slot) {
    return DRIVER_COMPAT_LINUX_MMIO_HOST_BASE +
           (uint64_t)slot * DRIVER_COMPAT_LINUX_MMIO_SLOT_STRIDE;
}

static uint64_t linux_mmio_guest_slot_base(uint32_t slot) {
    return DRIVER_COMPAT_LINUX_MMIO_GUEST_BASE +
           (uint64_t)slot * DRIVER_COMPAT_LINUX_MMIO_SLOT_STRIDE;
}

static int linux_mmio_unmap_slot(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, uint32_t slot) {
    driver_compat_linux_mmio_mapping_t *mapping;
    if (!runner || !guest || slot >= DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX ||
        runner->mmio_cap_handle >= CAP_HANDLE_LIMIT)
        return -1;
    mapping = &runner->mmio_mappings[slot];
    if (mapping->state == LINUX_MMIO_MAPPING_REVOKE_PENDING) {
        if ((int64_t)syscall2(SYS_MMIO_UNMAP, runner->mmio_cap_handle,
                              linux_mmio_host_slot_base(slot)) != 0)
            return -1;
        *mapping = (driver_compat_linux_mmio_mapping_t){0};
        return 0;
    }
    if (mapping->state != LINUX_MMIO_MAPPING_ACTIVE ||
        !mapping->reference_count)
        return -1;
    if (mapping->reference_count > 1U) {
        mapping->reference_count--;
        return 0;
    }
    if (driver_compat_x64_mmio_region_remove(
            guest, linux_mmio_guest_slot_base(slot)) != 0)
        return -1;
    mapping->state = LINUX_MMIO_MAPPING_REVOKE_PENDING;
    mapping->reference_count = 0U;
    if ((int64_t)syscall2(SYS_MMIO_UNMAP, runner->mmio_cap_handle,
                          linux_mmio_host_slot_base(slot)) != 0)
        return -1;
    *mapping = (driver_compat_linux_mmio_mapping_t){0};
    return 0;
}

static int linux_mmio_map(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t physical,
    uint64_t size, uint64_t *return_value) {
    uint64_t cap_bytes, cap_end, request_end;
    uint64_t mapped_physical, mapped_end, mapped_bytes;
    uint64_t page_offset, pages, total_pages = 0U;
    uint32_t free_slot = DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX;
    if (!guest || !return_value) return -1;
    *return_value = 0;
    if (!runner || runner->mmio_cap_handle >= CAP_HANDLE_LIMIT ||
        !runner->mmio_pages || runner->mmio_pages > 4096U ||
        (runner->mmio_physical_base &
         (DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U)) ||
        !size || physical > UINT64_MAX - size)
        return 0;
    cap_bytes = (uint64_t)runner->mmio_pages *
                DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    if (runner->mmio_physical_base > UINT64_MAX - cap_bytes)
        return 0;
    cap_end = runner->mmio_physical_base + cap_bytes;
    request_end = physical + size;
    if (physical < runner->mmio_physical_base || request_end > cap_end)
        return 0;
    mapped_physical = physical &
        ~(DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U);
    mapped_end = (request_end + DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U) &
        ~(DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U);
    if (mapped_end < request_end || mapped_physical < runner->mmio_physical_base)
        return 0;
    page_offset = (mapped_physical - runner->mmio_physical_base) /
                  DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    mapped_bytes = mapped_end - mapped_physical;
    pages = mapped_bytes / DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    if (!pages || page_offset > runner->mmio_pages ||
        pages > runner->mmio_pages - page_offset ||
        mapped_bytes > UINT64_MAX - DRIVER_COMPAT_LINUX_MMIO_GUEST_BASE ||
        physical - mapped_physical >
            UINT64_MAX - DRIVER_COMPAT_LINUX_MMIO_GUEST_BASE)
        return 0;

    if (mapped_bytes > DRIVER_COMPAT_LINUX_MMIO_SLOT_STRIDE ||
        pages > UINT32_MAX)
        return 0;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX; ++i) {
        driver_compat_linux_mmio_mapping_t *mapping =
            &runner->mmio_mappings[i];
        if (mapping->state == LINUX_MMIO_MAPPING_ACTIVE) {
            if (mapping->requested_physical == physical &&
                mapping->requested_size == size) {
                if (mapping->reference_count == UINT32_MAX) return 0;
                mapping->reference_count++;
                *return_value = mapping->guest_pointer;
                return 0;
            }
            total_pages += mapping->mapped_pages;
        } else if (mapping->state ==
                   LINUX_MMIO_MAPPING_REVOKE_PENDING) {
            total_pages += mapping->mapped_pages;
        } else if (mapping->state == LINUX_MMIO_MAPPING_FREE &&
                   free_slot == DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX) {
            free_slot = i;
        } else if (mapping->state != LINUX_MMIO_MAPPING_FREE) {
            return -1;
        }
    }
    if (free_slot == DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX ||
        total_pages > runner->mmio_pages ||
        pages > runner->mmio_pages - total_pages)
        return 0;

    if ((int64_t)syscall5(
            SYS_MMIO_MAP, runner->mmio_cap_handle,
            linux_mmio_host_slot_base(free_slot), page_offset, pages,
            MMIO_MAP_WRITE) != 0)
        return 0;
    driver_compat_linux_mmio_mapping_t *mapping =
        &runner->mmio_mappings[free_slot];
    mapping->requested_physical = physical;
    mapping->requested_size = size;
    mapping->guest_pointer = linux_mmio_guest_slot_base(free_slot) +
                             (physical - mapped_physical);
    mapping->mapped_pages = (uint32_t)pages;
    mapping->reference_count = 1U;
    if (driver_compat_x64_mmio_region_install(
            (driver_compat_x64_instance_t *)(uintptr_t)guest,
            linux_mmio_guest_slot_base(free_slot), mapped_bytes,
            (volatile void *)(uintptr_t)
                linux_mmio_host_slot_base(free_slot),
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE) != 0) {
        mapping->state = LINUX_MMIO_MAPPING_REVOKE_PENDING;
        mapping->reference_count = 0U;
        if ((int64_t)syscall2(SYS_MMIO_UNMAP, runner->mmio_cap_handle,
                              linux_mmio_host_slot_base(free_slot)) != 0)
            return -1;
        *mapping = (driver_compat_linux_mmio_mapping_t){0};
        return 0;
    }
    mapping->state = LINUX_MMIO_MAPPING_ACTIVE;
    *return_value = mapping->guest_pointer;
    return 0;
}

static int shim_ioremap(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    (void)shim_id;
    return linux_mmio_map(
        runner_context_from(context), guest,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : 0, return_value);
}

static int shim_iounmap(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t pointer;
    (void)shim_id;
    if (!guest || !return_value || !runner) return -1;
    pointer = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0U; i < DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX; ++i) {
        if (runner->mmio_mappings[i].state ==
                LINUX_MMIO_MAPPING_ACTIVE &&
            runner->mmio_mappings[i].guest_pointer == pointer) {
            if (linux_mmio_unmap_slot(
                    runner, (driver_compat_x64_instance_t *)(uintptr_t)guest,
                    i) != 0)
                return -1;
            *return_value = 0U;
            return 0;
        }
    }
    return -1;
}

#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
static int shim_pci_iomap_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t bar_argument, uint64_t offset, uint64_t requested_length,
    int exact_length, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    kernel_device_info_t device_info = {0};
    uint64_t physical, size, cap_bytes, cap_end;
    uint64_t device_pointer;
    if (!guest || !return_value) return -1;
    *return_value = 0;
    device_pointer = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!runner || !device_pointer || bar_argument >= 6U ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        (runner->pci_guest_device &&
         runner->pci_guest_device != device_pointer) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != device_pointer) ||
        !runner->mmio_pages || runner->mmio_pages > 4096U ||
        !guest_span_ok(guest, device_pointer, 1U, 0) ||
        driver_pci_get_info(runner->mmio_device_cap_handle,
                            &device_info) != 0)
        return 0;

    const kernel_device_bar_info_t *bar = &device_info.bars[bar_argument];
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) || !bar->size ||
        bar->base > UINT64_MAX - bar->size || offset >= bar->size ||
        runner->mmio_physical_base > UINT64_MAX -
            (uint64_t)runner->mmio_pages *
                DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE)
        return 0;

    size = bar->size - offset;
    if (exact_length) {
        if (!requested_length || requested_length > size) return 0;
        size = requested_length;
    } else if (requested_length && requested_length < size) {
        size = requested_length;
    }
    if (!size || bar->base > UINT64_MAX - offset) return 0;
    physical = bar->base + offset;
    cap_bytes = (uint64_t)runner->mmio_pages *
                DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    cap_end = runner->mmio_physical_base + cap_bytes;
    if (physical < runner->mmio_physical_base || physical >= cap_end ||
        size > cap_end - physical)
        return 0;
    return linux_mmio_map(runner, guest, physical, size, return_value);
}

static int shim_pci_iomap(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_iomap_common(
        context, guest,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : UINT64_MAX,
        0, guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0, 0,
        return_value);
}

static int shim_pci_iomap_range(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_iomap_common(
        context, guest,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : UINT64_MAX,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0, 0,
        return_value);
}

static int shim_pcim_iomap_range(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_iomap_common(
        context, guest,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : UINT64_MAX,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0, 1,
        return_value);
}

static int shim_pci_iounmap(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t pointer;
    (void)shim_id;
    if (!guest || !return_value || !runner) return -1;
    pointer = guest->gpr[DRIVER_COMPAT_X64_RSI];
    for (uint32_t i = 0U; i < DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX; ++i) {
        if (runner->mmio_mappings[i].state ==
                LINUX_MMIO_MAPPING_ACTIVE &&
            runner->mmio_mappings[i].guest_pointer == pointer) {
            if (linux_mmio_unmap_slot(
                    runner, (driver_compat_x64_instance_t *)(uintptr_t)guest,
                    i) != 0)
                return -1;
            *return_value = 0U;
            return 0;
        }
    }
    return -1;
}

#define LINUX_PCI_COMMAND_MEMORY_ENABLE (1U << 1)

static int shim_pci_enable_device_common(
    void *context, const driver_compat_x64_instance_t *guest,
    int memory_only, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    kernel_device_info_t device_info = {0};
    uint64_t pdev;
    if (!guest || !return_value || !runner) return -1;
    *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!pdev || !guest_span_ok(guest, pdev, 1U, 0)) return 0;
    if (runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        runner->pci_memory_decode_enabled > 1U ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev) ||
        (runner->pci_enable_references &&
         (!runner->pci_memory_decode_enabled ||
          runner->pci_guest_device != pdev)) ||
        (!runner->pci_enable_references &&
         (runner->pci_memory_decode_enabled != (runner->pci_guest_device != 0))))
        return -1;
    if (runner->pci_enable_references == UINT32_MAX) {
        *return_value = (uint64_t)(int64_t)-75; /* -EOVERFLOW */
        return 0;
    }
    if (driver_pci_get_info(runner->mmio_device_cap_handle,
                            &device_info) != 0) {
        *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
        return 0;
    }
    if (!memory_only) {
        for (uint32_t i = 0; i < 6U; ++i) {
            if ((device_info.bars[i].flags &
                 (KERNEL_DEVICE_BAR_PRESENT | KERNEL_DEVICE_BAR_IO)) ==
                (KERNEL_DEVICE_BAR_PRESENT | KERNEL_DEVICE_BAR_IO)) {
                *return_value = (uint64_t)(int64_t)-95; /* -EOPNOTSUPP */
                return 0;
            }
        }
    }
    if (!runner->pci_enable_references) {
        if (driver_pci_command_update(
                runner->mmio_device_cap_handle,
                LINUX_PCI_COMMAND_MEMORY_ENABLE, 0) != 0) {
            *return_value = (uint64_t)(int64_t)-5; /* -EIO */
            return 0;
        }
        runner->pci_guest_device = pdev;
        runner->pci_memory_decode_enabled = 1U;
    }
    runner->pci_enable_references++;
    *return_value = 0;
    return 0;
}

static int shim_pci_enable_device(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_enable_device_common(context, guest, 0, return_value);
}

static int shim_pci_enable_device_mem(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_enable_device_common(context, guest, 1, return_value);
}

static int shim_pci_disable_device(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t pdev;
    (void)shim_id;
    if (!guest || !return_value || !runner) return -1;
    *return_value = 0;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!pdev || !guest_span_ok(guest, pdev, 1U, 0)) return -1;
    if (runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        runner->pci_memory_decode_enabled > 1U ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev) ||
        (runner->pci_enable_references &&
         (!runner->pci_memory_decode_enabled ||
          runner->pci_guest_device != pdev)) ||
        (!runner->pci_enable_references &&
         runner->pci_memory_decode_enabled != (runner->pci_guest_device != 0)))
        return -1;
    if (!runner->pci_enable_references) return 0;
    if (runner->pci_enable_references > 1U) {
        runner->pci_enable_references--;
        return 0;
    }
    if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          runner->mmio_device_cap_handle, 0U) != 0)
        return -1;
    runner->pci_enable_references = 0;
#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
    if (runner->dma_device_cap_handle == runner->mmio_device_cap_handle) {
        runner->dma_bus_master_requested = 0U;
        runner->dma_bus_master_enabled = 0U;
    }
#endif
    return 0;
}

#define LINUX_PCIBIOS_DEVICE_NOT_FOUND 0x86U
#define LINUX_PCIBIOS_BAD_REGISTER_NUMBER 0x87U

static int shim_pci_read_config(
    void *context, const driver_compat_x64_instance_t *guest,
    uint8_t width, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t pdev, where, output;
    uint32_t value = 0;
    uint32_t bytes = width / 8U;
    if (!guest || !return_value || !runner) return -1;
    *return_value = LINUX_PCIBIOS_DEVICE_NOT_FOUND;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    where = guest->gpr[DRIVER_COMPAT_X64_RSI];
    output = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!pdev || !guest_span_ok(guest, pdev, 1U, 0) ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev) ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;
    if (where > 4095U || where + bytes > 4096U ||
        (where & (bytes - 1U))) {
        *return_value = LINUX_PCIBIOS_BAD_REGISTER_NUMBER;
        return 0;
    }
    if (!output || !guest_span_ok(guest, output, bytes, 1)) {
        *return_value = LINUX_PCIBIOS_BAD_REGISTER_NUMBER;
        return 0;
    }
    if ((int64_t)syscall4(SYS_DEVICE_PCI_CONFIG_READ,
                          runner->mmio_device_cap_handle, where, width,
                          (uint64_t)(uintptr_t)&value) != 0)
        return 0;
    if (driver_compat_x64_guest_copy_to(
            guest, output, &value, bytes) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_pci_read_config_byte(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_read_config(context, guest, 8U, return_value);
}

static int shim_pci_read_config_word(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_read_config(context, guest, 16U, return_value);
}

static int shim_pci_read_config_dword(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_read_config(context, guest, 32U, return_value);
}

/* Region requests are leases in this runner only. The manifest capability is
 * the actual security boundary and must cover the complete memory BAR. */
static int shim_pci_bar_authorized(
    const driver_compat_linux_runner_context_t *runner,
    const kernel_device_info_t *device_info, uint32_t bar_index) {
    const kernel_device_bar_info_t *bar;
    uint64_t cap_bytes, cap_end, bar_end;
    if (!runner || !device_info || bar_index >= 6U) return -22; /* -EINVAL */
    bar = &device_info->bars[bar_index];
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT)) return -22;
    if (bar->flags & KERNEL_DEVICE_BAR_IO) return -95; /* -EOPNOTSUPP */
    if (!bar->size || bar->base > UINT64_MAX - bar->size ||
        !runner->mmio_pages || runner->mmio_pages > 4096U)
        return -16; /* -EBUSY: resource cannot be granted by this profile */
    cap_bytes = (uint64_t)runner->mmio_pages *
                DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    if (runner->mmio_physical_base > UINT64_MAX - cap_bytes)
        return -16;
    cap_end = runner->mmio_physical_base + cap_bytes;
    bar_end = bar->base + bar->size;
    if (bar->base < runner->mmio_physical_base || bar_end > cap_end)
        return -16;
    return 0;
}

static int shim_pci_request_regions_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint32_t requested_bars, int all_present_bars,
    uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    kernel_device_info_t device_info = {0};
    uint64_t pdev;
    uint32_t bars = requested_bars;
    if (!guest || !return_value || !runner) return -1;
    *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!pdev || !guest_span_ok(guest, pdev, 1U, 0)) return 0;
    if (runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        !runner->mmio_pages || runner->mmio_pages > 4096U ||
        (runner->pci_requested_bars & ~LINUX_PCI_BAR_MASK) ||
        runner->pci_resource_reserved ||
        ((runner->pci_requested_bars != 0U) !=
         (runner->pci_resource_guest_device != 0U)))
        return -1;
    if ((runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev) ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev)) {
        *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
        return 0;
    }
    if (driver_pci_get_info(runner->mmio_device_cap_handle,
                            &device_info) != 0) {
        *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
        return 0;
    }
    uint32_t present_bars = 0;
    for (uint32_t i = 0; i < 6U; ++i)
        if (device_info.bars[i].flags & KERNEL_DEVICE_BAR_PRESENT)
            present_bars |= 1U << i;
    if (all_present_bars) {
        bars = present_bars;
    } else if (bars & ~LINUX_PCI_BAR_MASK) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    } else {
        /* Linux treats selected but absent BARs as empty resources. */
        bars &= present_bars;
    }
    if (!bars) {
        *return_value = 0;
        return 0;
    }
    if (runner->pci_requested_bars & bars) {
        *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
        return 0;
    }
    /* Preflight every BAR before recording any, so selected-region requests
     * remain all-or-nothing when one BAR is unavailable. */
    for (uint32_t i = 0; i < 6U; ++i) {
        if (!(bars & (1U << i))) continue;
        int status = shim_pci_bar_authorized(runner, &device_info, i);
        if (status != 0) {
            *return_value = (uint64_t)(int64_t)status;
            return 0;
        }
    }
    runner->pci_requested_bars |= bars;
    runner->pci_resource_guest_device = pdev;
    *return_value = 0;
    return 0;
}

static int shim_pci_request_region(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest || !return_value) return -1;
    uint64_t bar = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (bar >= 6U) {
        *return_value = (uint64_t)(int64_t)-22;
        return 0;
    }
    return shim_pci_request_regions_common(
        context, guest, 1U << (uint32_t)bar, 0, return_value);
}

static int shim_pci_request_regions(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_request_regions_common(context, guest, 0, 1,
                                           return_value);
}

static int shim_pci_request_selected_regions(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_pci_request_regions_common(
        context, guest, (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI], 0,
        return_value);
}

static int shim_pci_release_regions_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint32_t bars, int all_bars, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev;
    if (!guest || !return_value || !runner) return -1;
    *return_value = 0; /* Linux release APIs return void. */
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!pdev || !guest_span_ok(guest, pdev, 1U, 0) ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        (runner->pci_requested_bars & ~LINUX_PCI_BAR_MASK) ||
        runner->pci_resource_reserved ||
        ((runner->pci_requested_bars != 0U) !=
         (runner->pci_resource_guest_device != 0U)))
        return 0;
    if ((runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev) ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev))
        return 0;
    if (all_bars) bars = LINUX_PCI_BAR_MASK;
    bars &= LINUX_PCI_BAR_MASK;
    runner->pci_requested_bars &= ~bars;
    if (!runner->pci_requested_bars)
        runner->pci_resource_guest_device = 0;
    return 0;
}

static int shim_pci_release_region(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest || !return_value) return -1;
    uint64_t bar = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (bar >= 6U) {
        *return_value = 0;
        return 0;
    }
    return shim_pci_release_regions_common(
        context, guest, 1U << (uint32_t)bar, 0, return_value);
}

static int shim_pci_release_regions(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_release_regions_common(context, guest, 0, 1,
                                           return_value);
}

static int shim_pci_release_selected_regions(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_pci_release_regions_common(
        context, guest, (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI], 0,
        return_value);
}
#endif

#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
static int linux_dma_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner_context_from((void *)(uintptr_t)runner) &&
        runner->dma_device_cap_handle < CAP_HANDLE_LIMIT &&
        runner->dma_broker_cap_handle < CAP_HANDLE_LIMIT &&
        runner->dma_device_cap_handle != runner->dma_broker_cap_handle &&
        runner->dma_device_cap_handle != runner->irq_cap_handle &&
        runner->dma_device_cap_handle != runner->mmio_cap_handle &&
        runner->dma_max_address_bits >= 32U &&
        runner->dma_max_address_bits <= 48U &&
        runner->dma_streaming_address_bits >= 32U &&
        runner->dma_streaming_address_bits <=
            runner->dma_max_address_bits &&
        runner->dma_coherent_address_bits >= 32U &&
        runner->dma_coherent_address_bits <=
            runner->dma_max_address_bits &&
        runner->dma_active_count <= DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX &&
        runner->dma_bus_master_requested <= 1U &&
        runner->dma_bus_master_enabled <= 1U;
}

static int linux_dma_device_matches(
    driver_compat_linux_runner_context_t *runner, uint64_t guest_device,
    int establish) {
    if (!linux_dma_profile_valid(runner) || !guest_device) return 0;
    if (runner->pci_resource_guest_device &&
        runner->pci_resource_guest_device != guest_device)
        return 0;
    if (!runner->dma_guest_device && establish)
        runner->dma_guest_device = guest_device;
    return runner->dma_guest_device == guest_device;
}

static driver_compat_linux_dma_allocation_t *linux_dma_allocation_find(
    driver_compat_linux_runner_context_t *runner, uint64_t guest_base) {
    if (!runner || !guest_base) return NULL;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        if (allocation->active && allocation->guest_base == guest_base)
            return allocation;
    }
    return NULL;
}

static driver_compat_linux_dma_allocation_t *linux_dma_allocation_find_iova(
    driver_compat_linux_runner_context_t *runner, uint64_t iova) {
    if (!runner || !iova || iova == UINT64_MAX) return NULL;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        if (allocation->active && allocation->iova == iova)
            return allocation;
    }
    return NULL;
}

static driver_compat_linux_dma_allocation_t *
linux_dma_allocation_find_iova_range(
    driver_compat_linux_runner_context_t *runner, uint64_t iova,
    uint64_t length, uint64_t *offset_out) {
    if (!runner || !iova || iova == UINT64_MAX || !offset_out) return NULL;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        uint64_t offset;
        if (!allocation->active ||
            allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING ||
            iova < allocation->iova)
            continue;
        offset = iova - allocation->iova;
        if (offset <= allocation->requested_size &&
            length <= allocation->requested_size - offset) {
            *offset_out = offset;
            return allocation;
        }
    }
    return NULL;
}

static int linux_dma_guest_span_overlaps(
    const driver_compat_linux_runner_context_t *runner,
    uint64_t guest_address, uint64_t length) {
    uint64_t end;
    if (!runner || !length || guest_address > UINT64_MAX - length) return 1;
    end = guest_address + length;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        uint64_t base;
        uint64_t span;
        if (!allocation->active) continue;
        if (allocation->mapping_kind == LINUX_DMA_MAPPING_COHERENT) {
            base = allocation->guest_base;
            span = allocation->pages * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
        } else if (allocation->mapping_kind == LINUX_DMA_MAPPING_STREAMING) {
            base = allocation->guest_buffer;
            span = allocation->requested_size;
        } else {
            return 1;
        }
        if (!span || base > UINT64_MAX - span) return 1;
        if (guest_address < base + span && base < end) return 1;
    }
    return 0;
}

static uint32_t linux_dma_address_bits_from_mask(
    uint64_t mask, uint32_t maximum_bits) {
    for (uint32_t bits = 32U; bits <= maximum_bits; ++bits)
        if (mask == ((1ULL << bits) - 1U)) return bits;
    return 0;
}

static int linux_dma_context_quiescent(
    const driver_compat_linux_runner_context_t *runner) {
    if (!runner || !runner->virtual_irq_enabled || runner->callback_active)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i)
        if (runner->mutexes[i].locked) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SPINLOCK_MAX; ++i)
        if (runner->spinlocks[i].locked) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_RWLOCK_MAX; ++i)
        if (runner->rwlocks[i].reader_count ||
            runner->rwlocks[i].writer_locked)
            return 0;
    return 1;
}

static int linux_dma_record_release(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest,
    driver_compat_linux_dma_allocation_t *allocation) {
    driver_dma_buffer_t buffer;
    if (!runner || !guest || !allocation || !allocation->active ||
        allocation->object_cap == UINT64_MAX || !allocation->pages ||
        (allocation->mapping_kind != LINUX_DMA_MAPPING_COHERENT &&
         allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING) ||
        allocation->pages > DRIVER_COMPAT_LINUX_DMA_MAX_PAGES ||
        allocation->cpu_mapped > 1U || allocation->dma_mapped > 1U ||
        allocation->region_installed > 1U)
        return -1;
    if (allocation->region_installed) {
        if (driver_compat_x64_dma_region_remove(
                guest, allocation->guest_base) != 0)
            return -1;
        allocation->region_installed = 0;
    }
    buffer = (driver_dma_buffer_t){
        .object_cap = allocation->object_cap,
        .device_cap = runner->dma_device_cap_handle,
        .virtual_base = allocation->host_base,
        .iova = allocation->iova,
        .pages = allocation->pages,
        .dma_offset_pages = 0,
        .dma_pages = allocation->pages,
        .cpu_mapped = allocation->cpu_mapped,
        .dma_mapped = allocation->dma_mapped,
    };
    if (driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                  &buffer) != 0) {
        allocation->object_cap = buffer.object_cap;
        allocation->cpu_mapped = buffer.cpu_mapped;
        allocation->dma_mapped = buffer.dma_mapped;
        return -1;
    }
    if (!runner->dma_active_count) return -1;
    runner->dma_active_count--;
    *allocation = (driver_compat_linux_dma_allocation_t){0};
    return 0;
}

static int shim_dma_alloc_common(
    void *context, const driver_compat_x64_instance_t *guest_const,
    uint64_t attributes, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    driver_compat_linux_dma_allocation_t *allocation = NULL;
    driver_dma_buffer_t buffer = DRIVER_DMA_BUFFER_INITIALIZER;
    uint64_t guest_device, requested_size, dma_handle_out;
    uint64_t pages, alignment_pages = 1U;
    uint64_t host_base, guest_base;
    uint32_t slot;
    volatile uint8_t *host_bytes;

    if (!runner || !guest || !return_value) return -1;
    *return_value = 0;
    if (attributes != 0 || !linux_dma_profile_valid(runner) ||
        !linux_dma_context_quiescent(runner))
        return 0;
    guest_device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    requested_size = guest->gpr[DRIVER_COMPAT_X64_RSI];
    dma_handle_out = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!linux_dma_device_matches(runner, guest_device, 1) ||
        !requested_size ||
        requested_size > (uint64_t)DRIVER_COMPAT_LINUX_DMA_MAX_PAGES *
                             DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE ||
        !dma_handle_out || (dma_handle_out & 7U) ||
        !guest_span_ok(guest, dma_handle_out, sizeof(uint64_t), 1))
        return 0;

    pages = (requested_size + DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U) /
            DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    while (alignment_pages < pages) alignment_pages <<= 1;
    /* Memory Broker aligned allocations require an object whose page count
     * is a multiple of its alignment, matching Linux's coherent order. */
    pages = alignment_pages;
    for (slot = 0; slot < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++slot)
        if (!runner->dma_allocations[slot].active) break;
    if (slot == DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX) return 0;

    host_base = DRIVER_COMPAT_LINUX_DMA_HOST_BASE +
        (uint64_t)slot * DRIVER_COMPAT_LINUX_DMA_SLOT_STRIDE;
    guest_base = DRIVER_COMPAT_LINUX_DMA_GUEST_BASE +
        (uint64_t)slot * DRIVER_COMPAT_LINUX_DMA_SLOT_STRIDE;
    if (driver_dma_buffer_create_cpu_ex(
            runner->dma_broker_cap_handle,
            runner->dma_device_cap_handle, host_base, pages, alignment_pages,
            0, pages, MEMOBJ_MAP_WRITE, &buffer) != 0) {
        if (buffer.object_cap != UINT64_MAX &&
            driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                      &buffer) != 0)
            return -1;
        return 0;
    }

    host_bytes = (volatile uint8_t *)(uintptr_t)host_base;
    for (uint64_t i = 0; i < pages * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE; ++i)
        host_bytes[i] = 0;
    if (driver_dma_buffer_map_direction_ex(
            &buffer, runner->dma_device_cap_handle,
            DRIVER_DMA_BIDIRECTIONAL,
            (uint8_t)runner->dma_coherent_address_bits) != 0) {
        if (driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                      &buffer) != 0)
            return -1;
        return 0;
    }
    if (driver_compat_x64_dma_region_install(
            guest, guest_base,
            pages * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE,
            (volatile void *)(uintptr_t)host_base,
            DRIVER_COMPAT_X64_MEMORY_READ |
                DRIVER_COMPAT_X64_MEMORY_WRITE) != 0) {
        if (driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                      &buffer) != 0)
            return -1;
        return 0;
    }

    allocation = &runner->dma_allocations[slot];
    *allocation = (driver_compat_linux_dma_allocation_t){
        .guest_base = guest_base,
        .host_base = host_base,
        .iova = buffer.iova,
        .requested_size = requested_size,
        .pages = pages,
        .mapping_kind = LINUX_DMA_MAPPING_COHERENT,
        .object_cap = buffer.object_cap,
        .active = 1U,
        .cpu_mapped = buffer.cpu_mapped,
        .dma_mapped = buffer.dma_mapped,
        .region_installed = 1U,
    };
    runner->dma_active_count++;

    if (driver_compat_x64_guest_copy_to(
            guest, dma_handle_out, &buffer.iova, sizeof(buffer.iova)) != 0) {
        if (linux_dma_record_release(runner, guest, allocation) != 0)
            return -1;
        return 0;
    }
    if (runner->dma_bus_master_requested &&
        !runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(
                SYS_DEVICE_BUS_MASTER,
                runner->dma_device_cap_handle, 1U) != 0) {
            if (linux_dma_record_release(runner, guest, allocation) != 0)
                return -1;
            return 0;
        }
        runner->dma_bus_master_enabled = 1U;
    }
    *return_value = guest_base;
    return 0;
}

static int shim_dma_alloc_coherent(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_alloc_common(context, guest, 0, return_value);
}

static int shim_dma_alloc_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_alloc_common(
        context, guest, guest ? guest->gpr[DRIVER_COMPAT_X64_R8] : UINT64_MAX,
        return_value);
}

static int shim_dma_free_common(
    void *context, const driver_compat_x64_instance_t *guest_const,
    uint64_t attributes, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    uint64_t guest_device, requested_size, guest_base, iova;
    driver_compat_linux_dma_allocation_t *allocation;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0;
    if (attributes != 0 || !linux_dma_profile_valid(runner)) return -1;
    guest_device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    requested_size = guest->gpr[DRIVER_COMPAT_X64_RSI];
    guest_base = guest->gpr[DRIVER_COMPAT_X64_RDX];
    iova = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!linux_dma_device_matches(runner, guest_device, 0) ||
        !(allocation = linux_dma_allocation_find(runner, guest_base)) ||
        allocation->mapping_kind != LINUX_DMA_MAPPING_COHERENT ||
        allocation->requested_size != requested_size ||
        allocation->iova != iova)
        return -1;
    if (runner->dma_active_count == 1U &&
        runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 0U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 0U;
    }
    return linux_dma_record_release(runner, guest, allocation);
}

static int shim_dma_free_coherent(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_free_common(context, guest, 0, return_value);
}

static int shim_dma_free_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_free_common(
        context, guest, guest ? guest->gpr[DRIVER_COMPAT_X64_R8] : UINT64_MAX,
        return_value);
}

static int shim_dma_map_guest_buffer(
    void *context, const driver_compat_x64_instance_t *guest_const,
    uint64_t device, uint64_t guest_buffer, uint64_t requested_size,
    uint64_t direction_argument, uint64_t attributes,
    int enable_bus_master, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    driver_compat_linux_dma_allocation_t *allocation;
    driver_dma_buffer_t buffer = DRIVER_DMA_BUFFER_INITIALIZER;
    uint64_t pages, host_base;
    uint32_t linux_direction, slot;
    driver_dma_direction_t direction;

    if (!runner || !guest || !return_value) return -1;
    *return_value = UINT64_MAX;
    if (!linux_dma_profile_valid(runner) ||
        !linux_dma_context_quiescent(runner))
        return 0;
    linux_direction = (uint32_t)direction_argument;
    if (attributes != 0 || !linux_dma_device_matches(runner, device, 1) ||
        !guest_buffer || !requested_size || requested_size > UINT32_MAX ||
        requested_size > (uint64_t)DRIVER_COMPAT_LINUX_DMA_MAX_PAGES *
                             DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE ||
        direction_argument > LINUX_DMA_FROM_DEVICE ||
        linux_dma_guest_span_overlaps(runner, guest_buffer, requested_size))
        return 0;

    switch (linux_direction) {
    case LINUX_DMA_BIDIRECTIONAL:
        direction = DRIVER_DMA_BIDIRECTIONAL;
        break;
    case LINUX_DMA_TO_DEVICE:
        direction = DRIVER_DMA_TO_DEVICE;
        break;
    case LINUX_DMA_FROM_DEVICE:
        direction = DRIVER_DMA_FROM_DEVICE;
        break;
    default:
        return 0;
    }
    if ((linux_direction != LINUX_DMA_FROM_DEVICE &&
         !guest_span_ok(guest, guest_buffer, requested_size, 0)) ||
        (linux_direction != LINUX_DMA_TO_DEVICE &&
         !guest_span_ok(guest, guest_buffer, requested_size, 1)))
        return 0;

    pages = (requested_size + DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U) /
            DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    for (slot = 0; slot < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++slot)
        if (!runner->dma_allocations[slot].active) break;
    if (slot == DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX) return 0;
    host_base = DRIVER_COMPAT_LINUX_DMA_HOST_BASE +
        (uint64_t)slot * DRIVER_COMPAT_LINUX_DMA_SLOT_STRIDE;

    if (driver_dma_buffer_create_cpu_ex(
            runner->dma_broker_cap_handle,
            runner->dma_device_cap_handle, host_base, pages, 1U, 0, pages,
            MEMOBJ_MAP_WRITE, &buffer) != 0) {
        if (buffer.object_cap != UINT64_MAX &&
            driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                      &buffer) != 0)
            return -1;
        return 0;
    }
    volatile uint8_t *host_bytes = (volatile uint8_t *)(uintptr_t)host_base;
    for (uint64_t i = 0; i < pages * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE; ++i)
        host_bytes[i] = 0;
    if (linux_direction != LINUX_DMA_FROM_DEVICE &&
        driver_compat_x64_guest_copy_from(
            guest, guest_buffer, (void *)(uintptr_t)host_base,
            (uint32_t)requested_size) != 0) {
        if (driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                      &buffer) != 0)
            return -1;
        return 0;
    }
    if (driver_dma_buffer_map_direction_ex(
            &buffer, runner->dma_device_cap_handle, direction,
            (uint8_t)runner->dma_streaming_address_bits) != 0) {
        if (driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                      &buffer) != 0)
            return -1;
        return 0;
    }

    allocation = &runner->dma_allocations[slot];
    *allocation = (driver_compat_linux_dma_allocation_t){
        .host_base = host_base,
        .iova = buffer.iova,
        .requested_size = requested_size,
        .pages = pages,
        .guest_buffer = guest_buffer,
        .object_cap = buffer.object_cap,
        .active = 1U,
        .cpu_mapped = buffer.cpu_mapped,
        .dma_mapped = buffer.dma_mapped,
        .mapping_kind = LINUX_DMA_MAPPING_STREAMING,
        .direction = linux_direction,
    };
    runner->dma_active_count++;
    if (enable_bus_master && runner->dma_bus_master_requested &&
        !runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(
                SYS_DEVICE_BUS_MASTER,
                runner->dma_device_cap_handle, 1U) != 0) {
            if (linux_dma_record_release(runner, guest, allocation) != 0)
                return -1;
            return 0;
        }
        runner->dma_bus_master_enabled = 1U;
    }
    *return_value = buffer.iova;
    return 0;
}

static int shim_dma_unmap_single_common(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value,
    int with_attributes) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    driver_compat_linux_dma_allocation_t *allocation;
    uint64_t device, iova, requested_size, attributes;
    uint64_t direction_argument;
    uint32_t linux_direction;
    int copy_back_failed = 0;
    (void)shim_id;

    if (!runner || !guest || !return_value) return -1;
    *return_value = 0;
    if (!linux_dma_profile_valid(runner)) return -1;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    iova = guest->gpr[DRIVER_COMPAT_X64_RSI];
    requested_size = guest->gpr[DRIVER_COMPAT_X64_RDX];
    direction_argument = guest->gpr[DRIVER_COMPAT_X64_RCX];
    linux_direction = (uint32_t)direction_argument;
    attributes = with_attributes
        ? guest->gpr[DRIVER_COMPAT_X64_R8] : 0;
    if (attributes != 0 ||
        !linux_dma_device_matches(runner, device, 0) ||
        !(allocation = linux_dma_allocation_find_iova(runner, iova)) ||
        allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING ||
        allocation->requested_size != requested_size ||
        direction_argument > LINUX_DMA_FROM_DEVICE ||
        allocation->direction != linux_direction)
        return -1;

    if (runner->dma_active_count == 1U &&
        runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 0U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 0U;
    }
    if (allocation->dma_mapped) {
        if ((int64_t)syscall3(SYS_DMA_UNMAP,
                              runner->dma_device_cap_handle, allocation->iova,
                              allocation->pages) != 0) {
            /* Fall back to capability revocation; do not copy while the
             * device might still own the mapping. */
            if (linux_dma_record_release(runner, guest, allocation) != 0)
                return -1;
            return -1;
        }
        allocation->dma_mapped = 0U;
    }
    if (linux_direction != LINUX_DMA_TO_DEVICE &&
        driver_compat_x64_guest_copy_to(
            guest, allocation->guest_buffer,
            (const void *)(uintptr_t)allocation->host_base,
            (uint32_t)allocation->requested_size) != 0)
        copy_back_failed = 1;
    if (linux_dma_record_release(runner, guest, allocation) != 0) return -1;
    return copy_back_failed ? -1 : 0;
}

static int shim_dma_map_single_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t *return_value, int with_attributes) {
    if (!guest) return -1;
    return shim_dma_map_guest_buffer(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        guest->gpr[DRIVER_COMPAT_X64_RSI],
        guest->gpr[DRIVER_COMPAT_X64_RDX],
        guest->gpr[DRIVER_COMPAT_X64_RCX],
        with_attributes ? guest->gpr[DRIVER_COMPAT_X64_R8] : 0U,
        1, return_value);
}

static int shim_dma_map_single_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_map_single_common(
        context, guest, return_value, 1);
}

static int shim_dma_map_single(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_map_single_common(context, guest, return_value, 0);
}

static int shim_dma_unmap_single_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    return shim_dma_unmap_single_common(
        context, shim_id, guest, return_value, 1);
}

static int shim_dma_unmap_single(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    return shim_dma_unmap_single_common(
        context, shim_id, guest, return_value, 0);
}

static int shim_dma_map_page_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t page, offset, pfn, physical_offset, guest_buffer;
    uint64_t device, size, direction, attributes;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = UINT64_MAX;
    if (!runner->guest_page_size || !runner->guest_struct_page_size)
        return 0;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    page = guest->gpr[DRIVER_COMPAT_X64_RSI];
    offset = guest->gpr[DRIVER_COMPAT_X64_RDX];
    size = guest->gpr[DRIVER_COMPAT_X64_RCX];
    direction = guest->gpr[DRIVER_COMPAT_X64_R8];
    attributes = guest->gpr[DRIVER_COMPAT_X64_R9];
    if (page < runner->guest_vmemmap_base ||
        offset >= runner->guest_page_size)
        return 0;
    uint64_t page_delta = page - runner->guest_vmemmap_base;
    if (page_delta % runner->guest_struct_page_size) return 0;
    pfn = page_delta / runner->guest_struct_page_size;
    if (pfn > UINT64_MAX / runner->guest_page_size) return 0;
    physical_offset = pfn * runner->guest_page_size;
    if (physical_offset > UINT64_MAX - runner->guest_page_offset_base)
        return 0;
    guest_buffer = runner->guest_page_offset_base + physical_offset;
    if (offset > UINT64_MAX - guest_buffer) return 0;
    guest_buffer += offset;
    return shim_dma_map_guest_buffer(
        context, guest, device, guest_buffer, size, direction, attributes,
        1, return_value);
}

static int shim_dma_unmap_page_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    return shim_dma_unmap_single_common(
        context, shim_id, guest, return_value, 1);
}

#define LINUX_SG_CHAIN 1ULL
#define LINUX_SG_END 2ULL
#define LINUX_SG_FLAGS_MASK (LINUX_SG_CHAIN | LINUX_SG_END)
#define LINUX_SG_TRAVERSAL_MAX 2048U

typedef struct {
    uint64_t page_link;
    uint64_t guest_address;
    uint32_t offset;
    uint32_t length;
    uint64_t dma_address;
    uint32_t dma_length;
} linux_sg_entry_t;

typedef struct {
    uint64_t sgl;
    uint32_t nents;
    uint32_t orig_nents;
} linux_sg_table_t;

_Static_assert(sizeof(linux_sg_table_t) == 16U,
               "Linux x86-64 sg_table layout mismatch");

static int linux_sg_next_address(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t current,
    uint64_t *next_out);

static int linux_dma_page_guest_address(
    const driver_compat_linux_runner_context_t *runner, uint64_t page,
    uint64_t offset, uint64_t *guest_buffer_out) {
    uint64_t page_delta, pfn, physical_offset, guest_buffer;
    if (!runner || !guest_buffer_out || !runner->guest_page_size ||
        !runner->guest_struct_page_size || !runner->guest_vmemmap_base ||
        offset >= runner->guest_page_size || page < runner->guest_vmemmap_base)
        return -1;
    page_delta = page - runner->guest_vmemmap_base;
    if (page_delta % runner->guest_struct_page_size) return -1;
    pfn = page_delta / runner->guest_struct_page_size;
    if (pfn > UINT64_MAX / runner->guest_page_size) return -1;
    physical_offset = pfn * runner->guest_page_size;
    if (physical_offset > UINT64_MAX - runner->guest_page_offset_base)
        return -1;
    guest_buffer = runner->guest_page_offset_base + physical_offset;
    if (offset > UINT64_MAX - guest_buffer) return -1;
    *guest_buffer_out = guest_buffer + offset;
    return 0;
}

static int linux_dma_sg_read_entry(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t sg_address,
    uint32_t index, uint32_t nents, linux_sg_entry_t *entry) {
    uint64_t entry_address = sg_address, link;
    uint32_t length, offset;
    if (!runner || !guest || !entry || index >= nents || !nents ||
        !runner->guest_scatterlist_size ||
        runner->guest_scatterlist_size > 32U ||
        runner->guest_scatterlist_size < 24U ||
        (runner->guest_scatterlist_size & 7U) ||
        (runner->guest_sg_dma_length_offset != 0U &&
         (runner->guest_sg_dma_length_offset != 24U ||
          runner->guest_scatterlist_size < 32U)))
        return -1;
    for (uint32_t current_index = 0; current_index < index;
         ++current_index) {
        uint64_t next;
        if (linux_sg_next_address(runner, guest, entry_address, &next) != 1)
            return -1;
        entry_address = next;
    }
    if (!guest_span_ok(guest, entry_address, runner->guest_scatterlist_size,
                       1) ||
        driver_compat_x64_guest_copy_from(
            guest, entry_address, &link, sizeof(link)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, entry_address + 8U, &offset, sizeof(offset)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, entry_address + 12U, &length, sizeof(length)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, entry_address + 16U, &entry->dma_address,
            sizeof(entry->dma_address)) != 0)
        return -1;
    entry->page_link = link;
    entry->guest_address = entry_address;
    entry->offset = offset;
    entry->length = length;
    entry->dma_length = length;
    if (runner->guest_sg_dma_length_offset &&
        driver_compat_x64_guest_copy_from(
            guest, entry_address + runner->guest_sg_dma_length_offset,
            &entry->dma_length, sizeof(entry->dma_length)) != 0)
        return -1;
    if (!length || (link & LINUX_SG_CHAIN) ||
        ((link & LINUX_SG_END) != 0U) != (index + 1U == nents) ||
        !(link & ~LINUX_SG_FLAGS_MASK))
        return -1;
    return 0;
}

static int linux_dma_sg_write_mapping(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, uint64_t entry_address,
    uint64_t dma_address, uint32_t dma_length) {
    if (!runner || !guest || !entry_address ||
        !guest_span_ok(guest, entry_address,
                       runner->guest_scatterlist_size, 1))
        return -1;
    if (driver_compat_x64_guest_copy_to(
            guest, entry_address + 16U, &dma_address,
            sizeof(dma_address)) != 0)
        return -1;
    if (runner->guest_sg_dma_length_offset &&
        driver_compat_x64_guest_copy_to(
            guest, entry_address + runner->guest_sg_dma_length_offset,
            &dma_length, sizeof(dma_length)) != 0)
        return -1;
    return 0;
}

static void linux_dma_sg_clear_mapping(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, uint64_t sg_address,
    uint32_t nents) {
    uint64_t zero_address = 0U;
    uint32_t zero_length = 0U;
    uint64_t current = sg_address;
    for (uint32_t i = 0; i < nents; ++i) {
        linux_sg_entry_t entry = {0};
        if (linux_dma_sg_read_entry(
                runner, guest, sg_address, i, nents, &entry) != 0)
            return;
        current = entry.guest_address;
        (void)driver_compat_x64_guest_copy_to(
            guest, current + 16U, &zero_address,
            sizeof(zero_address));
        if (runner->guest_sg_dma_length_offset)
            (void)driver_compat_x64_guest_copy_to(
                guest, current + runner->guest_sg_dma_length_offset,
                &zero_length, sizeof(zero_length));
    }
}

static int linux_sg_layout_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner &&
        (runner->guest_scatterlist_size == 24U ||
         runner->guest_scatterlist_size == 32U) &&
        (runner->guest_sg_dma_length_offset == 0U ||
         (runner->guest_sg_dma_length_offset == 24U &&
          runner->guest_scatterlist_size == 32U));
}

static uint32_t linux_sg_max_chunk_entries(
    const driver_compat_linux_runner_context_t *runner) {
    if (!linux_sg_layout_valid(runner)) return 0U;
    return (uint32_t)(DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE /
                      runner->guest_scatterlist_size);
}

static int linux_sg_table_storage_entries(
    const driver_compat_linux_runner_context_t *runner, uint32_t nents,
    uint32_t *storage_entries_out) {
    uint32_t chunk_limit, remaining, storage_entries = 0U;
    if (!runner || !storage_entries_out || !nents ||
        nents > LINUX_SG_TRAVERSAL_MAX ||
        !(chunk_limit = linux_sg_max_chunk_entries(runner)) ||
        chunk_limit < 2U)
        return -1;
    remaining = nents;
    while (remaining) {
        int chained = runner->guest_sg_chain_enabled &&
                      remaining > chunk_limit;
        uint32_t alloc_entries = chained ? chunk_limit : remaining;
        uint32_t data_entries = chained ? chunk_limit - 1U : remaining;
        if (remaining > chunk_limit && !runner->guest_sg_chain_enabled)
            return -1;
        if (!data_entries ||
            storage_entries > UINT32_MAX - alloc_entries)
            return -1;
        storage_entries += alloc_entries;
        remaining -= data_entries;
    }
    *storage_entries_out = storage_entries;
    return 0;
}

static int linux_sg_initialize_guest_table(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, uint64_t sg_address,
    uint32_t nents) {
    uint64_t zero_words[32] = {0};
    uint64_t end_marker = LINUX_SG_END;
    uint64_t bytes;
    if (!linux_sg_layout_valid(runner) || !guest || !sg_address ||
        (sg_address & 7U) || !nents ||
        nents > LINUX_SG_TRAVERSAL_MAX)
        return -1;
    bytes = (uint64_t)nents * runner->guest_scatterlist_size;
    if (!guest_span_ok(guest, sg_address, bytes, 1)) return -1;
    for (uint64_t offset = 0; offset < bytes;) {
        uint32_t chunk = (uint32_t)(bytes - offset);
        if (chunk > sizeof(zero_words)) chunk = sizeof(zero_words);
        if (driver_compat_x64_guest_copy_to(
                guest, sg_address + offset, zero_words, chunk) != 0)
            return -1;
        offset += chunk;
    }
    return driver_compat_x64_guest_copy_to(
        guest,
        sg_address + (uint64_t)(nents - 1U) *
            runner->guest_scatterlist_size,
        &end_marker, sizeof(end_marker));
}

static int linux_sg_initialize_alloc_table(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, uint64_t sg_address,
    uint32_t nents, uint32_t *storage_entries_out) {
    uint64_t zero_words[32] = {0};
    uint32_t chunk_limit, storage_entries, remaining;
    uint64_t bytes, chunk_address;
    if (!runner || !guest || !sg_address || !storage_entries_out ||
        (sg_address & 7U) ||
        linux_sg_table_storage_entries(
            runner, nents, &storage_entries) != 0)
        return -1;
    chunk_limit = linux_sg_max_chunk_entries(runner);
    bytes = (uint64_t)storage_entries * runner->guest_scatterlist_size;
    if (!bytes || bytes > UINT32_MAX ||
        !guest_span_ok(guest, sg_address, bytes, 1))
        return -1;
    for (uint64_t offset = 0; offset < bytes;) {
        uint32_t chunk = (uint32_t)(bytes - offset);
        if (chunk > sizeof(zero_words)) chunk = sizeof(zero_words);
        if (driver_compat_x64_guest_copy_to(
                guest, sg_address + offset, zero_words, chunk) != 0)
            return -1;
        offset += chunk;
    }

    remaining = nents;
    chunk_address = sg_address;
    while (remaining) {
        int chained = runner->guest_sg_chain_enabled &&
                      remaining > chunk_limit;
        uint32_t alloc_entries = chained ? chunk_limit : remaining;
        uint32_t data_entries = chained ? chunk_limit - 1U : remaining;
        uint64_t marker_address, marker;
        if (!data_entries ||
            alloc_entries > UINT64_MAX / runner->guest_scatterlist_size ||
            chunk_address > UINT64_MAX -
                (uint64_t)alloc_entries * runner->guest_scatterlist_size)
            return -1;
        if (chained) {
            marker_address = chunk_address +
                (uint64_t)(alloc_entries - 1U) *
                    runner->guest_scatterlist_size;
            marker = chunk_address +
                (uint64_t)alloc_entries * runner->guest_scatterlist_size;
            marker |= LINUX_SG_CHAIN;
        } else {
            marker_address = chunk_address +
                (uint64_t)(data_entries - 1U) *
                    runner->guest_scatterlist_size;
            marker = LINUX_SG_END;
        }
        if (driver_compat_x64_guest_copy_to(
                guest, marker_address, &marker, sizeof(marker)) != 0)
            return -1;
        remaining -= data_entries;
        chunk_address +=
            (uint64_t)alloc_entries * runner->guest_scatterlist_size;
    }
    *storage_entries_out = storage_entries;
    return 0;
}

static int shim_sg_init_table(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    uint64_t sg_address, nents_argument;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    sg_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    nents_argument = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!linux_sg_layout_valid(runner) || !nents_argument ||
        nents_argument > LINUX_SG_TRAVERSAL_MAX ||
        linux_sg_initialize_guest_table(
            runner, guest, sg_address, (uint32_t)nents_argument) != 0)
        return -1;
    return 0;
}

static int shim_sg_init_one(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    uint64_t sg_address, buffer_address, length_argument;
    uint64_t direct_map_offset, pfn, page_offset, page_delta, page_address;
    uint64_t entry_words[4] = {0};
    uint32_t length;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    sg_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    buffer_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    length_argument = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!linux_sg_layout_valid(runner) || !runner->guest_page_size ||
        !runner->guest_struct_page_size || !runner->guest_vmemmap_base ||
        length_argument > UINT32_MAX || !sg_address || (sg_address & 7U) ||
        buffer_address < runner->guest_page_offset_base ||
        !guest_span_ok(guest, buffer_address,
                       length_argument ? length_argument : 1U, 1))
        return -1;
    direct_map_offset = buffer_address - runner->guest_page_offset_base;
    pfn = direct_map_offset / runner->guest_page_size;
    page_offset = direct_map_offset % runner->guest_page_size;
    if (pfn > UINT64_MAX / runner->guest_struct_page_size)
        return -1;
    page_delta = pfn * runner->guest_struct_page_size;
    if (page_delta > UINT64_MAX - runner->guest_vmemmap_base)
        return -1;
    page_address = runner->guest_vmemmap_base + page_delta;
    if (page_address & LINUX_SG_FLAGS_MASK) return -1;
    length = (uint32_t)length_argument;
    entry_words[0] = page_address | LINUX_SG_END;
    entry_words[1] = ((uint64_t)length << 32) | page_offset;
    if (!guest_span_ok(guest, sg_address,
                       runner->guest_scatterlist_size, 1) ||
        driver_compat_x64_guest_copy_to(
            guest, sg_address, entry_words,
            runner->guest_scatterlist_size) != 0)
        return -1;
    return 0;
}

static int shim_sg_alloc_table(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    linux_sg_table_t table = {0};
    driver_compat_linux_sg_table_allocation_t *record = NULL;
    uint64_t table_address, nents_argument, gfp_mask, sg_address = 0U;
    uint64_t allocation_bytes;
    uint32_t nents, storage_entries;
    int allocation_result;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    table_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    nents_argument = guest->gpr[DRIVER_COMPAT_X64_RSI];
    gfp_mask = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!linux_sg_layout_valid(runner) || !table_address ||
        (table_address & 7U) ||
        !guest_span_ok(guest, table_address, sizeof(table), 1))
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SG_TABLE_ALLOCATION_MAX;
         ++i) {
        driver_compat_linux_sg_table_allocation_t *candidate =
            &runner->sg_table_allocations[i];
        if (candidate->active &&
            candidate->guest_table_address == table_address)
            return -1;
        if (!record && !candidate->active) record = candidate;
    }
    if (driver_compat_x64_guest_copy_to(
            guest, table_address, &table, sizeof(table)) != 0)
        return -1;
    if (!nents_argument) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    if (!runner->guest_sg_chain_enabled &&
        nents_argument > linux_sg_max_chunk_entries(runner)) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    if (nents_argument > LINUX_SG_TRAVERSAL_MAX ||
        (gfp_mask & LINUX_GFP_ZONE_MASK)) {
        *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
        return 0;
    }
    if (!record) {
        *return_value = (uint64_t)(int64_t)-12;
        return 0;
    }
    nents = (uint32_t)nents_argument;
    if (linux_sg_table_storage_entries(
            runner, nents, &storage_entries) != 0 || !storage_entries) {
        *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
        return 0;
    }
    allocation_bytes =
        (uint64_t)storage_entries * runner->guest_scatterlist_size;
    allocation_result = driver_compat_x64_guest_heap_alloc_alias(
        guest, allocation_bytes,
        runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &sg_address);
    if (allocation_result > 0) {
        *return_value = (uint64_t)(int64_t)-12;
        return 0;
    }
    if (allocation_result < 0 ||
        linux_sg_initialize_alloc_table(
            runner, guest, sg_address, nents, &storage_entries) != 0) {
        if (sg_address)
            (void)driver_compat_x64_guest_heap_free_alias(guest, sg_address);
        return -1;
    }
    table.sgl = sg_address;
    table.nents = nents;
    table.orig_nents = nents;
    if (driver_compat_x64_guest_copy_to(
            guest, table_address, &table, sizeof(table)) != 0) {
        if (driver_compat_x64_guest_heap_free_alias(guest, sg_address) != 0)
            return -1;
        return -1;
    }
    *record = (driver_compat_linux_sg_table_allocation_t){
        .guest_table_address = table_address,
        .guest_sglist_address = sg_address,
        .entries = nents,
        .active = 1U,
    };
    return 0;
}

static int shim_sg_free_table(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    linux_sg_table_t table;
    driver_compat_linux_sg_table_allocation_t *record = NULL;
    uint64_t table_address;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    table_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!table_address || (table_address & 7U) ||
        !guest_span_ok(guest, table_address, sizeof(table), 1) ||
        driver_compat_x64_guest_copy_from(
            guest, table_address, &table, sizeof(table)) != 0)
        return -1;
    if (!table.sgl) {
        for (uint32_t i = 0;
             i < DRIVER_COMPAT_LINUX_SG_TABLE_ALLOCATION_MAX; ++i)
            if (runner->sg_table_allocations[i].active &&
                runner->sg_table_allocations[i].guest_table_address ==
                    table_address)
                return -1;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SG_TABLE_ALLOCATION_MAX;
         ++i) {
        driver_compat_linux_sg_table_allocation_t *candidate =
            &runner->sg_table_allocations[i];
        if (candidate->active &&
            candidate->guest_table_address == table_address &&
            candidate->guest_sglist_address == table.sgl &&
            candidate->entries == table.orig_nents &&
            candidate->entries == table.nents) {
            record = candidate;
            break;
        }
    }
    if (!record || driver_compat_x64_guest_heap_free_alias(
                       guest, record->guest_sglist_address) != 0)
        return -1;
    record->active = 0U;
    record->guest_table_address = 0U;
    record->guest_sglist_address = 0U;
    record->entries = 0U;
    table.sgl = 0U;
    return driver_compat_x64_guest_copy_to(
        guest, table_address, &table, sizeof(table));
}

static int linux_sg_read_link(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t sg_address,
    uint64_t *page_link_out) {
    if (!linux_sg_layout_valid(runner) || !guest || !sg_address ||
        (sg_address & 7U) || !page_link_out ||
        !guest_span_ok(guest, sg_address,
                       runner->guest_scatterlist_size, 0) ||
        driver_compat_x64_guest_copy_from(
            guest, sg_address, page_link_out, sizeof(*page_link_out)) != 0)
        return -1;
    return 0;
}

/* Returns 0 at SG_END, 1 with the next real entry, or -1 for malformed guest
 * links. Chain marker slots are skipped and never returned as data entries. */
static int linux_sg_next_address(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t current,
    uint64_t *next_out) {
    uint64_t link, next, next_link;
    if (!runner || !guest || !next_out || !current ||
        linux_sg_read_link(runner, guest, current, &link) != 0 ||
        (link & LINUX_SG_CHAIN))
        return -1;
    if (link & LINUX_SG_END) {
        *next_out = 0U;
        return 0;
    }
    if (current > UINT64_MAX - runner->guest_scatterlist_size)
        return -1;
    next = current + runner->guest_scatterlist_size;
    if (linux_sg_read_link(runner, guest, next, &next_link) != 0)
        return -1;
    if (next_link & LINUX_SG_CHAIN) {
        if (next_link & LINUX_SG_END) return -1;
        next = next_link & ~LINUX_SG_FLAGS_MASK;
        if (!next || (next & 7U) ||
            linux_sg_read_link(runner, guest, next, &next_link) != 0 ||
            (next_link & LINUX_SG_CHAIN))
            return -1;
    }
    *next_out = next;
    return 1;
}

static int shim_sg_next(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t next = 0U;
    int result;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    result = linux_sg_next_address(
        runner, guest, guest->gpr[DRIVER_COMPAT_X64_RDI], &next);
    if (result < 0) return -1;
    *return_value = next;
    return 0;
}

static int shim_sg_nents(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t current;
    uint32_t count = 0U;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_sg_layout_valid(runner))
        return -1;
    current = guest->gpr[DRIVER_COMPAT_X64_RDI];
    while (current) {
        uint64_t next;
        int result;
        if (++count > LINUX_SG_TRAVERSAL_MAX) {
            *return_value = (uint64_t)(int64_t)-7; /* -E2BIG */
            return 0;
        }
        result = linux_sg_next_address(runner, guest, current, &next);
        if (result < 0) return -1;
        current = next;
    }
    *return_value = count;
    return 0;
}

static int shim_sg_nents_for_len(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t current, requested, total = 0U;
    uint32_t count = 0U;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_sg_layout_valid(runner))
        return -1;
    current = guest->gpr[DRIVER_COMPAT_X64_RDI];
    requested = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!requested) {
        *return_value = 0U;
        return 0;
    }
    while (current) {
        uint64_t next, link;
        uint32_t length;
        int result;
        if (++count > LINUX_SG_TRAVERSAL_MAX) {
            *return_value = (uint64_t)(int64_t)-7; /* -E2BIG */
            return 0;
        }
        if (linux_sg_read_link(runner, guest, current, &link) != 0 ||
            (link & LINUX_SG_CHAIN) ||
            driver_compat_x64_guest_copy_from(
                guest, current + 12U, &length, sizeof(length)) != 0)
            return -1;
        if (total > UINT64_MAX - length) {
            *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
            return 0;
        }
        total += length;
        if (total >= requested) {
            *return_value = count;
            return 0;
        }
        result = linux_sg_next_address(runner, guest, current, &next);
        if (result < 0) return -1;
        if (!result) break;
        current = next;
    }
    *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
    return 0;
}

static int shim_sg_last(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t current, nents_argument, link;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_sg_layout_valid(runner))
        return -1;
    current = guest->gpr[DRIVER_COMPAT_X64_RDI];
    nents_argument = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!current || !nents_argument ||
        nents_argument > LINUX_SG_TRAVERSAL_MAX)
        return -1;
    for (uint64_t i = 1U; i < nents_argument; ++i) {
        uint64_t next;
        int result = linux_sg_next_address(
            runner, guest, current, &next);
        if (result != 1) return -1;
        current = next;
    }
    if (linux_sg_read_link(runner, guest, current, &link) != 0 ||
        (link & LINUX_SG_CHAIN) || !(link & LINUX_SG_END))
        return -1;
    *return_value = current;
    return 0;
}

static int shim_dma_map_sg_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    uint64_t device, sg_address, nents_argument, direction, attributes;
    uint64_t mapped_iovas[DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX] = {0};
    uint32_t nents, mapped = 0;
    int was_bus_master_enabled, restore_bus_master, failed = 0;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    sg_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    nents_argument = guest->gpr[DRIVER_COMPAT_X64_RDX];
    direction = guest->gpr[DRIVER_COMPAT_X64_RCX];
    attributes = guest->gpr[DRIVER_COMPAT_X64_R8];
    if (!linux_dma_profile_valid(runner) || !runner->guest_struct_page_size ||
        !runner->guest_scatterlist_size || attributes != 0U ||
        !nents_argument ||
        nents_argument > DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX ||
        direction > LINUX_DMA_FROM_DEVICE || !sg_address ||
        (sg_address & 7U) ||
        !linux_dma_context_quiescent(runner))
        return 0;
    nents = (uint32_t)nents_argument;
    if ((uint64_t)nents * runner->guest_scatterlist_size > UINT32_MAX ||
        !linux_dma_device_matches(runner, device, 1))
        return 0;
    for (uint32_t i = 0; i < nents; ++i) {
        linux_sg_entry_t entry = {0};
        if (linux_dma_sg_read_entry(runner, guest, sg_address, i, nents,
                                    &entry) != 0 ||
            entry.offset >= runner->guest_page_size)
            return 0;
    }

    was_bus_master_enabled = runner->dma_bus_master_enabled != 0U;
    restore_bus_master = was_bus_master_enabled;
    if (was_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 0U) != 0)
            return 0;
        runner->dma_bus_master_enabled = 0U;
    }
    for (uint32_t i = 0; i < nents; ++i) {
        linux_sg_entry_t entry = {0};
        uint64_t guest_buffer, mapped_iova = UINT64_MAX;
        if (linux_dma_sg_read_entry(runner, guest, sg_address, i, nents,
                                    &entry) != 0 ||
            linux_dma_page_guest_address(
                runner, entry.page_link & ~LINUX_SG_FLAGS_MASK,
                entry.offset, &guest_buffer) != 0 ||
            shim_dma_map_guest_buffer(
                context, guest, device, guest_buffer, entry.length,
                direction, 0U, 0, &mapped_iova) != 0 ||
            mapped_iova == UINT64_MAX) {
            failed = 1;
            break;
        }
        mapped_iovas[mapped++] = mapped_iova;
    }
    if (!failed) {
        for (uint32_t i = 0; i < nents; ++i) {
            linux_sg_entry_t entry = {0};
            if (linux_dma_sg_read_entry(runner, guest, sg_address, i, nents,
                                        &entry) != 0 ||
                linux_dma_sg_write_mapping(
                    runner, guest, entry.guest_address, mapped_iovas[i],
                    entry.length) != 0) {
                failed = 1;
                break;
            }
        }
    }
    if (!failed && (restore_bus_master || runner->dma_bus_master_requested)) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 1U) != 0) {
            failed = 1;
        } else {
            runner->dma_bus_master_enabled = 1U;
        }
    }
    if (failed) {
        if (runner->dma_bus_master_enabled) {
            if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                                  runner->dma_device_cap_handle, 0U) != 0)
                return -1;
            runner->dma_bus_master_enabled = 0U;
        }
        linux_dma_sg_clear_mapping(runner, guest, sg_address, nents);
        for (uint32_t i = 0; i < mapped; ++i) {
            driver_compat_linux_dma_allocation_t *allocation =
                linux_dma_allocation_find_iova(runner, mapped_iovas[i]);
            if (allocation && linux_dma_record_release(
                    runner, guest, allocation) != 0)
                return -1;
        }
        if (restore_bus_master) {
            if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                                  runner->dma_device_cap_handle, 1U) != 0)
                return -1;
            runner->dma_bus_master_enabled = 1U;
        }
        return 0;
    }
    *return_value = nents;
    return 0;
}

static int shim_dma_unmap_sg_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    uint64_t device, sg_address, nents_argument, direction, attributes;
    uint64_t seen_iovas[DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX] = {0};
    static const uint32_t argument_registers[5] = {
        DRIVER_COMPAT_X64_RDI, DRIVER_COMPAT_X64_RSI,
        DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_RCX,
        DRIVER_COMPAT_X64_R8,
    };
    uint64_t saved_gpr[5];
    uint32_t nents;
    int was_bus_master_enabled;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    sg_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    nents_argument = guest->gpr[DRIVER_COMPAT_X64_RDX];
    direction = guest->gpr[DRIVER_COMPAT_X64_RCX];
    attributes = guest->gpr[DRIVER_COMPAT_X64_R8];
    if (!linux_dma_profile_valid(runner) || !runner->guest_scatterlist_size ||
        attributes != 0U || !nents_argument ||
        nents_argument > DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX ||
        direction > LINUX_DMA_FROM_DEVICE || !sg_address ||
        (sg_address & 7U) ||
        !linux_dma_context_quiescent(runner) ||
        !linux_dma_device_matches(runner, device, 0))
        return -1;
    nents = (uint32_t)nents_argument;
    for (uint32_t i = 0; i < nents; ++i) {
        linux_sg_entry_t entry = {0};
        driver_compat_linux_dma_allocation_t *allocation;
        if (linux_dma_sg_read_entry(runner, guest, sg_address, i, nents,
                                    &entry) != 0 ||
            entry.dma_length != entry.length ||
            !(allocation = linux_dma_allocation_find_iova(
                  runner, entry.dma_address)) ||
            allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING ||
            allocation->requested_size != entry.dma_length ||
            allocation->direction != direction)
            return -1;
        for (uint32_t j = 0; j < i; ++j)
            if (seen_iovas[j] == entry.dma_address) return -1;
        seen_iovas[i] = entry.dma_address;
    }
    was_bus_master_enabled = runner->dma_bus_master_enabled != 0U;
    if (was_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 0U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 0U;
    }
    for (uint32_t i = 0; i < 5U; ++i)
        saved_gpr[i] = guest->gpr[argument_registers[i]];
    for (uint32_t i = 0; i < nents; ++i) {
        linux_sg_entry_t entry = {0};
        uint64_t ignored = 0U;
        if (linux_dma_sg_read_entry(runner, guest, sg_address, i, nents,
                                    &entry) != 0) {
            for (uint32_t j = 0; j < 5U; ++j)
                guest->gpr[argument_registers[j]] = saved_gpr[j];
            return -1;
        }
        guest->gpr[DRIVER_COMPAT_X64_RDI] = device;
        guest->gpr[DRIVER_COMPAT_X64_RSI] = entry.dma_address;
        guest->gpr[DRIVER_COMPAT_X64_RDX] = entry.dma_length;
        guest->gpr[DRIVER_COMPAT_X64_RCX] = direction;
        guest->gpr[DRIVER_COMPAT_X64_R8] = 0U;
        if (shim_dma_unmap_single_common(
                context, shim_id, guest, &ignored, 1) != 0) {
            for (uint32_t j = 0; j < 5U; ++j)
                guest->gpr[argument_registers[j]] = saved_gpr[j];
            return -1;
        }
    }
    for (uint32_t i = 0; i < 5U; ++i)
        guest->gpr[argument_registers[i]] = saved_gpr[i];
    if (was_bus_master_enabled && runner->dma_active_count &&
        runner->dma_bus_master_requested) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 1U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 1U;
    }
    return 0;
}

static void linux_dma_sync_barrier(void) {
#if defined(__x86_64__)
    __asm__ volatile("mfence" ::: "memory");
#elif defined(__aarch64__)
    __asm__ volatile("dmb osh" ::: "memory");
#else
#error "Linux DMA sync barriers require a supported host ISA"
#endif
}

static int shim_dma_sync_single_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t *return_value, int for_cpu) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    driver_compat_linux_dma_allocation_t *allocation;
    uint64_t device, iova, offset = 0U, length, direction;
    uint64_t guest_address, host_address;
    if (!runner || !guest || !return_value || for_cpu > 1 ||
        !linux_dma_profile_valid(runner))
        return -1;
    *return_value = 0U;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    iova = guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = guest->gpr[DRIVER_COMPAT_X64_RDX];
    direction = guest->gpr[DRIVER_COMPAT_X64_RCX];
    allocation = linux_dma_allocation_find_iova_range(
        runner, iova, length, &offset);
    if (direction > LINUX_DMA_FROM_DEVICE ||
        !linux_dma_device_matches(runner, device, 0) || !allocation ||
        allocation->direction != direction || !allocation->dma_mapped ||
        !allocation->cpu_mapped ||
        allocation->guest_buffer > UINT64_MAX - offset ||
        allocation->host_base > UINT64_MAX - offset)
        return -1;
    guest_address = allocation->guest_buffer + offset;
    host_address = allocation->host_base + offset;

    if (!length) {
        linux_dma_sync_barrier();
        return 0;
    }
    if (for_cpu) {
        if (direction != LINUX_DMA_TO_DEVICE) {
            if (!guest_span_ok(guest, guest_address, length, 1)) return -1;
            linux_dma_sync_barrier();
            if (driver_compat_x64_guest_copy_to(
                    guest, guest_address,
                    (const void *)(uintptr_t)host_address,
                    (uint32_t)length) != 0)
                return -1;
        }
        linux_dma_sync_barrier();
        return 0;
    }

    if (direction == LINUX_DMA_FROM_DEVICE) {
        volatile uint8_t *bytes = (volatile uint8_t *)(uintptr_t)host_address;
        for (uint64_t i = 0U; i < length; ++i) bytes[i] = 0U;
    } else {
        if (!guest_span_ok(guest, guest_address, length, 0)) return -1;
        if (driver_compat_x64_guest_copy_from(
                guest, guest_address, (void *)(uintptr_t)host_address,
                (uint32_t)length) != 0)
            return -1;
    }
    linux_dma_sync_barrier();
    return 0;
}

static int shim_dma_sync_single_for_cpu(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_sync_single_common(
        context, guest, return_value, 1);
}

static int shim_dma_sync_single_for_device(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_sync_single_common(
        context, guest, return_value, 0);
}

static int shim_dma_sync_sg_common(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const,
    uint64_t *return_value, int for_cpu) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    static const uint32_t argument_registers[4] = {
        DRIVER_COMPAT_X64_RDI, DRIVER_COMPAT_X64_RSI,
        DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_RCX,
    };
    uint64_t device, sg_address, nents_argument, direction;
    uint64_t saved_gpr[4];
    uint64_t seen_iovas[DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX] = {0};
    uint32_t nents;
    if (!runner || !guest || !return_value || (for_cpu != 0 && for_cpu != 1) ||
        !linux_dma_profile_valid(runner) ||
        !runner->guest_scatterlist_size)
        return -1;
    *return_value = 0U;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    sg_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    nents_argument = guest->gpr[DRIVER_COMPAT_X64_RDX];
    direction = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!nents_argument ||
        nents_argument > DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX ||
        direction > LINUX_DMA_FROM_DEVICE || !sg_address ||
        (sg_address & 7U) ||
        !linux_dma_device_matches(runner, device, 0))
        return -1;
    nents = (uint32_t)nents_argument;
    for (uint32_t i = 0; i < nents; ++i) {
        linux_sg_entry_t entry = {0};
        driver_compat_linux_dma_allocation_t *allocation;
        if (linux_dma_sg_read_entry(runner, guest, sg_address, i, nents,
                                    &entry) != 0 ||
            entry.dma_length != entry.length ||
            !(allocation = linux_dma_allocation_find_iova(
                  runner, entry.dma_address)) ||
            allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING ||
            allocation->requested_size != entry.dma_length ||
            allocation->direction != direction || !allocation->dma_mapped ||
            !allocation->cpu_mapped)
            return -1;
        for (uint32_t j = 0; j < i; ++j)
            if (seen_iovas[j] == entry.dma_address) return -1;
        seen_iovas[i] = entry.dma_address;
    }
    for (uint32_t i = 0; i < 4U; ++i)
        saved_gpr[i] = guest->gpr[argument_registers[i]];
    for (uint32_t i = 0; i < nents; ++i) {
        linux_sg_entry_t entry = {0};
        uint64_t ignored = 0U;
        if (linux_dma_sg_read_entry(runner, guest, sg_address, i, nents,
                                    &entry) != 0) {
            for (uint32_t j = 0; j < 4U; ++j)
                guest->gpr[argument_registers[j]] = saved_gpr[j];
            return -1;
        }
        guest->gpr[DRIVER_COMPAT_X64_RDI] = device;
        guest->gpr[DRIVER_COMPAT_X64_RSI] = entry.dma_address;
        guest->gpr[DRIVER_COMPAT_X64_RDX] = entry.dma_length;
        guest->gpr[DRIVER_COMPAT_X64_RCX] = direction;
        if (shim_dma_sync_single_common(
                context, guest, &ignored, for_cpu) != 0) {
            for (uint32_t j = 0; j < 4U; ++j)
                guest->gpr[argument_registers[j]] = saved_gpr[j];
            return -1;
        }
    }
    for (uint32_t i = 0; i < 4U; ++i)
        guest->gpr[argument_registers[i]] = saved_gpr[i];
    (void)shim_id;
    return 0;
}

static int shim_dma_sync_sg_for_cpu(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    return shim_dma_sync_sg_common(
        context, shim_id, guest, return_value, 1);
}

static int shim_dma_sync_sg_for_device(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    return shim_dma_sync_sg_common(
        context, shim_id, guest, return_value, 0);
}

static int shim_dma_mapping_error(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_dma_profile_valid(runner) ||
        !linux_dma_device_matches(
            runner, guest->gpr[DRIVER_COMPAT_X64_RDI], 1))
        return -1;
    *return_value = guest->gpr[DRIVER_COMPAT_X64_RSI] == UINT64_MAX;
    return 0;
}

static int shim_dma_set_mask_common(
    void *context, const driver_compat_x64_instance_t *guest,
    int set_streaming, int set_coherent, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint32_t bits;
    if (!runner || !guest || !return_value ||
        !linux_dma_profile_valid(runner) ||
        !linux_dma_device_matches(
            runner, guest->gpr[DRIVER_COMPAT_X64_RDI], 1))
        return -1;
    bits = linux_dma_address_bits_from_mask(
        guest->gpr[DRIVER_COMPAT_X64_RSI], runner->dma_max_address_bits);
    if (!bits) {
        *return_value = (uint64_t)(int64_t)-5; /* -EIO */
        return 0;
    }
    if (set_streaming) runner->dma_streaming_address_bits = bits;
    if (set_coherent) runner->dma_coherent_address_bits = bits;
    *return_value = 0;
    return 0;
}

static int shim_dma_set_mask(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_set_mask_common(context, guest, 1, 0, return_value);
}

static int shim_dma_set_coherent_mask(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_set_mask_common(context, guest, 0, 1, return_value);
}

static int shim_dma_set_mask_and_coherent(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_dma_set_mask_common(context, guest, 1, 1, return_value);
}

static int shim_pci_set_master(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_dma_profile_valid(runner) ||
        !linux_dma_device_matches(
            runner, guest->gpr[DRIVER_COMPAT_X64_RDI], 1))
        return -1;
    runner->dma_bus_master_requested = 1U;
    if (runner->dma_active_count && !runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 1U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 1U;
    }
    *return_value = 0;
    return 0;
}

static int shim_pci_clear_master(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_dma_profile_valid(runner) ||
        !linux_dma_device_matches(
            runner, guest->gpr[DRIVER_COMPAT_X64_RDI], 1))
        return -1;
    runner->dma_bus_master_requested = 0U;
    if (runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 0U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 0U;
    }
    *return_value = 0;
    return 0;
}
#endif

#define SHIM_EXPORT(name_literal, id, function) \
    {name_literal, (uint32_t)(sizeof(name_literal) - 1U), id, function}

static const driver_compat_linux_shim_export_t builtin_exports[] = {
    SHIM_EXPORT("memcpy", DRIVER_COMPAT_LINUX_SHIM_MEMCPY, shim_memcpy),
    SHIM_EXPORT("memmove", DRIVER_COMPAT_LINUX_SHIM_MEMMOVE, shim_memmove),
    SHIM_EXPORT("memset", DRIVER_COMPAT_LINUX_SHIM_MEMSET, shim_memset),
    SHIM_EXPORT("memcmp", DRIVER_COMPAT_LINUX_SHIM_MEMCMP, shim_memcmp),
    SHIM_EXPORT("kmalloc", DRIVER_COMPAT_LINUX_SHIM_KMALLOC, shim_kmalloc),
    SHIM_EXPORT("kzalloc", DRIVER_COMPAT_LINUX_SHIM_KMALLOC, shim_kmalloc),
    SHIM_EXPORT("__kmalloc", DRIVER_COMPAT_LINUX_SHIM_KMALLOC, shim_kmalloc),
    SHIM_EXPORT("kfree", DRIVER_COMPAT_LINUX_SHIM_KFREE, shim_kfree),
    SHIM_EXPORT("__get_free_pages",
                DRIVER_COMPAT_LINUX_SHIM_GET_FREE_PAGES,
                shim_get_free_pages),
    SHIM_EXPORT("get_free_pages_noprof",
                DRIVER_COMPAT_LINUX_SHIM_GET_FREE_PAGES,
                shim_get_free_pages),
    SHIM_EXPORT("get_zeroed_page",
                DRIVER_COMPAT_LINUX_SHIM_GET_ZEROED_PAGE,
                shim_get_zeroed_page),
    SHIM_EXPORT("get_zeroed_page_noprof",
                DRIVER_COMPAT_LINUX_SHIM_GET_ZEROED_PAGE,
                shim_get_zeroed_page),
    SHIM_EXPORT("free_pages",
                DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES,
                shim_free_pages),
    SHIM_EXPORT("free_page",
                DRIVER_COMPAT_LINUX_SHIM_FREE_PAGE,
                shim_free_page),
    SHIM_EXPORT("alloc_pages",
                DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES,
                shim_alloc_pages),
    SHIM_EXPORT("alloc_pages_noprof",
                DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES,
                shim_alloc_pages),
    SHIM_EXPORT("__free_pages",
                DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT,
                shim_free_pages_struct),
    SHIM_EXPORT("kcalloc", DRIVER_COMPAT_LINUX_SHIM_KMALLOC_ARRAY,
                shim_kmalloc_array),
    SHIM_EXPORT("kmalloc_array", DRIVER_COMPAT_LINUX_SHIM_KMALLOC_ARRAY,
                shim_kmalloc_array),
    SHIM_EXPORT("kfree_sensitive", DRIVER_COMPAT_LINUX_SHIM_KFREE_SENSITIVE,
                shim_kfree_sensitive),
    SHIM_EXPORT("strlen", DRIVER_COMPAT_LINUX_SHIM_STRLEN, shim_strlen),
    SHIM_EXPORT("strnlen", DRIVER_COMPAT_LINUX_SHIM_STRNLEN, shim_strnlen),
    SHIM_EXPORT("memchr", DRIVER_COMPAT_LINUX_SHIM_MEMCHR, shim_memchr),
    SHIM_EXPORT("memchr_inv", DRIVER_COMPAT_LINUX_SHIM_MEMCHR_INV,
                shim_memchr_inv),
    SHIM_EXPORT("kmemdup", DRIVER_COMPAT_LINUX_SHIM_KMEMDUP, shim_kmemdup),
    SHIM_EXPORT("kstrdup", DRIVER_COMPAT_LINUX_SHIM_KSTRDUP, shim_kstrdup),
    SHIM_EXPORT("kstrndup", DRIVER_COMPAT_LINUX_SHIM_KSTRNDUP,
                shim_kstrndup),
    SHIM_EXPORT("strcmp", DRIVER_COMPAT_LINUX_SHIM_STRCMP, shim_strcmp),
    SHIM_EXPORT("strncmp", DRIVER_COMPAT_LINUX_SHIM_STRNCMP, shim_strncmp),
    SHIM_EXPORT("strchr", DRIVER_COMPAT_LINUX_SHIM_STRCHR, shim_strchr),
    SHIM_EXPORT("strrchr", DRIVER_COMPAT_LINUX_SHIM_STRRCHR, shim_strrchr),
    SHIM_EXPORT("printk", DRIVER_COMPAT_LINUX_SHIM_PRINTK, shim_printk),
    SHIM_EXPORT("_printk", DRIVER_COMPAT_LINUX_SHIM_PRINTK, shim_printk),
    SHIM_EXPORT("strscpy", DRIVER_COMPAT_LINUX_SHIM_STRSCPY, shim_strscpy),
    SHIM_EXPORT("sized_strscpy", DRIVER_COMPAT_LINUX_SHIM_STRSCPY,
                shim_strscpy),
    SHIM_EXPORT("request_irq", DRIVER_COMPAT_LINUX_SHIM_REQUEST_IRQ,
                shim_request_irq),
    SHIM_EXPORT("request_threaded_irq",
                DRIVER_COMPAT_LINUX_SHIM_REQUEST_THREADED_IRQ,
                shim_request_threaded_irq),
    SHIM_EXPORT("free_irq", DRIVER_COMPAT_LINUX_SHIM_FREE_IRQ,
                shim_free_irq),
    SHIM_EXPORT("ioremap", DRIVER_COMPAT_LINUX_SHIM_IOREMAP,
                shim_ioremap),
    SHIM_EXPORT("iounmap", DRIVER_COMPAT_LINUX_SHIM_IOUNMAP,
                shim_iounmap),
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    SHIM_EXPORT("pci_iomap", DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP,
                shim_pci_iomap),
    SHIM_EXPORT("pci_iomap_range", DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP_RANGE,
                shim_pci_iomap_range),
    SHIM_EXPORT("pci_iounmap", DRIVER_COMPAT_LINUX_SHIM_PCI_IOUNMAP,
                shim_pci_iounmap),
    SHIM_EXPORT("pcim_iomap", DRIVER_COMPAT_LINUX_SHIM_PCIM_IOMAP,
                shim_pci_iomap),
    SHIM_EXPORT("pcim_iomap_range",
                DRIVER_COMPAT_LINUX_SHIM_PCIM_IOMAP_RANGE,
                shim_pcim_iomap_range),
    SHIM_EXPORT("pcim_iounmap", DRIVER_COMPAT_LINUX_SHIM_PCIM_IOUNMAP,
                shim_pci_iounmap),
    SHIM_EXPORT("pci_enable_device",
                DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_DEVICE,
                shim_pci_enable_device),
    SHIM_EXPORT("pcim_enable_device",
                DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_DEVICE,
                shim_pci_enable_device),
    SHIM_EXPORT("pci_enable_device_mem",
                DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_DEVICE_MEM,
                shim_pci_enable_device_mem),
    SHIM_EXPORT("pci_disable_device",
                DRIVER_COMPAT_LINUX_SHIM_PCI_DISABLE_DEVICE,
                shim_pci_disable_device),
    SHIM_EXPORT("pci_read_config_byte",
                DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_BYTE,
                shim_pci_read_config_byte),
    SHIM_EXPORT("pci_read_config_word",
                DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_WORD,
                shim_pci_read_config_word),
    SHIM_EXPORT("pci_read_config_dword",
                DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_DWORD,
                shim_pci_read_config_dword),
    SHIM_EXPORT("pci_request_region",
                DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGION,
                shim_pci_request_region),
    SHIM_EXPORT("pci_request_regions",
                DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGIONS,
                shim_pci_request_regions),
    SHIM_EXPORT("pci_request_regions_exclusive",
                DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGIONS_EXCLUSIVE,
                shim_pci_request_regions),
    SHIM_EXPORT("pci_request_selected_regions",
                DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_SELECTED_REGIONS,
                shim_pci_request_selected_regions),
    SHIM_EXPORT("pci_request_selected_regions_exclusive",
                DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_SELECTED_REGIONS_EXCLUSIVE,
                shim_pci_request_selected_regions),
    SHIM_EXPORT("pci_release_region",
                DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_REGION,
                shim_pci_release_region),
    SHIM_EXPORT("pci_release_regions",
                DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_REGIONS,
                shim_pci_release_regions),
    SHIM_EXPORT("pci_release_selected_regions",
                DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_SELECTED_REGIONS,
                shim_pci_release_selected_regions),
#endif
    SHIM_EXPORT("__mutex_init", DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT,
                shim_mutex_init_common),
    SHIM_EXPORT("mutex_init", DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT_GENERIC,
                shim_mutex_init_common),
    SHIM_EXPORT("mutex_init_generic",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT_GENERIC,
                shim_mutex_init_common),
    SHIM_EXPORT("mutex_lock", DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK,
                shim_mutex_acquire),
    SHIM_EXPORT("mutex_lock_nested", DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK,
                shim_mutex_acquire),
    SHIM_EXPORT("_mutex_lock_nest_lock",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK, shim_mutex_acquire),
    SHIM_EXPORT("mutex_lock_io", DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK,
                shim_mutex_acquire),
    SHIM_EXPORT("mutex_lock_io_nested",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK, shim_mutex_acquire),
    SHIM_EXPORT("mutex_lock_interruptible",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_INTERRUPTIBLE,
                shim_mutex_acquire),
    SHIM_EXPORT("mutex_lock_interruptible_nested",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_INTERRUPTIBLE,
                shim_mutex_acquire),
    SHIM_EXPORT("mutex_lock_killable",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_KILLABLE,
                shim_mutex_acquire),
    SHIM_EXPORT("_mutex_lock_killable",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_KILLABLE,
                shim_mutex_acquire),
    SHIM_EXPORT("mutex_trylock", DRIVER_COMPAT_LINUX_SHIM_MUTEX_TRYLOCK,
                shim_mutex_acquire),
    SHIM_EXPORT("_mutex_trylock_nest_lock",
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_TRYLOCK,
                shim_mutex_acquire),
    SHIM_EXPORT("mutex_unlock", DRIVER_COMPAT_LINUX_SHIM_MUTEX_UNLOCK,
                shim_mutex_unlock),
    SHIM_EXPORT("mutex_is_locked", DRIVER_COMPAT_LINUX_SHIM_MUTEX_IS_LOCKED,
                shim_mutex_is_locked),
    SHIM_EXPORT("mutex_destroy", DRIVER_COMPAT_LINUX_SHIM_MUTEX_DESTROY,
                shim_mutex_destroy),
#ifdef OS_LINUX_DRIVER_SPINLOCK_X86_QSPINLOCK_V1
    SHIM_EXPORT("_raw_spin_lock", DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_lock_nested",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NESTED,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_lock_nest_lock",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NEST_LOCK,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_lock_irqsave",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_lock_irqsave_nested",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE_NESTED,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_lock_irq",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQ,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_lock_bh",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_BH,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_trylock", DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_trylock_bh",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_BH,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_trylock_irq",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQ,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_trylock_irqsave",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQSAVE,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_unlock", DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_unlock_irqrestore",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_unlock_irq",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQ,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_unlock_bh",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_BH,
                shim_spinlock_operation),
    SHIM_EXPORT("_raw_spin_is_locked",
                DRIVER_COMPAT_LINUX_SHIM_SPIN_IS_LOCKED,
                shim_spinlock_operation),
#endif
#ifdef OS_LINUX_DRIVER_RWLOCK_X86_QRWLOCK_V1
    SHIM_EXPORT("_raw_read_lock", DRIVER_COMPAT_LINUX_SHIM_READ_LOCK,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_read_trylock",
                DRIVER_COMPAT_LINUX_SHIM_READ_TRYLOCK,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_read_unlock", DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_read_lock_bh",
                DRIVER_COMPAT_LINUX_SHIM_READ_LOCK_BH,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_read_unlock_bh",
                DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK_BH,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_write_lock", DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_write_trylock",
                DRIVER_COMPAT_LINUX_SHIM_WRITE_TRYLOCK,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_write_unlock", DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_write_lock_bh",
                DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK_BH,
                shim_rwlock_operation),
    SHIM_EXPORT("_raw_write_unlock_bh",
                DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK_BH,
                shim_rwlock_operation),
#endif
#ifdef OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET
    SHIM_EXPORT("down", DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN,
                shim_semaphore_operation),
    SHIM_EXPORT("down_interruptible",
                DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_INTERRUPTIBLE,
                shim_semaphore_operation),
    SHIM_EXPORT("down_killable",
                DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_KILLABLE,
                shim_semaphore_operation),
    SHIM_EXPORT("down_trylock",
                DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TRYLOCK,
                shim_semaphore_operation),
    SHIM_EXPORT("down_timeout",
                DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TIMEOUT,
                shim_semaphore_operation),
    SHIM_EXPORT("up", DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_UP,
                shim_semaphore_operation),
#endif
#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
    SHIM_EXPORT("dma_alloc_coherent",
                DRIVER_COMPAT_LINUX_SHIM_DMA_ALLOC_COHERENT,
                shim_dma_alloc_coherent),
    SHIM_EXPORT("dma_free_coherent",
                DRIVER_COMPAT_LINUX_SHIM_DMA_FREE_COHERENT,
                shim_dma_free_coherent),
    SHIM_EXPORT("dma_alloc_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_ALLOC_ATTRS,
                shim_dma_alloc_attrs),
    SHIM_EXPORT("dma_free_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_FREE_ATTRS,
                shim_dma_free_attrs),
    SHIM_EXPORT("dma_mapping_error",
                DRIVER_COMPAT_LINUX_SHIM_DMA_MAPPING_ERROR,
                shim_dma_mapping_error),
    SHIM_EXPORT("dma_set_mask",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MASK,
                shim_dma_set_mask),
    SHIM_EXPORT("dma_set_coherent_mask",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SET_COHERENT_MASK,
                shim_dma_set_coherent_mask),
    SHIM_EXPORT("dma_set_mask_and_coherent",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MASK_AND_COHERENT,
                shim_dma_set_mask_and_coherent),
    SHIM_EXPORT("pci_set_master",
                DRIVER_COMPAT_LINUX_SHIM_PCI_SET_MASTER,
                shim_pci_set_master),
    SHIM_EXPORT("pci_clear_master",
                DRIVER_COMPAT_LINUX_SHIM_PCI_CLEAR_MASTER,
                shim_pci_clear_master),
    SHIM_EXPORT("dma_map_single_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SINGLE_ATTRS,
                shim_dma_map_single_attrs),
    SHIM_EXPORT("dma_unmap_single_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SINGLE_ATTRS,
                shim_dma_unmap_single_attrs),
    SHIM_EXPORT("dma_map_single",
                DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SINGLE,
                shim_dma_map_single),
    SHIM_EXPORT("dma_unmap_single",
                DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SINGLE,
                shim_dma_unmap_single),
    SHIM_EXPORT("dma_map_page_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_PAGE_ATTRS,
                shim_dma_map_page_attrs),
    SHIM_EXPORT("dma_unmap_page_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_PAGE_ATTRS,
                shim_dma_unmap_page_attrs),
    SHIM_EXPORT("dma_map_sg_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SG_ATTRS,
                shim_dma_map_sg_attrs),
    SHIM_EXPORT("dma_unmap_sg_attrs",
                DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SG_ATTRS,
                shim_dma_unmap_sg_attrs),
    SHIM_EXPORT("__dma_sync_sg_for_cpu",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SG_FOR_CPU,
                shim_dma_sync_sg_for_cpu),
    SHIM_EXPORT("__dma_sync_sg_for_device",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SG_FOR_DEVICE,
                shim_dma_sync_sg_for_device),
    SHIM_EXPORT("__dma_sync_single_for_cpu",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SINGLE_FOR_CPU,
                shim_dma_sync_single_for_cpu),
    SHIM_EXPORT("__dma_sync_single_for_device",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SINGLE_FOR_DEVICE,
                shim_dma_sync_single_for_device),
    SHIM_EXPORT("sg_init_table",
                DRIVER_COMPAT_LINUX_SHIM_SG_INIT_TABLE,
                shim_sg_init_table),
    SHIM_EXPORT("sg_init_one",
                DRIVER_COMPAT_LINUX_SHIM_SG_INIT_ONE,
                shim_sg_init_one),
    SHIM_EXPORT("sg_alloc_table",
                DRIVER_COMPAT_LINUX_SHIM_SG_ALLOC_TABLE,
                shim_sg_alloc_table),
    SHIM_EXPORT("sg_free_table",
                DRIVER_COMPAT_LINUX_SHIM_SG_FREE_TABLE,
                shim_sg_free_table),
    SHIM_EXPORT("sg_next",
                DRIVER_COMPAT_LINUX_SHIM_SG_NEXT,
                shim_sg_next),
    SHIM_EXPORT("sg_nents",
                DRIVER_COMPAT_LINUX_SHIM_SG_NENTS,
                shim_sg_nents),
    SHIM_EXPORT("sg_nents_for_len",
                DRIVER_COMPAT_LINUX_SHIM_SG_NENTS_FOR_LEN,
                shim_sg_nents_for_len),
    SHIM_EXPORT("sg_last",
                DRIVER_COMPAT_LINUX_SHIM_SG_LAST,
                shim_sg_last),
#endif
};

_Static_assert(sizeof(builtin_exports) / sizeof(builtin_exports[0]) ==
                   BUILTIN_EXPORT_COUNT,
               "Linux built-in shim count mismatch");

#undef SHIM_EXPORT

static int linux_x64_canonical_address(uint64_t address) {
    uint64_t upper48 = address >> 48;
    uint64_t upper57 = address >> 57;
    int canonical48 = (address & (1ULL << 47))
        ? upper48 == 0xFFFFU : upper48 == 0U;
    int canonical57 = (address & (1ULL << 56))
        ? upper57 == 0x7FU : upper57 == 0U;
    return canonical48 || canonical57;
}

static int linux_struct_page_layout_valid(
    const driver_compat_linux_shim_profile_t *profile) {
    uint32_t flags, mapcount, refcount, size;
    if (!profile) return 0;
    flags = profile->kernel_struct_page_flags_offset;
    mapcount = profile->kernel_struct_page_mapcount_offset;
    refcount = profile->kernel_struct_page_refcount_offset;
    size = profile->kernel_struct_page_size;
    if (flags == UINT32_MAX && mapcount == UINT32_MAX &&
        refcount == UINT32_MAX)
        return 1;
    if (!size || flags == UINT32_MAX || mapcount == UINT32_MAX ||
        refcount == UINT32_MAX || (flags & 7U) || (mapcount & 3U) ||
        (refcount & 3U) || flags > size - 8U || mapcount > size - 4U ||
        refcount > size - 4U)
        return 0;
    if ((flags < mapcount + 4U && mapcount < flags + 8U) ||
        (flags < refcount + 4U && refcount < flags + 8U) ||
        (mapcount < refcount + 4U && refcount < mapcount + 4U))
        return 0;
    return 1;
}

static int profile_valid(const driver_compat_linux_shim_profile_t *profile) {
    if (!profile || profile->struct_size != sizeof(*profile) ||
        profile->registry_abi_version !=
            DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION ||
        profile->profile_id == 0 || !profile->vermagic ||
        profile->vermagic_length == 0 ||
        profile->vermagic_length >= DRIVER_COMPAT_ELF64_VERMAGIC_MAX ||
        profile->vermagic[profile->vermagic_length] != '\0' ||
        profile->export_count >
            DRIVER_COMPAT_LINUX_SHIM_EXPORT_MAX - BUILTIN_EXPORT_COUNT ||
        (profile->export_count && !profile->exports) ||
        profile->kernel_symbol_crc_count == 0 ||
        profile->kernel_symbol_crc_count >
            DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_MAX ||
        (profile->kernel_symbol_crc_count &&
         !profile->kernel_symbol_crcs) ||
        profile->kernel_percpu_size > DRIVER_COMPAT_X64_DATA_MAX ||
        profile->kernel_page_offset_base == 0U ||
        profile->kernel_vmemmap_base == 0U ||
        !linux_x64_canonical_address(profile->kernel_page_offset_base) ||
        !linux_x64_canonical_address(profile->kernel_vmemmap_base) ||
        (profile->kernel_page_offset_base & 0xFFFU) ||
        (profile->kernel_vmemmap_base & 0xFFFU) ||
        profile->kernel_page_offset_base == profile->kernel_vmemmap_base ||
        (profile->kernel_struct_page_size != 0U &&
         (profile->kernel_struct_page_size < 8U ||
          profile->kernel_struct_page_size >
              DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE ||
          (profile->kernel_struct_page_size & 7U))) ||
        !linux_struct_page_layout_valid(profile) ||
        (profile->kernel_scatterlist_size != 0U &&
         ((profile->kernel_scatterlist_size != 24U &&
           profile->kernel_scatterlist_size != 32U) ||
          (profile->kernel_sg_dma_length_offset != 0U &&
           (profile->kernel_sg_dma_length_offset != 24U ||
            profile->kernel_scatterlist_size != 32U)))) ||
        (profile->kernel_scatterlist_size == 0U &&
         profile->kernel_sg_dma_length_offset != 0U) ||
        profile->kernel_sg_chain_enabled > 1U ||
        !vermagic_has_modversions(profile))
        return 0;

    for (uint32_t i = 0; i < profile->vermagic_length; ++i)
        if (profile->vermagic[i] == '\0') return 0;
    for (uint32_t i = 0; i < profile->kernel_symbol_crc_count; ++i) {
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            &profile->kernel_symbol_crcs[i];
        if (!entry->name || entry->name_length == 0 ||
            entry->name_length >= DRIVER_COMPAT_LINUX_SHIM_NAME_MAX ||
            entry->name[entry->name_length] != '\0' ||
            (entry->flags & ~DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_FLAGS_MASK) ||
            (entry->percpu_offset !=
                 DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU &&
             (entry->percpu_offset >= profile->kernel_percpu_size ||
              profile->kernel_percpu_size == 0U)) ||
            !namespace_name_valid(entry->name_space,
                                  entry->namespace_length) ||
            entry->name_space[entry->namespace_length] != '\0')
            return 0;
        for (uint32_t j = 0; j < entry->name_length; ++j)
            if (entry->name[j] == '\0') return 0;
        if (i && compare_symbol_names(
                     profile->kernel_symbol_crcs[i - 1U].name,
                     profile->kernel_symbol_crcs[i - 1U].name_length,
                     entry->name, entry->name_length) >= 0)
            return 0;
    }
    for (uint32_t i = 0; i < profile->export_count; ++i) {
        const driver_compat_linux_shim_export_t *entry =
            &profile->exports[i];
        if (!entry->name || entry->name_length == 0 ||
            entry->name_length >= DRIVER_COMPAT_LINUX_SHIM_NAME_MAX ||
            entry->name[entry->name_length] != '\0' ||
            entry->shim_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID ||
            !entry->handler)
            return 0;
        if (vermagic_has_modversions(profile) &&
            !profile_symbol_crc_entry(profile, entry->name,
                                      entry->name_length))
            return 0;
        for (uint32_t name_index = 0; name_index < entry->name_length;
             ++name_index)
            if (entry->name[name_index] == '\0') return 0;
        for (uint32_t j = 0; j < i; ++j) {
            const driver_compat_linux_shim_export_t *previous =
                &profile->exports[j];
            if (bounded_string_matches(entry->name, entry->name_length,
                                       previous->name,
                                       previous->name_length))
                return 0;
            /* Aliases may share an ID only when they reach the same handler. */
            if (entry->shim_id == previous->shim_id &&
                entry->handler != previous->handler)
                return 0;
        }
        for (uint32_t j = 0; j < BUILTIN_EXPORT_COUNT; ++j) {
            const driver_compat_linux_shim_export_t *builtin =
                &builtin_exports[j];
            if (bounded_string_matches(entry->name, entry->name_length,
                                       builtin->name,
                                       builtin->name_length) ||
                (entry->shim_id == builtin->shim_id &&
                 entry->handler != builtin->handler))
                return 0;
        }
    }
    return 1;
}

static int binding_valid(const driver_compat_linux_shim_binding_t *binding) {
    return binding && binding->profile &&
           binding->registry_abi_version ==
               DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION &&
           binding->profile_id != 0 &&
           binding->profile->struct_size == sizeof(*binding->profile) &&
           binding->profile->registry_abi_version ==
               binding->registry_abi_version &&
           binding->profile->profile_id == binding->profile_id;
}

int driver_compat_linux_shim_binding_init(
    driver_compat_linux_shim_binding_t *binding,
    const driver_compat_linux_shim_profile_t *profile,
    void *driver_context) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(driver_context);
    if (!binding || !profile_valid(profile) || !runner) return -1;
    runner->guest_page_offset_base = profile->kernel_page_offset_base;
    runner->guest_vmemmap_base = profile->kernel_vmemmap_base;
    runner->guest_page_size = DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    runner->guest_struct_page_size = profile->kernel_struct_page_size;
    runner->guest_scatterlist_size = profile->kernel_scatterlist_size;
    runner->guest_sg_dma_length_offset =
        profile->kernel_sg_dma_length_offset;
    runner->guest_sg_chain_enabled = profile->kernel_sg_chain_enabled;
    binding->profile = profile;
    binding->driver_context = driver_context;
    binding->profile_id = profile->profile_id;
    binding->registry_abi_version = profile->registry_abi_version;
    return 0;
}

static int module_import_policy_valid(
    const driver_compat_linux_shim_binding_t *binding,
    const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata) {
    const driver_compat_linux_kernel_symbol_crc_t *profile_symbol;
    int namespace_imported = 0;
    if (!binding_valid(binding) || !symbol_name || !symbol_name_length ||
        !module_metadata || module_metadata->gpl_compatible > 1U ||
        module_metadata->imported_namespace_count >
            DRIVER_COMPAT_ELF64_IMPORT_NAMESPACE_MAX ||
        !(profile_symbol = profile_find_symbol(
              binding->profile, symbol_name, symbol_name_length)))
        return 0;
    for (uint32_t i = 0; i < module_metadata->imported_namespace_count; ++i) {
        const driver_compat_elf64_string_view_t *imported =
            &module_metadata->imported_namespaces[i];
        if (!namespace_name_valid(imported->name, imported->name_length))
            return 0;
        if (bounded_string_matches(
                profile_symbol->name_space,
                profile_symbol->namespace_length,
                imported->name, imported->name_length))
            namespace_imported = 1;
    }
    return (!(profile_symbol->flags &
              DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_GPL_ONLY) ||
            module_metadata->gpl_compatible) &&
           (profile_symbol->namespace_length == 0 || namespace_imported);
}

static int resolve_import(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *shim_id) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    if (!binding_valid(binding) || !symbol_name || !symbol_name_length ||
        symbol_name_length >= DRIVER_COMPAT_LINUX_SHIM_NAME_MAX || !shim_id ||
        !module_import_policy_valid(binding, symbol_name,
                                    symbol_name_length, module_metadata))
        return -1;
    for (uint32_t i = 0; i < BUILTIN_EXPORT_COUNT; ++i) {
        const driver_compat_linux_shim_export_t *entry = &builtin_exports[i];
        if (bounded_string_matches(symbol_name, symbol_name_length,
                                   entry->name, entry->name_length)) {
            *shim_id = entry->shim_id;
            return 0;
        }
    }
    for (uint32_t i = 0; i < binding->profile->export_count; ++i) {
        const driver_compat_linux_shim_export_t *entry =
            &binding->profile->exports[i];
        if (bounded_string_matches(symbol_name, symbol_name_length,
                                   entry->name, entry->name_length)) {
            *shim_id = entry->shim_id;
            return 0;
        }
    }
    return -1;
}

static int resolve_percpu_import(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *percpu_offset) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    const driver_compat_linux_kernel_symbol_crc_t *entry;
    if (!binding_valid(binding) || !symbol_name || !symbol_name_length ||
        !percpu_offset ||
        !module_import_policy_valid(binding, symbol_name,
                                    symbol_name_length, module_metadata) ||
        !(entry = profile_find_symbol(binding->profile, symbol_name,
                                      symbol_name_length)) ||
        entry->percpu_offset ==
            DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU ||
        entry->percpu_offset >= binding->profile->kernel_percpu_size)
        return -1;
    *percpu_offset = entry->percpu_offset;
    return 0;
}

static int resolve_kernel_data_import(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *slot_out, uint64_t *value_out) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    if (!binding_valid(binding) || !symbol_name || !symbol_name_length ||
        !slot_out || !value_out ||
        !module_import_policy_valid(binding, symbol_name,
                                    symbol_name_length, module_metadata))
        return -1;
    if (symbol_name_length == sizeof("page_offset_base") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length,
                               "page_offset_base",
                               sizeof("page_offset_base") - 1U)) {
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_PAGE_OFFSET_BASE;
        *value_out = binding->profile->kernel_page_offset_base;
        return 0;
    }
    if (symbol_name_length == sizeof("vmemmap_base") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length,
                               "vmemmap_base",
                               sizeof("vmemmap_base") - 1U)) {
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_VMEMMAP_BASE;
        *value_out = binding->profile->kernel_vmemmap_base;
        return 0;
    }
    return -1;
}

static int validate_symbol_crc(void *context, const char *symbol_name,
                               uint32_t symbol_name_length,
                               uint32_t module_crc) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    const driver_compat_linux_kernel_symbol_crc_t *profile_symbol;
    if (!binding_valid(binding) || !symbol_name || !symbol_name_length ||
        !vermagic_has_modversions(binding->profile) ||
        !(profile_symbol = profile_find_symbol(
              binding->profile, symbol_name, symbol_name_length)))
        return -1;
    return profile_symbol->crc == module_crc ? 0 : -1;
}

static int invoke_shim(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    if (!binding_valid(binding) || !guest || !return_value ||
        guest->hostcall_profile_id != binding->profile_id)
        return -1;
    for (uint32_t i = 0; i < BUILTIN_EXPORT_COUNT; ++i) {
        const driver_compat_linux_shim_export_t *entry = &builtin_exports[i];
        if (entry->shim_id == shim_id)
            return entry->handler(binding->driver_context, shim_id, guest,
                                  return_value);
    }
    for (uint32_t i = 0; i < binding->profile->export_count; ++i) {
        const driver_compat_linux_shim_export_t *entry =
            &binding->profile->exports[i];
        if (entry->shim_id == shim_id)
            return entry->handler(binding->driver_context, shim_id, guest,
                                  return_value);
    }
    return -1;
}

int driver_compat_linux_shim_load_instance(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info) {
    if (!binding_valid(binding) || !profile_valid(binding->profile) ||
        !instance)
        return -1;
    if (driver_compat_elf64_load_linux_x86_64_instance(
            instance, file, file_size, binding->profile->vermagic,
            resolve_import, resolve_percpu_import,
            resolve_kernel_data_import,
            binding->profile->kernel_percpu_size,
            validate_symbol_crc, (void *)binding,
            code_scratch, code_capacity,
            data_scratch, data_capacity, image_info) != 0)
        return -1;
    instance->hostcall_profile_id = binding->profile_id;
    return 0;
}

int driver_compat_linux_shim_dispatch_hostcall(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    if (!binding_valid(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id)
        return -1;
    return driver_compat_x64_dispatch_hostcall(instance, invoke_shim,
                                               (void *)binding);
}

int driver_compat_linux_shim_cleanup_mmio(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    int failed = 0;
    if (!binding_valid(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)))
        return -1;

    uint64_t cap_bytes = (uint64_t)runner->mmio_pages *
                         DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    uint64_t cap_end;
    if (runner->mmio_cap_handle >= CAP_HANDLE_LIMIT || !runner->mmio_pages ||
        runner->mmio_pages > 4096U ||
        (runner->mmio_physical_base &
         (DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U)) ||
        runner->mmio_physical_base > UINT64_MAX - cap_bytes)
        return -1;
    cap_end = runner->mmio_physical_base + cap_bytes;

    for (uint32_t i = 0U; i < DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX; ++i) {
        driver_compat_linux_mmio_mapping_t *mapping =
            &runner->mmio_mappings[i];
        uint64_t expected_pointer;
        if (mapping->state == LINUX_MMIO_MAPPING_FREE) {
            if (mapping->requested_physical || mapping->requested_size ||
                mapping->guest_pointer || mapping->mapped_pages ||
                mapping->reference_count || mapping->reserved)
                failed = 1;
            continue;
        }
        if (mapping->state != LINUX_MMIO_MAPPING_ACTIVE &&
            mapping->state != LINUX_MMIO_MAPPING_REVOKE_PENDING) {
            failed = 1;
            continue;
        }
        if (!mapping->requested_size || !mapping->mapped_pages ||
            mapping->mapped_pages > runner->mmio_pages ||
            mapping->reserved ||
            mapping->requested_physical < runner->mmio_physical_base ||
            mapping->requested_physical > UINT64_MAX -
                mapping->requested_size ||
            mapping->requested_physical + mapping->requested_size > cap_end) {
            failed = 1;
            continue;
        }
        expected_pointer = linux_mmio_guest_slot_base(i) +
            (mapping->requested_physical &
             (DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U));
        if (mapping->guest_pointer != expected_pointer) {
            failed = 1;
            continue;
        }
        if (mapping->state == LINUX_MMIO_MAPPING_ACTIVE) {
            if (!mapping->reference_count) {
                failed = 1;
                continue;
            }
            if (driver_compat_x64_mmio_region_remove(
                    instance, linux_mmio_guest_slot_base(i)) != 0) {
                failed = 1;
                continue;
            }
            mapping->state = LINUX_MMIO_MAPPING_REVOKE_PENDING;
            mapping->reference_count = 0U;
        } else if (mapping->reference_count) {
            failed = 1;
            continue;
        }
        if ((int64_t)syscall2(
                SYS_MMIO_UNMAP, runner->mmio_cap_handle,
                linux_mmio_host_slot_base(i)) != 0) {
            failed = 1;
            continue;
        }
        *mapping = (driver_compat_linux_mmio_mapping_t){0};
    }
    return failed ? -1 : 0;
}

int driver_compat_linux_shim_cleanup_pci(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)) ||
        runner->pci_memory_decode_enabled > 1U ||
        runner->pci_resource_reserved ||
        (runner->pci_requested_bars & ~LINUX_PCI_BAR_MASK) ||
        ((runner->pci_requested_bars != 0U) !=
         (runner->pci_resource_guest_device != 0U)) ||
        (runner->pci_resource_guest_device &&
         !guest_span_ok(instance, runner->pci_resource_guest_device,
                        1U, 0)))
        return -1;

#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    if (!runner->pci_enable_references &&
        !runner->pci_memory_decode_enabled && !runner->pci_guest_device &&
        !runner->pci_requested_bars && !runner->pci_resource_guest_device)
        return 0;
    if (runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        runner->pci_memory_decode_enabled !=
            (runner->pci_guest_device != 0) ||
        (runner->pci_enable_references &&
         !runner->pci_memory_decode_enabled))
        return -1;
    if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          runner->mmio_device_cap_handle, 0U) != 0)
        return -1;
#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
    if (runner->dma_device_cap_handle == runner->mmio_device_cap_handle) {
        runner->dma_bus_master_requested = 0U;
        runner->dma_bus_master_enabled = 0U;
    }
#endif
    if (runner->pci_memory_decode_enabled &&
        driver_pci_command_update(runner->mmio_device_cap_handle, 0,
                                  LINUX_PCI_COMMAND_MEMORY_ENABLE) != 0)
        return -1;
    runner->pci_enable_references = 0;
    runner->pci_memory_decode_enabled = 0;
    runner->pci_guest_device = 0;
    runner->pci_requested_bars = 0;
    runner->pci_resource_guest_device = 0;
    return 0;
#else
    return runner->pci_enable_references ||
                   runner->pci_memory_decode_enabled || runner->pci_guest_device ||
                   runner->pci_requested_bars ||
                   runner->pci_resource_guest_device
               ? -1 : 0;
#endif
}

int driver_compat_linux_shim_cleanup_dma(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)))
        return -1;

#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
    int copy_back_failed = 0;
    if (!linux_dma_profile_valid(runner)) return -1;
    uint32_t active_count = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i)
        if (runner->dma_allocations[i].active) active_count++;
    if (active_count != runner->dma_active_count) return -1;

    runner->dma_bus_master_requested = 0U;
    if (runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 0U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 0U;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        if (!allocation->active) continue;
        if (allocation->mapping_kind == LINUX_DMA_MAPPING_STREAMING) {
            if (allocation->direction > LINUX_DMA_FROM_DEVICE)
                return -1;
            if (allocation->dma_mapped) {
                if ((int64_t)syscall3(
                        SYS_DMA_UNMAP, runner->dma_device_cap_handle,
                        allocation->iova, allocation->pages) != 0) {
                    /* Record release falls back to revoking the memory
                     * capability, so no device mapping survives shutdown. */
                    if (linux_dma_record_release(
                            runner, instance, allocation) != 0)
                        return -1;
                    continue;
                }
                allocation->dma_mapped = 0U;
            }
            if (allocation->direction != LINUX_DMA_TO_DEVICE &&
                driver_compat_x64_guest_copy_to(
                    instance, allocation->guest_buffer,
                    (const void *)(uintptr_t)allocation->host_base,
                    (uint32_t)allocation->requested_size) != 0)
                copy_back_failed = 1;
        } else if (allocation->mapping_kind !=
                   LINUX_DMA_MAPPING_COHERENT) {
            return -1;
        }
        if (linux_dma_record_release(runner, instance, allocation) != 0)
            return -1;
    }
    if (runner->dma_active_count) return -1;
    runner->dma_guest_device = 0;
    runner->dma_streaming_address_bits = runner->dma_max_address_bits;
    runner->dma_coherent_address_bits = 32U;
    return copy_back_failed ? -1 : 0;
#else
    if (runner->dma_active_count || runner->dma_bus_master_requested ||
        runner->dma_bus_master_enabled || runner->dma_guest_device)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i)
        if (runner->dma_allocations[i].active ||
            runner->dma_allocations[i].object_cap ||
            runner->dma_allocations[i].region_installed)
            return -1;
    return 0;
#endif
}

static int module_range_overlaps(const void *left, uint64_t left_size,
                                 const void *right, uint64_t right_size) {
    uintptr_t left_start = (uintptr_t)left;
    uintptr_t right_start = (uintptr_t)right;
    if (!left_size || !right_size) return 0;
    if (!left || !right || left_size > UINTPTR_MAX - left_start ||
        right_size > UINTPTR_MAX - right_start)
        return 1;
    return left_start < right_start + (uintptr_t)right_size &&
           right_start < left_start + (uintptr_t)left_size;
}

static int module_binding_valid(const driver_compat_linux_module_t *module) {
    return module && module->instance &&
           binding_valid(&module->binding) &&
           module->instance->hostcall_profile_id == module->binding.profile_id;
}

int driver_compat_linux_module_load(
    driver_compat_linux_module_t *module,
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity) {
    driver_compat_elf64_image_info_t image_info = {0};
    if (!module || module->state != DRIVER_COMPAT_LINUX_MODULE_EMPTY ||
        module->instance || module->binding.profile ||
        module->binding.driver_context || module->binding.profile_id ||
        module->binding.registry_abi_version || module->init_entry ||
        module->exit_entry || module->init_status ||
        module->callback_status || module->callback_result_ready ||
        module->reserved || !binding_valid(binding) ||
        !profile_valid(binding->profile) || !instance ||
        instance->state != DRIVER_COMPAT_X64_EMPTY)
        return -1;
    if (module_range_overlaps(module, sizeof(*module), binding,
                              sizeof(*binding)) ||
        module_range_overlaps(module, sizeof(*module), binding->profile,
                              sizeof(*binding->profile)) ||
        module_range_overlaps(module, sizeof(*module), binding->profile->exports,
            (uint64_t)binding->profile->export_count *
                sizeof(*binding->profile->exports)) ||
        module_range_overlaps(module, sizeof(*module),
            binding->profile->kernel_symbol_crcs,
            (uint64_t)binding->profile->kernel_symbol_crc_count *
                sizeof(*binding->profile->kernel_symbol_crcs)) ||
        module_range_overlaps(module, sizeof(*module), instance,
                              sizeof(*instance)) ||
        module_range_overlaps(module, sizeof(*module), file, file_size) ||
        module_range_overlaps(module, sizeof(*module), code_scratch,
                              code_capacity) ||
        module_range_overlaps(module, sizeof(*module), data_scratch,
                              data_capacity))
        return -1;
    if (driver_compat_linux_shim_load_instance(
            binding, instance, file, file_size, code_scratch,
            code_capacity, data_scratch, data_capacity, &image_info) != 0)
        return -1;
    if (image_info.init_offset == DRIVER_COMPAT_ELF64_ENTRY_ABSENT ||
        image_info.init_offset >= instance->code_size ||
        (image_info.exit_offset != DRIVER_COMPAT_ELF64_ENTRY_ABSENT &&
         image_info.exit_offset >= instance->code_size)) {
        driver_compat_x64_destroy(instance);
        return -1;
    }
    module->binding = *binding;
    module->instance = instance;
    module->init_entry = image_info.init_offset;
    module->exit_entry = image_info.exit_offset;
    module->init_status = 0;
    module->callback_status = 0;
    module->callback_result_ready = 0;
    module->reserved = 0;
    module->state = DRIVER_COMPAT_LINUX_MODULE_LOADED;
    return 0;
}

int driver_compat_linux_module_start(
    driver_compat_linux_module_t *module, uint64_t fuel) {
    if (!module_binding_valid(module) ||
        module->state != DRIVER_COMPAT_LINUX_MODULE_LOADED ||
        module->instance->state != DRIVER_COMPAT_X64_READY ||
        driver_compat_x64_start(module->instance, module->init_entry,
                                fuel) != 0) {
        if (module && module->state == DRIVER_COMPAT_LINUX_MODULE_LOADED)
            module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
        return -1;
    }
    module->state = DRIVER_COMPAT_LINUX_MODULE_INITIALIZING;
    return 0;
}

static driver_compat_linux_module_step_result_t linux_module_step_impl(
    driver_compat_linux_module_t *module, driver_compat_code_cache_t *cache,
    uint8_t *generated_buffer, uint32_t buffer_capacity,
    uint64_t broker_cap, uint64_t staging_address, uint64_t code_address,
    int use_native) {
    driver_compat_x64_step_t result;
    if (!module ||
        (module->state != DRIVER_COMPAT_LINUX_MODULE_INITIALIZING &&
         module->state != DRIVER_COMPAT_LINUX_MODULE_STOPPING &&
         module->state != DRIVER_COMPAT_LINUX_MODULE_CALLBACK_RUNNING))
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    if (!module_binding_valid(module) ||
        module->instance->state != DRIVER_COMPAT_X64_RUNNING) {
        module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
        return DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED;
    }

    result = use_native
        ? driver_compat_x64_step_native(
              module->instance, cache, generated_buffer, buffer_capacity,
              broker_cap, staging_address, code_address)
        : driver_compat_x64_step(module->instance);
    if (result == DRIVER_COMPAT_X64_STEP_HOSTCALL) {
        if (driver_compat_linux_shim_dispatch_hostcall(
                &module->binding, module->instance) != 0) {
            module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
            return DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED;
        }
        return DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED;
    }
    if (result == DRIVER_COMPAT_X64_STEP_BLOCK)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED;
    if (result == DRIVER_COMPAT_X64_STEP_HALTED) {
        if (module->state == DRIVER_COMPAT_LINUX_MODULE_INITIALIZING) {
            module->init_status = (int32_t)(uint32_t)module->instance->gpr[0];
            if (module->init_status != 0) {
                module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
                return DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED;
            }
            module->state = DRIVER_COMPAT_LINUX_MODULE_ACTIVE;
            return DRIVER_COMPAT_LINUX_MODULE_STEP_INITIALIZED;
        }
        if (module->state == DRIVER_COMPAT_LINUX_MODULE_CALLBACK_RUNNING) {
            module->callback_status = module->instance->gpr[
                DRIVER_COMPAT_X64_RAX];
            module->callback_result_ready = 1;
            module->state = DRIVER_COMPAT_LINUX_MODULE_ACTIVE;
            return DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE;
        }
        module->state = DRIVER_COMPAT_LINUX_MODULE_STOPPED;
        return DRIVER_COMPAT_LINUX_MODULE_STEP_STOPPED;
    }
    module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
    return DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED;
}

driver_compat_linux_module_step_result_t driver_compat_linux_module_step(
    driver_compat_linux_module_t *module) {
    return linux_module_step_impl(module, 0, 0, 0, 0, 0, 0, 0);
}

driver_compat_linux_module_step_result_t
driver_compat_linux_module_step_native(
    driver_compat_linux_module_t *module,
    driver_compat_code_cache_t *cache, uint8_t *generated_buffer,
    uint32_t buffer_capacity, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address) {
    return linux_module_step_impl(module, cache, generated_buffer,
                                  buffer_capacity, broker_cap,
                                  staging_address, code_address, 1);
}

int driver_compat_linux_module_invoke_callback(
    driver_compat_linux_module_t *module, uint32_t entry_offset,
    const uint64_t arguments[6], uint64_t fuel) {
    static const uint8_t argument_registers[6] = {
        DRIVER_COMPAT_X64_RDI, DRIVER_COMPAT_X64_RSI,
        DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_RCX,
        DRIVER_COMPAT_X64_R8, DRIVER_COMPAT_X64_R9,
    };
    uint64_t saved_arguments[6] = {0};
    if (!module_binding_valid(module) ||
        module->state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        module->callback_result_ready || !fuel ||
        fuel > DRIVER_COMPAT_X64_FUEL_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance, entry_offset) ||
        (module->instance->hostcall_count &&
         entry_offset >= module->instance->hostcall_thunk_start))
        return -1;
    if (arguments)
        for (uint32_t i = 0; i < 6; ++i)
            saved_arguments[i] = arguments[i];
    if (driver_compat_x64_restart(module->instance, entry_offset, fuel) != 0) {
        module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
        return -1;
    }
    for (uint32_t i = 0; i < 6; ++i)
        module->instance->gpr[argument_registers[i]] = saved_arguments[i];
    module->callback_status = 0;
    module->callback_result_ready = 0;
    module->state = DRIVER_COMPAT_LINUX_MODULE_CALLBACK_RUNNING;
    return 0;
}

int driver_compat_linux_module_take_callback_result(
    driver_compat_linux_module_t *module, uint64_t *result_out) {
    if (!module_binding_valid(module) || !result_out ||
        module->state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->callback_result_ready ||
        module_range_overlaps(module, sizeof(*module), result_out,
                              sizeof(*result_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              result_out, sizeof(*result_out)))
        return -1;
    uint64_t result = module->callback_status;
    module->callback_status = 0;
    module->callback_result_ready = 0;
    *result_out = result;
    return 0;
}

int driver_compat_linux_module_stop(
    driver_compat_linux_module_t *module, uint64_t fuel) {
    if (!module_binding_valid(module) ||
        module->state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE ||
        module->callback_result_ready ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED)
        return -1;
    if (module->exit_entry == DRIVER_COMPAT_ELF64_ENTRY_ABSENT) {
        module->state = DRIVER_COMPAT_LINUX_MODULE_STOPPED;
        return 0;
    }
    if (driver_compat_x64_restart(module->instance, module->exit_entry,
                                  fuel) != 0) {
        module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
        return -1;
    }
    module->state = DRIVER_COMPAT_LINUX_MODULE_STOPPING;
    return 0;
}

int driver_compat_linux_module_destroy(
    driver_compat_linux_module_t *module) {
    if (!module || !module->instance ||
        (module->state != DRIVER_COMPAT_LINUX_MODULE_LOADED &&
         module->state != DRIVER_COMPAT_LINUX_MODULE_STOPPED &&
         module->state != DRIVER_COMPAT_LINUX_MODULE_FAILED))
        return -1;
    driver_compat_x64_destroy(module->instance);
    *module = (driver_compat_linux_module_t)DRIVER_COMPAT_LINUX_MODULE_INIT;
    return 0;
}

int driver_compat_linux_module_abort(
    driver_compat_linux_module_t *module) {
    if (!module || !module->instance ||
        module->state == DRIVER_COMPAT_LINUX_MODULE_EMPTY)
        return -1;
    driver_compat_x64_destroy(module->instance);
    *module = (driver_compat_linux_module_t)DRIVER_COMPAT_LINUX_MODULE_INIT;
    return 0;
}
