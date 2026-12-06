#include "driver_compat_linux_shims.h"
#include "driver_compat_linux_group.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "../include/abi/syscall.h"

_Static_assert(DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX == CAP_HANDLE_LIMIT,
               "Linux DMA slots must track the capability-table limit");

static driver_compat_linux_runner_context_t *runner_context_from(
    void *context);
static int linux_x64_canonical_address(uint64_t address);
static int binding_valid(
    const driver_compat_linux_shim_binding_t *binding);
static int namespace_name_valid(const char *name, uint32_t length);
static int export_table_has_name(
    const driver_compat_linux_shim_binding_t *binding,
    const char *name, uint32_t name_length);
static int invoke_shim(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value);
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
static int linux_pci_device_pointer_valid(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t pdev);
#endif

#define SHIM_COPY_CHUNK 256U
#define LINUX_WORK_CALLBACK_STACK_SIZE (64U * 1024U)
#define LINUX_WORK_CALLBACK_FUEL (1ULL << 24)
#define LINUX_WORK_CALLBACK_MAX_TICKS (1U * KERNEL_CLOCK_TICK_HZ)
#define LINUX_WORK_FLUSH_MAX_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#define LINUX_PCI_CALLBACK_MAX_TICKS (10U * KERNEL_CLOCK_TICK_HZ)

static uint64_t linux_callback_deadline_after_ticks(uint64_t interval_ticks) {
    uint64_t now = syscall1(SYS_CLOCK_TICKS, 0U);
    return now > UINT64_MAX - interval_ticks
        ? UINT64_MAX
        : now + interval_ticks;
}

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
#if !defined(OS_LINUX_DRIVER_MMIO_PROFILE_ENABLE) && \
    !defined(OS_LINUX_DRIVER_MMIO_GRANT_COUNT) && \
    (!defined(OS_LINUX_DRIVER_MMIO_CAP_HANDLE) || \
     !defined(OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE) || \
     !defined(OS_LINUX_DRIVER_MMIO_PAGES))
#error "Linux PCI iomap compatibility requires an MMIO capability profile"
#endif
#if defined(OS_LINUX_DRIVER_MMIO_GRANT_COUNT) && \
    (OS_LINUX_DRIVER_MMIO_GRANT_COUNT < 1U || \
     OS_LINUX_DRIVER_MMIO_GRANT_COUNT > DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX)
#error "Linux PCI iomap compatibility requires one through six MMIO grants"
#endif
#endif
#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
#define LINUX_DMA_EXPORT_COUNT 31U
#else
#define LINUX_DMA_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define LINUX_PCI_MMIO_EXPORT_COUNT 21U
#else
#define LINUX_PCI_MMIO_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define LINUX_PCI_REGISTRATION_EXPORT_COUNT 2U
#define LINUX_PCI_IRQ_EXPORT_COUNT 5U
#else
#define LINUX_PCI_REGISTRATION_EXPORT_COUNT 0U
#define LINUX_PCI_IRQ_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_FIRMWARE_ENABLE
#define LINUX_FIRMWARE_EXPORT_COUNT 5U
#else
#define LINUX_FIRMWARE_EXPORT_COUNT 0U
#endif
#define BUILTIN_EXPORT_COUNT \
    (66U + LINUX_SEMAPHORE_EXPORT_COUNT + \
     LINUX_SPINLOCK_EXPORT_COUNT + LINUX_RWLOCK_EXPORT_COUNT + \
     LINUX_DMA_EXPORT_COUNT + LINUX_PCI_MMIO_EXPORT_COUNT + \
     LINUX_PCI_REGISTRATION_EXPORT_COUNT + LINUX_PCI_IRQ_EXPORT_COUNT + \
     LINUX_FIRMWARE_EXPORT_COUNT)
#define LINUX_GFP_ZONE_MASK 0x7ULL
#define LINUX_SHIM_SCAN_MAX (16U * 1024U * 1024U)
#define LINUX_PRINTK_FORMAT_MAX 256U
#define LINUX_PRINTK_OUTPUT_MAX 80U
#define LINUX_PRINTK_ARGUMENT_MAX 32U
#define LINUX_IRQF_ONESHOT 0x00002000ULL
#define LINUX_IRQF_SHARED 0x00000080ULL
#define LINUX_PCI_BAR_MASK 0x3FU
#define LINUX_PCI_IRQ_MODE_NONE 0U
#define LINUX_PCI_IRQ_MODE_MSI 1U
#define LINUX_PCI_IRQ_MODE_MSIX 2U
#define LINUX_PCI_IRQ_MODE_INTX 3U
#define LINUX_PCI_IRQ_FLAG_INTX 0x01U
#define LINUX_PCI_IRQ_FLAG_MSI 0x02U
#define LINUX_PCI_IRQ_FLAG_MSIX 0x04U
#define LINUX_PCI_IRQ_FLAG_AFFINITY 0x08U
#define LINUX_PCI_IRQ_SUPPORTED_FLAGS \
    (LINUX_PCI_IRQ_FLAG_INTX | LINUX_PCI_IRQ_FLAG_MSI | \
     LINUX_PCI_IRQ_FLAG_MSIX)
#define LINUX_PCI_IRQ_NUMBER_BASE DRIVER_COMPAT_LINUX_IRQ_NUMBER_BASE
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
#define LINUX_WQ_UNBOUND 0x00000002U
#define LINUX_WQ_PERCPU 0x00000100U
#define LINUX_WQ_ORDERED 0x00020000U
#define LINUX_WQ_LEGACY 0x00040000U
#define LINUX_WQ_SUPPORTED_FLAGS \
    (LINUX_WQ_UNBOUND | LINUX_WQ_PERCPU | LINUX_WQ_ORDERED | \
     LINUX_WQ_LEGACY)
/* Linux include/linux/workqueue.h defines WORK_STRUCT_PENDING_BIT as zero. */
#define LINUX_WORK_STRUCT_PENDING_MASK UINT64_C(1)
#define LINUX_WORK_BUSY_PENDING 0x1U
#define LINUX_WORK_BUSY_RUNNING 0x2U
#define LINUX_WORKQUEUE_HANDLE_BASE UINT64_C(0xFFFFF00000010000)
#define LINUX_WORKQUEUE_HANDLE_STRIDE 16U
#define LINUX_WORKQUEUE_HANDLE_MAX 0x000FFFFFU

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

static const driver_compat_linux_group_export_t *group_find_export(
    const driver_compat_linux_shim_binding_t *binding,
    const char *name, uint32_t name_length) {
    if (!binding || !binding->group_exports || !name || !name_length ||
        binding->group_export_count >
            DRIVER_COMPAT_LINUX_GROUP_EXPORT_MAX)
        return 0;
    for (uint32_t i = 0; i < binding->group_export_count; ++i) {
        const driver_compat_linux_group_export_t *entry =
            &binding->group_exports[i];
        if (entry->name_length == name_length &&
            bounded_string_matches(entry->name, entry->name_length,
                                   name, name_length))
            return entry;
    }
    return 0;
}

static int group_import_policy_valid(
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_linux_group_export_t *entry,
    const driver_compat_elf64_module_metadata_t *module_metadata) {
    int namespace_imported = 0;
    if (!binding || !entry || !module_metadata ||
        module_metadata->gpl_compatible > 1U ||
        entry->provider_index >= binding->group_module_index ||
        entry->provider_index >= binding->group_module_count ||
        (entry->flags & ~DRIVER_COMPAT_LINUX_GROUP_EXPORT_GPL_ONLY) ||
        !namespace_name_valid(entry->name_space, entry->namespace_length))
        return 0;
    for (uint32_t i = 0; i < module_metadata->imported_namespace_count; ++i) {
        const driver_compat_elf64_string_view_t *imported =
            &module_metadata->imported_namespaces[i];
        if (!namespace_name_valid(imported->name, imported->name_length))
            return 0;
        if (bounded_string_matches(entry->name_space,
                                   entry->namespace_length,
                                   imported->name, imported->name_length))
            namespace_imported = 1;
    }
    return (!(entry->flags & DRIVER_COMPAT_LINUX_GROUP_EXPORT_GPL_ONLY) ||
            module_metadata->gpl_compatible) &&
           (entry->namespace_length == 0 || namespace_imported);
}

/* Secondary members may use only CPU/guest-memory shims. Host capabilities
 * (PCI, MMIO, IRQ, DMA, firmware, and workqueues) stay owned by the
 * dependency-root member, so reverse teardown can revoke them in one place. */
static int group_secondary_shim_allowed(uint32_t shim_id) {
    switch (shim_id) {
    case DRIVER_COMPAT_LINUX_SHIM_MEMCPY:
    case DRIVER_COMPAT_LINUX_SHIM_MEMMOVE:
    case DRIVER_COMPAT_LINUX_SHIM_MEMSET:
    case DRIVER_COMPAT_LINUX_SHIM_MEMCMP:
    case DRIVER_COMPAT_LINUX_SHIM_KMALLOC:
    case DRIVER_COMPAT_LINUX_SHIM_KFREE:
    case DRIVER_COMPAT_LINUX_SHIM_KMALLOC_ARRAY:
    case DRIVER_COMPAT_LINUX_SHIM_KFREE_SENSITIVE:
    case DRIVER_COMPAT_LINUX_SHIM_STRLEN:
    case DRIVER_COMPAT_LINUX_SHIM_STRNLEN:
    case DRIVER_COMPAT_LINUX_SHIM_MEMCHR:
    case DRIVER_COMPAT_LINUX_SHIM_MEMCHR_INV:
    case DRIVER_COMPAT_LINUX_SHIM_KMEMDUP:
    case DRIVER_COMPAT_LINUX_SHIM_KSTRDUP:
    case DRIVER_COMPAT_LINUX_SHIM_KSTRNDUP:
    case DRIVER_COMPAT_LINUX_SHIM_STRCMP:
    case DRIVER_COMPAT_LINUX_SHIM_STRNCMP:
    case DRIVER_COMPAT_LINUX_SHIM_STRCHR:
    case DRIVER_COMPAT_LINUX_SHIM_STRRCHR:
    case DRIVER_COMPAT_LINUX_SHIM_PRINTK:
    case DRIVER_COMPAT_LINUX_SHIM_STRSCPY:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT_GENERIC:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_INTERRUPTIBLE:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_KILLABLE:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_TRYLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_UNLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_IS_LOCKED:
    case DRIVER_COMPAT_LINUX_SHIM_MUTEX_DESTROY:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_INTERRUPTIBLE:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_KILLABLE:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TRYLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TIMEOUT:
    case DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_UP:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NESTED:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NEST_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE_NESTED:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQ:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_BH:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_BH:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQ:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQSAVE:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQ:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_BH:
    case DRIVER_COMPAT_LINUX_SHIM_SPIN_IS_LOCKED:
    case DRIVER_COMPAT_LINUX_SHIM_READ_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_READ_TRYLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_READ_LOCK_BH:
    case DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK_BH:
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK:
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_TRYLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK:
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK_BH:
    case DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK_BH:
    case DRIVER_COMPAT_LINUX_SHIM_DMA_MAPPING_ERROR:
    case DRIVER_COMPAT_LINUX_SHIM_SG_INIT_TABLE:
    case DRIVER_COMPAT_LINUX_SHIM_SG_INIT_ONE:
    case DRIVER_COMPAT_LINUX_SHIM_SG_ALLOC_TABLE:
    case DRIVER_COMPAT_LINUX_SHIM_SG_FREE_TABLE:
    case DRIVER_COMPAT_LINUX_SHIM_SG_NEXT:
    case DRIVER_COMPAT_LINUX_SHIM_SG_NENTS:
    case DRIVER_COMPAT_LINUX_SHIM_SG_NENTS_FOR_LEN:
    case DRIVER_COMPAT_LINUX_SHIM_SG_LAST:
    case DRIVER_COMPAT_LINUX_SHIM_GET_FREE_PAGES:
    case DRIVER_COMPAT_LINUX_SHIM_GET_ZEROED_PAGE:
    case DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES:
    case DRIVER_COMPAT_LINUX_SHIM_FREE_PAGE:
    case DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES:
    case DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT:
        return 1;
    default:
        return 0;
    }
}

static int group_export_filter(void *context, const char *symbol_name,
                               uint32_t symbol_name_length) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    if (!binding || !binding->group_exports || !symbol_name ||
        !symbol_name_length ||
        binding->group_export_count >
            DRIVER_COMPAT_LINUX_GROUP_EXPORT_MAX ||
        binding->group_module_index >= binding->group_module_count)
        return -1;
    for (uint32_t i = 0; i < binding->group_export_count; ++i) {
        const driver_compat_linux_group_export_t *entry =
            &binding->group_exports[i];
        if (entry->provider_index == binding->group_module_index &&
            entry->name_length == symbol_name_length &&
            bounded_string_matches(entry->name, entry->name_length,
                                   symbol_name, symbol_name_length))
            return 1;
    }
    return 0;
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

#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
static driver_compat_linux_irq_vector_t *linux_pci_irq_vector_find(
    driver_compat_linux_runner_context_t *runner, uint64_t linux_irq) {
    if (!runner || linux_irq > UINT32_MAX ||
        runner->pci_irq_vector_count > DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX)
        return 0;
    for (uint32_t i = 0; i < runner->pci_irq_vector_count; ++i) {
        driver_compat_linux_irq_vector_t *vector =
            &runner->pci_irq_vectors[i];
        if (vector->allocated == 1U &&
            vector->linux_irq_number == (uint32_t)linux_irq)
            return vector;
    }
    return 0;
}
#endif

static int shim_request_irq_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t *return_value, int threaded_api) {
    driver_compat_linux_runner_context_t *irq = runner_context_from(context);
    driver_compat_linux_irq_vector_t *vector = 0;
    uint32_t *irq_cap_handle, *registered, *handler_offset;
    uint32_t *thread_handler_offset;
    int32_t *endpoint_cap_handle;
    uint64_t *registered_dev_id;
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
    if (!irq) return -1;
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    vector = linux_pci_irq_vector_find(irq, irq_number);
#endif
    if (vector) {
        if (vector->irq_cap_handle >= CAP_HANDLE_LIMIT ||
            vector->callback_active > 1U)
            return -1;
        irq_cap_handle = &vector->irq_cap_handle;
        registered = &vector->registered;
        handler_offset = &vector->handler_offset;
        thread_handler_offset = &vector->thread_handler_offset;
        endpoint_cap_handle = &vector->endpoint_cap_handle;
        registered_dev_id = &vector->dev_id;
    } else {
        if (irq->irq_cap_handle >= CAP_HANDLE_LIMIT ||
            irq->linux_irq_number == UINT32_MAX) {
            *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
            return 0;
        }
        irq_cap_handle = &irq->irq_cap_handle;
        registered = &irq->registered;
        handler_offset = &irq->handler_offset;
        thread_handler_offset = &irq->thread_handler_offset;
        endpoint_cap_handle = &irq->endpoint_cap_handle;
        registered_dev_id = &irq->dev_id;
    }
    if (*irq_cap_handle >= CAP_HANDLE_LIMIT || *endpoint_cap_handle < -1) {
        *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
        return 0;
    }
    int default_primary = threaded_api && !handler && thread_handler;
    int threaded_pair = threaded_api && handler && thread_handler;
    uint64_t nonshared_flags = flags & ~LINUX_IRQF_SHARED;
    int shared_vector = vector &&
        (irq->pci_irq_vector_mode == LINUX_PCI_IRQ_MODE_MSI ||
         irq->pci_irq_vector_mode == LINUX_PCI_IRQ_MODE_MSIX);
    int bad_thread_flags = threaded_api && thread_handler &&
        ((nonshared_flags != 0 &&
          nonshared_flags != LINUX_IRQF_ONESHOT) ||
         (handler && nonshared_flags != LINUX_IRQF_ONESHOT));
    if (irq_number > UINT32_MAX ||
        irq_number != (vector ? vector->linux_irq_number
                              : irq->linux_irq_number) ||
        (!handler && !default_primary) ||
        (flags & ~(threaded_api
                       ? (LINUX_IRQF_ONESHOT | LINUX_IRQF_SHARED)
                       : LINUX_IRQF_SHARED)) ||
        ((flags & LINUX_IRQF_SHARED) &&
         (!shared_vector || !handler || !dev_id)) ||
        (!threaded_api && (nonshared_flags || thread_handler)) ||
        (threaded_api && !thread_handler && nonshared_flags) ||
        bad_thread_flags ||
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
    if (*registered) {
        *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
        return 0;
    }
    if (*endpoint_cap_handle < 0) {
        int64_t endpoint = (int64_t)syscall0(SYS_EP_CREATE);
        if (endpoint < 0 || endpoint >= (int64_t)CAP_HANDLE_LIMIT) {
            *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
            return 0;
        }
        *endpoint_cap_handle = (int32_t)endpoint;
    }
    if ((int64_t)syscall2(SYS_IRQ_BIND, *irq_cap_handle,
                          (uint32_t)*endpoint_cap_handle) != 0) {
        (void)syscall2(SYS_CAP_REVOKE,
                       (uint32_t)*endpoint_cap_handle,
                       CAP_READ | CAP_WRITE | CAP_GRANT);
        *endpoint_cap_handle = -1;
        *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
        return 0;
    }
    *handler_offset = (uint32_t)handler;
    *thread_handler_offset = (uint32_t)thread_handler;
    *registered_dev_id = dev_id;
    *registered = 1U;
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
    driver_compat_linux_irq_vector_t *vector = 0;
    uint32_t irq_cap_handle, registered;
    uint64_t registered_dev_id;
    uint64_t irq_number, dev_id;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    irq_number = guest->gpr[DRIVER_COMPAT_X64_RDI];
    dev_id = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!irq || irq->callback_active || irq_number > UINT32_MAX)
        return -1;
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    vector = linux_pci_irq_vector_find(irq, irq_number);
#endif
    if (vector) {
        if (vector->allocated != 1U ||
            vector->irq_cap_handle >= CAP_HANDLE_LIMIT ||
            vector->callback_active > 1U || vector->callback_active)
            return -1;
        irq_cap_handle = vector->irq_cap_handle;
        registered = vector->registered;
        registered_dev_id = vector->dev_id;
    } else {
        if (irq->irq_cap_handle >= CAP_HANDLE_LIMIT ||
            irq_number != irq->linux_irq_number)
            return -1;
        irq_cap_handle = irq->irq_cap_handle;
        registered = irq->registered;
        registered_dev_id = irq->dev_id;
    }
    if (!registered) {
        *return_value = 0;
        return 0;
    }
    if (registered_dev_id != dev_id ||
        (int64_t)syscall1(SYS_IRQ_UNBIND, irq_cap_handle) != 0)
        return -1;
    if (vector) {
        vector->registered = 0U;
        vector->handler_offset = 0U;
        vector->thread_handler_offset = 0U;
        vector->dev_id = 0U;
    } else {
        irq->registered = 0U;
        irq->handler_offset = 0U;
        irq->thread_handler_offset = 0U;
        irq->dev_id = 0U;
    }
    *return_value = 0;
    return 0;
}

static uint32_t linux_workqueue_find(
    const driver_compat_linux_runner_context_t *runner, uint64_t handle) {
    if (!runner || !handle ||
        handle == DRIVER_COMPAT_LINUX_SYSTEM_PERCPU_WQ_HANDLE)
        return UINT32_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORKQUEUE_MAX; ++i)
        if (runner->workqueues[i].active == 1U &&
            runner->workqueues[i].guest_handle == handle)
            return i;
    return UINT32_MAX;
}

static uint32_t linux_work_item_find(
    const driver_compat_linux_runner_context_t *runner,
    uint64_t work_address) {
    if (!runner || !work_address) return UINT32_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i)
        if (runner->work_items[i].state !=
                DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE &&
            runner->work_items[i].guest_work_address == work_address)
            return i;
    return UINT32_MAX;
}

static int linux_workqueue_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner && runner->work_struct_size >= 2U * sizeof(uint64_t) &&
           runner->work_struct_size <= 4096U &&
           runner->workqueue_nr_cpus > 0U &&
           runner->workqueue_nr_cpus <= INT32_MAX &&
           runner->work_struct_data_offset <=
               runner->work_struct_size - sizeof(uint64_t) &&
           !(runner->work_struct_data_offset & 7U) &&
           runner->work_struct_func_offset <=
               runner->work_struct_size - sizeof(uint64_t) &&
           !(runner->work_struct_func_offset & 7U) &&
           (runner->work_struct_data_offset + sizeof(uint64_t) <=
                runner->work_struct_func_offset ||
            runner->work_struct_func_offset + sizeof(uint64_t) <=
                runner->work_struct_data_offset);
}

static int linux_work_struct_data_read(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t work_address,
    uint64_t *data_out) {
    uint64_t data_address;
    if (!runner || !guest || !data_out ||
        !linux_workqueue_profile_valid(runner) ||
        work_address > UINT64_MAX - runner->work_struct_data_offset)
        return -1;
    data_address = work_address + runner->work_struct_data_offset;
    if (!guest_span_ok(guest, data_address, sizeof(*data_out), 0) ||
        driver_compat_x64_guest_copy_from(
            guest, data_address, data_out, sizeof(*data_out)) != 0)
        return -1;
    return 0;
}

static int linux_work_struct_pending_read(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t work_address,
    uint32_t *pending_out) {
    uint64_t data;
    if (!pending_out || linux_work_struct_data_read(
            runner, guest, work_address, &data) != 0)
        return -1;
    *pending_out =
        (data & LINUX_WORK_STRUCT_PENDING_MASK) != 0U ? 1U : 0U;
    return 0;
}

static int linux_work_struct_pending_update(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t work_address,
    uint32_t expected_pending, uint32_t new_pending) {
    uint64_t data_address;
    uint64_t data;
    uint32_t current_pending;
    if (expected_pending > 1U || new_pending > 1U ||
        linux_work_struct_data_read(
            runner, guest, work_address, &data) != 0)
        return -1;
    data_address = work_address + runner->work_struct_data_offset;
    current_pending =
        (data & LINUX_WORK_STRUCT_PENDING_MASK) != 0U ? 1U : 0U;
    if (current_pending != expected_pending)
        return -1;
    uint64_t updated = new_pending
        ? data | LINUX_WORK_STRUCT_PENDING_MASK
        : data & ~LINUX_WORK_STRUCT_PENDING_MASK;
    if (updated == data) return 0;
    if (!guest_span_ok(guest, data_address, sizeof(updated), 1)) return -1;
    return driver_compat_x64_guest_copy_to(
        guest, data_address, &updated, sizeof(updated));
}

static int linux_workqueue_lookup(
    const driver_compat_linux_runner_context_t *runner, uint64_t handle,
    uint32_t *queue_index_out) {
    if (!runner || !handle || !queue_index_out) return -1;
    if (handle == DRIVER_COMPAT_LINUX_SYSTEM_PERCPU_WQ_HANDLE) {
        *queue_index_out = UINT32_MAX;
        return 0;
    }
    uint32_t queue_index = linux_workqueue_find(runner, handle);
    if (queue_index == UINT32_MAX) return -1;
    *queue_index_out = queue_index;
    return 0;
}

static int shim_alloc_workqueue_key(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t format_length = 0;
    uint64_t format = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint64_t flags_value = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RSI] : UINT64_MAX;
    uint64_t max_active = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX;
    uint32_t slot = UINT32_MAX;
    uint64_t handle;
    (void)shim_id;

    if (!runner || !guest || !return_value ||
        !linux_workqueue_profile_valid(runner) ||
        shim_guest_string_length(guest, format, 128U, 1,
                                &format_length) != 0 ||
        format_length == 0U || flags_value > UINT32_MAX)
        return -1;
    uint32_t flags = (uint32_t)flags_value;
    int ordered = (flags & LINUX_WQ_ORDERED) != 0U;
    if ((flags & ~LINUX_WQ_SUPPORTED_FLAGS) != 0U ||
        max_active != 1U ||
        (ordered && (!(flags & LINUX_WQ_UNBOUND) ||
                     (flags & LINUX_WQ_PERCPU) || max_active != 1U)) ||
        (!ordered && (flags & LINUX_WQ_UNBOUND))) {
        *return_value = 0;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORKQUEUE_MAX; ++i)
        if (runner->workqueues[i].active == 0U) {
            slot = i;
            break;
        }
    if (slot == UINT32_MAX ||
        runner->workqueue_handle_next >= LINUX_WORKQUEUE_HANDLE_MAX) {
        *return_value = 0;
        return 0;
    }
    if (runner->workqueue_handle_next == 0U)
        runner->workqueue_handle_next = 1U;
    handle = LINUX_WORKQUEUE_HANDLE_BASE +
        runner->workqueue_handle_next * LINUX_WORKQUEUE_HANDLE_STRIDE;
    runner->workqueue_handle_next++;
    runner->workqueues[slot] = (driver_compat_linux_workqueue_t){
        .guest_handle = handle,
        .flags = (uint32_t)flags_value,
        .active = 1U,
    };
    *return_value = handle;
    return 0;
}

static int shim_destroy_workqueue(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t handle = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint32_t queue_index;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_workqueue_profile_valid(runner) ||
        (queue_index = linux_workqueue_find(runner, handle)) == UINT32_MAX)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i) {
        const driver_compat_linux_work_item_t *item =
            &runner->work_items[i];
        if (item->state != DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE &&
            (item->queue_index == queue_index ||
             (item->rerun && item->rerun_queue_index == queue_index)))
            return -1; /* No synchronous drain/flush API is exposed yet. */
    }
    runner->workqueues[queue_index] =
        (driver_compat_linux_workqueue_t){0};
    *return_value = 0;
    return 0;
}

static int shim_queue_work_on(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    int64_t cpu = guest
        ? (int64_t)guest->gpr[DRIVER_COMPAT_X64_RDI] : INT64_MIN;
    uint64_t handle = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RSI] : 0U;
    uint64_t work_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0U;
    uint64_t callback_entry = 0;
    uint32_t queue_index;
    uint32_t item_index;
    (void)shim_id;

    if (!runner || !guest || !return_value ||
        !linux_workqueue_profile_valid(runner) ||
        (cpu != 0 && cpu != (int64_t)runner->workqueue_nr_cpus) ||
        linux_workqueue_lookup(runner, handle, &queue_index) != 0 ||
        !guest_span_ok(guest, work_address,
                       runner->work_struct_size, 1) ||
        runner->work_struct_func_offset > UINT64_MAX - work_address ||
        driver_compat_x64_guest_copy_from(
            guest, work_address + runner->work_struct_func_offset,
            &callback_entry, sizeof(callback_entry)) != 0 ||
        callback_entry > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(guest, callback_entry) ||
        (guest->hostcall_count &&
         callback_entry >= guest->hostcall_thunk_start))
        return -1;

    item_index = linux_work_item_find(runner, work_address);
    if (item_index != UINT32_MAX) {
        driver_compat_linux_work_item_t *item =
            &runner->work_items[item_index];
        if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING) {
            if (linux_work_struct_pending_update(
                    runner, guest, work_address, 1U, 1U) != 0)
                return -1;
            *return_value = 0;
            return 0;
        }
        if (item->state != DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING)
            return -1;
        if (item->rerun) {
            if (linux_work_struct_pending_update(
                    runner, guest, work_address, 1U, 1U) != 0)
                return -1;
            *return_value = 0;
            return 0;
        }
        if (runner->work_sequence_next == UINT64_MAX) return -1;
        if (runner->work_sequence_next == 0U)
            runner->work_sequence_next = 1U;
        if (linux_work_struct_pending_update(
                runner, guest, work_address, 0U, 1U) != 0)
            return -1;
        item->rerun = 1U;
        item->rerun_queue_index = queue_index;
        item->rerun_callback_entry = (uint32_t)callback_entry;
        item->sequence = runner->work_sequence_next++;
        *return_value = 1;
        return 0;
    }

    if (runner->work_sequence_next == UINT64_MAX) return -1;
    if (runner->work_sequence_next == 0U)
        runner->work_sequence_next = 1U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i)
        if (runner->work_items[i].state ==
            DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE) {
            item_index = i;
            break;
        }
    if (item_index == UINT32_MAX) {
        return -1; /* Do not report an unqueued item as already pending. */
    }
    runner->work_items[item_index] = (driver_compat_linux_work_item_t){
        .guest_work_address = work_address,
        .sequence = runner->work_sequence_next++,
        .callback_entry = (uint32_t)callback_entry,
        .queue_index = queue_index,
        .state = DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING,
    };
    if (linux_work_struct_pending_update(
            runner, guest, work_address, 0U, 1U) != 0) {
        runner->work_items[item_index] =
            (driver_compat_linux_work_item_t){0};
        return -1;
    }
    *return_value = 1;
    return 0;
}

static int shim_cancel_work_sync(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t work_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint32_t item_index;
    (void)shim_id;

    if (!runner || !guest || !return_value ||
        !linux_workqueue_profile_valid(runner) ||
        !guest_span_ok(guest, work_address,
                       runner->work_struct_size, 1))
        return -1;
    item_index = linux_work_item_find(runner, work_address);
    if (item_index == UINT32_MAX) {
        if (linux_work_struct_pending_update(
                runner, guest, work_address, 0U, 0U) != 0)
            return -1;
        *return_value = 0U;
        return 0;
    }

    driver_compat_linux_work_item_t *item = &runner->work_items[item_index];
    if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING &&
        item->rerun == 0U) {
        if (linux_work_struct_pending_update(
                runner, guest, work_address, 1U, 0U) != 0)
            return -1;
        *item = (driver_compat_linux_work_item_t){0};
        *return_value = 1U;
        return 0;
    }

    /* A single guest executor cannot wait for its currently running callback
     * to finish from inside that callback. Do not claim synchronous cancel. */
    return -1;
}

static int shim_work_busy(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t work_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint32_t item_index;
    uint32_t pending;
    (void)shim_id;

    if (!runner || !guest || !return_value ||
        !linux_workqueue_profile_valid(runner) ||
        !guest_span_ok(guest, work_address,
                       runner->work_struct_size, 0) ||
        linux_work_struct_pending_read(
            runner, guest, work_address, &pending) != 0)
        return -1;
    item_index = linux_work_item_find(runner, work_address);
    if (item_index == UINT32_MAX) {
        if (pending) return -1;
        *return_value = 0U;
        return 0;
    }

    const driver_compat_linux_work_item_t *item =
        &runner->work_items[item_index];
    if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING) {
        if (item->rerun || !pending) return -1;
        *return_value = LINUX_WORK_BUSY_PENDING;
        return 0;
    }
    if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING) {
        if (item->rerun > 1U || pending != item->rerun) return -1;
        *return_value = LINUX_WORK_BUSY_RUNNING |
            (pending ? LINUX_WORK_BUSY_PENDING : 0U);
        return 0;
    }
    return -1;
}

static int shim_flush_workqueue(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_shim_binding_t *binding;
    uint64_t handle = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint64_t callback_stack = 0U;
    uint64_t flush_deadline_ticks;
    uint32_t queue_index;
    int result = -1;
    (void)shim_id;

    if (!runner || !guest || !return_value ||
        guest->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL ||
        !linux_workqueue_profile_valid(runner) ||
        runner->active_work_address ||
        !(binding = runner->active_binding) ||
        !binding_valid(binding) || binding->driver_context != context ||
        linux_workqueue_lookup(runner, handle, &queue_index) != 0)
        return -1;

    flush_deadline_ticks = linux_callback_deadline_after_ticks(
        LINUX_WORK_FLUSH_MAX_TICKS);
    for (uint32_t serviced = 0;
         serviced <= DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++serviced) {
        if (syscall1(SYS_CLOCK_TICKS, 0U) >= flush_deadline_ticks)
            goto done;
        uint32_t selected = UINT32_MAX;
        uint64_t oldest_sequence = UINT64_MAX;
        for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i) {
            const driver_compat_linux_work_item_t *item =
                &runner->work_items[i];
            if (item->state > DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING ||
                item->rerun > 1U)
                goto done;
            if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE) {
                if (item->guest_work_address || item->sequence ||
                    item->callback_entry || item->queue_index ||
                    item->rerun || item->rerun_callback_entry ||
                    item->rerun_queue_index)
                    goto done;
                continue;
            }
            if (!item->guest_work_address || !item->sequence ||
                !item->callback_entry ||
                (item->queue_index != UINT32_MAX &&
                 (item->queue_index >= DRIVER_COMPAT_LINUX_WORKQUEUE_MAX ||
                  runner->workqueues[item->queue_index].active != 1U)) ||
                (item->rerun &&
                 (!item->rerun_callback_entry ||
                  (item->rerun_queue_index != UINT32_MAX &&
                   (item->rerun_queue_index >=
                        DRIVER_COMPAT_LINUX_WORKQUEUE_MAX ||
                    runner->workqueues[item->rerun_queue_index].active !=
                        1U)))))
                goto done;
            if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING)
                goto done;
            if (item->queue_index == queue_index &&
                item->sequence < oldest_sequence) {
                selected = i;
                oldest_sequence = item->sequence;
            }
        }
        if (selected == UINT32_MAX) {
            *return_value = 0U;
            result = 0;
            break;
        }
        if (serviced == DRIVER_COMPAT_LINUX_WORK_ITEM_MAX)
            goto done;

        driver_compat_linux_work_item_t *item =
            &runner->work_items[selected];
        uint64_t work_address = item->guest_work_address;
        uint64_t callback_entry = 0U;
        uint64_t callback_deadline_ticks =
            linux_callback_deadline_after_ticks(
                LINUX_WORK_CALLBACK_MAX_TICKS);
        uint32_t pending = 0U;
        if (!guest_span_ok(guest, work_address,
                           runner->work_struct_size, 1) ||
            runner->work_struct_func_offset > UINT64_MAX - work_address ||
            linux_work_struct_pending_read(
                runner, guest, work_address, &pending) != 0 || !pending ||
            driver_compat_x64_guest_copy_from(
                guest, work_address + runner->work_struct_func_offset,
                &callback_entry, sizeof(callback_entry)) != 0 ||
            callback_entry != item->callback_entry ||
            callback_entry > UINT32_MAX ||
            !driver_compat_x64_is_verified_entry(
                guest, (uint32_t)callback_entry) ||
            (guest->hostcall_count &&
             callback_entry >= guest->hostcall_thunk_start))
            goto done;
        if (callback_deadline_ticks > flush_deadline_ticks)
            callback_deadline_ticks = flush_deadline_ticks;
        if (!callback_stack) {
            if (driver_compat_x64_guest_heap_alloc(
                    guest, LINUX_WORK_CALLBACK_STACK_SIZE,
                    &callback_stack) != 0 ||
                callback_stack > UINT32_MAX)
                goto done;
        }
        uint64_t arguments[6] = {0};
        uint64_t callback_result = 0U;
        arguments[0] = work_address;
        if (linux_work_struct_pending_update(
                runner, guest, work_address, 1U, 0U) != 0)
            goto done;
        item->state = DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING;
        runner->active_work_address = work_address;
        if (driver_compat_x64_call_nested(
                (driver_compat_x64_instance_t *)(uintptr_t)guest,
                (uint32_t)callback_entry, arguments,
                (uint32_t)callback_stack, LINUX_WORK_CALLBACK_STACK_SIZE,
                LINUX_WORK_CALLBACK_FUEL, callback_deadline_ticks,
                invoke_shim, (void *)binding,
                &callback_result) != 0 ||
            driver_compat_linux_shim_complete_work(
                binding, (driver_compat_x64_instance_t *)(uintptr_t)guest,
                work_address) != 0)
            goto done;
    }

done:
    if (callback_stack && driver_compat_x64_guest_heap_free(
            guest, callback_stack) != 0)
        result = -1;
    return result;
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

static int linux_mmio_grant_valid(
    const driver_compat_linux_mmio_grant_t *grant) {
    uint64_t cap_bytes;
    if (!grant || grant->cap_handle >= CAP_HANDLE_LIMIT ||
        !grant->pages || grant->pages > 4096U ||
        (grant->physical_base &
         (DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U)))
        return 0;
    if (grant->bar_index == DRIVER_COMPAT_LINUX_MMIO_GRANT_NO_BAR) {
        if (grant->bar_offset_pages) return 0;
    } else {
        if (grant->bar_index >= 6U ||
            grant->bar_offset_pages >
                UINT64_MAX / DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE ||
            grant->bar_offset_pages > UINT64_MAX - grant->pages)
            return 0;
    }
    cap_bytes = (uint64_t)grant->pages *
                DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    return grant->physical_base <= UINT64_MAX - cap_bytes;
}

static int linux_mmio_grant_aliases_resource(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_linux_mmio_grant_t *grant) {
    if (!runner || !grant) return 1;
    if (grant->cap_handle == runner->mmio_device_cap_handle ||
        grant->cap_handle == runner->irq_cap_handle ||
        grant->cap_handle == runner->service_endpoint_cap_handle ||
        grant->cap_handle == runner->dma_device_cap_handle ||
        grant->cap_handle == runner->dma_broker_cap_handle)
        return 1;
    if (runner->endpoint_cap_handle >= 0 &&
        grant->cap_handle == (uint32_t)runner->endpoint_cap_handle)
        return 1;
    if (runner->firmware_map_count >
        DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX)
        return 1;
    for (uint32_t i = 0U; i < runner->firmware_map_count; ++i)
        if (runner->firmware_maps[i].cap_handle == grant->cap_handle)
            return 1;
    return 0;
}

/* A profile is usable only when all grants are valid, use distinct capability
 * handles, describe disjoint physical intervals, and do not duplicate or
 * overlap BAR subranges. Keeping this check in one place makes every mapping,
 * BAR request, and teardown path fail closed. */
static int linux_mmio_grant_set_valid(
    const driver_compat_linux_runner_context_t *runner) {
    if (!runner ||
        runner->mmio_grant_count > DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX)
        return 0;
    for (uint32_t i = 0U; i < runner->mmio_grant_count; ++i) {
        const driver_compat_linux_mmio_grant_t *grant =
            &runner->mmio_grants[i];
        uint64_t grant_bytes, grant_end;
        if (!linux_mmio_grant_valid(grant) ||
            linux_mmio_grant_aliases_resource(runner, grant))
            return 0;
        grant_bytes = (uint64_t)grant->pages *
                      DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
        grant_end = grant->physical_base + grant_bytes;
        for (uint32_t j = 0U; j < i; ++j) {
            const driver_compat_linux_mmio_grant_t *previous =
                &runner->mmio_grants[j];
            uint64_t previous_bytes, previous_end;
            if (previous->cap_handle == grant->cap_handle)
                return 0;
            previous_bytes = (uint64_t)previous->pages *
                             DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
            previous_end = previous->physical_base + previous_bytes;
            if (grant->physical_base < previous_end &&
                previous->physical_base < grant_end)
                return 0;
            if (grant->bar_index !=
                    DRIVER_COMPAT_LINUX_MMIO_GRANT_NO_BAR &&
                previous->bar_index == grant->bar_index) {
                uint64_t grant_end_pages =
                    grant->bar_offset_pages + grant->pages;
                uint64_t previous_end_pages =
                    previous->bar_offset_pages + previous->pages;
                if (grant->bar_offset_pages == previous->bar_offset_pages ||
                    (grant->bar_offset_pages < previous_end_pages &&
                     previous->bar_offset_pages < grant_end_pages))
                    return 0;
            }
        }
    }
    return 1;
}

#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
static int linux_mmio_grant_handle_used(
    const driver_compat_linux_runner_context_t *runner, uint32_t handle) {
    if (!runner ||
        runner->mmio_grant_count > DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX)
        return 1;
    for (uint32_t i = 0U; i < runner->mmio_grant_count; ++i)
        if (runner->mmio_grants[i].cap_handle == handle) return 1;
    return 0;
}
#endif

/* Return exactly one grant whose complete physical interval contains the
 * request. Overflow, an unmapped range, or a range spanning two grants is a
 * policy denial. */
static int linux_mmio_find_grant(
    const driver_compat_linux_runner_context_t *runner, uint64_t physical,
    uint64_t size, uint32_t *grant_index_out) {
    uint64_t request_end;
    uint32_t matches = 0U, match_index = 0U;
    if (!runner || !grant_index_out || !size ||
        physical > UINT64_MAX - size)
        return 0;
    *grant_index_out = 0U;
    if (!linux_mmio_grant_set_valid(runner)) return 0;
    request_end = physical + size;
    for (uint32_t i = 0U; i < runner->mmio_grant_count; ++i) {
        const driver_compat_linux_mmio_grant_t *grant =
            &runner->mmio_grants[i];
        uint64_t grant_bytes = (uint64_t)grant->pages *
                               DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
        uint64_t grant_end = grant->physical_base + grant_bytes;
        if (physical >= grant->physical_base && request_end <= grant_end) {
            if (++matches > 1U) return 0;
            match_index = i;
        }
    }
    if (matches != 1U) return 0;
    *grant_index_out = match_index;
    return 1;
}

#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
/* Bind a grant to the exact PCI BAR slot and the reported BAR base/size. BAR-
 * backed grants must encode the matching BAR-relative offset and absolute base;
 * legacy physical-only grants remain accepted when wholly inside this BAR. */
static int linux_mmio_grant_matches_bar(
    const driver_compat_linux_mmio_grant_t *grant, uint32_t bar_index,
    const kernel_device_bar_info_t *bar) {
    uint64_t grant_bytes, grant_end, offset_bytes, bar_end;
    if (!grant || !bar ||
        !(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) || !bar->size ||
        bar->base > UINT64_MAX - bar->size ||
        !linux_mmio_grant_valid(grant))
        return 0;
    grant_bytes = (uint64_t)grant->pages *
                  DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    if (grant->physical_base > UINT64_MAX - grant_bytes) return 0;
    grant_end = grant->physical_base + grant_bytes;
    bar_end = bar->base + bar->size;
    if (grant->bar_index == DRIVER_COMPAT_LINUX_MMIO_GRANT_NO_BAR)
        return grant->physical_base >= bar->base && grant_end <= bar_end;
    if (grant->bar_index != bar_index ||
        grant->bar_offset_pages >
            UINT64_MAX / DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE)
        return 0;
    offset_bytes = grant->bar_offset_pages *
                   DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    if (offset_bytes > bar->size ||
        grant->physical_base < bar->base ||
        grant->physical_base - bar->base != offset_bytes ||
        grant_bytes > bar->size - offset_bytes)
        return 0;
    return 1;
}

static int linux_mmio_bar_has_grant(
    const driver_compat_linux_runner_context_t *runner,
    const kernel_device_info_t *device_info, uint32_t bar_index) {
    if (!runner || !device_info || bar_index >= 6U ||
        !linux_mmio_grant_set_valid(runner))
        return 0;
    for (uint32_t i = 0U; i < runner->mmio_grant_count; ++i)
        if (linux_mmio_grant_matches_bar(
                &runner->mmio_grants[i], bar_index,
                &device_info->bars[bar_index]))
            return 1;
    return 0;
}
#endif

static int linux_mmio_unmap_slot(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, uint32_t slot) {
    driver_compat_linux_mmio_mapping_t *mapping;
    const driver_compat_linux_mmio_grant_t *grant;
    if (!runner || !guest || slot >= DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX ||
        runner->mmio_grant_count > DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX)
        return -1;
    mapping = &runner->mmio_mappings[slot];
    if (mapping->grant_index >= runner->mmio_grant_count)
        return -1;
    grant = &runner->mmio_grants[mapping->grant_index];
    if (!linux_mmio_grant_valid(grant)) return -1;
    if (mapping->state == LINUX_MMIO_MAPPING_REVOKE_PENDING) {
        if ((int64_t)syscall2(SYS_MMIO_UNMAP, grant->cap_handle,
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
    if ((int64_t)syscall2(SYS_MMIO_UNMAP, grant->cap_handle,
                          linux_mmio_host_slot_base(slot)) != 0)
        return -1;
    *mapping = (driver_compat_linux_mmio_mapping_t){0};
    return 0;
}

static int linux_mmio_map(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t physical,
    uint64_t size, uint64_t *return_value) {
    const driver_compat_linux_mmio_grant_t *grant;
    uint64_t cap_bytes, cap_end, request_end;
    uint64_t mapped_physical, mapped_end, mapped_bytes;
    uint64_t page_offset, pages;
    uint64_t grant_pages_used[DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX] = {0};
    uint32_t grant_index = 0U;
    uint32_t free_slot = DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX;
    if (!guest || !return_value) return -1;
    *return_value = 0;
    if (!linux_mmio_find_grant(runner, physical, size, &grant_index))
        return 0;
    grant = &runner->mmio_grants[grant_index];
    cap_bytes = (uint64_t)grant->pages *
                DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    cap_end = grant->physical_base + cap_bytes;
    request_end = physical + size;
    if (physical < grant->physical_base || request_end > cap_end)
        return 0;
    mapped_physical = physical &
        ~(DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U);
    mapped_end = (request_end + DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U) &
        ~(DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U);
    if (mapped_end < request_end ||
        mapped_physical < grant->physical_base ||
        mapped_end > cap_end)
        return 0;
    page_offset = (mapped_physical - grant->physical_base) /
                  DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    mapped_bytes = mapped_end - mapped_physical;
    pages = mapped_bytes / DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    if (!pages || page_offset > grant->pages ||
        pages > grant->pages - page_offset ||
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
                if (mapping->grant_index != grant_index ||
                    mapping->reference_count == UINT32_MAX)
                    return -1;
                mapping->reference_count++;
                *return_value = mapping->guest_pointer;
                return 0;
            }
        }
        if (mapping->state == LINUX_MMIO_MAPPING_ACTIVE ||
            mapping->state == LINUX_MMIO_MAPPING_REVOKE_PENDING) {
            if (mapping->grant_index >= runner->mmio_grant_count ||
                !mapping->mapped_pages ||
                mapping->mapped_pages >
                    runner->mmio_grants[mapping->grant_index].pages ||
                !linux_mmio_grant_valid(
                    &runner->mmio_grants[mapping->grant_index]))
                return -1;
            grant_pages_used[mapping->grant_index] +=
                mapping->mapped_pages;
        } else if (mapping->state == LINUX_MMIO_MAPPING_FREE &&
                   free_slot == DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX) {
            free_slot = i;
        } else if (mapping->state != LINUX_MMIO_MAPPING_FREE) {
            return -1;
        }
    }
    for (uint32_t i = 0U; i < runner->mmio_grant_count; ++i) {
        if (grant_pages_used[i] > runner->mmio_grants[i].pages)
            return -1;
    }
    if (free_slot == DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX ||
        grant_pages_used[grant_index] > grant->pages ||
        pages > grant->pages - grant_pages_used[grant_index])
        return 0;

    if ((int64_t)syscall5(
            SYS_MMIO_MAP, grant->cap_handle,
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
    mapping->grant_index = grant_index;
    if (driver_compat_x64_mmio_region_install(
            (driver_compat_x64_instance_t *)(uintptr_t)guest,
            linux_mmio_guest_slot_base(free_slot), mapped_bytes,
            (volatile void *)(uintptr_t)
                linux_mmio_host_slot_base(free_slot),
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE) != 0) {
        mapping->state = LINUX_MMIO_MAPPING_REVOKE_PENDING;
        mapping->reference_count = 0U;
        if ((int64_t)syscall2(SYS_MMIO_UNMAP, grant->cap_handle,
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
    uint64_t physical, size;
    uint64_t device_pointer;
    uint32_t grant_index = 0U;
    if (!guest || !return_value) return -1;
    *return_value = 0;
    device_pointer = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!runner || !device_pointer || bar_argument >= 6U ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        (runner->pci_guest_device &&
         runner->pci_guest_device != device_pointer) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != device_pointer) ||
        !linux_pci_device_pointer_valid(runner, guest, device_pointer) ||
        driver_pci_get_info(runner->mmio_device_cap_handle,
                            &device_info) != 0)
        return 0;

    const kernel_device_bar_info_t *bar = &device_info.bars[bar_argument];
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) || !bar->size ||
        bar->base > UINT64_MAX - bar->size || offset >= bar->size)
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
    if (offset == 0U && size == bar->size) {
        /* A full-BAR mapping must be covered by one complete grant. Never
         * satisfy it with only the first granted subrange. */
        if (!linux_mmio_find_grant(
                runner, bar->base, bar->size, &grant_index))
            return 0;
    } else if (!linux_mmio_find_grant(
                   runner, physical, size, &grant_index)) {
        return 0;
    }
    if (!linux_mmio_grant_matches_bar(
            &runner->mmio_grants[grant_index], (uint32_t)bar_argument, bar))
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
    if (!linux_pci_device_pointer_valid(
            runner, guest, guest->gpr[DRIVER_COMPAT_X64_RDI]))
        return -1;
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
    if (!linux_pci_device_pointer_valid(runner, guest, pdev)) return 0;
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
    if (!linux_pci_device_pointer_valid(runner, guest, pdev)) return -1;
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
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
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

/* Region requests model Linux resource claiming in this runner only. They are
 * deliberately independent from mapping authority: a driver may claim an exact
 * device memory BAR while its MMIO grants cover only a subrange. Mapping still
 * requires a matching explicit grant. */
static int shim_pci_bar_claimable(
    const driver_compat_linux_runner_context_t *runner,
    const kernel_device_info_t *device_info, uint32_t bar_index) {
    const kernel_device_bar_info_t *bar;
    if (!runner || !device_info || bar_index >= 6U) return -22; /* -EINVAL */
    bar = &device_info->bars[bar_index];
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT)) return -22;
    if (bar->flags & KERNEL_DEVICE_BAR_IO) return -95; /* -EOPNOTSUPP */
    if (!bar->size || bar->base > UINT64_MAX - bar->size)
        return -16; /* -EBUSY: resource is not representable */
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
    if (!linux_pci_device_pointer_valid(runner, guest, pdev)) return 0;
    if (runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        runner->mmio_grant_count >
            DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX ||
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
        int status = shim_pci_bar_claimable(runner, &device_info, i);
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
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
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
        !linux_mmio_grant_handle_used(
            runner, runner->dma_device_cap_handle) &&
        !linux_mmio_grant_handle_used(
            runner, runner->dma_broker_cap_handle) &&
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
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    if (runner && runner->pci_layout_version == 1U) {
        const driver_compat_linux_shim_binding_t *binding =
            runner->active_binding;
        uint64_t embedded_device;
        if (!binding_valid(binding) ||
            binding->driver_context != runner ||
            binding->profile->kernel_pci_layout.version != 1U ||
            !runner->pci_synthetic_device ||
            runner->pci_synthetic_device > UINT64_MAX -
                binding->profile->kernel_pci_layout.pci_dev.dev)
            return 0;
        embedded_device = runner->pci_synthetic_device +
            binding->profile->kernel_pci_layout.pci_dev.dev;
        if (guest_device != runner->pci_synthetic_device &&
            guest_device != embedded_device)
            return 0;
        guest_device = runner->pci_synthetic_device;
    }
#endif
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
        (runner->dma_max_segment_size &&
         requested_size > runner->dma_max_segment_size) ||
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

static int shim_dma_set_max_seg_size(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t size;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_dma_profile_valid(runner) ||
        !linux_dma_device_matches(
            runner, guest->gpr[DRIVER_COMPAT_X64_RDI], 1))
        return -1;
    size = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!size || size > UINT32_MAX) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    runner->dma_max_segment_size = (uint32_t)size;
    *return_value = 0U;
    return 0;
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

#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define LINUX_PCI_ID_TABLE_SCAN_MAX_BYTES (1024U * 1024U)
#define LINUX_PCI_CALLBACK_STACK_SIZE (64U * 1024U)
#define LINUX_PCI_CALLBACK_FUEL (1ULL << 24)
#define LINUX_PCI_ANY_ID UINT32_MAX
#define LINUX_IORESOURCE_IO 0x00000100ULL
#define LINUX_IORESOURCE_MEM 0x00000200ULL
#define LINUX_IORESOURCE_PREFETCH 0x00002000ULL
#define LINUX_IORESOURCE_MEM_64 0x00100000ULL

static int linux_pci_device_pointer_valid(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t pdev) {
    if (!runner || !guest || !pdev ||
        !guest_span_ok(guest, pdev, 1U, 0))
        return 0;
    if (runner->pci_layout_version == 1U)
        return runner->pci_synthetic_device &&
               pdev == runner->pci_synthetic_device;
    return runner->pci_layout_version == 0U;
}

static int linux_pci_guest_scalar(
    const driver_compat_x64_instance_t *guest, uint64_t base,
    uint32_t offset, uint32_t width, uint64_t *value_out) {
    uint8_t bytes[8] = {0};
    if (!guest || !value_out ||
        (width != 1U && width != 2U && width != 4U && width != 8U) ||
        base > UINT64_MAX - offset ||
        !guest_span_ok(guest, base + offset, width, 0) ||
        driver_compat_x64_guest_copy_from(
            guest, base + offset, bytes, width) != 0)
        return -1;
    *value_out = 0;
    for (uint32_t i = 0; i < width; ++i)
        *value_out |= (uint64_t)bytes[i] << (i * 8U);
    return 0;
}

static int linux_pci_guest_store_scalar(
    const driver_compat_x64_instance_t *guest, uint64_t base,
    uint32_t offset, uint32_t width, uint64_t value) {
    uint8_t bytes[8] = {0};
    if (!guest ||
        (width != 1U && width != 2U && width != 4U && width != 8U) ||
        base > UINT64_MAX - offset ||
        !guest_span_ok(guest, base + offset, width, 1))
        return -1;
    for (uint32_t i = 0; i < width; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
    return driver_compat_x64_guest_copy_to(
        guest, base + offset, bytes, width);
}

static int linux_pci_store_scalar(
    uint8_t *bytes, uint32_t bytes_size, uint32_t offset,
    uint32_t width, uint64_t value) {
    if (!bytes || (width != 1U && width != 2U && width != 4U && width != 8U) ||
        offset > bytes_size || width > bytes_size - offset)
        return -1;
    for (uint32_t i = 0; i < width; ++i)
        bytes[offset + i] = (uint8_t)(value >> (i * 8U));
    return 0;
}

static uint64_t linux_pci_linux_resource_flags(
    const kernel_device_bar_info_t *bar) {
    uint64_t flags;
    if (!bar || !(bar->flags & KERNEL_DEVICE_BAR_PRESENT)) return 0U;
    flags = (bar->flags & KERNEL_DEVICE_BAR_IO)
        ? LINUX_IORESOURCE_IO : LINUX_IORESOURCE_MEM;
    if (bar->flags & KERNEL_DEVICE_BAR_PREFETCHABLE)
        flags |= LINUX_IORESOURCE_PREFETCH;
    if (bar->flags & KERNEL_DEVICE_BAR_64BIT)
        flags |= LINUX_IORESOURCE_MEM_64;
    return flags;
}

static int linux_pci_synthesize_guest_device(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest,
    const kernel_device_info_t *info, uint64_t *pdev_out) {
    const driver_compat_linux_pci_layout_t *layout;
    const driver_compat_linux_pci_dev_layout_t *pdev_layout;
    const driver_compat_linux_resource_layout_t *resource_layout;
    const driver_compat_linux_pci_bus_layout_t *bus_layout;
    uint8_t pdev_bytes[4096] = {0};
    uint8_t bus_bytes[4096] = {0};
    uint64_t pdev_address = 0, bus_address = 0;
    if (!runner || !binding_valid(binding) || !guest || !info || !pdev_out ||
        binding->driver_context != runner ||
        runner->pci_layout_version != 1U)
        return -1;
    layout = &binding->profile->kernel_pci_layout;
    if (layout->version != 1U)
        return -1;
    pdev_layout = &layout->pci_dev;
    resource_layout = &layout->resource;
    bus_layout = &layout->pci_bus;
    if (info->size < sizeof(*info))
        return -1;
    if (runner->pci_synthetic_device || runner->pci_synthetic_bus) {
        if (!runner->pci_synthetic_device || !runner->pci_synthetic_bus)
            return -1;
        *pdev_out = runner->pci_synthetic_device;
        return 0;
    }
    if (pdev_layout->size > sizeof(pdev_bytes) ||
        bus_layout->size > sizeof(bus_bytes) ||
        pdev_layout->size < 1U || bus_layout->size < 1U)
        return -1;
    if (driver_compat_x64_guest_heap_alloc(
            guest, pdev_layout->size, &pdev_address) != 0 ||
        !pdev_address ||
        driver_compat_x64_guest_heap_alloc(
            guest, bus_layout->size, &bus_address) != 0 ||
        !bus_address) {
        if (pdev_address)
            (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
        return -1;
    }

    if (linux_pci_store_scalar(
            bus_bytes, bus_layout->size, bus_layout->number, 1U,
            info->bus) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->bus, 8U,
            bus_address) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->devfn, 4U,
            ((uint64_t)info->device << 3) | info->function) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->vendor, 2U,
            info->vendor_id) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->device, 2U,
            info->device_id) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->subsystem_vendor,
            2U, info->subsystem_vendor_id) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->subsystem_device,
            2U, info->subsystem_device_id) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->class_code, 4U,
            info->class_code) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->revision, 1U,
            info->revision) != 0 ||
        linux_pci_store_scalar(
            pdev_bytes, pdev_layout->size, pdev_layout->irq, 4U,
            runner->linux_irq_number < CAP_HANDLE_LIMIT
                ? runner->linux_irq_number : 0U) != 0) {
        (void)driver_compat_x64_guest_heap_free(guest, bus_address);
        (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
        return -1;
    }

    for (uint32_t i = 0; i < 6U; ++i) {
        const kernel_device_bar_info_t *bar = &info->bars[i];
        uint64_t entry_offset =
            (uint64_t)pdev_layout->resource +
            (uint64_t)i * resource_layout->size;
        uint64_t end = 0;
        uint64_t start = 0;
        uint64_t flags = 0;
        if ((bar->flags & KERNEL_DEVICE_BAR_PRESENT) &&
            linux_mmio_bar_has_grant(runner, info, i)) {
            if (!bar->size || bar->base > UINT64_MAX - (bar->size - 1U)) {
                (void)driver_compat_x64_guest_heap_free(guest, bus_address);
                (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
                return -1;
            }
            start = bar->base;
            end = bar->base + bar->size - 1U;
            flags = linux_pci_linux_resource_flags(bar);
        }
        if (entry_offset > UINT32_MAX ||
            linux_pci_store_scalar(
                pdev_bytes, pdev_layout->size, (uint32_t)entry_offset +
                    resource_layout->start, 8U,
                start) != 0 ||
            linux_pci_store_scalar(
                pdev_bytes, pdev_layout->size, (uint32_t)entry_offset +
                    resource_layout->end, 8U, end) != 0 ||
            linux_pci_store_scalar(
                pdev_bytes, pdev_layout->size, (uint32_t)entry_offset +
                    resource_layout->flags, 8U, flags) != 0) {
            (void)driver_compat_x64_guest_heap_free(guest, bus_address);
            (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
            return -1;
        }
    }
    if (driver_compat_x64_guest_copy_to(
            guest, pdev_address, pdev_bytes, pdev_layout->size) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, bus_address, bus_bytes, bus_layout->size) != 0) {
        (void)driver_compat_x64_guest_heap_free(guest, bus_address);
        (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
        return -1;
    }
    runner->pci_synthetic_device = pdev_address;
    runner->pci_synthetic_bus = bus_address;
    *pdev_out = pdev_address;
    return 0;
}

static int linux_pci_id_table_find_match(
    const driver_compat_linux_pci_layout_t *layout,
    const driver_compat_x64_instance_t *guest, uint64_t id_table,
    const kernel_device_info_t *info, uint64_t *matched_id_out) {
    uint8_t id_bytes[4096];
    uint32_t entry_size;
    uint32_t entry_limit;
    if (!layout || !guest || !id_table || !info || !matched_id_out)
        return -22;
    entry_size = layout->pci_device_id.size;
    if (!entry_size || entry_size > sizeof(id_bytes)) return -22;
    entry_limit = LINUX_PCI_ID_TABLE_SCAN_MAX_BYTES / entry_size;
    if (!entry_limit) return -7;
    for (uint32_t i = 0; i < entry_limit; ++i) {
        uint64_t entry_address;
        uint64_t vendor, device, subvendor, subdevice, class_code, class_mask;
        if ((uint64_t)i > (UINT64_MAX - id_table) / entry_size)
            return -14;
        entry_address = id_table + (uint64_t)i * entry_size;
        if (!guest_span_ok(guest, entry_address, entry_size, 0) ||
            driver_compat_x64_guest_copy_from(
                guest, entry_address, id_bytes, entry_size) != 0)
            return -14;
        uint32_t nonzero = 0;
        for (uint32_t byte = 0; byte < entry_size; ++byte)
            nonzero |= id_bytes[byte];
        if (!nonzero) return 0;
        const driver_compat_linux_pci_device_id_layout_t *id_layout =
            &layout->pci_device_id;
        if (linux_pci_guest_scalar(
                guest, entry_address, id_layout->vendor, 4U, &vendor) != 0 ||
            linux_pci_guest_scalar(
                guest, entry_address, id_layout->device, 4U, &device) != 0 ||
            linux_pci_guest_scalar(
                guest, entry_address, id_layout->subvendor, 4U,
                &subvendor) != 0 ||
            linux_pci_guest_scalar(
                guest, entry_address, id_layout->subdevice, 4U,
                &subdevice) != 0 ||
            linux_pci_guest_scalar(
                guest, entry_address, id_layout->class_code, 4U,
                &class_code) != 0 ||
            linux_pci_guest_scalar(
                guest, entry_address, id_layout->class_mask, 4U,
                &class_mask) != 0)
            return -14;
        if (id_layout->override_only != UINT32_MAX) {
            uint64_t override_only;
            if (linux_pci_guest_scalar(
                    guest, entry_address, id_layout->override_only, 4U,
                    &override_only) != 0)
                return -14;
            /* This guest has no driver_override sysfs control. */
            if (override_only) continue;
        }
        if ((vendor == LINUX_PCI_ANY_ID || vendor == info->vendor_id) &&
            (device == LINUX_PCI_ANY_ID || device == info->device_id) &&
            (subvendor == LINUX_PCI_ANY_ID ||
             subvendor == info->subsystem_vendor_id) &&
            (subdevice == LINUX_PCI_ANY_ID ||
             subdevice == info->subsystem_device_id) &&
            (((class_code ^ info->class_code) & class_mask) == 0U)) {
            *matched_id_out = entry_address;
            return 1;
        }
    }
    return -7; /* -E2BIG: table had no bounded all-zero terminator. */
}

static int linux_pci_call_callback(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t callback_entry,
    const uint64_t arguments[6], uint64_t *callback_result_out) {
    uint64_t stack_address = 0;
    int status;
    if (!runner || !binding || !guest || !callback_entry ||
        callback_entry > UINT32_MAX || !callback_result_out ||
        runner->pci_callback_active || runner->pci_layout_version != 1U ||
        !driver_compat_x64_is_verified_entry(guest, callback_entry) ||
        (guest->hostcall_count &&
         callback_entry >= guest->hostcall_thunk_start))
        return -1;
    if (driver_compat_x64_guest_heap_alloc(
            guest, LINUX_PCI_CALLBACK_STACK_SIZE, &stack_address) != 0)
        return -1;
    if (stack_address > UINT32_MAX) {
        (void)driver_compat_x64_guest_heap_free(guest, stack_address);
        return -1;
    }
    runner->pci_callback_active = 1U;
    status = driver_compat_x64_call_nested(
        (driver_compat_x64_instance_t *)(uintptr_t)guest,
        (uint32_t)callback_entry, arguments, (uint32_t)stack_address,
        LINUX_PCI_CALLBACK_STACK_SIZE, LINUX_PCI_CALLBACK_FUEL,
        linux_callback_deadline_after_ticks(LINUX_PCI_CALLBACK_MAX_TICKS),
        invoke_shim, (void *)binding, callback_result_out);
    runner->pci_callback_active = 0U;
    if (driver_compat_x64_guest_heap_free(guest, stack_address) != 0)
        status = -1;
    return status;
}

static int shim_pci_register_driver(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_shim_binding_t *binding;
    const driver_compat_linux_pci_layout_t *layout;
    const driver_compat_linux_pci_driver_layout_t *driver_layout;
    kernel_device_info_t info = {0};
    uint64_t driver_address, id_table, probe, remove, name, name_length;
    uint64_t matched_id = 0, pdev = 0, callback_result = 0;
    uint64_t callback_arguments[6] = {0};
    int match_result = 0;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
    binding = runner->active_binding;
    if (!binding || binding->driver_context != context ||
        !binding_valid(binding) || runner->pci_callback_active ||
        runner->pci_dispatch_depth > 8U ||
        runner->pci_driver_registered > 1U ||
        runner->pci_device_bound > 1U ||
        runner->pci_layout_version != 1U ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        binding->profile->kernel_pci_layout.version != 1U)
        return 0;
    layout = &binding->profile->kernel_pci_layout;
    driver_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!driver_address ||
        !guest_span_ok(guest, driver_address,
                       layout->pci_driver.size, 0))
        return 0;
    if (runner->pci_driver_registered) {
        *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
        return 0;
    }
    driver_layout = &layout->pci_driver;
    /* Probe/remove are guest-supplied offsets. Verify the full 64-bit value
     * before any 32-bit callback use; truncating first would let a non-entry
     * pointer alias a verified entry. */
    if (linux_pci_guest_scalar(
            guest, driver_address, driver_layout->name, 8U, &name) != 0 ||
        linux_pci_guest_scalar(
            guest, driver_address, driver_layout->id_table, 8U,
            &id_table) != 0 ||
        linux_pci_guest_scalar(
            guest, driver_address, driver_layout->probe, 8U, &probe) != 0 ||
        linux_pci_guest_scalar(
            guest, driver_address, driver_layout->remove, 8U, &remove) != 0 ||
        !name || shim_guest_string_length(
                     guest, name, 128U, 1, &name_length) != 0 ||
        !name_length || (probe &&
            (probe > UINT32_MAX ||
             !driver_compat_x64_is_verified_entry(guest, probe) ||
             (guest->hostcall_count &&
              probe >= guest->hostcall_thunk_start))) ||
        (remove && (remove > UINT32_MAX ||
                    !driver_compat_x64_is_verified_entry(guest, remove) ||
                    (guest->hostcall_count &&
                     remove >= guest->hostcall_thunk_start))))
        return 0;
    if (id_table) {
        if (driver_pci_get_info(runner->mmio_device_cap_handle, &info) != 0 ||
            info.size < sizeof(info)) {
            *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
            return 0;
        }
        match_result = linux_pci_id_table_find_match(
            layout, guest, id_table, &info, &matched_id);
        if (match_result < 0) {
            *return_value = (uint64_t)(int64_t)match_result;
            return 0;
        }
        if (match_result > 0 && !probe) {
            *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
            return 0;
        }
    }
    if (match_result > 0 &&
        linux_pci_synthesize_guest_device(
            runner, binding, guest, &info, &pdev) != 0) {
        *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
        return 0;
    }

    runner->pci_driver_guest_address = driver_address;
    runner->pci_id_table_guest_address = id_table;
    runner->pci_probe_entry = probe;
    runner->pci_remove_entry = remove;
    runner->pci_matched_id_guest_address = matched_id;
    runner->pci_driver_registered = 1U;
    runner->pci_device_bound = 0U;
    if (match_result > 0) {
        callback_arguments[0] = pdev;
        callback_arguments[1] = matched_id;
        if (linux_pci_call_callback(
                runner, binding, guest, probe, callback_arguments,
                &callback_result) != 0) {
            runner->pci_driver_registered = 0U;
            runner->pci_driver_guest_address = 0U;
            runner->pci_id_table_guest_address = 0U;
            runner->pci_probe_entry = 0U;
            runner->pci_remove_entry = 0U;
            runner->pci_matched_id_guest_address = 0U;
            return -1;
        }
        runner->pci_device_bound =
            (int32_t)(uint32_t)callback_result == 0 ? 1U : 0U;
    }
    *return_value = 0U;
    return 0;
}

static int shim_pci_unregister_driver(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_shim_binding_t *binding;
    uint64_t driver_address;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    if (!runner->pci_driver_registered) return 0;
    if (!(binding = runner->active_binding) ||
        !binding_valid(binding) || runner->pci_callback_active ||
        runner->pci_driver_registered != 1U ||
        runner->pci_device_bound > 1U)
        return -1;
    driver_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (driver_address != runner->pci_driver_guest_address) return -1;
    if (runner->pci_device_bound && runner->pci_remove_entry) {
        uint64_t callback_arguments[6] = {runner->pci_synthetic_device};
        uint64_t ignored = 0U;
        if (linux_pci_call_callback(
                runner, binding, guest, runner->pci_remove_entry,
                callback_arguments, &ignored) != 0)
            return -1;
    }
    runner->pci_device_bound = 0U;
    runner->pci_driver_registered = 0U;
    runner->pci_driver_guest_address = 0U;
    runner->pci_id_table_guest_address = 0U;
    runner->pci_probe_entry = 0U;
    runner->pci_remove_entry = 0U;
    runner->pci_matched_id_guest_address = 0U;
    return 0;
}

static driver_compat_linux_irq_vector_t linux_pci_empty_irq_vector(void) {
    return (driver_compat_linux_irq_vector_t){
        .irq_cap_handle = UINT32_MAX,
        .linux_irq_number = 0U,
        .endpoint_cap_handle = -1,
    };
}

static int linux_pci_irq_vector_is_empty(
    const driver_compat_linux_irq_vector_t *vector) {
    return vector && vector->allocated == 0U &&
        vector->irq_cap_handle == UINT32_MAX &&
        vector->linux_irq_number == 0U &&
        vector->endpoint_cap_handle == -1 &&
        vector->handler_offset == 0U &&
        vector->thread_handler_offset == 0U &&
        vector->registered == 0U &&
        vector->callback_active == 0U &&
        vector->reserved == 0U && vector->dev_id == 0U;
}

static int linux_pci_revoke_irq_vector(
    driver_compat_linux_irq_vector_t *vector) {
    int failed = 0;
    if (linux_pci_irq_vector_is_empty(vector)) return 0;
    if (!vector || vector->allocated != 1U || vector->registered ||
        vector->callback_active || vector->reserved)
        return -1;
    if (vector->endpoint_cap_handle >= 0) {
        if ((uint32_t)vector->endpoint_cap_handle >= CAP_HANDLE_LIMIT ||
            (int64_t)syscall2(SYS_CAP_REVOKE,
                              (uint32_t)vector->endpoint_cap_handle,
                              CAP_READ | CAP_WRITE | CAP_GRANT) != 0) {
            failed = 1;
        } else {
            vector->endpoint_cap_handle = -1;
        }
    }
    if (vector->irq_cap_handle < CAP_HANDLE_LIMIT) {
        if ((int64_t)syscall2(SYS_CAP_REVOKE, vector->irq_cap_handle,
                              CAP_READ | CAP_WRITE) != 0) {
            failed = 1;
        } else {
            vector->irq_cap_handle = UINT32_MAX;
        }
    }
    if (failed) return -1;
    *vector = linux_pci_empty_irq_vector();
    return 0;
}

/* Preserve capabilities that could not be revoked during a failed
 * allocation rollback so runner teardown can retry them. Successfully
 * revoked slots are kept as canonical empty entries; count may therefore
 * cover holes until cleanup completes. */
static int linux_pci_cleanup_new_irq_caps(
    driver_compat_linux_runner_context_t *runner,
    const uint32_t *cap_handles, uint32_t vector_count, uint32_t mode) {
    uint32_t tracked_count = 0U;
    int failed = 0;
    if (!runner || !cap_handles ||
        vector_count > DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX ||
        (mode != LINUX_PCI_IRQ_MODE_MSI &&
         mode != LINUX_PCI_IRQ_MODE_MSIX))
        return -1;
    for (uint32_t i = 0; i < vector_count; ++i) {
        uint32_t cap = cap_handles[i];
        driver_compat_linux_irq_vector_t vector =
            linux_pci_empty_irq_vector();
        if (cap < CAP_HANDLE_LIMIT &&
            (int64_t)syscall2(SYS_CAP_REVOKE, cap,
                              CAP_READ | CAP_WRITE) != 0) {
            vector.irq_cap_handle = cap;
            vector.linux_irq_number =
                LINUX_PCI_IRQ_NUMBER_BASE + i;
            vector.allocated = 1U;
            tracked_count = i + 1U;
            failed = 1;
        }
        runner->pci_irq_vectors[i] = vector;
    }
    if (failed) {
        runner->pci_irq_vector_count = tracked_count;
        runner->pci_irq_vector_mode = mode;
        return -1;
    }
    return 0;
}

static int linux_pci_allocate_irq_mode(
    driver_compat_linux_runner_context_t *runner, uint32_t min_vectors,
    uint32_t max_vectors, uint32_t mode) {
    uint32_t cap_handles[DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX];
    uint32_t target;
    uint32_t allocated = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX; ++i)
        cap_handles[i] = UINT32_MAX;
    if (!runner || (mode != LINUX_PCI_IRQ_MODE_MSI &&
                    mode != LINUX_PCI_IRQ_MODE_MSIX))
        return -1;
    if (mode == LINUX_PCI_IRQ_MODE_MSI) {
        if (min_vectors > 1U) return 0;
        target = 1U;
    } else {
        target = max_vectors < DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX
            ? max_vectors : DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX;
    }
    for (; allocated < target; ++allocated) {
        int64_t handle = (int64_t)syscall2(
            SYS_IRQ_MSI, runner->mmio_device_cap_handle, mode);
        if (handle < 0 || handle >= (int64_t)CAP_HANDLE_LIMIT) break;
        cap_handles[allocated] = (uint32_t)handle;
    }
    if (allocated < min_vectors) {
        return linux_pci_cleanup_new_irq_caps(
                   runner, cap_handles, allocated, mode) != 0
            ? -1 : 0;
    }
    if (runner->irq_cap_handle < CAP_HANDLE_LIMIT &&
        runner->linux_irq_number >= LINUX_PCI_IRQ_NUMBER_BASE &&
        runner->linux_irq_number < LINUX_PCI_IRQ_NUMBER_BASE + allocated) {
        (void)linux_pci_cleanup_new_irq_caps(
            runner, cap_handles, allocated, mode);
        return -1;
    }
    for (uint32_t i = 0; i < allocated; ++i) {
        uint32_t irq_number = LINUX_PCI_IRQ_NUMBER_BASE + i;
        runner->pci_irq_vectors[i] = (driver_compat_linux_irq_vector_t){
            .irq_cap_handle = cap_handles[i],
            .linux_irq_number = irq_number,
            .endpoint_cap_handle = -1,
            .allocated = 1U,
        };
    }
    runner->pci_irq_vector_count = allocated;
    runner->pci_irq_vector_mode = mode;
    return (int)allocated;
}

static int shim_pci_alloc_irq_vectors(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_shim_binding_t *binding;
    uint64_t pdev, min_value, max_value, flags_value;
    uint32_t min_vectors, max_vectors, flags;
    int allocated = 0;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
    binding = runner->active_binding;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    min_value = guest->gpr[DRIVER_COMPAT_X64_RSI];
    max_value = guest->gpr[DRIVER_COMPAT_X64_RDX];
    flags_value = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!binding || binding->driver_context != runner ||
        !binding_valid(binding) ||
        !linux_pci_device_pointer_valid(runner, guest, pdev) ||
        min_value == 0U || min_value > UINT32_MAX ||
        max_value < min_value || max_value > UINT32_MAX ||
        flags_value > UINT32_MAX ||
        (flags_value & ~LINUX_PCI_IRQ_SUPPORTED_FLAGS))
        return 0;
    if (runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        runner->pci_irq_vector_count ||
        runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_NONE) {
        *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
        return 0;
    }
    min_vectors = (uint32_t)min_value;
    max_vectors = (uint32_t)max_value;
    flags = (uint32_t)flags_value;
    if (!(flags & (LINUX_PCI_IRQ_FLAG_INTX | LINUX_PCI_IRQ_FLAG_MSI |
                   LINUX_PCI_IRQ_FLAG_MSIX)))
        return 0;

    if (flags & LINUX_PCI_IRQ_FLAG_MSIX)
        allocated = linux_pci_allocate_irq_mode(
            runner, min_vectors, max_vectors, LINUX_PCI_IRQ_MODE_MSIX);
    if (allocated == 0 && (flags & LINUX_PCI_IRQ_FLAG_MSI))
        allocated = linux_pci_allocate_irq_mode(
            runner, min_vectors, max_vectors, LINUX_PCI_IRQ_MODE_MSI);
    if (allocated < 0) return -1;
    if (allocated > 0) {
        *return_value = (uint64_t)allocated;
        return 0;
    }
    if ((flags & LINUX_PCI_IRQ_FLAG_INTX) && min_vectors == 1U &&
        runner->irq_cap_handle < CAP_HANDLE_LIMIT &&
        runner->linux_irq_number != UINT32_MAX) {
        runner->pci_irq_vector_mode = LINUX_PCI_IRQ_MODE_INTX;
        runner->pci_irq_vector_count = 1U;
        *return_value = 1U;
        return 0;
    }
    *return_value = (uint64_t)(int64_t)-28; /* -ENOSPC */
    return 0;
}

static int shim_pci_irq_vector(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev, index_value;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    index_value = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
        index_value > UINT32_MAX || !runner->pci_irq_vector_count)
        return 0;
    if (runner->pci_irq_vector_mode == LINUX_PCI_IRQ_MODE_INTX) {
        if (index_value == 0U && runner->linux_irq_number != UINT32_MAX)
            *return_value = runner->linux_irq_number;
        return 0;
    }
    if (runner->pci_irq_vector_count >
            DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX ||
        (runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_MSI &&
         runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_MSIX) ||
        index_value >= runner->pci_irq_vector_count)
        return 0;
    const driver_compat_linux_irq_vector_t *vector =
        &runner->pci_irq_vectors[index_value];
    if (vector->allocated == 1U &&
        vector->irq_cap_handle < CAP_HANDLE_LIMIT &&
        vector->linux_irq_number >= LINUX_PCI_IRQ_NUMBER_BASE &&
        vector->linux_irq_number < LINUX_PCI_IRQ_NUMBER_BASE +
                                       DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX)
        *return_value = vector->linux_irq_number;
    return 0;
}

static int shim_pci_free_irq_vectors(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
        runner->pci_irq_vector_count >
            DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX ||
        runner->callback_active || runner->pci_legacy_msi_enabled)
        return -1;
    if (runner->pci_irq_vector_mode == LINUX_PCI_IRQ_MODE_NONE &&
        !runner->pci_irq_vector_count)
        return 0;
    if (runner->pci_irq_vector_mode == LINUX_PCI_IRQ_MODE_INTX) {
        if (runner->pci_irq_vector_count != 1U || runner->registered)
            return -1;
        runner->pci_irq_vector_count = 0U;
        runner->pci_irq_vector_mode = LINUX_PCI_IRQ_MODE_NONE;
        return 0;
    }
    if ((runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_MSI &&
         runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_MSIX) ||
        !runner->pci_irq_vector_count)
        return -1;
    /* Validate the whole vector set before revoking any capability. This
     * makes ordinary misuse (free before free_irq) transactional, while the
     * idempotent per-vector revoke below permits retry after a syscall-level
     * failure partway through cleanup. */
    for (uint32_t i = 0; i < runner->pci_irq_vector_count; ++i) {
        const driver_compat_linux_irq_vector_t *vector =
            &runner->pci_irq_vectors[i];
        if (linux_pci_irq_vector_is_empty(vector)) continue;
        if (vector->allocated != 1U || vector->registered ||
            vector->callback_active || vector->reserved ||
            (vector->irq_cap_handle >= CAP_HANDLE_LIMIT &&
             vector->irq_cap_handle != UINT32_MAX) ||
            (vector->irq_cap_handle == UINT32_MAX &&
             vector->endpoint_cap_handle < 0) ||
            vector->linux_irq_number != LINUX_PCI_IRQ_NUMBER_BASE + i ||
            vector->endpoint_cap_handle < -1 ||
            vector->endpoint_cap_handle >= (int32_t)CAP_HANDLE_LIMIT ||
            vector->handler_offset || vector->thread_handler_offset ||
            vector->dev_id)
            return -1;
    }
    for (uint32_t i = 0; i < runner->pci_irq_vector_count; ++i) {
        if (linux_pci_revoke_irq_vector(&runner->pci_irq_vectors[i]) != 0)
            return -1;
    }
    runner->pci_irq_vector_count = 0U;
    runner->pci_irq_vector_mode = LINUX_PCI_IRQ_MODE_NONE;
    return 0;
}

static int shim_pci_enable_msi(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_shim_binding_t *binding;
    const driver_compat_linux_pci_dev_layout_t *pdev_layout;
    uint64_t pdev, original_irq;
    int allocated;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    binding = runner->active_binding;
    if (!binding_valid(binding) || binding->driver_context != runner ||
        !linux_pci_device_pointer_valid(runner, guest, pdev) ||
        runner->pci_layout_version != 1U ||
        binding->profile->kernel_pci_layout.version != 1U ||
        runner->pci_driver_registered != 1U ||
        runner->pci_device_bound != 1U ||
        runner->pci_synthetic_device != pdev ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;
    if (runner->pci_legacy_msi_enabled ||
        runner->pci_irq_vector_count ||
        runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_NONE) {
        *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
        return 0;
    }
    pdev_layout = &binding->profile->kernel_pci_layout.pci_dev;
    if (linux_pci_guest_scalar(
            guest, pdev, pdev_layout->irq, sizeof(uint32_t),
            &original_irq) != 0 || original_irq > UINT32_MAX) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }

    /* The MSI capability is minted from this manifest-authorized PCI device
     * capability by the same allocator used by pci_alloc_irq_vectors(). */
    allocated = linux_pci_allocate_irq_mode(
        runner, 1U, 1U, LINUX_PCI_IRQ_MODE_MSI);
    if (allocated <= 0) {
        *return_value = (uint64_t)(int64_t)(allocated < 0 ? -5 : -28);
        return 0;
    }
    driver_compat_linux_irq_vector_t *vector = &runner->pci_irq_vectors[0];
    if (allocated != 1 || runner->pci_irq_vector_count != 1U ||
        runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_MSI ||
        vector->allocated != 1U ||
        vector->irq_cap_handle >= CAP_HANDLE_LIMIT ||
        vector->linux_irq_number < LINUX_PCI_IRQ_NUMBER_BASE ||
        vector->linux_irq_number >= LINUX_PCI_IRQ_NUMBER_BASE +
                                       DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX ||
        linux_pci_guest_store_scalar(
            guest, pdev, pdev_layout->irq, sizeof(uint32_t),
            vector->linux_irq_number) != 0) {
        if (linux_pci_revoke_irq_vector(vector) == 0) {
            runner->pci_irq_vector_count = 0U;
            runner->pci_irq_vector_mode = LINUX_PCI_IRQ_MODE_NONE;
        }
        *return_value = (uint64_t)(int64_t)-5; /* -EIO */
        return 0;
    }
    runner->pci_legacy_msi_original_irq = (uint32_t)original_irq;
    runner->pci_legacy_msi_device = pdev;
    runner->pci_legacy_msi_enabled = 1U;
    *return_value = 0U;
    return 0;
}

static int shim_pci_disable_msi(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_shim_binding_t *binding;
    const driver_compat_linux_pci_dev_layout_t *pdev_layout;
    driver_compat_linux_irq_vector_t *vector;
    uint64_t pdev, current_irq;
    uint32_t msi_irq;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U; /* Linux declares pci_disable_msi() void. */
    if (runner->pci_legacy_msi_enabled == 0U) return 0;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    binding = runner->active_binding;
    if (!binding_valid(binding) || binding->driver_context != runner ||
        !linux_pci_device_pointer_valid(runner, guest, pdev) ||
        runner->pci_layout_version != 1U ||
        binding->profile->kernel_pci_layout.version != 1U ||
        runner->pci_legacy_msi_enabled != 1U ||
        runner->pci_legacy_msi_device != pdev ||
        runner->pci_irq_vector_count != 1U ||
        runner->pci_irq_vector_mode != LINUX_PCI_IRQ_MODE_MSI ||
        runner->pci_callback_active || runner->callback_active)
        return -1;
    vector = &runner->pci_irq_vectors[0];
    if (vector->allocated != 1U ||
        vector->irq_cap_handle >= CAP_HANDLE_LIMIT ||
        vector->linux_irq_number != LINUX_PCI_IRQ_NUMBER_BASE ||
        vector->registered || vector->callback_active || vector->reserved ||
        vector->handler_offset || vector->thread_handler_offset ||
        vector->dev_id)
        return -1;
    pdev_layout = &binding->profile->kernel_pci_layout.pci_dev;
    if (linux_pci_guest_scalar(
            guest, pdev, pdev_layout->irq, sizeof(uint32_t),
            &current_irq) != 0 || current_irq != vector->linux_irq_number)
        return -1;

    /* Restore the original INTx IRQ only while the MSI capability can still
     * be rolled back. Keep tracking intact on a revoke failure for teardown. */
    msi_irq = vector->linux_irq_number;
    if (linux_pci_guest_store_scalar(
            guest, pdev, pdev_layout->irq, sizeof(uint32_t),
            runner->pci_legacy_msi_original_irq) != 0)
        return -1;
    if (linux_pci_revoke_irq_vector(vector) != 0) {
        (void)linux_pci_guest_store_scalar(
            guest, pdev, pdev_layout->irq, sizeof(uint32_t), msi_irq);
        return -1;
    }
    runner->pci_irq_vector_count = 0U;
    runner->pci_irq_vector_mode = LINUX_PCI_IRQ_MODE_NONE;
    runner->pci_legacy_msi_enabled = 0U;
    runner->pci_legacy_msi_original_irq = 0U;
    runner->pci_legacy_msi_device = 0U;
    return 0;
}
#endif

#ifdef OS_LINUX_DRIVER_FIRMWARE_ENABLE
static int shim_request_firmware(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t output_address;
    uint64_t name_address;
    uint64_t firmware_struct = 0;
    uint64_t firmware_data = 0;
    uint64_t firmware_struct_backing = 0;
    uint64_t firmware_data_backing = 0;
    uint64_t allocated_size = 0;
    uint32_t map_index = UINT32_MAX;
    uint32_t request_index = UINT32_MAX;
    char name[DRIVER_COMPAT_LINUX_FIRMWARE_NAME_MAX + 1U];
    uint64_t firmware_layout[4] = {0};
    uint32_t name_length = 0;
    int terminated = 0;
    int result;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->guest_page_offset_base ||
        runner->firmware_map_count > DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX ||
        runner->firmware_request_count >
            DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX)
        return -1;

    output_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    name_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!guest_span_ok(guest, output_address, sizeof(uint64_t), 1) ||
        !name_address) {
        *return_value = (uint64_t)(int64_t)-14; /* -EFAULT */
        return 0;
    }
    for (; name_length <= DRIVER_COMPAT_LINUX_FIRMWARE_NAME_MAX;
         ++name_length) {
        uint8_t byte = 0;
        if (name_address > UINT64_MAX - name_length ||
            driver_compat_x64_guest_copy_from(
                guest, name_address + name_length, &byte, sizeof(byte)) != 0) {
            *return_value = (uint64_t)(int64_t)-14; /* -EFAULT */
            return 0;
        }
        if (!byte) {
            terminated = 1;
            break;
        }
        name[name_length] = (char)byte;
    }
    if (!terminated) {
        *return_value = (uint64_t)(int64_t)-36; /* -ENAMETOOLONG */
        return 0;
    }

    for (uint32_t i = 0; i < runner->firmware_map_count; ++i) {
        const driver_compat_linux_firmware_map_t *blob =
            &runner->firmware_maps[i];
        if (!blob->mapped || blob->reserved || !blob->name ||
            !blob->name_length ||
            blob->name_length > DRIVER_COMPAT_LINUX_FIRMWARE_NAME_MAX ||
            blob->size == 0 || blob->size > UINT32_MAX)
            return -1;
        if (blob->name_length != name_length) continue;
        uint32_t character = 0;
        while (character < name_length &&
               blob->name[character] == name[character])
            ++character;
        if (character == name_length) {
            map_index = i;
            break;
        }
    }
    if (map_index == UINT32_MAX) {
        *return_value = (uint64_t)(int64_t)-2; /* -ENOENT */
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX; ++i) {
        const driver_compat_linux_firmware_request_t *request =
            &runner->firmware_requests[i];
        if (!request->active) {
            if (request->firmware_struct || request->firmware_data ||
                request->map_index)
                return -1;
            request_index = i;
            break;
        }
        if (request->active != 1U || !request->firmware_struct ||
            !request->firmware_data ||
            request->map_index >= runner->firmware_map_count)
            return -1;
    }
    if (request_index == UINT32_MAX) {
        *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
        return 0;
    }

    const driver_compat_linux_firmware_map_t *blob =
        &runner->firmware_maps[map_index];
    result = driver_compat_x64_guest_heap_alloc_alias(
        guest, sizeof(firmware_layout), runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ,
        &firmware_struct);
    if (result != 0) {
        *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
        return 0;
    }
    result = driver_compat_x64_guest_heap_alloc_alias(
        guest, blob->size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ,
        &firmware_data);
    if (result != 0) {
        if (driver_compat_x64_guest_heap_free_alias(
                guest, firmware_struct) != 0)
            return -1;
        *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
        return 0;
    }
    if (firmware_struct < runner->guest_page_offset_base ||
        firmware_data < runner->guest_page_offset_base ||
        driver_compat_x64_guest_heap_alias_size(
            guest, firmware_struct, &allocated_size) != 0 ||
        allocated_size < sizeof(firmware_layout)) {
        if (driver_compat_x64_guest_heap_free_alias(
                guest, firmware_data) != 0 ||
            driver_compat_x64_guest_heap_free_alias(
                guest, firmware_struct) != 0)
            return -1;
        *return_value = (uint64_t)(int64_t)-14; /* -EFAULT */
        return 0;
    }
    firmware_struct_backing = firmware_struct -
        runner->guest_page_offset_base;
    firmware_data_backing = firmware_data - runner->guest_page_offset_base;
    if (firmware_struct_backing > UINT32_MAX ||
        firmware_data_backing > UINT32_MAX ||
        driver_compat_x64_guest_heap_alias_size(
            guest, firmware_data, &allocated_size) != 0 ||
        allocated_size < blob->size) {
        if (driver_compat_x64_guest_heap_free_alias(
                guest, firmware_data) != 0 ||
            driver_compat_x64_guest_heap_free_alias(
                guest, firmware_struct) != 0)
            return -1;
        *return_value = (uint64_t)(int64_t)-14; /* -EFAULT */
        return 0;
    }
    firmware_layout[0] = blob->size;
    firmware_layout[1] = firmware_data;
    if (driver_compat_x64_guest_copy_to(
            guest, firmware_struct_backing, firmware_layout,
            sizeof(firmware_layout)) != 0) {
        if (driver_compat_x64_guest_heap_free_alias(
                guest, firmware_data) != 0 ||
            driver_compat_x64_guest_heap_free_alias(
                guest, firmware_struct) != 0)
            return -1;
        *return_value = (uint64_t)(int64_t)-14; /* -EFAULT */
        return 0;
    }
    for (uint64_t offset = 0; offset < blob->size;) {
        uint8_t scratch[SHIM_COPY_CHUNK];
        uint32_t chunk = (uint32_t)(blob->size - offset);
        const volatile uint8_t *source =
            (const volatile uint8_t *)(uintptr_t)blob->mapping_base + offset;
        if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
        for (uint32_t i = 0; i < chunk; ++i) scratch[i] = source[i];
        if (driver_compat_x64_guest_copy_to(
                guest, firmware_data_backing + offset, scratch, chunk) != 0) {
            if (driver_compat_x64_guest_heap_free_alias(
                    guest, firmware_data) != 0 ||
                driver_compat_x64_guest_heap_free_alias(
                    guest, firmware_struct) != 0)
                return -1;
            *return_value = (uint64_t)(int64_t)-14; /* -EFAULT */
            return 0;
        }
        offset += chunk;
    }
    if (driver_compat_x64_guest_copy_to(
            guest, output_address, &firmware_struct,
            sizeof(firmware_struct)) != 0) {
        if (driver_compat_x64_guest_heap_free_alias(
                guest, firmware_data) != 0 ||
            driver_compat_x64_guest_heap_free_alias(
                guest, firmware_struct) != 0)
            return -1;
        *return_value = (uint64_t)(int64_t)-14; /* -EFAULT */
        return 0;
    }
    runner->firmware_requests[request_index] =
        (driver_compat_linux_firmware_request_t){
            .firmware_struct = firmware_struct,
            .firmware_data = firmware_data,
            .map_index = map_index,
            .active = 1U,
        };
    runner->firmware_request_count++;
    *return_value = 0;
    return 0;
}

static int shim_release_firmware(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t firmware_struct;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        runner->firmware_request_count >
            DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX)
        return -1;
    firmware_struct = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX; ++i) {
        driver_compat_linux_firmware_request_t *request =
            &runner->firmware_requests[i];
        if (request->active != 1U) {
            if (request->active || request->firmware_struct ||
                request->firmware_data || request->map_index)
                return -1;
            continue;
        }
        if (!request->firmware_struct || !request->firmware_data ||
            request->map_index >= runner->firmware_map_count)
            return -1;
        if (request->firmware_struct != firmware_struct) continue;
        if (driver_compat_x64_guest_heap_free_alias(
                guest, request->firmware_data) != 0 ||
            driver_compat_x64_guest_heap_free_alias(
                guest, request->firmware_struct) != 0 ||
            runner->firmware_request_count == 0U)
            return -1;
        *request = (driver_compat_linux_firmware_request_t){0};
        runner->firmware_request_count--;
        *return_value = 0;
        return 0;
    }
    return -1;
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
    /* The x86 host maps all guest MMIO as uncached today. Keep ioremap_wc()
     * functional with that conservative fallback until PAT/WC mappings are
     * implemented; this may reduce framebuffer throughput. */
    SHIM_EXPORT("ioremap_wc", DRIVER_COMPAT_LINUX_SHIM_IOREMAP,
                shim_ioremap),
    SHIM_EXPORT("iounmap", DRIVER_COMPAT_LINUX_SHIM_IOUNMAP,
                shim_iounmap),
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    SHIM_EXPORT("pci_iomap", DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP,
                shim_pci_iomap),
    /* Preserve capability-scoped UC mappings as the safe fallback for
     * drivers requesting WC BAR mappings; no write-combining is claimed. */
    SHIM_EXPORT("pci_iomap_wc", DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP,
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
    SHIM_EXPORT("__pci_register_driver",
                DRIVER_COMPAT_LINUX_SHIM_PCI_REGISTER_DRIVER,
                shim_pci_register_driver),
    SHIM_EXPORT("pci_unregister_driver",
                DRIVER_COMPAT_LINUX_SHIM_PCI_UNREGISTER_DRIVER,
                shim_pci_unregister_driver),
    SHIM_EXPORT("pci_alloc_irq_vectors",
                DRIVER_COMPAT_LINUX_SHIM_PCI_ALLOC_IRQ_VECTORS,
                shim_pci_alloc_irq_vectors),
    SHIM_EXPORT("pci_irq_vector",
                DRIVER_COMPAT_LINUX_SHIM_PCI_IRQ_VECTOR,
                shim_pci_irq_vector),
    SHIM_EXPORT("pci_free_irq_vectors",
                DRIVER_COMPAT_LINUX_SHIM_PCI_FREE_IRQ_VECTORS,
                shim_pci_free_irq_vectors),
    SHIM_EXPORT("pci_enable_msi",
                DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_MSI,
                shim_pci_enable_msi),
    SHIM_EXPORT("pci_disable_msi",
                DRIVER_COMPAT_LINUX_SHIM_PCI_DISABLE_MSI,
                shim_pci_disable_msi),
#endif
    SHIM_EXPORT("__alloc_workqueue_key",
                DRIVER_COMPAT_LINUX_SHIM_ALLOC_WORKQUEUE_KEY,
                shim_alloc_workqueue_key),
    SHIM_EXPORT("alloc_workqueue",
                DRIVER_COMPAT_LINUX_SHIM_ALLOC_WORKQUEUE_KEY,
                shim_alloc_workqueue_key),
    SHIM_EXPORT("destroy_workqueue",
                DRIVER_COMPAT_LINUX_SHIM_DESTROY_WORKQUEUE,
                shim_destroy_workqueue),
    SHIM_EXPORT("queue_work_on",
                DRIVER_COMPAT_LINUX_SHIM_QUEUE_WORK_ON,
                shim_queue_work_on),
    SHIM_EXPORT("cancel_work_sync",
                DRIVER_COMPAT_LINUX_SHIM_CANCEL_WORK_SYNC,
                shim_cancel_work_sync),
    SHIM_EXPORT("work_busy", DRIVER_COMPAT_LINUX_SHIM_WORK_BUSY,
                shim_work_busy),
    SHIM_EXPORT("__flush_workqueue",
                DRIVER_COMPAT_LINUX_SHIM_FLUSH_WORKQUEUE,
                shim_flush_workqueue),
    SHIM_EXPORT("flush_workqueue",
                DRIVER_COMPAT_LINUX_SHIM_FLUSH_WORKQUEUE,
                shim_flush_workqueue),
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
    SHIM_EXPORT("dma_set_max_seg_size",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MAX_SEG_SIZE,
                shim_dma_set_max_seg_size),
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
#ifdef OS_LINUX_DRIVER_FIRMWARE_ENABLE
    SHIM_EXPORT("request_firmware",
                DRIVER_COMPAT_LINUX_SHIM_REQUEST_FIRMWARE,
                shim_request_firmware),
    SHIM_EXPORT("firmware_request_nowarn",
                DRIVER_COMPAT_LINUX_SHIM_REQUEST_FIRMWARE,
                shim_request_firmware),
    SHIM_EXPORT("request_firmware_direct",
                DRIVER_COMPAT_LINUX_SHIM_REQUEST_FIRMWARE,
                shim_request_firmware),
    SHIM_EXPORT("devm_request_firmware",
                DRIVER_COMPAT_LINUX_SHIM_REQUEST_FIRMWARE,
                shim_request_firmware),
    SHIM_EXPORT("release_firmware",
                DRIVER_COMPAT_LINUX_SHIM_RELEASE_FIRMWARE,
                shim_release_firmware),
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

static int linux_layout_ranges_valid(uint32_t size,
                                    const uint32_t *offsets,
                                    const uint32_t *widths,
                                    uint32_t count) {
    if (!size || size > 4096U || !offsets || !widths || !count || count > 16U)
        return 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!widths[i]) return 0;
        uint32_t alignment = widths[i] > 8U ? 8U : widths[i];
        if (offsets[i] > size ||
            widths[i] > size - offsets[i] || offsets[i] % alignment)
            return 0;
        for (uint32_t j = 0; j < i; ++j) {
            if (offsets[i] < offsets[j] + widths[j] &&
                offsets[j] < offsets[i] + widths[i])
                return 0;
        }
    }
    return 1;
}

static int linux_pci_layout_valid(
    const driver_compat_linux_pci_layout_t *layout) {
    if (!layout || layout->reserved) return 0;
    if (layout->version == 0U) {
        const uint8_t *digest = layout->source_btf_sha256;
        for (uint32_t i = 0; i < 32U; ++i)
            if (digest[i]) return 0;
        const uint32_t values[] = {
            layout->pci_device_id.size,
            layout->pci_device_id.vendor,
            layout->pci_device_id.device,
            layout->pci_device_id.subvendor,
            layout->pci_device_id.subdevice,
            layout->pci_device_id.class_code,
            layout->pci_device_id.class_mask,
            layout->pci_device_id.driver_data,
            layout->pci_device_id.override_only,
            layout->pci_driver.size, layout->pci_driver.name,
            layout->pci_driver.id_table, layout->pci_driver.probe,
            layout->pci_driver.remove,
            layout->pci_dev.size, layout->pci_dev.dev,
            layout->pci_dev.bus, layout->pci_dev.devfn,
            layout->pci_dev.vendor, layout->pci_dev.device,
            layout->pci_dev.subsystem_vendor,
            layout->pci_dev.subsystem_device,
            layout->pci_dev.class_code, layout->pci_dev.revision,
            layout->pci_dev.irq, layout->pci_dev.resource,
            layout->device.size, layout->device.driver_data,
            layout->pci_bus.size, layout->pci_bus.number,
            layout->resource.size, layout->resource.start,
            layout->resource.end, layout->resource.flags,
        };
        for (uint32_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
            if (values[i]) return 0;
        return 1;
    }
    if (layout->version != 1U) return 0;
    uint32_t digest_nonzero = 0;
    for (uint32_t i = 0; i < 32U; ++i)
        digest_nonzero |= layout->source_btf_sha256[i];
    if (!digest_nonzero) return 0;

    const driver_compat_linux_pci_device_id_layout_t *id =
        &layout->pci_device_id;
    const uint32_t id_offsets[] = {
        id->vendor, id->device, id->subvendor, id->subdevice,
        id->class_code, id->class_mask, id->driver_data, id->override_only,
    };
    const uint32_t id_widths[] = {4U, 4U, 4U, 4U, 4U, 4U, 8U, 4U};
    uint32_t id_field_count = id->override_only == UINT32_MAX ? 7U : 8U;
    if (!linux_layout_ranges_valid(id->size, id_offsets, id_widths,
                                   id_field_count))
        return 0;

    const driver_compat_linux_pci_driver_layout_t *driver =
        &layout->pci_driver;
    const uint32_t driver_offsets[] = {
        driver->name, driver->id_table, driver->probe, driver->remove,
    };
    const uint32_t pointer_widths[] = {8U, 8U, 8U, 8U};
    if (!linux_layout_ranges_valid(
            driver->size, driver_offsets, pointer_widths,
            sizeof(driver_offsets) / sizeof(driver_offsets[0])))
        return 0;

    const driver_compat_linux_device_layout_t *device = &layout->device;
    const uint32_t device_offsets[] = {device->driver_data};
    const uint32_t device_widths[] = {8U};
    if (!linux_layout_ranges_valid(device->size, device_offsets,
                                   device_widths, 1U))
        return 0;

    const driver_compat_linux_pci_bus_layout_t *bus = &layout->pci_bus;
    const uint32_t bus_offsets[] = {bus->number};
    const uint32_t bus_widths[] = {1U};
    if (!linux_layout_ranges_valid(bus->size, bus_offsets, bus_widths, 1U))
        return 0;

    const driver_compat_linux_resource_layout_t *resource = &layout->resource;
    const uint32_t resource_offsets[] = {
        resource->start, resource->end, resource->flags,
    };
    const uint32_t resource_widths[] = {8U, 8U, 8U};
    if (!linux_layout_ranges_valid(
            resource->size, resource_offsets, resource_widths,
            sizeof(resource_offsets) / sizeof(resource_offsets[0])))
        return 0;

    const driver_compat_linux_pci_dev_layout_t *pdev = &layout->pci_dev;
    if (resource->size > UINT32_MAX / 6U) return 0;
    const uint32_t pdev_offsets[] = {
        pdev->dev, pdev->bus, pdev->devfn, pdev->vendor, pdev->device,
        pdev->subsystem_vendor, pdev->subsystem_device, pdev->class_code,
        pdev->revision, pdev->irq, pdev->resource,
    };
    const uint32_t pdev_widths[] = {
        device->size, 8U, 4U, 2U, 2U, 2U, 2U, 4U, 1U, 4U,
        resource->size * 6U,
    };
    return linux_layout_ranges_valid(
        pdev->size, pdev_offsets, pdev_widths,
        sizeof(pdev_offsets) / sizeof(pdev_offsets[0]));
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
        profile->kernel_percpu_size >
            DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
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
        !linux_pci_layout_valid(&profile->kernel_pci_layout) ||
        ((profile->kernel_work_struct_size == 0U) !=
         (profile->kernel_work_struct_func_offset == UINT32_MAX)) ||
        ((profile->kernel_work_struct_size == 0U) !=
         (profile->kernel_work_struct_data_offset == UINT32_MAX)) ||
        (profile->kernel_work_struct_size != 0U &&
         (profile->kernel_work_struct_size < 2U * sizeof(uint64_t) ||
          profile->kernel_work_struct_size > 4096U ||
          profile->kernel_work_struct_data_offset >
              profile->kernel_work_struct_size - sizeof(uint64_t) ||
          (profile->kernel_work_struct_data_offset & 7U) ||
          profile->kernel_work_struct_func_offset >
              profile->kernel_work_struct_size - sizeof(uint64_t) ||
          (profile->kernel_work_struct_func_offset & 7U) ||
          !(profile->kernel_work_struct_data_offset + sizeof(uint64_t) <=
                profile->kernel_work_struct_func_offset ||
            profile->kernel_work_struct_func_offset + sizeof(uint64_t) <=
                profile->kernel_work_struct_data_offset))) ||
        profile->kernel_workqueue_nr_cpus > INT32_MAX ||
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
            (entry->shim_id >= DRIVER_COMPAT_LINUX_GROUP_SHIM_ID_BASE &&
             entry->shim_id < DRIVER_COMPAT_LINUX_GROUP_SHIM_ID_BASE +
                 DRIVER_COMPAT_LINUX_GROUP_SHIM_ID_MAX) ||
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
    if (!binding || !binding->profile ||
        binding->registry_abi_version !=
            DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION ||
        binding->profile_id == 0 ||
        binding->profile->struct_size != sizeof(*binding->profile) ||
        binding->profile->registry_abi_version !=
            binding->registry_abi_version ||
        binding->profile->profile_id != binding->profile_id)
        return 0;
    /* Linux .ko module groups are disabled.  A group binding would hand the
     * single runner context multiple guest instances whose guest addresses
     * alias in the PCI/MMIO/DMA/work/lock/page tables.  Reject every group
     * field, including partial bindings, so no shim path can be reached with
     * unscoped cross-instance state.  The single_module path below stays
     * unchanged and still requires all group fields to be zero. */
    if (binding->group_module_count || binding->group_module_index ||
        binding->group_exports || binding->group_export_count ||
        binding->group_reserved || binding->group_export_handler ||
        binding->group_export_context)
        return 0;
    return 1;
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
    runner->pci_layout_version = profile->kernel_pci_layout.version;
    runner->work_struct_size = profile->kernel_work_struct_size;
    runner->work_struct_data_offset =
        profile->kernel_work_struct_data_offset;
    runner->work_struct_func_offset =
        profile->kernel_work_struct_func_offset;
    runner->workqueue_nr_cpus = profile->kernel_workqueue_nr_cpus;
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

static int export_table_has_name(
    const driver_compat_linux_shim_binding_t *binding,
    const char *name, uint32_t name_length) {
    if (!binding || !binding->profile || !name || !name_length) return 1;
    for (uint32_t i = 0; i < BUILTIN_EXPORT_COUNT; ++i)
        if (bounded_string_matches(name, name_length,
                                   builtin_exports[i].name,
                                   builtin_exports[i].name_length))
            return 1;
    for (uint32_t i = 0; i < binding->profile->export_count; ++i)
        if (bounded_string_matches(name, name_length,
                                   binding->profile->exports[i].name,
                                   binding->profile->exports[i].name_length))
            return 1;
    return 0;
}

static int resolve_import(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *shim_id) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    const driver_compat_linux_group_export_t *group_entry;
    uint32_t selected_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    int selected_profile = 0;
    if (!binding_valid(binding) || !symbol_name || !symbol_name_length ||
        symbol_name_length >= DRIVER_COMPAT_LINUX_SHIM_NAME_MAX || !shim_id)
        return -1;
    group_entry = group_find_export(binding, symbol_name, symbol_name_length);
    if (group_entry) {
        if (export_table_has_name(binding, symbol_name,
                                  symbol_name_length) ||
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length) ||
            !group_import_policy_valid(binding, group_entry,
                                       module_metadata))
            return -1;
        *shim_id = group_entry->shim_id;
        return 0;
    }
    if (!module_import_policy_valid(binding, symbol_name,
                                    symbol_name_length, module_metadata))
        return -1;
    if ((bounded_string_matches(
             symbol_name, symbol_name_length, "__alloc_workqueue_key",
             sizeof("__alloc_workqueue_key") - 1U) ||
         bounded_string_matches(
             symbol_name, symbol_name_length, "alloc_workqueue",
             sizeof("alloc_workqueue") - 1U) ||
         bounded_string_matches(
             symbol_name, symbol_name_length, "destroy_workqueue",
             sizeof("destroy_workqueue") - 1U) ||
         bounded_string_matches(
             symbol_name, symbol_name_length, "queue_work_on",
             sizeof("queue_work_on") - 1U) ||
         bounded_string_matches(
             symbol_name, symbol_name_length, "cancel_work_sync",
             sizeof("cancel_work_sync") - 1U) ||
         bounded_string_matches(
             symbol_name, symbol_name_length, "work_busy",
             sizeof("work_busy") - 1U)) &&
        !linux_workqueue_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context))
        return -1;
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    if ((bounded_string_matches(symbol_name, symbol_name_length,
                                "__pci_register_driver",
                                sizeof("__pci_register_driver") - 1U) ||
         bounded_string_matches(symbol_name, symbol_name_length,
                                "pci_unregister_driver",
                                sizeof("pci_unregister_driver") - 1U)) &&
        binding->profile->kernel_pci_layout.version != 1U)
        return -1;
#endif
    for (uint32_t i = 0; i < BUILTIN_EXPORT_COUNT; ++i) {
        const driver_compat_linux_shim_export_t *entry = &builtin_exports[i];
        if (bounded_string_matches(symbol_name, symbol_name_length,
                                   entry->name, entry->name_length)) {
            selected_id = entry->shim_id;
            selected_profile = 0;
            break;
        }
    }
    if (selected_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID) {
        for (uint32_t i = 0; i < binding->profile->export_count; ++i) {
            const driver_compat_linux_shim_export_t *entry =
                &binding->profile->exports[i];
            if (bounded_string_matches(symbol_name, symbol_name_length,
                                       entry->name, entry->name_length)) {
                selected_id = entry->shim_id;
                selected_profile = 1;
                break;
            }
        }
    }
    if (selected_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID) return -1;
    if (binding->group_module_count && binding->group_module_index != 0 &&
        (selected_profile ||
         !group_secondary_shim_allowed(selected_id)))
        return -1;
    *shim_id = selected_id;
    return 0;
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
    if (((symbol_name_length == sizeof("system_percpu_wq") - 1U &&
          bounded_string_matches(symbol_name, symbol_name_length,
                                 "system_percpu_wq",
                                 sizeof("system_percpu_wq") - 1U)) ||
         (symbol_name_length == sizeof("system_wq") - 1U &&
          bounded_string_matches(symbol_name, symbol_name_length,
                                 "system_wq",
                                 sizeof("system_wq") - 1U))) &&
        linux_workqueue_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_SYSTEM_PERCPU_WQ;
        *value_out = DRIVER_COMPAT_LINUX_SYSTEM_PERCPU_WQ_HANDLE;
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
    const driver_compat_linux_group_export_t *group_entry;
    if (!binding_valid(binding) || !symbol_name || !symbol_name_length ||
        !vermagic_has_modversions(binding->profile))
        return -1;
    profile_symbol = profile_find_symbol(binding->profile, symbol_name,
                                         symbol_name_length);
    group_entry = group_find_export(binding, symbol_name, symbol_name_length);
    if (group_entry && profile_symbol) return -1;
    if (group_entry) {
        if (group_entry->provider_index >= binding->group_module_index)
            return -1;
        return group_entry->crc == module_crc ? 0 : -1;
    }
    if (!profile_symbol) return -1;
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
    if (binding->group_export_handler && binding->group_export_context) {
        for (uint32_t i = 0; i < binding->group_export_count; ++i) {
            if (binding->group_exports[i].shim_id == shim_id)
                return binding->group_export_handler(
                    binding->group_export_context, shim_id, guest,
                    return_value);
        }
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
    if (binding->group_module_count) {
        if (driver_compat_elf64_load_linux_x86_64_instance_filtered(
                instance, file, file_size, binding->profile->vermagic,
                resolve_import, resolve_percpu_import,
                resolve_kernel_data_import,
                binding->profile->kernel_percpu_size,
                validate_symbol_crc, group_export_filter, (void *)binding,
                (void *)binding, code_scratch, code_capacity,
                data_scratch, data_capacity, image_info) != 0)
            return -1;
    } else if (driver_compat_elf64_load_linux_x86_64_instance(
                   instance, file, file_size, binding->profile->vermagic,
                   resolve_import, resolve_percpu_import,
                   resolve_kernel_data_import,
                   binding->profile->kernel_percpu_size,
                   validate_symbol_crc, (void *)binding,
                   code_scratch, code_capacity,
                   data_scratch, data_capacity, image_info) != 0) {
        return -1;
    }
    instance->hostcall_profile_id = binding->profile_id;
    return 0;
}

int driver_compat_linux_shim_dispatch_hostcall(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    int result;
    if (!binding_valid(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id ||
        !(runner = runner_context_from(binding->driver_context)) ||
        runner->pci_dispatch_depth >= 8U ||
        (runner->active_binding && runner->active_binding != binding &&
         !(runner->active_binding->group_export_context &&
           runner->active_binding->group_export_context ==
               binding->group_export_context)))
        return -1;
    if (!runner->pci_dispatch_depth) runner->active_binding = binding;
    runner->pci_dispatch_depth++;
    result = driver_compat_x64_dispatch_hostcall(instance, invoke_shim,
                                                 (void *)binding);
    runner->pci_dispatch_depth--;
    if (!runner->pci_dispatch_depth) runner->active_binding = 0;
    return result;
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

    if (!linux_mmio_grant_set_valid(runner)) return -1;
    uint64_t grant_pages_used[DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX] = {0};

    for (uint32_t i = 0U; i < DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX; ++i) {
        driver_compat_linux_mmio_mapping_t *mapping =
            &runner->mmio_mappings[i];
        const driver_compat_linux_mmio_grant_t *grant;
        uint64_t grant_bytes, grant_end, expected_pointer;
        if (mapping->state == LINUX_MMIO_MAPPING_FREE) {
            if (mapping->requested_physical || mapping->requested_size ||
                mapping->guest_pointer || mapping->mapped_pages ||
                mapping->reference_count || mapping->grant_index)
                failed = 1;
            continue;
        }
        if (mapping->state != LINUX_MMIO_MAPPING_ACTIVE &&
            mapping->state != LINUX_MMIO_MAPPING_REVOKE_PENDING) {
            failed = 1;
            continue;
        }
        if (mapping->grant_index >= runner->mmio_grant_count) {
            failed = 1;
            continue;
        }
        grant = &runner->mmio_grants[mapping->grant_index];
        if (!linux_mmio_grant_valid(grant)) {
            failed = 1;
            continue;
        }
        grant_bytes = (uint64_t)grant->pages *
                      DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
        grant_end = grant->physical_base + grant_bytes;
        if (!mapping->requested_size || !mapping->mapped_pages ||
            mapping->mapped_pages > grant->pages ||
            mapping->requested_physical < grant->physical_base ||
            mapping->requested_physical > UINT64_MAX -
                mapping->requested_size ||
            mapping->requested_physical + mapping->requested_size > grant_end) {
            failed = 1;
            continue;
        }
        grant_pages_used[mapping->grant_index] += mapping->mapped_pages;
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
                SYS_MMIO_UNMAP, grant->cap_handle,
                linux_mmio_host_slot_base(i)) != 0) {
            failed = 1;
            continue;
        }
        *mapping = (driver_compat_linux_mmio_mapping_t){0};
    }
    for (uint32_t i = 0U; i < runner->mmio_grant_count; ++i)
        if (grant_pages_used[i] > runner->mmio_grants[i].pages)
            failed = 1;
    return failed ? -1 : 0;
}

int driver_compat_linux_shim_cleanup_pci(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    int cleanup_failed = 0;
    if (!binding_valid(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)) ||
        runner->pci_layout_version !=
            binding->profile->kernel_pci_layout.version ||
        runner->pci_dispatch_depth > 8U ||
        runner->pci_callback_active > 1U ||
        runner->pci_driver_registered > 1U ||
        runner->pci_device_bound > 1U ||
        runner->pci_memory_decode_enabled > 1U ||
        runner->pci_resource_reserved ||
        (runner->pci_requested_bars & ~LINUX_PCI_BAR_MASK) ||
        ((runner->pci_requested_bars != 0U) !=
         (runner->pci_resource_guest_device != 0U)) ||
        (runner->pci_resource_guest_device &&
         !guest_span_ok(instance, runner->pci_resource_guest_device,
                        1U, 0)))
        return -1;

    if (runner->pci_driver_registered || runner->pci_device_bound ||
        runner->pci_callback_active || runner->pci_dispatch_depth ||
        runner->active_binding)
        cleanup_failed = 1;

#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    if (!runner->pci_enable_references &&
        !runner->pci_memory_decode_enabled && !runner->pci_guest_device &&
        !runner->pci_requested_bars && !runner->pci_resource_guest_device)
        return cleanup_failed ? -1 : 0;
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
    return cleanup_failed ? -1 : 0;
#else
    return cleanup_failed || runner->pci_enable_references ||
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
    module->image_info = image_info;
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

int driver_compat_linux_shim_take_work(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t *work_address_out,
    uint32_t *callback_entry_out) {
    driver_compat_linux_runner_context_t *runner;
    uint32_t selected = UINT32_MAX;
    uint64_t oldest_sequence = UINT64_MAX;
    uint64_t callback_entry = 0;
    if (!binding_valid(binding) || !instance || !work_address_out ||
        !callback_entry_out ||
        !(runner = runner_context_from(binding->driver_context)) ||
        !linux_workqueue_profile_valid(runner) ||
        runner->active_work_address != 0U ||
        instance->state != DRIVER_COMPAT_X64_HALTED)
        return -1;
    *work_address_out = 0;
    *callback_entry_out = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i) {
        const driver_compat_linux_work_item_t *item =
            &runner->work_items[i];
        if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING &&
            item->sequence < oldest_sequence) {
            selected = i;
            oldest_sequence = item->sequence;
        }
    }
    if (selected == UINT32_MAX) return 0;
    driver_compat_linux_work_item_t *item = &runner->work_items[selected];
    if (!item->guest_work_address ||
        !guest_span_ok(instance, item->guest_work_address,
                       runner->work_struct_size, 1) ||
        runner->work_struct_func_offset >
            UINT64_MAX - item->guest_work_address ||
        driver_compat_x64_guest_copy_from(
            instance,
            item->guest_work_address + runner->work_struct_func_offset,
            &callback_entry, sizeof(callback_entry)) != 0 ||
        callback_entry != item->callback_entry ||
        callback_entry > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(instance, callback_entry) ||
        (instance->hostcall_count &&
         callback_entry >= instance->hostcall_thunk_start) ||
        (item->queue_index != UINT32_MAX &&
         (item->queue_index >= DRIVER_COMPAT_LINUX_WORKQUEUE_MAX ||
          runner->workqueues[item->queue_index].active != 1U)))
        return -1;
    if (linux_work_struct_pending_update(
            runner, instance, item->guest_work_address, 1U, 0U) != 0)
        return -1;
    item->state = DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING;
    runner->active_work_address = item->guest_work_address;
    *work_address_out = item->guest_work_address;
    *callback_entry_out = item->callback_entry;
    return 1;
}

int driver_compat_linux_shim_complete_work(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t work_address) {
    driver_compat_linux_runner_context_t *runner;
    uint32_t item_index;
    if (!binding_valid(binding) || !instance || !work_address ||
        !(runner = runner_context_from(binding->driver_context)) ||
        runner->active_work_address != work_address ||
        (instance->state != DRIVER_COMPAT_X64_HALTED &&
         instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL) ||
        (item_index = linux_work_item_find(runner, work_address)) ==
            UINT32_MAX)
        return -1;
    driver_compat_linux_work_item_t *item = &runner->work_items[item_index];
    if (item->state != DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING ||
        item->rerun > 1U)
        return -1;
    if (item->rerun) {
        if (item->rerun_queue_index != UINT32_MAX &&
            (item->rerun_queue_index >=
                 DRIVER_COMPAT_LINUX_WORKQUEUE_MAX ||
             runner->workqueues[item->rerun_queue_index].active != 1U) ||
            linux_work_struct_pending_update(
                runner, instance, work_address, 1U, 1U) != 0)
            return -1;
    }
    /* A callback may free its containing work object before returning. */
    runner->active_work_address = 0U;
    if (item->rerun) {
        item->callback_entry = item->rerun_callback_entry;
        item->queue_index = item->rerun_queue_index;
        item->rerun = 0U;
        item->rerun_callback_entry = 0U;
        item->rerun_queue_index = 0U;
        item->state = DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING;
        return 0;
    }
    runner->work_items[item_index] =
        (driver_compat_linux_work_item_t){0};
    return 0;
}

int driver_compat_linux_shim_workqueues_quiescent(
    const driver_compat_linux_shim_binding_t *binding) {
    const driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) ||
        !(runner = (const driver_compat_linux_runner_context_t *)
              binding->driver_context) ||
        runner->active_work_address != 0U)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORKQUEUE_MAX; ++i)
        if (runner->workqueues[i].active != 0U ||
            runner->workqueues[i].guest_handle != 0U)
            return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i)
        if (runner->work_items[i].state !=
            DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE)
            return 0;
    return 1;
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
