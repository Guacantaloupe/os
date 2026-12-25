#include "driver_compat_linux_shims.h"
#include "driver_compat_linux_group.h"
#include "driver_compat_linux_weak_absence.h"
#include "driver_compat_sha256.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "../include/abi/netdev.h"
#include "../include/abi/syscall.h"

_Static_assert(DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX == CAP_HANDLE_LIMIT,
               "Linux DMA slots must track the capability-table limit");

static driver_compat_linux_runner_context_t *runner_context_from(
    void *context);
static int linux_x64_canonical_address(uint64_t address);
static int module_range_overlaps(const void *left, uint64_t left_size,
                                 const void *right, uint64_t right_size);

static const driver_compat_elf64_hostcall_dependency_t linux_hostcall_dependencies[] = {
    { DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_FIND_CONTINUOUS,
      DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_LINEAR_DATA },
};

static int linux_bytes_equal(const uint8_t *a, const uint8_t *b,
                             uint32_t length) {
    if (!a || !b) return 0;
    for (uint32_t i = 0U; i < length; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}
static int binding_valid(
    const driver_compat_linux_shim_binding_t *binding);
static int linux_pci_layout_valid(
    const driver_compat_linux_pci_layout_t *layout);
static int linux_skb_profile_valid(
    const driver_compat_linux_runner_context_t *runner);
static int linux_guest_read_u64(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint64_t *value_out);
static int namespace_name_valid(const char *name, uint32_t length);
static const driver_compat_linux_kernel_symbol_crc_t *profile_find_symbol(
    const driver_compat_linux_shim_profile_t *profile,
    const char *name, uint32_t name_length);
static int resolve_kernel_data_import(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *slot_out, uint64_t *value_out);
static int export_table_has_name(
    const driver_compat_linux_shim_binding_t *binding,
    const char *name, uint32_t name_length);
static int invoke_shim(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value);
static int shim_queue_work_on(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value);
static int shim_cancel_work_sync(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value);
static int linux_skb_allocation_table_valid(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest);
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
static int linux_pci_device_pointer_valid(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t pdev);
#endif
#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
static void linux_dma_sync_barrier(void);
#endif

#define SHIM_COPY_CHUNK 256U
#define LINUX_WORK_CALLBACK_STACK_SIZE (64U * 1024U)
#define LINUX_WORK_CALLBACK_FUEL (1ULL << 24)
#define LINUX_WORK_CALLBACK_MAX_TICKS (1U * KERNEL_CLOCK_TICK_HZ)
#define LINUX_WORK_FLUSH_MAX_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#define LINUX_PCI_CALLBACK_MAX_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
/* Host DBT fixtures cap the ordinary data image at 64 KiB. Keep the exact
 * production profile checks while mapping this shadow into the fixture. */
#define LINUX_E1000_BH_ENABLE_CALLSITE UINT64_C(0x299)
#define LINUX_E1000_PCPU_HOT_OFFSET UINT64_C(0x100)
#else
#define LINUX_E1000_BH_ENABLE_CALLSITE UINT64_C(0x7299)
#define LINUX_E1000_PCPU_HOT_OFFSET UINT64_C(0x34340)
#define LINUX_E1000_COND_RESCHED_SITE_1 UINT64_C(0x9d71)
#define LINUX_E1000_COND_RESCHED_SITE_2 UINT64_C(0xa202)
#define LINUX_E1000_COND_RESCHED_SITE_3 UINT64_C(0xa46b)
#endif
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
#define LINUX_E1000_COND_RESCHED_SITE_1 UINT64_C(0x100)
#define LINUX_E1000_COND_RESCHED_SITE_2 UINT64_C(0x110)
#define LINUX_E1000_COND_RESCHED_SITE_3 UINT64_C(0x120)
#endif

static uint64_t linux_callback_deadline_after_ticks(uint64_t interval_ticks) {
    uint64_t now = syscall1(SYS_CLOCK_TICKS, 0U);
    return now > UINT64_MAX - interval_ticks
        ? UINT64_MAX
        : now + interval_ticks;
}

#define LINUX_TARGET_INITIAL_JIFFIES UINT64_C(4294667296)

static uint64_t linux_target_jiffies_from_os_ticks(
    const driver_compat_linux_runner_context_t *runner, uint64_t ticks) {
    uint64_t hz = runner ? runner->kernel_hz : 0U;
    if (!hz) return 0U;
    /* Preserve Linux's target boot epoch, then advance at target HZ. Unsigned
     * arithmetic intentionally follows jiffies wrap semantics. */
    return LINUX_TARGET_INITIAL_JIFFIES +
        (ticks / KERNEL_CLOCK_TICK_HZ) * hz +
        ((ticks % KERNEL_CLOCK_TICK_HZ) * hz) /
            KERNEL_CLOCK_TICK_HZ;
}

static uint64_t linux_timer_read_ticks(void) {
#ifdef DRIVER_COMPAT_LINUX_TIMER_TEST
    extern uint64_t driver_compat_linux_test_timer_ticks(void);
    return driver_compat_linux_test_timer_ticks();
#else
    return syscall1(SYS_CLOCK_TICKS, 0U);
#endif
}

static int guest_span_ok(const driver_compat_x64_instance_t *guest,
                         uint64_t address, uint64_t length,
                         int write_access);

static int linux_zero_guest_range(
    const driver_compat_x64_instance_t *guest,
    uint64_t address, uint64_t length) {
    const uint8_t zeroes[256] = {0};
    if (!guest) return -1;
    for (uint64_t offset = 0U; offset < length;) {
        uint32_t part = (uint32_t)(length - offset);
        if (part > sizeof(zeroes)) part = sizeof(zeroes);
        if (!guest_span_ok(guest, address + offset, part, 1U) ||
            driver_compat_x64_guest_copy_to(
                guest, address + offset, zeroes, part) != 0)
            return -1;
        offset += part;
    }
    return 0;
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
#define LINUX_DMA_EXPORT_COUNT 33U
#else
#define LINUX_DMA_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define LINUX_BASE_EXPORT_COUNT 189U
#define LINUX_PCI_MMIO_EXPORT_COUNT 33U
#else
#define LINUX_BASE_EXPORT_COUNT 185U
#define LINUX_PCI_MMIO_EXPORT_COUNT 0U
#endif
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define LINUX_PCI_REGISTRATION_EXPORT_COUNT 6U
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
    (LINUX_BASE_EXPORT_COUNT + LINUX_SEMAPHORE_EXPORT_COUNT + \
     LINUX_SPINLOCK_EXPORT_COUNT + LINUX_RWLOCK_EXPORT_COUNT + \
     LINUX_DMA_EXPORT_COUNT + LINUX_PCI_MMIO_EXPORT_COUNT + \
     LINUX_PCI_REGISTRATION_EXPORT_COUNT + LINUX_PCI_IRQ_EXPORT_COUNT + \
     LINUX_FIRMWARE_EXPORT_COUNT)
#define LINUX_GFP_ZONE_MASK 0xFULL
#define LINUX_SHIM_SCAN_MAX (16U * 1024U * 1024U)
#define LINUX_UBUNTU_680031_VMALLOC_START UINT64_C(0xffffc90000000000)
#define LINUX_UBUNTU_680031_VMALLOC_SIZE (UINT64_C(32) << 40)
#define LINUX_UBUNTU_680031_VMALLOC_END \
    (LINUX_UBUNTU_680031_VMALLOC_START + \
     LINUX_UBUNTU_680031_VMALLOC_SIZE - 1U)
#define LINUX_PRINTK_FORMAT_MAX 256U
#define LINUX_PRINTK_OUTPUT_MAX 80U
#define LINUX_PRINTK_ARGUMENT_MAX 32U
#define LINUX_SLEEP_MAX_TICKS 6000U
_Static_assert(LINUX_SLEEP_MAX_TICKS == KERNEL_SLEEP_TICKS_MAX,
               "Linux shim sleep ceiling must match SYS_SLEEP_TICKS");
#define LINUX_UDELAY_MAX_US 10000U
#define LINUX_CONST_UDELAY_DENOMINATOR (UINT64_C(1) << 32)
#define LINUX_CONST_UDELAY_MAX_XLOOPS \
    (((uint64_t)LINUX_UDELAY_MAX_US * LINUX_CONST_UDELAY_DENOMINATOR) / \
     UINT64_C(1000000))
#define LINUX_TASK_UNINTERRUPTIBLE 0x00000002U
#define LINUX_USLEEP_TICK_US \
    (1000000U / KERNEL_CLOCK_TICK_HZ)
_Static_assert(KERNEL_CLOCK_TICK_HZ != 0U &&
                   KERNEL_CLOCK_TICK_HZ <= 1000U,
               "Linux msleep conversion requires at least 1 ms per tick");
_Static_assert(LINUX_USLEEP_TICK_US != 0U,
               "Linux usleep conversion requires a nonzero tick interval");
_Static_assert(LINUX_CONST_UDELAY_MAX_XLOOPS <=
                   UINT64_MAX / UINT64_C(1000000),
               "Linux __const_udelay conversion must not overflow");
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
#define LINUX_PAGE_DMA_NONE 0U
#define LINUX_PAGE_DMA_DEVICE 1U
#define LINUX_PAGE_DMA_CPU 2U
#define LINUX_DMA_OWNER_DEVICE 1U
#define LINUX_DMA_OWNER_CPU 2U
#define LINUX_DMA_OWNER_COHERENT 3U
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

static int weak_absence_contains(
    const driver_compat_linux_shim_binding_t *binding,
    const char *name, uint32_t name_length) {
    if (!binding || !binding->profile || !name || !name_length ||
        !binding->profile->weak_absent_symbol_count ||
        !binding->profile->weak_absent_symbols ||
        profile_find_symbol(binding->profile, name, name_length))
        return 0;
    return driver_compat_linux_weak_absence_contains(
        binding->profile->weak_absent_symbols,
        binding->profile->weak_absent_symbol_count, name, name_length);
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
    case DRIVER_COMPAT_LINUX_SHIM_CSUM_IPV6_MAGIC:
    case DRIVER_COMPAT_LINUX_SHIM_FIND_NEXT_BIT:
    case DRIVER_COMPAT_LINUX_SHIM_COMPILER_FAIL_STOP:
    case DRIVER_COMPAT_LINUX_SHIM_MSLEEP:
    case DRIVER_COMPAT_LINUX_SHIM_MSLEEP_INTERRUPTIBLE:
    case DRIVER_COMPAT_LINUX_SHIM_USLEEP_RANGE_STATE:
    case DRIVER_COMPAT_LINUX_SHIM_UDELAY:
    case DRIVER_COMPAT_LINUX_SHIM_CONST_UDELAY:
    case DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_LEGACY_U32_TO_LINK_MODE:
    case DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_LINK_MODE_TO_LEGACY_U32:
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
    /* Linear images keep code and read-only data in a protected prefix.
     * Mapped images describe each module section independently in the DBT's
     * memory_regions table, so applying the linear prefix here would also
     * reject writes to writable .data/.bss sections. */
    if (!guest->mapped_memory_layout) {
        readonly_end = (uint64_t)guest->code_size +
                       guest->readonly_data_size;
        if (write_access && length && address < readonly_end) return 0;
    }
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

static int linux_kmalloc_allocate(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t size,
    uint64_t *address) {
    if (runner->shared_heap)
        return driver_compat_x64_shared_heap_alloc(
            runner->shared_heap, guest, size, 16U, address);
    return driver_compat_x64_guest_heap_alloc_alias(
        guest, size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        address);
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
    /* Plain kmalloc does not inspect sk_buff or net_device layouts. */
    if (size > (1U << 20) ||
        (gfp_flags != UINT64_C(0x920) &&
         gfp_flags != UINT64_C(0xcc0) &&
         gfp_flags != UINT64_C(0xdc0)))
        return -1;
    if (size == 0) {
        *return_value = DRIVER_COMPAT_X64_ZERO_SIZE_PTR;
        return 0;
    }
    /* DMA/high-memory allocation zones still require the DMA broker. */
    if (gfp_flags & LINUX_GFP_ZONE_MASK) {
        *return_value = 0;
        return 0;
    }
    allocation_result = linux_kmalloc_allocate(runner, guest, size, &address);
    if (allocation_result < 0) return -1;
    *return_value = allocation_result == 0 ? address : 0;
    return 0;
}

static int shim_kmalloc_trace(void *context, uint32_t shim_id,
                              const driver_compat_x64_instance_t *guest,
                              uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t token, flags, size, table_end, token_bytes, token_base;
    uint64_t table_base, table_value, table_bytes, cache_base;
    uint32_t type_bucket, bucket, expected_bucket;
    uint8_t marker[8];
    uint64_t address = 0U;
    int allocation_result;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->random_kmalloc_seed_ready ||
        runner->random_kmalloc_seed_reserved ||
        !linux_skb_profile_valid(runner) ||
        guest->readonly_data_size <
            DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES *
            DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS *
            (sizeof(uint64_t) +
             DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE))
        return -1;
    token = guest->gpr[DRIVER_COMPAT_X64_RDI];
    flags = guest->gpr[DRIVER_COMPAT_X64_RSI];
    size = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (size == 48U && (flags == UINT64_C(0x920) ||
                        flags == UINT64_C(0xdc0)))
        expected_bucket = 6U;
    else if (size == 512U && flags == UINT64_C(0x920))
        expected_bucket = 9U;
    else if (size == 2112U && flags == UINT64_C(0xdc0))
        expected_bucket = 12U;
    else
        return -1;
    cache_base = runner->guest_kmalloc_caches_address;
    table_bytes = (uint64_t)DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES *
                  DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS *
                  sizeof(uint64_t);
    token_bytes = (uint64_t)DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES *
                  DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS *
                  DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE;
    /* Use the loader-recorded slot address: kernel-data slots after
     * kmalloc_caches may follow it in read-only data, so the end of the
     * read-only region is not the end of this table. */
    if (!cache_base || cache_base > UINT32_MAX ||
        table_bytes > UINT32_MAX - cache_base ||
        token_bytes > UINT32_MAX - cache_base - table_bytes ||
        !guest_span_ok(guest, cache_base,
                       (uint32_t)(table_bytes + token_bytes), 0))
        return -1;
    table_base = cache_base;
    token_base = table_base + table_bytes;
    table_end = token_base + token_bytes;
    if (token < token_base || token >= table_end ||
        ((token - token_base) %
         DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE) != 0U)
        return -1;
    type_bucket = (uint32_t)((token - token_base) /
        DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE);
    bucket = type_bucket % DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS;
    if (type_bucket >= DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES *
                           DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS ||
        bucket != expected_bucket)
        return -1;
    if (driver_compat_x64_guest_copy_from(
            guest, table_base + (uint64_t)type_bucket * sizeof(uint64_t),
            &table_value, sizeof(table_value)) != 0 || table_value != token ||
        driver_compat_x64_guest_copy_from(guest, token, marker,
                                          sizeof(marker)) != 0 ||
        marker[0] != 0x4BU || marker[1] != 0x4DU ||
        marker[2] != 0x43U || marker[3] != 0x48U ||
        marker[4] != 0U || marker[5] != 0U ||
        marker[6] != 0U || marker[7] != 0U)
        return -1;
    allocation_result = linux_kmalloc_allocate(runner, guest, size, &address);
    if (allocation_result < 0) return -1;
    *return_value = allocation_result == 0 ? address : 0U;
    return 0;
}

static int linux_devm_table_valid(
    const driver_compat_linux_runner_context_t *runner) {
    uint32_t active = 0U;
    if (!runner || runner->devm_allocation_count >
                       DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX ||
        runner->devm_reserved)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_devm_allocation_t *allocation =
            &runner->devm_allocations[i];
        if (!allocation->active) {
            if (allocation->device_address || allocation->guest_address ||
                allocation->size || allocation->reserved)
                return 0;
            continue;
        }
        if (allocation->active != 1U || !allocation->device_address ||
            !allocation->guest_address ||
            allocation->guest_address == DRIVER_COMPAT_X64_ZERO_SIZE_PTR ||
            !allocation->size || allocation->reserved)
            return 0;
        active++;
        for (uint32_t j = 0; j < i; ++j)
            if (runner->devm_allocations[j].active == 1U &&
                (runner->devm_allocations[j].guest_address ==
                     allocation->guest_address ||
                 (runner->devm_allocations[j].device_address ==
                      allocation->device_address &&
                  runner->devm_allocations[j].guest_address ==
                      allocation->guest_address)))
                return 0;
    }
    return active == runner->devm_allocation_count;
}

static int linux_devm_expected_device(
    const driver_compat_linux_runner_context_t *runner,
    uint64_t *device_address_out) {
    const driver_compat_linux_shim_binding_t *binding;
    const driver_compat_linux_pci_layout_t *layout;
    uint64_t pdev;
    if (!runner || !device_address_out ||
        !(binding = runner->active_binding) ||
        !binding_valid(binding) || binding->driver_context != runner ||
        !runner->pci_driver_registered ||
        runner->pci_synthetic_device == 0U)
        return -1;
    layout = &binding->profile->kernel_pci_layout;
    if (layout->version != 1U) return -1;
    pdev = runner->pci_synthetic_device;
    if (pdev > UINT64_MAX - layout->pci_dev.dev) return -1;
    *device_address_out = pdev + layout->pci_dev.dev;
    return *device_address_out ? 0 : -1;
}

static int linux_devm_release_device(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t device_address,
    int all_devices) {
    int quiescent;
    if (!runner || !guest || !linux_devm_table_valid(runner) ||
        (!all_devices && !device_address))
        return -1;
    quiescent = guest->state == DRIVER_COMPAT_X64_HALTED;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX; ++i) {
        driver_compat_linux_devm_allocation_t *allocation =
            &runner->devm_allocations[i];
        if (allocation->active != 1U ||
            (!all_devices && allocation->device_address != device_address))
            continue;
        int result = quiescent
            ? driver_compat_x64_guest_heap_free_alias_quiescent(
                  guest, allocation->guest_address)
            : driver_compat_x64_guest_heap_free_alias(
                  guest, allocation->guest_address);
        if (result != 0 || runner->devm_allocation_count == 0U) return -1;
        *allocation = (driver_compat_linux_devm_allocation_t){0};
        runner->devm_allocation_count--;
    }
    return linux_devm_table_valid(runner) ? 0 : -1;
}

static int shim_devm_kmalloc_common(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t device_address, uint64_t size, uint64_t gfp_flags,
    uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t expected_device = 0U;
    uint64_t address = 0U;
    uint32_t slot = UINT32_MAX;
    int allocation_result;
    if (!runner || !guest || !return_value ||
        !linux_devm_table_valid(runner) ||
        linux_devm_expected_device(runner, &expected_device) != 0 ||
        device_address != expected_device ||
        !runner->guest_page_offset_base) {
        return -1;
    }
    if (!size) {
        *return_value = DRIVER_COMPAT_X64_ZERO_SIZE_PTR;
        return 0;
    }
    /* DMA zones require the DMA broker and must never silently become
     * ordinary CPU heap memory. */
    if (gfp_flags & LINUX_GFP_ZONE_MASK) {
        *return_value = 0U;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX; ++i) {
        if (runner->devm_allocations[i].active == 0U) {
            slot = i;
            break;
        }
        if (runner->devm_allocations[i].active != 1U) return -1;
    }
    if (slot == UINT32_MAX ||
        runner->devm_allocation_count ==
            DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX) {
        *return_value = 0U;
        return 0;
    }
    allocation_result = driver_compat_x64_guest_heap_alloc_alias(
        guest, size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &address);
    if (allocation_result < 0) return -1;
    if (allocation_result > 0) {
        *return_value = 0U;
        return 0;
    }
    runner->devm_allocations[slot] =
        (driver_compat_linux_devm_allocation_t){
            .device_address = device_address,
            .guest_address = address,
            .size = size,
            .active = 1U,
        };
    runner->devm_allocation_count++;
    *return_value = address;
    return 0;
}

static int shim_devm_kmalloc(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest) return -1;
    return shim_devm_kmalloc_common(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        guest->gpr[DRIVER_COMPAT_X64_RSI],
        guest->gpr[DRIVER_COMPAT_X64_RDX], return_value);
}

static int shim_devm_kmalloc_array(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t count, element_size;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    count = guest->gpr[DRIVER_COMPAT_X64_RSI];
    element_size = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (count && element_size > UINT64_MAX / count) {
        *return_value = 0U;
        return 0;
    }
    return shim_devm_kmalloc_common(
        context, guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
        count * element_size, guest->gpr[DRIVER_COMPAT_X64_RCX],
        return_value);
}

static int shim_devm_kfree(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t expected_device = 0U;
    uint64_t device_address, guest_address;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_devm_table_valid(runner) ||
        linux_devm_expected_device(runner, &expected_device) != 0)
        return -1;
    device_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    guest_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (device_address != expected_device) return -1;
    if (guest_address == DRIVER_COMPAT_X64_ZERO_SIZE_PTR) {
        *return_value = 0U;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX; ++i) {
        driver_compat_linux_devm_allocation_t *allocation =
            &runner->devm_allocations[i];
        if (allocation->active != 1U ||
            allocation->guest_address != guest_address)
            continue;
        if (allocation->device_address != device_address ||
            runner->devm_allocation_count == 0U ||
            driver_compat_x64_guest_heap_free_alias(
                guest, guest_address) != 0)
            return -1;
        *allocation = (driver_compat_linux_devm_allocation_t){0};
        runner->devm_allocation_count--;
        *return_value = 0U;
        return linux_devm_table_valid(runner) ? 0 : -1;
    }
    return -1;
}

static int linux_page_frag_profile_valid(
    const driver_compat_linux_runner_context_t *runner);
static int linux_page_frag_table_valid(
    const driver_compat_linux_runner_context_t *runner);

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

static int linux_page_allocation_is_pinned(
    const driver_compat_linux_runner_context_t *runner, uint32_t slot) {
    if (!runner || slot >= DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX) return 1;
    const driver_compat_linux_page_allocation_t *page =
        &runner->page_allocations[slot];
    if ((page->dma_state != LINUX_PAGE_DMA_NONE &&
         page->dma_state != LINUX_PAGE_DMA_CPU) || page->skb_frag_refs)
        return 1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i)
        if (runner->page_frags[i].active == 1U &&
            runner->page_frags[i].page_allocation_slot == slot)
            return 1;
    return 0;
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
    if (slot == UINT32_MAX || linux_page_allocation_is_pinned(runner, slot) ||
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

/* Linux v6.8 __folio_put terminal path for the only pages in this profile:
 * tracked order-0 synthetic RAM with refcount already decremented to zero by
 * the guest. Refuse compound/device pages and retain DMA/fragment pins. */
static int shim_folio_put(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t page_handle;
    uint32_t slot;
    uint64_t flags;
    int32_t mapcount, refcount;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_page_descriptor_layout_ready(runner))
        return -1;
    page_handle = guest->gpr[DRIVER_COMPAT_X64_RDI];
    slot = linux_page_allocation_find_handle(runner, page_handle);
    if (slot == UINT32_MAX || runner->page_allocations[slot].order != 0U ||
        page_handle > UINT64_MAX - runner->guest_struct_page_refcount_offset ||
        driver_compat_x64_guest_copy_from(
            guest, page_handle + runner->guest_struct_page_refcount_offset,
            &refcount, sizeof(refcount)) != 0 || refcount != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, page_handle + runner->guest_struct_page_flags_offset,
            &flags, sizeof(flags)) != 0 || flags != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, page_handle + runner->guest_struct_page_mapcount_offset,
            &mapcount, sizeof(mapcount)) != 0 || mapcount != -1)
        return -1;
    return shim_free_pages_common(
        context, guest, runner->page_allocations[slot].guest_address,
        0U, 1, return_value);
}

static int shim_netdev_alloc_frag_align(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t page_handle = 0U;
    uint64_t saved_rdi, saved_rsi;
    driver_compat_x64_instance_t *mutable_guest;
    uint32_t page_slot;
    int result;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_page_frag_profile_valid(runner))
        return -1;
    *return_value = 0U;
    /* Exact e1000 RX allocation only: ALIGN(1522 + 127, 64) + 320 = 1920. */
    if (guest->gpr[DRIVER_COMPAT_X64_RDI] != 1920U ||
        guest->gpr[DRIVER_COMPAT_X64_RSI] != UINT32_MAX)
        return -1;
    mutable_guest = (driver_compat_x64_instance_t *)(uintptr_t)guest;
    saved_rdi = mutable_guest->gpr[DRIVER_COMPAT_X64_RDI];
    saved_rsi = mutable_guest->gpr[DRIVER_COMPAT_X64_RSI];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = 0x20U; /* GFP_ATOMIC */
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = 0U;
    result = shim_alloc_pages(context, DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES,
                              mutable_guest, &page_handle);
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = saved_rdi;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved_rsi;
    if (result != 0 || !page_handle) return result;
    page_slot = linux_page_allocation_find_handle(runner, page_handle);
    if (page_slot == UINT32_MAX ||
        driver_compat_linux_page_frag_record_create(
            runner, runner->page_allocations[page_slot].guest_address,
            page_handle, 1920U, page_slot) != 0) {
        mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = page_handle;
        mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = 0U;
        if (shim_free_pages_struct(
                context, DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT,
                mutable_guest, &page_handle) != 0) {
            mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = saved_rdi;
            mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved_rsi;
            return -1;
        }
        mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = saved_rdi;
        mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved_rsi;
        return -1;
    }
    *return_value = runner->page_allocations[page_slot].guest_address;
    return 0;
}

static int shim_page_frag_free(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t address;
    uint32_t slot = UINT32_MAX;
    uint64_t page_handle;
    driver_compat_x64_instance_t *mutable_guest;
    uint64_t saved_rdi, saved_rsi;
    int result;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_page_frag_profile_valid(runner))
        return -1;
    *return_value = 0U;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (frag->active != 1U ||
            (address != frag->base_address && address != frag->base_address + 64U))
            continue;
        if ((frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED &&
             frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_CPU_OWNED &&
             frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED) ||
            frag->reference_count !=
                (frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED ? 0U : 1U) ||
            frag->dma_address ||
            frag->skb_allocation_slot != UINT32_MAX)
            return -1;
        slot = i;
        break;
    }
    if (slot == UINT32_MAX || !linux_page_frag_table_valid(runner)) return -1;
    page_handle = runner->page_frags[slot].page_handle;
    if (driver_compat_linux_page_frag_record_destroy(
            runner, runner->page_frags[slot].base_address) != 0)
        return -1;
    mutable_guest = (driver_compat_x64_instance_t *)(uintptr_t)guest;
    saved_rdi = mutable_guest->gpr[DRIVER_COMPAT_X64_RDI];
    saved_rsi = mutable_guest->gpr[DRIVER_COMPAT_X64_RSI];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = page_handle;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = 0U;
    result = shim_free_pages_struct(
        context, DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT,
        mutable_guest, return_value);
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = saved_rdi;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved_rsi;
    if (result != 0) {
        /* A failed backing release poisons the owner; never report it freed. */
        runner->page_frags[slot].active = 2U;
        return -1;
    }
    return 0;
}

static int shim_kfree(void *context, uint32_t shim_id,
                      const driver_compat_x64_instance_t *guest,
                      uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t address = guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_devm_table_valid(runner))
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX; ++i)
        if (runner->devm_allocations[i].active == 1U &&
            runner->devm_allocations[i].guest_address == address)
            return -1;
    if (runner->shared_heap &&
        driver_compat_x64_shared_heap_contains(runner->shared_heap, address)) {
        if (driver_compat_x64_shared_heap_free(
                runner->shared_heap, guest, address) != 0)
            return -1;
        *return_value = 0U;
        return 0;
    }
    if ((address > UINT32_MAX &&
         linux_page_allocation_find(
             runner, address) != UINT32_MAX) ||
        driver_compat_x64_guest_heap_free_alias(
            guest, address) != 0)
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
    allocation_result = linux_kmalloc_allocate(runner, guest, size, &address);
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
    uint64_t scan_limit;

    if (!guest || !length_out) return -1;
    *length_out = 0;
    if (!requested) return require_terminator ? -1 : 0;
    if (!address) return -1;
    /* Addresses may name either the low guest offsets or a direct-map alias
     * installed for a guest heap object. guest_span_ok() validates both. */
    scan_limit = requested;
    if (scan_limit > LINUX_SHIM_SCAN_MAX)
        scan_limit = LINUX_SHIM_SCAN_MAX;

    for (uint64_t offset = 0; offset < scan_limit;) {
        uint32_t chunk = (uint32_t)(scan_limit - offset);
        if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
        /* A string may end near the end of one protected section. Do not
         * require a fixed 256-byte window that would cross into the next
         * section; shrink only the tail read at a section boundary. */
        while (chunk && !guest_span_ok(guest, address + offset, chunk, 0))
            chunk >>= 1;
        if (!chunk ||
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

    if (require_terminator || requested > scan_limit)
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
    uint64_t length;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value || !guest->guest_memory_size) return -1;
    uint64_t address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (shim_guest_string_length(
            guest, address, LINUX_SHIM_SCAN_MAX, 1, &length) != 0)
        return -1;
    *return_value = length;
    return 0;
}

static int shim_kstrdup(void *context, uint32_t shim_id,
                        const driver_compat_x64_instance_t *guest,
                        uint64_t *return_value) {
    uint64_t source;
    uint64_t length;
    uint64_t address = 0;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    source = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!source) return -1;
    if (shim_guest_string_length(
            guest, source, DRIVER_COMPAT_X64_HEAP_SIZE, 1, &length) != 0)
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
        uint64_t chunk64 = limit - offset;
        if (chunk64 > sizeof(left_scratch)) chunk64 = sizeof(left_scratch);
        uint32_t chunk = (uint32_t)chunk64;
        /* Both strings may end near the end of a protected section. Use the
         * largest readable window for both rather than rejecting a valid
         * comparison just because a fixed window would cross a section end. */
        while (chunk &&
               (!guest_span_ok(guest, left + offset, chunk, 0) ||
                !guest_span_ok(guest, right + offset, chunk, 0)))
            chunk >>= 1;
        if (!chunk ||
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
    uint64_t limit;
    uint64_t last_match = 0;

    if (!guest || !result_out || !address)
        return -1;
    limit = LINUX_SHIM_SCAN_MAX;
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

/* Linux csum_ipv6_magic() adds the IPv6 pseudo-header to an existing
 * architecture-native partial checksum and returns the folded one's
 * complement. The x86-64 guest checksum accumulator sums little-endian 16-bit
 * words, while the pseudo-header fields are encoded in network byte order. */
static uint64_t linux_checksum_add_bytes(uint64_t sum,
                                        const uint8_t *bytes,
                                        uint32_t length) {
    for (uint32_t i = 0; i + 1U < length; i += 2U)
        sum += (uint16_t)bytes[i] | ((uint16_t)bytes[i + 1U] << 8);
    if (length & 1U) sum += bytes[length - 1U];
    return sum;
}

static int shim_csum_ipv6_magic(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint8_t source[16], destination[16];
    uint8_t pseudo_header_tail[8];
    uint64_t source_address, destination_address, sum;
    uint32_t length;
    uint8_t protocol;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    source_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    destination_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    protocol = (uint8_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    sum = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    if (!source_address || !destination_address ||
        !guest_span_ok(guest, source_address, sizeof(source), 0) ||
        !guest_span_ok(guest, destination_address,
                       sizeof(destination), 0) ||
        driver_compat_x64_guest_copy_from(
            guest, source_address, source, sizeof(source)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, destination_address, destination,
            sizeof(destination)) != 0)
        return -1;
    sum = linux_checksum_add_bytes(sum, source, sizeof(source));
    sum = linux_checksum_add_bytes(sum, destination, sizeof(destination));
    /* Pseudo-header tail is { length:be32, zero[3], next_header }. */
    pseudo_header_tail[0] = (uint8_t)(length >> 24);
    pseudo_header_tail[1] = (uint8_t)(length >> 16);
    pseudo_header_tail[2] = (uint8_t)(length >> 8);
    pseudo_header_tail[3] = (uint8_t)length;
    pseudo_header_tail[4] = 0U;
    pseudo_header_tail[5] = 0U;
    pseudo_header_tail[6] = 0U;
    pseudo_header_tail[7] = protocol;
    sum = linux_checksum_add_bytes(
        sum, pseudo_header_tail, sizeof(pseudo_header_tail));
    sum = (sum & 0xFFFFU) + (sum >> 16);
    sum = (sum & 0xFFFFU) + (sum >> 16);
    *return_value = (uint16_t)~sum;
    return 0;
}

/* Linux x86-64 uses 64-bit unsigned-long bitmap words. Search only the
 * profile-independent guest memory supplied by the caller; reject scans that
 * exceed the runner's explicit 16 MiB bitmap bound. */
static int shim_find_next_bit(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t bitmap_address, bit_count, start, word_count, byte_count;
    uint64_t first_word, last_word;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    bitmap_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    bit_count = guest->gpr[DRIVER_COMPAT_X64_RSI];
    start = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (start >= bit_count) {
        *return_value = bit_count;
        return 0;
    }
    if (!bitmap_address || bit_count > UINT64_MAX - 63U) return -1;
    word_count = (bit_count + 63U) / 64U;
    if (word_count > (uint64_t)LINUX_SHIM_SCAN_MAX / sizeof(uint64_t))
        return -1;
    byte_count = word_count * sizeof(uint64_t);
    if (!guest_span_ok(guest, bitmap_address, byte_count, 0)) return -1;
    first_word = start / 64U;
    last_word = word_count - 1U;
    for (uint64_t index = first_word; index <= last_word; ++index) {
        uint8_t bytes[sizeof(uint64_t)];
        uint64_t word = 0U;
        uint64_t address = bitmap_address + index * sizeof(bytes);
        if (driver_compat_x64_guest_copy_from(
                guest, address, bytes, sizeof(bytes)) != 0)
            return -1;
        for (uint32_t byte = 0; byte < sizeof(bytes); ++byte)
            word |= (uint64_t)bytes[byte] << (byte * 8U);
        if (index == first_word)
            word &= UINT64_MAX << (start & 63U);
        if (index == last_word && (bit_count & 63U))
            word &= (UINT64_C(1) << (bit_count & 63U)) - 1U;
        if (word) {
            *return_value = index * 64U +
                            (uint32_t)__builtin_ctzll(word);
            return 0;
        }
    }
    *return_value = bit_count;
    return 0;
}

/* These helpers mirror Linux v6.8 net/ethtool/ioctl.c. The mask width is
 * accepted only from the immutable kernel profile produced from the pinned
 * compiled-UAPI layout probe; absent or malformed profile data fails closed. */
static uint32_t linux_ethtool_mask_bytes(uint32_t nbits) {
    return ((nbits + 63U) / 64U) * (uint32_t)sizeof(uint64_t);
}

static int shim_ethtool_convert_legacy_u32_to_link_mode(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint8_t word[sizeof(uint64_t)] = {0};
    uint64_t destination;
    uint32_t nbits, byte_count;
    uint32_t legacy;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        (nbits = runner->guest_ethtool_link_mode_mask_nbits) < 32U ||
        nbits > 4096U)
        return -1;
    destination = guest->gpr[DRIVER_COMPAT_X64_RDI];
    legacy = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    byte_count = linux_ethtool_mask_bytes(nbits);
    if (!destination || (destination & (sizeof(uint64_t) - 1U)) ||
        !guest_span_ok(guest, destination, byte_count, 1))
        return -1;
    /* linkmode_zero() clears the full BITS_TO_LONGS(nbits) range first. */
    for (uint32_t offset = 0; offset < byte_count; offset += sizeof(word)) {
        if (driver_compat_x64_guest_copy_to(
                guest, destination + offset, word, sizeof(word)) != 0)
            return -1;
    }
    for (uint32_t byte = 0; byte < sizeof(legacy); ++byte)
        word[byte] = (uint8_t)(legacy >> (byte * 8U));
    if (driver_compat_x64_guest_copy_to(
            guest, destination, word, sizeof(legacy)) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

static int shim_ethtool_convert_link_mode_to_legacy_u32(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint8_t low_word[sizeof(uint32_t)];
    uint8_t legacy_bytes[sizeof(uint32_t)];
    uint64_t source, destination;
    uint32_t nbits, byte_count, legacy;
    int has_high_bits = 0;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        (nbits = runner->guest_ethtool_link_mode_mask_nbits) < 32U ||
        nbits > 4096U)
        return -1;
    destination = guest->gpr[DRIVER_COMPAT_X64_RDI];
    source = guest->gpr[DRIVER_COMPAT_X64_RSI];
    byte_count = linux_ethtool_mask_bytes(nbits);
    if (!destination || !source || (destination & 3U) ||
        (source & (sizeof(uint64_t) - 1U)) ||
        !guest_span_ok(guest, destination, sizeof(legacy_bytes), 1) ||
        !guest_span_ok(guest, source, byte_count, 0) ||
        driver_compat_x64_guest_copy_from(
            guest, source, low_word, sizeof(low_word)) != 0)
        return -1;
    legacy = (uint32_t)low_word[0] |
             ((uint32_t)low_word[1] << 8U) |
             ((uint32_t)low_word[2] << 16U) |
             ((uint32_t)low_word[3] << 24U);
    for (uint32_t bit = 32U; bit < nbits; ++bit) {
        uint8_t byte;
        if (driver_compat_x64_guest_copy_from(
                guest, source + bit / 8U, &byte, sizeof(byte)) != 0)
            return -1;
        if (byte & (uint8_t)(1U << (bit & 7U))) {
            has_high_bits = 1;
            break;
        }
    }
    for (uint32_t index = 0; index < sizeof(legacy_bytes); ++index)
        legacy_bytes[index] = (uint8_t)(legacy >> (index * 8U));
    if (driver_compat_x64_guest_copy_to(
            guest, destination, legacy_bytes, sizeof(legacy_bytes)) != 0)
        return -1;
    /* Linux returns true iff find_next_bit(src, nbits, 32) == nbits. */
    *return_value = has_high_bits ? 0U : 1U;
    return 0;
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

/* The OS has no Linux-kernel log sink or netdev log-level policy yet. These
 * Linux APIs are diagnostics only: deliberately discard the variadic message
 * without dereferencing the device, format string, or arguments. */
static int shim_netdev_diagnostic_drop(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    return 0;
}

static int linux_skb_profile_valid(
    const driver_compat_linux_runner_context_t *runner);
static int linux_guest_read_u64(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint64_t *value);

static int shim_dynamic_netdev_dbg(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t descriptor, device, format, descriptor_format;
    uint64_t ignored_length;
    uint8_t flags;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner))
        return -1;
    descriptor = guest->gpr[DRIVER_COMPAT_X64_RDI];
    device = guest->gpr[DRIVER_COMPAT_X64_RSI];
    format = guest->gpr[DRIVER_COMPAT_X64_RDX];
    /* Ubuntu 6.8 _ddebug: four pointers, lineno/class_id, then flags at 35. */
    if (!guest_span_ok(guest, descriptor, 36U, 0U) ||
        linux_guest_read_u64(guest, descriptor + 24U,
                             &descriptor_format) != 0 ||
        descriptor_format != format || !format ||
        (device && !guest_span_ok(
            guest, device, runner->guest_skb_layout.net_device_size, 0U)) ||
        shim_guest_string_length(guest, format, 1024U, 1,
                                 &ignored_length) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, descriptor + 35U, &flags, sizeof(flags)) != 0 ||
        (flags & (uint8_t)~0x3FU))
        return -1;
    /* Dynamic debug disabled at the callsite means no output or vararg reads. */
    if ((flags & 1U) == 0U) {
        *return_value = 0U;
        return 0;
    }
    /* Enabled output needs the OS logging/printf adapter; fail closed. */
    return -1;
}

static int shim_is_vmalloc_addr(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t address;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        runner->guest_page_offset_base != UINT64_C(0xffff888000000000) ||
        runner->guest_vmemmap_base != UINT64_C(0xffffea0000000000) ||
        runner->guest_page_size != 4096U ||
        !linux_skb_profile_valid(runner))
        return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!address) {
        *return_value = 0U;
        return 0;
    }
    if (!linux_x64_canonical_address(address)) return -1;
    if (address >= LINUX_UBUNTU_680031_VMALLOC_START &&
        address <= LINUX_UBUNTU_680031_VMALLOC_END) {
        *return_value = 1U;
        return 0;
    }
    /* The exact Ubuntu 6.8.0-31 x86-64 four-level profile used by this runner
     * pins the direct map below the vmalloc window. The target package enables
     * dynamic layout, but this DBT profile deliberately models the measured
     * four-level base addresses used by its page_offset/vmemmap globals. */
    if (address >= runner->guest_page_offset_base &&
        address < LINUX_UBUNTU_680031_VMALLOC_START) {
        *return_value = 0U;
        return 0;
    }
    *return_value = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_page_allocation_t *page =
            &runner->page_allocations[i];
        if (page->active == 1U && address >= page->guest_page_handle &&
            address - page->guest_page_handle < runner->guest_struct_page_size)
            return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DEVM_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_devm_allocation_t *item =
            &runner->devm_allocations[i];
        if (item->active == 1U && address >= item->guest_address &&
            address - item->guest_address < item->size)
            return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX; ++i) {
        const driver_compat_linux_mmio_mapping_t *mapping =
            &runner->mmio_mappings[i];
        if (mapping->state == 1U && address >= mapping->guest_pointer &&
            address - mapping->guest_pointer < mapping->requested_size)
            return 0;
    }
    if (address >= runner->guest_vmemmap_base &&
        address < runner->guest_vmemmap_base +
            (uint64_t)DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX *
                runner->guest_struct_page_size)
        return 0;
    return -1;
}

static int shim_dev_err(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *mutable_guest;
    uint64_t dev, format, rsp, saved[7], ignored = 0U;
    int result;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner))
        return -1;
    dev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    format = guest->gpr[DRIVER_COMPAT_X64_RSI];
    rsp = guest->gpr[DRIVER_COMPAT_X64_RSP];
    if (!dev || !linux_x64_canonical_address(dev) ||
        !guest_span_ok(guest, dev, 1U, 0U) || !format ||
        shim_guest_string_length(guest, format, LINUX_PRINTK_FORMAT_MAX,
                                 1, &ignored) != 0 ||
        rsp > UINT64_MAX - 16U || !guest_span_ok(guest, rsp + 8U, 8U, 0U))
        return -1;
    /* _dev_err(dev, fmt, ...) has one additional fixed argument compared to
     * printk(fmt, ...). Shift the SysV vararg registers and advance the stack
     * view by one word; shim_printk performs bounded conversion and validates
     * every guest string/stack argument before writing only to SYS_DEBUG_LOG. */
    mutable_guest = (driver_compat_x64_instance_t *)(uintptr_t)guest;
    saved[0] = mutable_guest->gpr[DRIVER_COMPAT_X64_RDI];
    saved[1] = mutable_guest->gpr[DRIVER_COMPAT_X64_RSI];
    saved[2] = mutable_guest->gpr[DRIVER_COMPAT_X64_RDX];
    saved[3] = mutable_guest->gpr[DRIVER_COMPAT_X64_RCX];
    saved[4] = mutable_guest->gpr[DRIVER_COMPAT_X64_R8];
    saved[5] = mutable_guest->gpr[DRIVER_COMPAT_X64_R9];
    saved[6] = rsp;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = format;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved[2];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDX] = saved[3];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RCX] = saved[4];
    mutable_guest->gpr[DRIVER_COMPAT_X64_R8] = saved[5];
    mutable_guest->gpr[DRIVER_COMPAT_X64_R9] = 0U;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSP] = rsp + 8U;
    result = shim_printk(context, DRIVER_COMPAT_LINUX_SHIM_PRINTK,
                         mutable_guest, return_value);
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = saved[0];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved[1];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDX] = saved[2];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RCX] = saved[3];
    mutable_guest->gpr[DRIVER_COMPAT_X64_R8] = saved[4];
    mutable_guest->gpr[DRIVER_COMPAT_X64_R9] = saved[5];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSP] = saved[6];
    (void)shim_id;
    return result;
}

/* printk-style hexadecimal dumps have no kernel log destination in this
 * profile. Validate the ABI arguments and guest buffer bounds, then suppress
 * only the diagnostic output (no guest bytes or device state are changed). */
static int shim_print_hex_dump(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t level = guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint64_t prefix = guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : 0U;
    uint64_t prefix_type = guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0U;
    uint64_t rowsize = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t groupsize = guest ? guest->gpr[DRIVER_COMPAT_X64_R8] : 0U;
    uint64_t buffer = guest ? guest->gpr[DRIVER_COMPAT_X64_R9] : 0U;
    uint64_t rsp = guest ? guest->gpr[DRIVER_COMPAT_X64_RSP] : 0U;
    uint64_t length = 0U, ascii = 0U;
    uint64_t ignored;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value || rsp > UINT64_MAX - 24U ||
        !guest_span_ok(guest, rsp + 8U, 16U, 0U) ||
        driver_compat_x64_guest_copy_from(
            guest, rsp + 8U, &length, sizeof(length)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, rsp + 16U, &ascii, sizeof(ascii)) != 0 ||
        prefix_type > 2U ||
        (rowsize != 16U && rowsize != 32U) ||
        (groupsize != 1U && groupsize != 2U &&
         groupsize != 4U && groupsize != 8U) ||
        length > 4096U || ascii > 1U ||
        shim_guest_string_length(guest, level, 32U, 1, &ignored) != 0 ||
        shim_guest_string_length(guest, prefix, 128U, 1, &ignored) != 0 ||
        (length && (!buffer || !guest_span_ok(guest, buffer, length, 0U))))
        return -1;
    *return_value = 0U;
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

/* Stack protector, UBSAN, and fortify failure hooks must never return to the
 * corrupted or undefined guest operation. A rejected hostcall faults the
 * guest instance, which makes the runner clean up and stop this driver. */
static int shim_compiler_fail_stop(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    (void)guest;
    (void)return_value;
    return -1;
}

/* Sleep imports are available only through the native runner thread's
 * bounded kernel sleep syscall. With no signal delivery in this Linux
 * personality, msleep_interruptible completes normally and returns zero. */
static int shim_sleep_ticks_common(
    const driver_compat_x64_instance_t *guest, uint64_t milliseconds,
    uint64_t *return_value) {
    uint64_t ticks, ms_per_tick;
    if (!guest || !return_value ||
        milliseconds > (uint64_t)LINUX_SLEEP_MAX_TICKS * 1000U /
                           KERNEL_CLOCK_TICK_HZ)
        return -1;
    ms_per_tick = 1000U / KERNEL_CLOCK_TICK_HZ;
    ticks = milliseconds / ms_per_tick +
            ((milliseconds % ms_per_tick) != 0U);
    if (ticks > LINUX_SLEEP_MAX_TICKS ||
        syscall1(SYS_SLEEP_TICKS, ticks) != 0U)
        return -1;
    *return_value = 0U;
    return 0;
}

static int shim_msleep(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    return guest ? shim_sleep_ticks_common(
                       guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
                       return_value) : -1;
}

static int shim_msleep_interruptible(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    /* No signal model is exposed: after the full requested sleep, Linux's
     * remaining-time return is zero. Never report an interruption. */
    return shim_msleep(context, shim_id, guest, return_value);
}

/* At 100 Hz, only ranges containing an integer number of 10 ms ticks have a
 * representable sleep duration. Accept only TASK_UNINTERRUPTIBLE, the state
 * used by the pinned e1000 module; other task-state semantics are absent. */
static int shim_usleep_range_state(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t minimum_us, maximum_us, minimum_ticks, maximum_ticks;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value ||
        guest->gpr[DRIVER_COMPAT_X64_RDX] !=
            LINUX_TASK_UNINTERRUPTIBLE)
        return -1;
    minimum_us = guest->gpr[DRIVER_COMPAT_X64_RDI];
    maximum_us = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!minimum_us || maximum_us < minimum_us ||
        maximum_us > (uint64_t)LINUX_SLEEP_MAX_TICKS * LINUX_USLEEP_TICK_US)
        return -1;
    minimum_ticks = minimum_us / LINUX_USLEEP_TICK_US +
                    ((minimum_us % LINUX_USLEEP_TICK_US) != 0U);
    maximum_ticks = maximum_us / LINUX_USLEEP_TICK_US;
    if (!minimum_ticks || minimum_ticks > maximum_ticks ||
        maximum_ticks > LINUX_SLEEP_MAX_TICKS ||
        syscall1(SYS_SLEEP_TICKS, minimum_ticks) != 0U)
        return -1;
    *return_value = 0U;
    return 0;
}

/* Linux delay imports are busy waits. Keep each host stall inside the
 * kernel's 100-us limit and bound the total per import to 10 ms. */
static int linux_stall_us(uint64_t usecs) {
    if (usecs > LINUX_UDELAY_MAX_US) return -1;
    while (usecs) {
        uint64_t slice = usecs > KERNEL_CLOCK_STALL_MAX_US
            ? KERNEL_CLOCK_STALL_MAX_US : usecs;
        if (syscall1(SYS_CLOCK_STALL_US, slice) != 0U) return -1;
        usecs -= slice;
    }
    return 0;
}

static int shim_udelay(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    if (linux_stall_us(guest->gpr[DRIVER_COMPAT_X64_RDI]) != 0) return -1;
    *return_value = 0U;
    return 0;
}

/* Linux's fixed-point __const_udelay input represents xloops in 2^-32
 * microsecond units scaled by 1e6: ceil(xloops * 1,000,000 / 2^32) us.
 * Bound xloops before multiplication, then perform checked-width arithmetic. */
static int shim_const_udelay(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t xloops, numerator, usecs;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    xloops = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (xloops > LINUX_CONST_UDELAY_MAX_XLOOPS ||
        xloops > UINT64_MAX / UINT64_C(1000000))
        return -1;
    numerator = xloops * UINT64_C(1000000);
    usecs = numerator / LINUX_CONST_UDELAY_DENOMINATOR;
    if (numerator % LINUX_CONST_UDELAY_DENOMINATOR) usecs++;
    if (usecs > LINUX_UDELAY_MAX_US || linux_stall_us(usecs) != 0)
        return -1;
    *return_value = 0U;
    return 0;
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
    if (!mutex_guest_address_valid(guest, address)) return -1;
    driver_compat_linux_mutex_state_t *state =
        mutex_state_find(runner, address);
    if (state && state->locked) return -1;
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
    /* No waiter state is retained by this serialized guest executor. */
    *state = (driver_compat_linux_mutex_state_t){0};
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
        *state = (driver_compat_linux_spinlock_state_t){0};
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
    /* A busy guest word does not require a new bookkeeping slot. */
    if (lock_word) {
        if (!try_only) return -1;
        *return_value = 0;
        return 0;
    }
    state = spinlock_state_get(runner, guest, address, 1);
    if (!state) return -1;
    if (state->locked) {
        if (!try_only) return -1;
        /* A failed trylock leaves the caller's interrupt state unchanged. */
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
    if (rwlock_guest_word_read(guest, address, &lock_word) != 0)
        return -1;
    writer_bits = lock_word & LINUX_QRWLOCK_WRITER_MASK;
    reader_count = lock_word >> LINUX_QRWLOCK_READER_SHIFT;
    if ((writer_bits != 0U &&
         writer_bits != LINUX_QRWLOCK_WRITER_LOCKED &&
         writer_bits != LINUX_QRWLOCK_WRITER_WAITING) ||
        (writer_bits == LINUX_QRWLOCK_WRITER_LOCKED && reader_count))
        return -1;
    /* Failed trylocks do not need a bookkeeping slot. */
    if (is_try && (is_read ? writer_bits != 0U : lock_word != 0U)) {
        *return_value = 0;
        return 0;
    }
    state = rwlock_state_get(runner, guest, address, !is_unlock);
    if (!state) return -1;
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
        if (!lock_word) *state = (driver_compat_linux_rwlock_state_t){0};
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
    int prebound = !vector && irq->irq_prebound == 1U;
    uint64_t nonshared_flags = flags & ~LINUX_IRQF_SHARED;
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
        /* The kernel grants each IRQ line to one driver capability, so
         * IRQF_SHARED is accepted for the single registered handler as long
         * as the handler and non-null dev_id are present. */
        ((flags & LINUX_IRQF_SHARED) && (!handler || !dev_id)) ||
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
        if (prebound) {
            *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
            return 0;
        }
        int64_t endpoint = (int64_t)syscall0(SYS_EP_CREATE);
        if (endpoint < 0 || endpoint >= (int64_t)CAP_HANDLE_LIMIT) {
            *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
            return 0;
        }
        *endpoint_cap_handle = (int32_t)endpoint;
    }
    if (!prebound &&
        (int64_t)syscall2(SYS_IRQ_BIND, *irq_cap_handle,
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
    /* A process-context callback such as ndo_stop may call free_irq. Only
     * reject when this specific IRQ handler is actively executing. */
    if (!irq || irq_number > UINT32_MAX ||
        (irq->irq_dispatch_depth != 0U &&
         irq->irq_dispatch_number == (uint32_t)irq_number))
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
    if (registered_dev_id != dev_id)
        return -1;
    if (!(!vector && irq->irq_prebound == 1U) &&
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

static int linux_generation_owned(
    uint64_t owner, const driver_compat_x64_instance_t *guest) {
    return guest && guest->image_generation &&
           owner == guest->image_generation;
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

static int linux_delayed_work_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return linux_workqueue_profile_valid(runner) &&
           runner->kernel_hz == 1000U &&
           runner->workqueue_nr_cpus == 8192U &&
           runner->work_struct_size == 32U &&
           runner->work_struct_data_offset == 0U &&
           runner->work_struct_func_offset == 24U &&
           runner->delayed_work_size == 88U &&
           runner->delayed_work_work_offset == 0U &&
           runner->delayed_work_timer_offset == 32U &&
           runner->delayed_work_wq_offset == 72U &&
           runner->delayed_work_cpu_offset == 80U &&
           runner->timer_list_size == 40U &&
           runner->timer_list_entry_offset == 0U &&
           runner->timer_list_expires_offset == 16U &&
           runner->timer_list_function_offset == 24U &&
           runner->timer_list_flags_offset == 32U &&
           runner->hlist_node_size == 16U &&
           runner->hlist_node_next_offset == 0U &&
           runner->hlist_node_pprev_offset == sizeof(uint64_t) &&
           runner->delayed_work_reserved == 0U;
}

static int linux_skb_layout_is_empty(
    const driver_compat_linux_skb_layout_t *layout) {
    const uint32_t *values = (const uint32_t *)layout;
    if (!layout) return 0;
    for (uint32_t i = 0; i < sizeof(*layout) / sizeof(*values); ++i)
        if (values[i] != 0U) return 0;
    return 1;
}

static int linux_skb_layout_is_ubuntu_680031(
    const driver_compat_linux_skb_layout_t *layout) {
    return layout && layout->skb_size == 232U &&
        layout->skb_next_offset == 0U &&
        layout->skb_dev_offset == 16U &&
        layout->skb_sk_offset == 24U &&
        layout->skb_protocol_offset == 180U &&
        layout->skb_mac_header_offset == 186U &&
        layout->skb_pkt_type_offset == 128U &&
        layout->skb_len_offset == 112U &&
        layout->skb_data_len_offset == 116U &&
        layout->skb_truesize_offset == 216U &&
        layout->skb_tail_offset == 188U &&
        layout->skb_end_offset == 192U &&
        layout->skb_head_offset == 200U &&
        layout->skb_data_offset == 208U &&
        layout->skb_users_offset == 220U &&
        layout->skb_destructor_offset == 96U &&
        layout->skb_refdst_offset == 88U &&
        layout->skb_nfct_offset == 104U &&
        layout->skb_active_extensions_offset == 127U &&
        layout->skb_cloned_flags_offset == 126U &&
        layout->shared_info_size == 320U &&
        layout->shared_info_flags_offset == 0U &&
        layout->shared_info_nr_frags_offset == 2U &&
        layout->shared_info_frag_list_offset == 8U &&
        layout->shared_info_dataref_offset == 32U &&
        layout->shared_info_destructor_arg_offset == 40U &&
        layout->shared_info_frags_offset == 48U &&
        layout->skb_frag_size == 16U &&
        layout->skb_frag_page_offset == 0U &&
        layout->skb_frag_len_offset == 8U &&
        layout->skb_frag_offset_offset == 12U &&
        layout->max_skb_frags == 17U &&
        layout->skb_napi_id_offset == 160U &&
        layout->napi_size == 400U && layout->napi_dev_offset == 56U &&
        layout->net_device_size == 2512U &&
        layout->net_device_dev_offset == 1464U &&
        layout->net_device_phydev_offset == 2328U &&
        layout->net_device_dev_addr_offset == 1072U &&
        layout->net_device_dev_addr_shadow_offset == 2448U &&
        layout->net_device_dev_addrs_offset == 936U &&
        layout->net_device_broadcast_offset == 1104U &&
        layout->net_device_addr_len_offset == 853U &&
        layout->netdev_hw_addr_size == 104U &&
        layout->netdev_hw_addr_node_offset == 16U &&
        layout->netdev_hw_addr_list_offset == 0U &&
        layout->netdev_hw_addr_addr_offset == 40U &&
        layout->netdev_hw_addr_addr_size == 32U &&
        layout->netdev_hw_addr_type_offset == 72U &&
        layout->netdev_hw_addr_refcount_offset == 80U &&
        layout->netdev_hw_addr_list_size == 32U &&
        layout->netdev_hw_addr_list_count_offset == 16U &&
        layout->netdev_hw_addr_list_tree_offset == 24U &&
        layout->rb_node_size == 24U &&
        layout->rb_node_parent_color_offset == 0U &&
        layout->rb_node_right_offset == 8U &&
        layout->rb_node_left_offset == 16U &&
        layout->net_skb_pad == 64U &&
        layout->net_ip_align == 0U && layout->l1_cache_bytes == 64U;
}

static int linux_napi_layout_is_ubuntu_680031(
    const driver_compat_linux_napi_layout_t *layout);

static int linux_page_frag_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner && runner->guest_page_size == 4096U &&
        runner->guest_struct_page_size == 64U &&
        runner->guest_skb_layout.net_skb_pad == 64U &&
        runner->guest_skb_layout.net_ip_align == 0U &&
        runner->guest_skb_layout.l1_cache_bytes == 64U &&
        linux_skb_layout_is_ubuntu_680031(&runner->guest_skb_layout) &&
        linux_napi_layout_is_ubuntu_680031(&runner->guest_napi_layout);
}

static int linux_page_frag_table_valid(
    const driver_compat_linux_runner_context_t *runner) {
    uint32_t active = 0U;
    if (!runner || runner->page_frag_count >
            DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX || runner->page_frag_reserved)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        const driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (!frag->active) {
            if (frag->base_address || frag->page_handle || frag->dma_address ||
                frag->fragment_size || frag->dma_offset || frag->dma_size ||
                frag->dma_attrs || frag->dma_direction ||
                frag->reference_count || frag->state ||
                frag->page_allocation_slot || frag->skb_allocation_slot ||
                frag->reserved)
                return 0;
            continue;
        }
        if (frag->active != 1U || !frag->base_address || !frag->page_handle ||
            frag->fragment_size != 1920U ||
            frag->state < DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED ||
            frag->state > DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED ||
            (frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED &&
             frag->reference_count != 1U) ||
            (frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED &&
             (frag->reference_count != 0U || frag->dma_address ||
              frag->dma_offset || frag->dma_size || frag->dma_attrs ||
              frag->dma_direction ||
              frag->skb_allocation_slot != UINT32_MAX)) ||
            frag->page_allocation_slot >=
                DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX || frag->reserved ||
            runner->page_allocations[frag->page_allocation_slot].active != 1U ||
            runner->page_allocations[frag->page_allocation_slot].guest_address !=
                frag->base_address ||
            runner->page_allocations[frag->page_allocation_slot].guest_page_handle !=
                frag->page_handle ||
            runner->page_allocations[frag->page_allocation_slot].size != 4096U ||
            runner->page_allocations[frag->page_allocation_slot].order != 0U)
            return 0;
        if ((frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED ||
             frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_CPU_OWNED) &&
            (frag->dma_address || frag->dma_offset || frag->dma_size ||
             frag->dma_attrs || frag->dma_direction))
            return 0;
        if (frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_DMA_DEVICE &&
            (!frag->dma_address || frag->dma_offset != 64U ||
             frag->dma_size != 1522U || frag->dma_attrs != 0U ||
             frag->dma_direction != 2U))
            return 0;
        if (frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA &&
            (!frag->dma_address || frag->dma_offset != 64U ||
             frag->dma_size != 1522U || frag->dma_attrs != 0U ||
             frag->dma_direction != 2U ||
             frag->skb_allocation_slot >= DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX))
            return 0;
        if (frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED &&
            (frag->dma_address || frag->dma_offset || frag->dma_size ||
             frag->dma_attrs || frag->dma_direction ||
             frag->skb_allocation_slot >= DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX))
            return 0;
        active++;
        for (uint32_t j = 0; j < i; ++j)
            if (runner->page_frags[j].active == 1U &&
                (runner->page_frags[j].base_address == frag->base_address ||
                 runner->page_frags[j].page_handle == frag->page_handle))
                return 0;
    }
    return active == runner->page_frag_count;
}

int driver_compat_linux_page_frag_record_create(
    driver_compat_linux_runner_context_t *runner, uint64_t base_address,
    uint64_t page_handle, uint32_t fragment_size,
    uint32_t page_allocation_slot) {
    uint32_t slot = UINT32_MAX;
    if (!linux_page_frag_profile_valid(runner) ||
        !linux_page_frag_table_valid(runner) || !base_address || !page_handle ||
        fragment_size != 1920U || page_allocation_slot >=
            DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX ||
        (base_address & 4095U) != 0U)
        return -1;
    const driver_compat_linux_page_allocation_t *page =
        &runner->page_allocations[page_allocation_slot];
    if (page->active != 1U || page->guest_address != base_address ||
        page->guest_page_handle != page_handle || page->size != 4096U ||
        page->order != 0U)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        if (runner->page_frags[i].active == 0U && slot == UINT32_MAX)
            slot = i;
        else if (runner->page_frags[i].active != 0U &&
                 (runner->page_frags[i].base_address == base_address ||
                  runner->page_frags[i].page_handle == page_handle))
            return -1;
    }
    if (slot == UINT32_MAX || runner->page_frag_count >=
            DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX)
        return -1;
    runner->page_frags[slot] = (driver_compat_linux_page_frag_t){
        .base_address = base_address,
        .page_handle = page_handle,
        .fragment_size = fragment_size,
        .reference_count = 1U,
        .state = DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED,
        .page_allocation_slot = page_allocation_slot,
        .skb_allocation_slot = UINT32_MAX,
        .active = 1U,
    };
    runner->page_frag_count++;
    return linux_page_frag_table_valid(runner) ? 0 : -1;
}

int driver_compat_linux_page_frag_record_destroy(
    driver_compat_linux_runner_context_t *runner, uint64_t base_address) {
    if (!linux_page_frag_profile_valid(runner) ||
        !linux_page_frag_table_valid(runner) || !base_address)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (frag->active != 1U || frag->base_address != base_address) continue;
        if ((frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED &&
             frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_CPU_OWNED &&
             frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED) ||
            frag->reference_count !=
                (frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED ? 0U : 1U) ||
            frag->dma_address ||
            frag->skb_allocation_slot != UINT32_MAX ||
            runner->page_frag_count == 0U)
            return -1;
        *frag = (driver_compat_linux_page_frag_t){0};
        runner->page_frag_count--;
        return linux_page_frag_table_valid(runner) ? 0 : -1;
    }
    return -1;
}

int driver_compat_linux_page_frag_dma_map(
    driver_compat_linux_runner_context_t *runner, uint64_t base_address,
    uint64_t dma_address, uint32_t offset, uint32_t size,
    uint32_t direction, uint32_t attrs) {
    if (!linux_page_frag_profile_valid(runner) ||
        !linux_page_frag_table_valid(runner) || !base_address ||
        !dma_address || offset != 64U || size != 1522U ||
        direction != 2U || attrs != 0U)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (frag->active != 1U || frag->base_address != base_address) continue;
        if (frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED ||
            frag->reference_count != 1U || frag->dma_address ||
            frag->skb_allocation_slot != UINT32_MAX)
            return -1;
        frag->dma_address = dma_address;
        frag->dma_offset = offset;
        frag->dma_size = size;
        frag->dma_direction = direction;
        frag->dma_attrs = attrs;
        frag->state = DRIVER_COMPAT_LINUX_PAGE_FRAG_DMA_DEVICE;
        return linux_page_frag_table_valid(runner) ? 0 : -1;
    }
    return -1;
}

int driver_compat_linux_page_frag_dma_unmap(
    driver_compat_linux_runner_context_t *runner, uint64_t dma_address) {
    if (!linux_page_frag_profile_valid(runner) ||
        !linux_page_frag_table_valid(runner) || !dma_address)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (frag->active != 1U || frag->dma_address != dma_address) continue;
        if ((frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_DMA_DEVICE &&
             frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA) ||
            frag->dma_offset != 64U || frag->dma_size != 1522U ||
            frag->dma_direction != 2U || frag->dma_attrs != 0U)
            return -1;
        frag->dma_address = 0U;
        frag->dma_offset = 0U;
        frag->dma_size = 0U;
        frag->dma_direction = 0U;
        frag->dma_attrs = 0U;
        frag->state = frag->state == DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA
            ? DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED
            : DRIVER_COMPAT_LINUX_PAGE_FRAG_CPU_OWNED;
        return linux_page_frag_table_valid(runner) ? 0 : -1;
    }
    return -1;
}

static int linux_skb_layout_profile_field_valid(
    const driver_compat_linux_skb_layout_t *layout) {
    return linux_skb_layout_is_empty(layout) ||
           linux_skb_layout_is_ubuntu_680031(layout);
}

static int linux_dql_layout_is_empty(
    const driver_compat_linux_dql_layout_t *layout) {
    const uint32_t *words = (const uint32_t *)layout;
    if (!layout) return 0;
    for (uint32_t i = 0; i < sizeof(*layout) / sizeof(words[0]); ++i)
        if (words[i]) return 0;
    return 1;
}

static int linux_dql_layout_is_ubuntu_680031(
    const driver_compat_linux_dql_layout_t *layout) {
    return layout && layout->size == 128U &&
        layout->num_queued_offset == 0U &&
        layout->adj_limit_offset == 4U &&
        layout->last_obj_cnt_offset == 8U &&
        layout->limit_offset == 64U &&
        layout->num_completed_offset == 68U &&
        layout->prev_ovlimit_offset == 72U &&
        layout->prev_num_queued_offset == 76U &&
        layout->prev_last_obj_cnt_offset == 80U &&
        layout->lowest_slack_offset == 84U &&
        layout->slack_start_time_offset == 88U &&
        layout->max_limit_offset == 96U &&
        layout->min_limit_offset == 100U &&
        layout->slack_hold_time_offset == 104U;
}

static int linux_dql_layout_profile_field_valid(
    const driver_compat_linux_dql_layout_t *layout) {
    return linux_dql_layout_is_empty(layout) ||
        linux_dql_layout_is_ubuntu_680031(layout);
}

static int linux_qdisc_layout_is_empty(
    const driver_compat_linux_qdisc_layout_t *layout) {
    const uint32_t *words = (const uint32_t *)layout;
    if (!layout) return 0;
    for (uint32_t i = 0; i < sizeof(*layout) / sizeof(words[0]); ++i)
        if (words[i]) return 0;
    return 1;
}

static int linux_qdisc_layout_is_ubuntu_680031(
    const driver_compat_linux_qdisc_layout_t *layout) {
    return layout && layout->qdisc_size == 384U &&
        layout->qdisc_state_offset == 216U &&
        layout->qdisc_next_sched_offset == 232U &&
        layout->qdisc_dequeue_offset == 8U &&
        layout->netdev_queue_size == 384U &&
        layout->netdev_queue_state_offset == 208U &&
        layout->netdev_queue_qdisc_offset == 8U &&
        layout->qdisc_scheduled_bit == 1U &&
        layout->xmit_stopped_mask == 3U;
}

static int linux_qdisc_layout_profile_field_valid(
    const driver_compat_linux_qdisc_layout_t *layout) {
    return linux_qdisc_layout_is_empty(layout) ||
        linux_qdisc_layout_is_ubuntu_680031(layout);
}

static int linux_napi_layout_is_empty(
    const driver_compat_linux_napi_layout_t *layout) {
    const uint32_t *words = (const uint32_t *)layout;
    if (!layout) return 0;
    for (uint32_t i = 0; i < sizeof(*layout) / sizeof(words[0]); ++i)
        if (words[i]) return 0;
    return 1;
}

static int linux_napi_layout_is_ubuntu_680031(
    const driver_compat_linux_napi_layout_t *layout) {
    return layout && layout->napi_size == 400U &&
        layout->napi_poll_list_offset == 0U &&
        layout->napi_state_offset == 16U &&
        layout->napi_defer_hard_irqs_count_offset == 28U &&
        layout->napi_gro_bitmask_offset == 32U &&
        layout->napi_list_owner_offset == 52U &&
        layout->napi_dev_offset == 56U &&
        layout->napi_rx_list_offset == 264U &&
        layout->napi_rx_count_offset == 280U &&
           layout->napi_skb_offset == 256U &&
           layout->napi_id_offset == 284U &&
           layout->gro_max_head == 304U &&
        layout->net_device_size == 2512U &&
        layout->net_device_state_offset == 352U &&
        layout->net_device_carrier_up_count_offset == 752U &&
        layout->net_device_carrier_down_count_offset == 756U &&
        layout->net_device_napi_defer_hard_irqs_offset == 240U &&
        layout->net_device_gro_flush_timeout_offset == 232U &&
        layout->state_sched_mask == 1U &&
        layout->state_missed_mask == 2U &&
        layout->state_early_return_mask == 72U &&
        layout->state_clear_mask == 643U;
}

static int linux_napi_layout_profile_field_valid(
    const driver_compat_linux_napi_layout_t *layout) {
    return linux_napi_layout_is_empty(layout) ||
        linux_napi_layout_is_ubuntu_680031(layout);
}

static int linux_skb_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner && runner->guest_ethtool_link_mode_mask_nbits == 102U &&
        runner->kernel_hz == 1000U &&
        runner->guest_struct_page_size == 64U &&
        runner->guest_struct_page_flags_offset == 0U &&
        runner->guest_struct_page_mapcount_offset == 48U &&
        runner->guest_struct_page_refcount_offset == 52U &&
        linux_skb_layout_is_ubuntu_680031(&runner->guest_skb_layout);
}

static int linux_dql_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner && runner->kernel_hz == 1000U &&
        linux_dql_layout_is_ubuntu_680031(&runner->guest_dql_layout);
}

static int linux_qdisc_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner && linux_qdisc_layout_is_ubuntu_680031(
        &runner->guest_qdisc_layout) &&
        runner->qdisc_schedule_count <=
            DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX &&
        runner->qdisc_schedule_reserved == 0U;
}

static int linux_napi_profile_valid(
    const driver_compat_linux_runner_context_t *runner) {
    return runner && runner->kernel_hz == 1000U &&
        linux_napi_layout_is_ubuntu_680031(&runner->guest_napi_layout);
}

static int linux_netdev_lifecycle_table_valid(
    const driver_compat_linux_runner_context_t *runner) {
    uint32_t count = 0U;
    if (!runner || runner->netdev_lifecycle_state >
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_UNREGISTERING ||
        runner->netdev_lifecycle_reserved != 0U ||
        runner->netdev_lifecycle_count >
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX ||
        runner->netdev_lifecycle_table_reserved != 0U)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i) {
        const driver_compat_linux_netdev_lifecycle_t *item =
            &runner->netdev_lifecycles[i];
        if (!item->active) {
            if (item->netdev_address || item->state || item->reserved ||
                item->reserved2 || item->allocation_address ||
                item->tx_queue_address || item->rx_queue_address ||
                item->qdisc_address || item->dev_addr_address ||
                item->napi_address ||
                item->napi_poll_address || item->allocation_size ||
                item->private_size || item->tx_queue_count ||
                item->rx_queue_count || item->napi_weight ||
                item->owner_reserved || item->napi_queue_state ||
                item->napi_queue_reserved)
                return 0;
            continue;
        }
        if (item->active != 1U || !item->netdev_address ||
            item->state < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED ||
            item->state > DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_UNREGISTERING ||
            item->reserved || item->reserved2 || item->owner_reserved ||
            (item->qdisc_address & 7U) ||
            item->napi_queue_state > 2U || item->napi_queue_reserved)
            return 0;
        if ((item->napi_queue_state &&
             (item->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
              !item->napi_address || item->napi_weight != 64U)) ||
            (!item->napi_address && item->napi_queue_state))
            return 0;
        count++;
        for (uint32_t j = 0; j < i; ++j)
            if (runner->netdev_lifecycles[j].active == 1U &&
                runner->netdev_lifecycles[j].netdev_address ==
                    item->netdev_address)
                return 0;
    }
    return count == runner->netdev_lifecycle_count;
}

static driver_compat_linux_netdev_lifecycle_t *linux_netdev_lifecycle_find(
    driver_compat_linux_runner_context_t *runner, uint64_t netdev_address) {
    if (!runner || !netdev_address) return NULL;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            runner->netdev_lifecycles[i].netdev_address == netdev_address)
            return &runner->netdev_lifecycles[i];
    return NULL;
}

static int shim_dev_driver_string(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_pci_layout_t *layout;
    const driver_compat_linux_device_layout_t *device_layout;
    uint64_t device, netdev, expected_parent, parent, driver, bus, class_ptr;
    uint64_t string_address = 0U, length = 0U;
    driver_compat_linux_netdev_lifecycle_t *lifecycle;
    if (!runner || !guest || !return_value ||
        !linux_netdev_lifecycle_table_valid(runner) ||
        !runner->active_binding || !binding_valid(runner->active_binding) ||
        runner->active_binding->driver_context != runner ||
        runner->pci_layout_version != 1U || !runner->pci_device_bound ||
        !runner->pci_synthetic_device ||
        !linux_pci_layout_valid(&runner->active_binding->profile->kernel_pci_layout))
        return -1;
    layout = &runner->active_binding->profile->kernel_pci_layout;
    device_layout = &layout->device;
    if (!linux_skb_profile_valid(runner)) return -1;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (device < runner->guest_skb_layout.net_device_dev_offset) return -1;
    netdev = device - runner->guest_skb_layout.net_device_dev_offset;
    lifecycle = linux_netdev_lifecycle_find(runner, netdev);
    if (!lifecycle || (lifecycle->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED &&
            lifecycle->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED) ||
        !guest_span_ok(guest, netdev, runner->guest_skb_layout.net_device_size, 0U) ||
        !guest_span_ok(guest, device, device_layout->size, 0U) ||
        runner->pci_synthetic_device > UINT64_MAX - layout->pci_dev.dev)
        return -1;
    expected_parent = runner->pci_synthetic_device + layout->pci_dev.dev;
    if (device > UINT64_MAX - device_layout->parent ||
        linux_guest_read_u64(guest, device + device_layout->parent, &parent) != 0 ||
        parent != expected_parent ||
        linux_guest_read_u64(guest, device + device_layout->driver, &driver) != 0 ||
        linux_guest_read_u64(guest, device + device_layout->bus, &bus) != 0 ||
        linux_guest_read_u64(guest, device + device_layout->class, &class_ptr) != 0)
        return -1;
    if (driver) {
        if (!guest_span_ok(guest, driver, layout->device_driver.size, 0U) ||
            driver > UINT64_MAX - layout->device_driver.name ||
            linux_guest_read_u64(guest, driver + layout->device_driver.name,
                                 &string_address) != 0)
            return -1;
    } else if (bus) {
        if (!guest_span_ok(guest, bus, layout->bus_type.size, 0U) ||
            bus > UINT64_MAX - layout->bus_type.name ||
            linux_guest_read_u64(guest, bus + layout->bus_type.name,
                                 &string_address) != 0)
            return -1;
    } else if (class_ptr) {
        if (!guest_span_ok(guest, class_ptr, layout->class.size, 0U) ||
            class_ptr > UINT64_MAX - layout->class.name ||
            linux_guest_read_u64(guest, class_ptr + layout->class.name,
                                 &string_address) != 0)
            return -1;
    } else {
        if (!runner->dev_driver_string_empty) {
            const uint8_t zero = 0U;
            int allocated = driver_compat_x64_guest_heap_alloc_alias(
                guest, 1U, runner->guest_page_offset_base,
                DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
                &runner->dev_driver_string_empty);
            if (allocated != 0 || !runner->dev_driver_string_empty ||
                driver_compat_x64_guest_copy_to(
                    guest, runner->dev_driver_string_empty, &zero, 1U) != 0) {
                if (runner->dev_driver_string_empty)
                    (void)driver_compat_x64_guest_heap_free_alias(
                        guest, runner->dev_driver_string_empty);
                runner->dev_driver_string_empty = 0U;
                return -1;
            }
        }
        string_address = runner->dev_driver_string_empty;
    }
    if (!string_address || !guest_span_ok(guest, string_address, 1U, 0U) ||
        shim_guest_string_length(guest, string_address, 128U, 1, &length) != 0)
        return -1;
    *return_value = string_address;
    (void)shim_id;
    return 0;
}

/* Ubuntu 6.8 asm-generic/bug.h declares __warn_printk(fmt, ...) as void.
 * Keep the SysV variadic argument frame unchanged and reuse the bounded printk
 * formatter, whose only side effect is writing to this runner's debug log. */
static int shim_warn_printk(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t ignored = 0U;
    if (!return_value) return -1;
    *return_value = 0U;
    int result = shim_printk(context, DRIVER_COMPAT_LINUX_SHIM_PRINTK,
                             guest, &ignored);
    (void)shim_id;
    return result;
}

/* Ubuntu 6.8 timestamping.c returns without side effects when no PHY
 * timestamper is attached.  The e1000 profile supports only that branch:
 * if net_device.phydev is non-NULL, cloning and invoking mii_ts->txtstamp
 * requires the Linux socket/timestamp stack and is deliberately rejected. */
static int shim_skb_clone_tx_timestamp(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t skb, dev, sk, phydev;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!guest_span_ok(guest, skb, runner->guest_skb_layout.skb_size, 0U) ||
        skb > UINT64_MAX - runner->guest_skb_layout.skb_sk_offset ||
        skb > UINT64_MAX - runner->guest_skb_layout.skb_dev_offset ||
        driver_compat_x64_guest_copy_from(
            guest, skb + runner->guest_skb_layout.skb_sk_offset,
            &sk, sizeof(sk)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + runner->guest_skb_layout.skb_dev_offset,
            &dev, sizeof(dev)) != 0)
        return -1;
    *return_value = 0U;
    if (!sk || !dev) {
        (void)shim_id;
        return 0;
    }
    if (!linux_netdev_lifecycle_find(runner, dev) ||
        !guest_span_ok(guest, dev, runner->guest_skb_layout.net_device_size, 0U) ||
        dev > UINT64_MAX - runner->guest_skb_layout.net_device_phydev_offset ||
        driver_compat_x64_guest_copy_from(
            guest, dev + runner->guest_skb_layout.net_device_phydev_offset,
            &phydev, sizeof(phydev)) != 0)
        return -1;
    if (phydev) return -1;
    (void)shim_id;
    return 0;
}

/* Ubuntu 6.8 skb_tstamp_tx() delegates with orig_skb->sk.  The matching
 * __skb_tstamp_tx() returns without side effects when that socket is NULL.
 * Keep socket-backed timestamp delivery closed until the runner implements
 * skb cloning, timestamp creation, and the socket error queue. */
static int shim_skb_tstamp_tx(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t skb, sk;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!skb || (skb & 7U) ||
        skb > UINT64_MAX - runner->guest_skb_layout.skb_size ||
        !guest_span_ok(guest, skb, runner->guest_skb_layout.skb_size, 0U) ||
        skb > UINT64_MAX - runner->guest_skb_layout.skb_sk_offset ||
        driver_compat_x64_guest_copy_from(
            guest, skb + runner->guest_skb_layout.skb_sk_offset,
            &sk, sizeof(sk)) != 0)
        return -1;
    *return_value = 0U;
    return sk == 0U ? 0 : -1;
}

/* Ubuntu 6.8 net/core/utils.c keeps one DEFINE_RATELIMIT_STATE with a
 * five-second interval and burst of ten. The runner serializes guest
 * callbacks per driver, so this state is private and needs no guest-visible
 * spinlock; malformed state fails closed. */
static int shim_net_ratelimit(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t now, interval;
    (void)shim_id;
    (void)guest;
    if (!runner || !return_value || runner->kernel_hz != 1000U ||
        runner->net_ratelimit_initialized > 1U ||
        runner->net_ratelimit_remaining > 10U ||
        (!runner->net_ratelimit_initialized &&
         (runner->net_ratelimit_begin || runner->net_ratelimit_remaining)))
        return -1;
    now = linux_target_jiffies_from_os_ticks(runner, runner->monotonic_ticks);
    interval = 5U * runner->kernel_hz;
    if (!runner->net_ratelimit_initialized) {
        runner->net_ratelimit_begin = now;
        runner->net_ratelimit_remaining = 10U;
        runner->net_ratelimit_initialized = 1U;
    } else if ((int64_t)(now -
                   (runner->net_ratelimit_begin + interval)) > 0) {
        runner->net_ratelimit_begin = now;
        runner->net_ratelimit_remaining = 10U;
    }
    *return_value = runner->net_ratelimit_remaining != 0U;
    if (runner->net_ratelimit_remaining)
        runner->net_ratelimit_remaining--;
    return 0;
}

/* The Linux 6.8 RSS key is generated once and shared by callers. This runner
 * keeps the key private to its isolated driver group. */
static int shim_netdev_rss_key_fill(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t destination = guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint64_t length = guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : UINT64_MAX;
    (void)shim_id;
    if (!runner || !guest || !return_value || runner->rss_key_initialized > 1U ||
        length > DRIVER_COMPAT_LINUX_RSS_KEY_SIZE ||
        (length && !guest_span_ok(guest, destination, length, 1)))
        return -1;
    if (!runner->rss_key_initialized) {
        uint8_t key[DRIVER_COMPAT_LINUX_RSS_KEY_SIZE] = {0};
#ifdef DRIVER_COMPAT_LINUX_RANDOM_TEST
        extern int64_t driver_compat_linux_test_random_bytes(uint8_t *, size_t);
        int64_t written = driver_compat_linux_test_random_bytes(key, sizeof(key));
#else
        int64_t written = (int64_t)syscall2(
            SYS_RANDOM_BYTES, (uint64_t)(uintptr_t)key, sizeof(key));
#endif
        if (written == (int64_t)sizeof(key))
            for (uint32_t i = 0; i < sizeof(key); ++i) runner->rss_key[i] = key[i];
        volatile uint8_t *wipe = key;
        for (uint32_t i = 0; i < sizeof(key); ++i) wipe[i] = 0U;
        if (written != (int64_t)sizeof(key)) return -1;
        runner->rss_key_initialized = 1U;
    }
    if (length && driver_compat_x64_guest_copy_to(
            guest, destination, runner->rss_key, length) != 0)
        return -1;
    *return_value = 0U;
    return 0;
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
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t handle,
    uint32_t *queue_index_out) {
    if (!runner || !guest || !guest->image_generation ||
        !handle || !queue_index_out) return -1;
    if (handle == DRIVER_COMPAT_LINUX_SYSTEM_PERCPU_WQ_HANDLE) {
        *queue_index_out = UINT32_MAX;
        return 0;
    }
    uint32_t queue_index = linux_workqueue_find(runner, handle);
    if (queue_index == UINT32_MAX ||
        !linux_generation_owned(
            runner->workqueues[queue_index].owner_generation, guest))
        return -1;
    *queue_index_out = queue_index;
    return 0;
}

static int linux_workqueue_index_owned(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint32_t index) {
    return guest && guest->image_generation &&
        (index == UINT32_MAX ||
         (index < DRIVER_COMPAT_LINUX_WORKQUEUE_MAX &&
          runner->workqueues[index].active == 1U &&
          linux_generation_owned(
              runner->workqueues[index].owner_generation, guest)));
}

static int linux_guest_has_hostcall(
    const driver_compat_x64_instance_t *guest, uint32_t shim_id) {
    if (!guest || guest->hostcall_count > DRIVER_COMPAT_X64_HOSTCALL_MAX)
        return 0;
    for (uint32_t i = 0; i < guest->hostcall_count; ++i)
        if (guest->hostcall_ids[i] == shim_id) return 1;
    return 0;
}

static int linux_guest_read_u64(const driver_compat_x64_instance_t *guest,
                                uint64_t address, uint64_t *value) {
    return value && guest_span_ok(guest, address, sizeof(*value), 0) &&
        driver_compat_x64_guest_copy_from(
            guest, address, value, sizeof(*value)) == 0 ? 0 : -1;
}

static int linux_guest_write_u64(const driver_compat_x64_instance_t *guest,
                                 uint64_t address, uint64_t value) {
    return guest_span_ok(guest, address, sizeof(value), 1) &&
        driver_compat_x64_guest_copy_to(
            guest, address, &value, sizeof(value)) == 0 ? 0 : -1;
}

static int linux_guest_read_u32(const driver_compat_x64_instance_t *guest,
                                uint64_t address, uint32_t *value) {
    return value && guest_span_ok(guest, address, sizeof(*value), 0) &&
        driver_compat_x64_guest_copy_from(
            guest, address, value, sizeof(*value)) == 0 ? 0 : -1;
}

static int linux_guest_read_u16(const driver_compat_x64_instance_t *guest,
                                uint64_t address, uint16_t *value) {
    return value && guest_span_ok(guest, address, sizeof(*value), 0) &&
        driver_compat_x64_guest_copy_from(
            guest, address, value, sizeof(*value)) == 0 ? 0 : -1;
}

static int linux_guest_write_u32(const driver_compat_x64_instance_t *guest,
                                 uint64_t address, uint32_t value) {
    return guest_span_ok(guest, address, sizeof(value), 1) &&
        driver_compat_x64_guest_copy_to(
            guest, address, &value, sizeof(value)) == 0 ? 0 : -1;
}

static int linux_guest_write_u16(const driver_compat_x64_instance_t *guest,
                                 uint64_t address, uint16_t value) {
    return guest_span_ok(guest, address, sizeof(value), 1) &&
        driver_compat_x64_guest_copy_to(
            guest, address, &value, sizeof(value)) == 0 ? 0 : -1;
}

static int linux_skb_heap_alias_size(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    int quiescent, uint64_t *size_out) {
    return quiescent
        ? driver_compat_x64_guest_heap_alias_size_quiescent(
              guest, address, size_out)
        : driver_compat_x64_guest_heap_alias_size(
              guest, address, size_out);
}

static int linux_skb_allocation_table_valid_state(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, int quiescent) {
    uint32_t active = 0U;
    if (!runner || !guest || runner->skb_reserved ||
        runner->skb_allocation_count >
            DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_skb_allocation_t *item =
            &runner->skb_allocations[i];
        uint64_t alias_size;
        if (!item->active) {
            if (item->skb_address || item->head_address ||
                item->head_allocation_size || item->owner_kind ||
                item->page_frag_slot || item->reserved)
                return 0;
            continue;
        }
        if (item->active != 1U || !item->skb_address || !item->head_address ||
            item->reserved ||
            item->head_allocation_size <
                runner->guest_skb_layout.shared_info_size ||
            !guest_span_ok(guest, item->skb_address,
                           runner->guest_skb_layout.skb_size, 1U) ||
            linux_skb_heap_alias_size(
                guest, item->skb_address, quiescent, &alias_size) != 0 ||
            alias_size != ((runner->guest_skb_layout.skb_size + 15U) &
                           ~UINT64_C(15)))
            return 0;
        if (item->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE) {
            if (item->page_frag_slot ||
                !guest_span_ok(guest, item->head_address,
                               item->head_allocation_size, 1U) ||
                linux_skb_heap_alias_size(
                    guest, item->head_address, quiescent, &alias_size) != 0 ||
                alias_size != item->head_allocation_size)
                return 0;
        } else if (item->owner_kind ==
                   DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG) {
            if (!linux_page_frag_table_valid(runner) ||
                item->page_frag_slot >= DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX ||
                item->head_allocation_size != 1920U ||
                !guest_span_ok(guest, item->head_address, 1920U, 1U))
                return 0;
            const driver_compat_linux_page_frag_t *frag =
                &runner->page_frags[item->page_frag_slot];
            if (frag->active != 1U || frag->base_address != item->head_address ||
                frag->skb_allocation_slot >= DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX ||
                frag->skb_allocation_slot >= DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX ||
                frag->state < DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA ||
                frag->state > DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED ||
                frag->skb_allocation_slot != i)
                return 0;
        } else return 0;
        active++;
        for (uint32_t j = 0; j < i; ++j)
            if (runner->skb_allocations[j].active == 1U &&
                (runner->skb_allocations[j].skb_address ==
                     item->skb_address ||
                 runner->skb_allocations[j].head_address ==
                     item->head_address ||
                 runner->skb_allocations[j].skb_address ==
                     item->head_address ||
                 runner->skb_allocations[j].head_address ==
                     item->skb_address))
                return 0;
    }
    return active == runner->skb_allocation_count;
}


static int linux_skb_allocation_table_valid(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest) {
    return linux_skb_allocation_table_valid_state(runner, guest, 0);
}

static int linux_skb_guest_read32(
    const driver_compat_x64_instance_t *guest, uint64_t skb,
    uint32_t offset, uint32_t *value) {
    if (skb > UINT64_MAX - offset) return -1;
    return linux_guest_read_u32(guest, skb + offset, value);
}

static int linux_skb_guest_read64(
    const driver_compat_x64_instance_t *guest, uint64_t skb,
    uint32_t offset, uint64_t *value) {
    if (skb > UINT64_MAX - offset) return -1;
    return linux_guest_read_u64(guest, skb + offset, value);
}

static int linux_skb_guest_write32(
    const driver_compat_x64_instance_t *guest, uint64_t skb,
    uint32_t offset, uint32_t value) {
    if (skb > UINT64_MAX - offset) return -1;
    return linux_guest_write_u32(guest, skb + offset, value);
}

static int linux_skb_guest_write64(
    const driver_compat_x64_instance_t *guest, uint64_t skb,
    uint32_t offset, uint64_t value) {
    if (skb > UINT64_MAX - offset) return -1;
    return linux_guest_write_u64(guest, skb + offset, value);
}

static int linux_skb_allocate(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t capacity,
    uint64_t gfp_flags, uint64_t alloc_flags, uint64_t node,
    uint64_t napi, uint64_t netdev, int netdev_allocation,
    uint64_t *skb_out, int quiescent) {
    const driver_compat_linux_skb_layout_t *layout;
    uint64_t aligned_capacity, head_allocation_size, skb_address = 0U;
    uint64_t head_address = 0U, true_size;
    uint64_t dev_address = 0U, data_address;
    uint32_t headroom;
    uint32_t free_slot = DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX;
    int result;
    if (!runner || !guest || !skb_out) return -1;
    if (!linux_skb_profile_valid(runner)) { runner->skb_reserved = 10U; return -1; }
    if (!linux_skb_allocation_table_valid_state(runner, guest, quiescent)) { runner->skb_reserved = 11U; return -1; }
    if ((gfp_flags & LINUX_GFP_ZONE_MASK) || alloc_flags != 0U ||
        (node != 0U && node != UINT32_MAX) ||
        (!capacity && !netdev_allocation) ||
        capacity > (1U << 20) ||
        runner->skb_allocation_count >=
            DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX ||
        (napi && !guest_span_ok(guest, napi, 400U, 0U))) {
        runner->skb_reserved = 12U;
        return -1;
    }
    *skb_out = 0U;
    layout = &runner->guest_skb_layout;
    headroom = netdev_allocation ? layout->net_skb_pad :
        (napi ? layout->net_skb_pad + layout->net_ip_align : 0U);
    if (netdev_allocation && netdev) {
        if (napi || !linux_netdev_lifecycle_table_valid(runner) ||
            !linux_netdev_lifecycle_find(runner, netdev))
            return -1;
        dev_address = netdev;
    }
    if (napi) {
        if (napi > UINT64_MAX - layout->napi_dev_offset ||
            linux_guest_read_u64(guest, napi + layout->napi_dev_offset,
                                 &dev_address) != 0 || !dev_address ||
            !guest_span_ok(guest, dev_address, layout->net_device_size, 0U))
            return -1;
    }
    if (capacity > UINT64_MAX - headroom) return -1;
    uint64_t allocation_capacity = capacity + headroom;
    aligned_capacity = (allocation_capacity + 63U) & ~UINT64_C(63);
    if (aligned_capacity < allocation_capacity ||
        aligned_capacity > UINT32_MAX - layout->shared_info_size)
        return -1;
    head_allocation_size = aligned_capacity + layout->shared_info_size;
    true_size = aligned_capacity + 256U + layout->shared_info_size;
    if (head_allocation_size > UINT32_MAX || true_size > UINT32_MAX)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (!runner->skb_allocations[i].active) {
            free_slot = i;
            break;
        }
    if (free_slot == DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX) return -1;
    runner->skb_reserved = 1U;
    result = quiescent
        ? driver_compat_x64_guest_heap_alloc_alias_quiescent(
              guest, layout->skb_size, runner->guest_page_offset_base,
              DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
              &skb_address)
        : driver_compat_x64_guest_heap_alloc_alias(
              guest, layout->skb_size, runner->guest_page_offset_base,
              DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
              &skb_address);
    if (result != 0) { runner->skb_reserved = 0U; return result < 0 ? -1 : 0; }
    runner->skb_reserved = 2U;
    result = quiescent
        ? driver_compat_x64_guest_heap_alloc_alias_quiescent(
              guest, head_allocation_size, runner->guest_page_offset_base,
              DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
              &head_address)
        : driver_compat_x64_guest_heap_alloc_alias(
              guest, head_allocation_size, runner->guest_page_offset_base,
              DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
              &head_address);
    if (result != 0) {
        if ((quiescent ? driver_compat_x64_guest_heap_free_alias_quiescent : driver_compat_x64_guest_heap_free_alias)(guest, skb_address) != 0) {
            runner->skb_reserved = 3U;
            return -1;
        }
        runner->skb_reserved = 0U;
        return result < 0 ? -1 : 0;
    }
    runner->skb_reserved = 3U;
    uint64_t shared_info = head_address + aligned_capacity;
    data_address = head_address + headroom;
    uint32_t one = 1U;
    if (shared_info < head_address ||
        data_address < head_address ||
        /* Fresh RX/TX skbs must not inherit stale metadata or shared-info
         * state from a recycled heap block; the driver and validation
         * shims assume Linux's zero-initialized skb/shinfo contract. */
        linux_zero_guest_range(guest, skb_address, layout->skb_size) != 0 ||
        linux_zero_guest_range(guest, shared_info,
                               layout->shared_info_size) != 0 ||
        linux_skb_guest_write32(guest, skb_address,
                                layout->skb_end_offset,
                                (uint32_t)aligned_capacity) != 0 ||
        linux_skb_guest_write64(guest, skb_address,
                                layout->skb_head_offset, head_address) != 0 ||
        linux_skb_guest_write64(guest, skb_address,
                                layout->skb_data_offset, data_address) != 0 ||
        linux_skb_guest_write64(guest, skb_address,
                                layout->skb_dev_offset, dev_address) != 0 ||
        linux_skb_guest_write32(guest, skb_address,
                                layout->skb_truesize_offset,
                                (uint32_t)true_size) != 0 ||
        linux_skb_guest_write32(guest, skb_address,
                                layout->skb_tail_offset, headroom) != 0 ||
        linux_skb_guest_write32(guest, skb_address,
                                layout->skb_len_offset, 0U) != 0 ||
        linux_skb_guest_write32(guest, skb_address,
                                layout->skb_data_len_offset, 0U) != 0 ||
        linux_skb_guest_write32(guest, skb_address,
                                layout->skb_users_offset, one) != 0 ||
        linux_guest_write_u32(guest,
            shared_info + layout->shared_info_flags_offset, 0U) != 0 ||
        linux_guest_write_u32(guest,
            shared_info + layout->shared_info_nr_frags_offset, 0U) != 0 ||
        linux_guest_write_u64(guest,
            shared_info + layout->shared_info_frag_list_offset, 0U) != 0 ||
        linux_guest_write_u32(guest,
                              shared_info +
                                  layout->shared_info_dataref_offset,
                              one) != 0 ||
        linux_guest_write_u64(guest,
            shared_info + layout->shared_info_destructor_arg_offset, 0U) != 0) {
        int rollback = (quiescent ? driver_compat_x64_guest_heap_free_alias_quiescent : driver_compat_x64_guest_heap_free_alias)(
            guest, head_address);
        rollback |= (quiescent ? driver_compat_x64_guest_heap_free_alias_quiescent : driver_compat_x64_guest_heap_free_alias)(
            guest, skb_address);
        runner->skb_reserved = rollback == 0 ? 0U : 3U;
        return -1;
    }
    runner->skb_allocations[free_slot] =
        (driver_compat_linux_skb_allocation_t){
            .skb_address = skb_address,
            .head_address = head_address,
            .dev_address = dev_address,
            .head_allocation_size = (uint32_t)head_allocation_size,
            .headroom = headroom,
            .active = 1U,
        };
    runner->skb_allocation_count++;
    runner->skb_reserved = 0U;
    *skb_out = skb_address;
    return 0;
}

static int linux_skb_head_flags_ok(
    const driver_compat_linux_skb_allocation_t *allocation,
    uint8_t clone_flags) {
    if (!allocation) return 0;
    if (allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE)
        return clone_flags == 0U;
    if (allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG)
        return clone_flags == 0x20U; /* skb->head_frag */
    return 0;
}

/* Validate the physical backing of a tracked skb head. Private skbs own a
 * heap alias; napi_build_skb() skbs own a page-frag whose DMA/CPU ownership
 * record replaces the heap-alias proof. */
static int linux_skb_head_owner_valid(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest,
    const driver_compat_linux_skb_allocation_t *allocation,
    uint64_t skb, uint64_t *alias_size_out) {
    uint64_t alias_size = 0U;
    if (!runner || !guest || !allocation || !alias_size_out) return 0;
    if (allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE) {
        if (driver_compat_x64_guest_heap_alias_size(
                guest, allocation->head_address, &alias_size) != 0 ||
            alias_size != allocation->head_allocation_size)
            return 0;
        *alias_size_out = alias_size;
        return 1;
    }
    if (allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG) {
        const driver_compat_linux_page_frag_t *frag;
        if (allocation->page_frag_slot >= DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX ||
            !linux_page_frag_profile_valid(runner) ||
            !linux_page_frag_table_valid(runner))
            return 0;
        frag = &runner->page_frags[allocation->page_frag_slot];
        if (frag->active != 1U ||
            frag->base_address != allocation->head_address ||
            frag->fragment_size != allocation->head_allocation_size ||
            frag->skb_allocation_slot >=
                DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX ||
            runner->skb_allocations[frag->skb_allocation_slot].active != 1U ||
            runner->skb_allocations[frag->skb_allocation_slot].skb_address !=
                skb ||
            (frag->state !=
                 DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA &&
             frag->state !=
                 DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED))
            return 0;
        *alias_size_out = frag->fragment_size;
        return 1;
    }
    return 0;
}

static int linux_page_frag_release_backing(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint32_t frag_slot);

static int linux_skb_consume(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t skb_address) {
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = 0;
    uint64_t head, data, skb_dev, shared_info, expected_end, alias_size;
    uint32_t end, tail, len, data_len, users, dataref;
    uint64_t next, destructor, refdst, nfct;
    uint32_t page_frag_slot = UINT32_MAX;
    uint8_t active_extensions, clone_flags;
    uint8_t shared_state[320];
    if (!runner || !guest || !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    if (!skb_address) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb_address) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation) return -1;
    layout = &runner->guest_skb_layout;
    if (allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG) {
        page_frag_slot = allocation->page_frag_slot;
        if (page_frag_slot >= DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX ||
            !linux_page_frag_table_valid(runner) ||
            runner->page_frags[page_frag_slot].state !=
                DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED ||
            runner->page_frags[page_frag_slot].skb_allocation_slot >=
                DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX ||
            runner->page_frags[page_frag_slot].skb_allocation_slot !=
                (uint32_t)(allocation - runner->skb_allocations) ||
            runner->page_frags[page_frag_slot].reference_count != 1U)
            return -1;
    }
    if (linux_skb_guest_read64(guest, skb_address, layout->skb_head_offset,
                               &head) != 0 ||
        linux_skb_guest_read64(guest, skb_address, layout->skb_data_offset,
                               &data) != 0 ||
        linux_skb_guest_read64(guest, skb_address, layout->skb_dev_offset,
                               &skb_dev) != 0 ||
        linux_skb_guest_read64(guest, skb_address, layout->skb_next_offset,
                               &next) != 0 ||
        linux_skb_guest_read32(guest, skb_address, layout->skb_end_offset,
                               &end) != 0 ||
        linux_skb_guest_read32(guest, skb_address, layout->skb_tail_offset,
                               &tail) != 0 ||
        linux_skb_guest_read32(guest, skb_address, layout->skb_len_offset,
                               &len) != 0 ||
        linux_skb_guest_read32(guest, skb_address,
                               layout->skb_data_len_offset, &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb_address, layout->skb_users_offset,
                               &users) != 0 ||
        linux_skb_guest_read64(guest, skb_address,
                               layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb_address, layout->skb_refdst_offset,
                               &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb_address, layout->skb_nfct_offset,
                               &nfct) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb_address + layout->skb_active_extensions_offset,
            &active_extensions, sizeof(active_extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb_address + layout->skb_cloned_flags_offset,
            &clone_flags, sizeof(clone_flags)) != 0 ||
        head != allocation->head_address ||
        end > allocation->head_allocation_size ||
        end + layout->shared_info_size != allocation->head_allocation_size ||
        head > UINT64_MAX - end || tail > end || data < head ||
        data - head > tail || !users || next || data_len || destructor ||
        (allocation->dev_address && skb_dev != allocation->dev_address) ||
        refdst || nfct || active_extensions ||
        (allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE
             ? clone_flags != 0U : clone_flags != 0x20U) ||
        len > tail - (data - head) ||
        linux_skb_guest_read32(guest, skb_address,
                               layout->skb_truesize_offset, &data_len) != 0 ||
        data_len != end + 256U + layout->shared_info_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, allocation->skb_address, &alias_size) != 0 ||
        alias_size != ((layout->skb_size + 15U) & ~UINT64_C(15)))
        return -1;
    expected_end = head + end;
    shared_info = expected_end;
    if (shared_info < head || layout->shared_info_size > sizeof(shared_state) ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info, shared_state,
            layout->shared_info_size) != 0 ||
        linux_guest_read_u32(guest,
            shared_info + layout->shared_info_dataref_offset,
            &dataref) != 0 || dataref != 1U)
        return -1;
    for (uint32_t i = 0; i < layout->shared_info_size; ++i) {
        uint8_t expected =
            (i >= layout->shared_info_dataref_offset &&
             i < layout->shared_info_dataref_offset + sizeof(dataref))
                ? (uint8_t)(dataref >> ((i -
                    layout->shared_info_dataref_offset) * 8U)) : 0U;
        if (shared_state[i] != expected) return -1;
    }
    /* refcount_t saturates at REFCOUNT_SATURATED and never decrements or
     * frees after saturation. Other negative/corrupt bit patterns fail. The
     * single guest executor serializes all skb refcount updates. */
    if (users == UINT32_C(0xC0000000)) return 0;
    if (users > INT32_MAX) return -1;
    if (users > 1U)
        return linux_skb_guest_write32(guest, skb_address,
                                       layout->skb_users_offset, users - 1U);
    if (runner->skb_allocation_count == 0U ||
        driver_compat_x64_guest_heap_alias_size(
            guest, allocation->skb_address, &alias_size) != 0 ||
        alias_size != ((layout->skb_size + 15U) & ~UINT64_C(15)))
        return -1;
    if (allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE) {
        if (driver_compat_x64_guest_heap_alias_size(
                guest, allocation->head_address, &alias_size) != 0 ||
            alias_size != allocation->head_allocation_size ||
            driver_compat_x64_guest_heap_free_alias(
                guest, allocation->head_address) != 0)
            return -1;
    } else if (page_frag_slot == UINT32_MAX ||
               runner->page_frags[page_frag_slot].base_address !=
                   allocation->head_address) {
        return -1;
    }
    if (driver_compat_x64_guest_heap_free_alias(
            guest, allocation->skb_address) != 0)
        return -1;
    if (page_frag_slot != UINT32_MAX) {
        runner->page_frags[page_frag_slot].reference_count--;
        runner->page_frags[page_frag_slot].state =
            DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED;
        runner->page_frags[page_frag_slot].skb_allocation_slot = UINT32_MAX;
    }
    *allocation = (driver_compat_linux_skb_allocation_t){0};
    runner->skb_allocation_count--;
    if (page_frag_slot != UINT32_MAX &&
        linux_page_frag_release_backing(
            runner, guest, page_frag_slot) != 0)
        return -1;
    return 0;
}

static int shim_alloc_skb(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t capacity, gfp, flags, node, napi = 0U, skb = 0U;
    if (!runner || !guest || !return_value) return -1;
    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB) {
        napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
        capacity = guest->gpr[DRIVER_COMPAT_X64_RSI];
        gfp = guest->gpr[DRIVER_COMPAT_X64_RDX];
        flags = 0U;
        node = UINT32_MAX;
    } else if (shim_id == DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB) {
        capacity = guest->gpr[DRIVER_COMPAT_X64_RDI];
        gfp = guest->gpr[DRIVER_COMPAT_X64_RSI];
        flags = guest->gpr[DRIVER_COMPAT_X64_RDX];
        node = guest->gpr[DRIVER_COMPAT_X64_RCX];
    } else {
        return -1;
    }
    if (linux_skb_allocate(runner, guest, capacity, gfp, flags, node,
                           napi, 0U, 0, &skb, 0) != 0)
        return -1;
    *return_value = skb;
    return 0;
}

/* Linux __netdev_alloc_skb(dev, length, gfp) reserves NET_SKB_PAD and
 * associates the buffer with the supplied network device. */
static int shim_netdev_alloc_skb(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t skb = 0U;
    if (!runner || !guest || !return_value ||
        shim_id != DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_SKB)
        return -1;
    if (linux_skb_allocate(runner, guest,
            (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI],
            (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX], 0U, UINT32_MAX,
            0U, guest->gpr[DRIVER_COMPAT_X64_RDI], 1, &skb, 0) != 0)
        return -1;
    *return_value = skb;
    return 0;
}

/* Linux 6.8 napi_get_frags(): reuse napi->skb when present; otherwise allocate
 * napi_alloc_skb(napi, GRO_MAX_HEAD), store it in napi->skb, and tag napi_id.
 * This only creates the tracked skb. It does not imply GRO or RX delivery. */
static int shim_napi_get_frags(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_napi_layout_t *napi_layout;
    const driver_compat_linux_skb_layout_t *skb_layout;
    driver_compat_linux_skb_allocation_t *allocation = 0;
    uint64_t napi, skb, dev;
    uint32_t napi_id, skb_napi_id;
    int result;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    napi_layout = &runner->guest_napi_layout;
    skb_layout = &runner->guest_skb_layout;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!napi || (napi & 7U) ||
        !guest_span_ok(guest, napi, napi_layout->napi_size, 0U) ||
        linux_guest_read_u64(
            guest, napi + napi_layout->napi_skb_offset, &skb) != 0 ||
        linux_guest_read_u32(
            guest, napi + napi_layout->napi_id_offset, &napi_id) != 0 ||
        linux_guest_read_u64(
            guest, napi + napi_layout->napi_dev_offset, &dev) != 0 ||
        !dev || (dev & 7U) ||
        !guest_span_ok(guest, dev, napi_layout->net_device_size, 0U))
        return -1;
    if (skb) {
        for (uint32_t i = 0;
             i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i) {
            if (runner->skb_allocations[i].active == 1U &&
                runner->skb_allocations[i].skb_address == skb) {
                allocation = &runner->skb_allocations[i];
                break;
            }
        }
        if (!allocation ||
            allocation->owner_kind != DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE ||
            allocation->dev_address != dev ||
            linux_skb_guest_read32(guest, skb, skb_layout->skb_napi_id_offset,
                                   &skb_napi_id) != 0 ||
            skb_napi_id != napi_id)
            return -1;
        *return_value = skb;
        return 0;
    }

    result = linux_skb_allocate(runner, guest, napi_layout->gro_max_head,
                                0U, 0U, UINT32_MAX, napi, 0U, 0, &skb, 0);
    if (result != 0) return result;
    if (!skb) {
        *return_value = 0U; /* Linux allocation failure returns NULL. */
        return 0;
    }
    if (linux_skb_guest_write32(
            guest, skb, skb_layout->skb_napi_id_offset, napi_id) != 0 ||
        linux_guest_write_u64(
            guest, napi + napi_layout->napi_skb_offset, skb) != 0) {
        /* Roll back only this runner-owned allocation. */
        (void)linux_skb_consume(runner, guest, skb);
        return -1;
    }
    *return_value = skb;
    return 0;
}

/* Full e1000 RX handoff is not yet representable here: napi->skb may contain
 * multiple skb_fill_page_desc pages whose page refs were transferred from
 * the RX ring. The existing bridge only accepts an owned frame copy, so this
 * import remains fail-closed until every fragment's DMA/CPU ownership and
 * page release can be proven. Do not clear napi->skb or claim GRO_NORMAL. */
static int shim_napi_gro_frags(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t napi, skb;
    (void)shim_id;
    (void)return_value;
    if (!runner || !guest ||
        !linux_napi_profile_valid(runner) ||
        !linux_skb_profile_valid(runner))
        return -1;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!napi || (napi & 7U) ||
        !guest_span_ok(guest, napi, runner->guest_napi_layout.napi_size, 0U) ||
        linux_guest_read_u64(
            guest, napi + runner->guest_napi_layout.napi_skb_offset,
            &skb) != 0 || !skb)
        return -1;
    return -1;
}

static int shim_napi_build_skb(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    uint64_t head, frag_size, skb = 0U, shared_info;
    uint32_t frag_slot = UINT32_MAX, skb_slot = UINT32_MAX;
    uint32_t truesize = 1600U + 256U + 320U;
    uint16_t unset_header = UINT16_MAX;
    uint32_t dataref = 1U;
    uint8_t shared[320] = {0};
    int result;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_page_frag_profile_valid(runner) ||
        !linux_page_frag_table_valid(runner) ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    *return_value = 0U;
    head = guest->gpr[DRIVER_COMPAT_X64_RDI];
    frag_size = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!head || frag_size != 1920U ||
        runner->skb_allocation_count >= DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        const driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (frag->active != 1U || frag->base_address != head) continue;
        if (frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_DMA_DEVICE ||
            frag->fragment_size != frag_size || frag->dma_offset != 64U ||
            frag->dma_size != 1522U || frag->dma_attrs != 0U ||
            frag->dma_direction != 2U || !frag->dma_address ||
            frag->skb_allocation_slot != UINT32_MAX)
            return -1;
        frag_slot = i;
        break;
    }
    if (frag_slot == UINT32_MAX) return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 0U) {
            skb_slot = i;
            break;
        }
    if (skb_slot == UINT32_MAX) return -1;
    layout = &runner->guest_skb_layout;
    shared_info = head + 1600U;
    if (shared_info < head) return -1;
    result = driver_compat_x64_guest_heap_alloc_alias(
        guest, layout->skb_size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &skb);
    if (result != 0) return result < 0 ? -1 : 0;
    if (linux_guest_write_u64(guest, skb + layout->skb_next_offset, 0U) != 0 ||
        linux_guest_write_u64(guest, skb + layout->skb_dev_offset, 0U) != 0 ||
        linux_guest_write_u16(guest, skb + 180U, 0U) != 0 ||
        linux_guest_write_u16(guest, skb + 182U, unset_header) != 0 ||
        linux_guest_write_u16(guest, skb + 184U, unset_header) != 0 ||
        linux_guest_write_u16(guest, skb + layout->skb_mac_header_offset,
                             unset_header) != 0 ||
        linux_guest_write_u32(guest, skb + layout->skb_len_offset, 0U) != 0 ||
        linux_guest_write_u32(guest, skb + layout->skb_data_len_offset, 0U) != 0 ||
        linux_guest_write_u32(guest, skb + layout->skb_truesize_offset,
                             truesize) != 0 ||
        linux_guest_write_u32(guest, skb + layout->skb_tail_offset, 0U) != 0 ||
        linux_guest_write_u32(guest, skb + layout->skb_end_offset, 1600U) != 0 ||
        linux_guest_write_u64(guest, skb + layout->skb_head_offset, head) != 0 ||
        linux_guest_write_u64(guest, skb + layout->skb_data_offset, head) != 0 ||
        linux_guest_write_u32(guest, skb + layout->skb_users_offset, 1U) != 0 ||
        linux_guest_write_u64(guest, skb + layout->skb_destructor_offset, 0U) != 0 ||
        linux_guest_write_u64(guest, skb + layout->skb_refdst_offset, 0U) != 0 ||
        linux_guest_write_u64(guest, skb + layout->skb_nfct_offset, 0U) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, skb + layout->skb_active_extensions_offset,
            &(uint8_t){0U}, 1U) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, skb + layout->skb_cloned_flags_offset,
            &(uint8_t){0x20U}, 1U) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, shared_info, shared, sizeof(shared)) != 0 ||
        linux_guest_write_u32(
            guest, shared_info + layout->shared_info_dataref_offset,
            dataref) != 0) {
        if (driver_compat_x64_guest_heap_free_alias(guest, skb) != 0)
            runner->skb_reserved = 20U;
        return -1;
    }
    runner->skb_allocations[skb_slot] = (driver_compat_linux_skb_allocation_t){
        .skb_address = skb,
        .head_address = head,
        .head_allocation_size = 1920U,
        .active = 1U,
        .owner_kind = DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG,
        .page_frag_slot = frag_slot,
    };
    runner->skb_allocation_count++;
    runner->page_frags[frag_slot].skb_allocation_slot = skb_slot;
    runner->page_frags[frag_slot].state =
        DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA;
    if (!linux_skb_allocation_table_valid(runner, guest) ||
        !linux_page_frag_table_valid(runner))
        return -1;
    *return_value = skb;
    return 0;
}

static int linux_page_frag_release_backing(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint32_t frag_slot) {
    driver_compat_linux_page_frag_t saved_frag;
    driver_compat_x64_instance_t *mutable_guest;
    uint64_t saved_rdi, saved_rsi, page_handle, ignored = 0U;
    if (!runner || !guest || frag_slot >= DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX ||
        !linux_page_frag_table_valid(runner))
        return -1;
    saved_frag = runner->page_frags[frag_slot];
    if (saved_frag.active != 1U ||
        saved_frag.state != DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_RELEASED ||
        saved_frag.reference_count != 0U || saved_frag.dma_address ||
        saved_frag.skb_allocation_slot != UINT32_MAX)
        return -1;
    page_handle = saved_frag.page_handle;
    if (driver_compat_linux_page_frag_record_destroy(
            runner, saved_frag.base_address) != 0)
        return -1;
    mutable_guest = (driver_compat_x64_instance_t *)(uintptr_t)guest;
    saved_rdi = mutable_guest->gpr[DRIVER_COMPAT_X64_RDI];
    saved_rsi = mutable_guest->gpr[DRIVER_COMPAT_X64_RSI];
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = page_handle;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = 0U;
    int result = shim_free_pages_struct(
        runner, DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT,
        mutable_guest, &ignored);
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = saved_rdi;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved_rsi;
    if (result != 0) {
        saved_frag.active = 2U;
        runner->page_frags[frag_slot] = saved_frag;
        runner->page_frag_count++;
        return -1;
    }
    return 0;
}

static int shim_skb_put(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint64_t skb, head, data, dev, next, destructor, refdst, nfct;
    uint64_t return_address, shared_info, alias_size;
    uint32_t len, data_len, users, truesize, tail, end, requested;
    uint32_t dataref = 0U;
    uint8_t extensions, clone_flags, shared_state[320];
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (guest->gpr[DRIVER_COMPAT_X64_RSI] > UINT32_MAX || !skb || (skb & 7U))
        return -1;
    requested = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation) return -1;
    layout = &runner->guest_skb_layout;
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset, &head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset, &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_dev_offset, &dev) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_next_offset, &next) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_refdst_offset,
                               &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_nfct_offset, &nfct) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset, &users) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &clone_flags, sizeof(clone_flags)) != 0)
        return -1;
    int head_owner_ok = linux_skb_head_owner_valid(
        runner, guest, allocation, skb, &alias_size);
    if (head != allocation->head_address ||
        (allocation->dev_address && dev != allocation->dev_address) ||
        next || destructor || refdst || nfct || extensions ||
        !linux_skb_head_flags_ok(allocation, clone_flags)) {
                                                                                        return -1;
    }
    if (users != 1U || data_len != 0U || end < tail ||
        allocation->head_allocation_size < layout->shared_info_size ||
        end != allocation->head_allocation_size -
                   layout->shared_info_size || data < head ||
        data - head > tail || tail < data - head ||
        len != tail - (data - head) ||
        truesize != end + 256U + layout->shared_info_size) {
                                                                                return -1;
    }
    if (!head_owner_ok) return -1;
    shared_info = head + end;
    if (shared_info < head || layout->shared_info_size > sizeof(shared_state) ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info, shared_state, layout->shared_info_size) != 0 ||
        linux_guest_read_u32(
            guest, shared_info + layout->shared_info_dataref_offset,
            &dataref) != 0) {
                        return -1;
    }
    for (uint32_t i = 0; i < layout->shared_info_size; ++i) {
        uint8_t expected =
            (i >= layout->shared_info_dataref_offset &&
             i < layout->shared_info_dataref_offset + sizeof(dataref))
                ? (uint8_t)(dataref >> ((i -
                    layout->shared_info_dataref_offset) * 8U)) : 0U;
        if (shared_state[i] != expected) {
                                                return -1;
        }
    }
    /* skb_put panics on tailroom exhaustion in Linux. The isolated runner
     * rejects before touching fields, with the same tail/data/length bounds. */
    if (requested > end - tail || requested > UINT32_MAX - len ||
        head > UINT64_MAX - tail) {
                                return -1;
    }
    return_address = head + tail;
    if (!guest_span_ok(guest, return_address, requested, 1U)) {
                        return -1;
    }
    if (linux_skb_guest_write32(
            guest, skb, layout->skb_tail_offset, tail + requested) != 0 ||
        linux_skb_guest_write32(
            guest, skb, layout->skb_len_offset, len + requested) != 0) {
        (void)linux_skb_guest_write32(
            guest, skb, layout->skb_tail_offset, tail);
        (void)linux_skb_guest_write32(
            guest, skb, layout->skb_len_offset, len);
        return -1;
    }
    *return_value = return_address;
    return 0;
}

/* Bounded Ubuntu 6.8 __skb_pad path used by e1000_xmit_frame: pad is exactly
 * ETH_ZLEN - skb->len (1..59), free_on_error is true, and the fast linear
 * unshared branch only zeroes tailroom without changing skb length/tail. */
static int shim_skb_pad(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint64_t skb, head, data, next, destructor, refdst, nfct, alias_size;
    uint32_t pad_arg, free_on_error, len, data_len, users, tail, end, truesize;
    uint32_t data_offset, dataref;
    uint8_t nr_frags, shinfo_flags;
    uint64_t frag_list;
    uint8_t extensions, cloned_flags;
    uint8_t zeros[59] = {0};
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!skb || (skb & 7U) || guest->gpr[DRIVER_COMPAT_X64_RSI] > 59U ||
        guest->gpr[DRIVER_COMPAT_X64_RDX] != 1U)
        return -1;
    pad_arg = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    free_on_error = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!pad_arg) return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation || allocation->owner_kind !=
            DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE)
        return -1;
    layout = &runner->guest_skb_layout;
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset, &head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset, &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_next_offset, &next) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_refdst_offset, &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_nfct_offset, &nfct) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset, &users) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &cloned_flags, sizeof(cloned_flags)) != 0 ||
        head != allocation->head_address || next || destructor || refdst || nfct ||
        extensions || cloned_flags || users != 1U || data_len ||
        len > 59U || pad_arg != 60U - len || end < tail || data < head ||
        data - head > tail || len != tail - (uint32_t)(data - head) ||
        allocation->head_allocation_size < layout->shared_info_size ||
        end != allocation->head_allocation_size - layout->shared_info_size ||
        truesize != end + 256U + layout->shared_info_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, allocation->head_address, &alias_size) != 0 ||
        alias_size != allocation->head_allocation_size)
        return -1;
    data_offset = (uint32_t)(data - head);
    if (data_offset > end || len > end - data_offset || tail > end ||
        pad_arg > end - tail || head > UINT64_MAX - tail ||
        !guest_span_ok(guest, head + tail, pad_arg, 1U))
        return -1; /* Expansion/linearize path is not part of this profile. */
    if (head > UINT64_MAX - end || end - tail > UINT32_MAX ||
        guest_span_ok(guest, head + end, layout->shared_info_size, 0U) == 0 ||
        linux_guest_read_u32(
            guest, head + end + layout->shared_info_dataref_offset,
            &dataref) != 0 || dataref != 1U ||
        linux_guest_read_u64(
            guest, head + end + layout->shared_info_frag_list_offset,
            &frag_list) != 0 || frag_list ||
        driver_compat_x64_guest_copy_from(
            guest, head + end + layout->shared_info_nr_frags_offset,
            &nr_frags, sizeof(nr_frags)) != 0 || nr_frags ||
        driver_compat_x64_guest_copy_from(
            guest, head + end + layout->shared_info_flags_offset,
            &shinfo_flags, sizeof(shinfo_flags)) != 0 || shinfo_flags)
        return -1;
    if (driver_compat_x64_guest_copy_to(
            guest, head + tail, zeros, pad_arg) != 0)
        return -1;
    *return_value = 0U;
    (void)free_on_error;
    (void)shim_id;
    return 0;
}

/* e1000_xmit_frame uses skb_copy_bits only to read four bytes from its linear
 * Ethernet/network header or checksum-start prefix into a stack local.  This
 * profile accepts only tracked private linear skbs and refuses any fragment,
 * cloned head, unsupported length, or out-of-range read. */
static int shim_skb_copy_bits(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint64_t skb, head, data, to, next, destructor, refdst, nfct, alias_size;
    uint32_t offset_arg, len, len_arg, data_len, users, tail, end, truesize;
    uint32_t data_offset, dataref;
    uint8_t extensions, cloned_flags, nr_frags, shinfo_flags;
    uint64_t frag_list;
    uint8_t copied[4];
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!skb || (skb & 7U) ||
        guest->gpr[DRIVER_COMPAT_X64_RSI] > INT32_MAX ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] != sizeof(copied))
        return -1;
    offset_arg = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    to = guest->gpr[DRIVER_COMPAT_X64_RDX];
    len_arg = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation || allocation->owner_kind !=
            DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE)
        return -1;
    layout = &runner->guest_skb_layout;
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset, &head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset, &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_next_offset, &next) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_refdst_offset, &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_nfct_offset, &nfct) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset, &users) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &cloned_flags, sizeof(cloned_flags)) != 0 ||
        head != allocation->head_address || next || destructor || refdst || nfct ||
        extensions || cloned_flags || users != 1U || data_len || end < tail ||
        data < head || data - head > tail ||
        len != tail - (uint32_t)(data - head) ||
        allocation->head_allocation_size < layout->shared_info_size ||
        end != allocation->head_allocation_size - layout->shared_info_size ||
        truesize != end + 256U + layout->shared_info_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, allocation->head_address, &alias_size) != 0 ||
        alias_size != allocation->head_allocation_size)
        return -1;
    data_offset = (uint32_t)(data - head);
    if (offset_arg > len || len_arg > len - offset_arg ||
        data_offset > tail || offset_arg > tail - data_offset ||
        len_arg > tail - data_offset - offset_arg ||
        head > UINT64_MAX - data_offset - offset_arg ||
        !guest_span_ok(guest, to, len_arg, 1U))
        return -1;
    uint64_t shared_info = head + end;
    if (head > UINT64_MAX - end ||
        !guest_span_ok(guest, shared_info, layout->shared_info_size, 0U) ||
        linux_guest_read_u32(
            guest, shared_info + layout->shared_info_dataref_offset,
            &dataref) != 0 || dataref != 1U ||
        linux_guest_read_u64(
            guest, shared_info + layout->shared_info_frag_list_offset,
            &frag_list) != 0 || frag_list ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info + layout->shared_info_nr_frags_offset,
            &nr_frags, sizeof(nr_frags)) != 0 || nr_frags ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info + layout->shared_info_flags_offset,
            &shinfo_flags, sizeof(shinfo_flags)) != 0 || shinfo_flags ||
        driver_compat_x64_guest_copy_from(
            guest, head + data_offset + offset_arg,
            copied, len_arg) != 0 ||
        driver_compat_x64_guest_copy_to(guest, to, copied, len_arg) != 0)
        return -1;
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

/* Exact trivial __pskb_pull_tail case: delta==0 on an owned, private,
 * linear skb returns skb_tail_pointer without changing state.  The e1000e
 * callsites normally request bytes from non-linear data; those require the
 * Ubuntu skb_frag_t layout and tracked fragment leases, which this profile
 * does not yet carry.  Such requests are rejected instead of copying from an
 * untracked fragment or claiming a pull succeeded. */
static int shim_pskb_pull_tail(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint64_t skb, head, data, next, destructor, refdst, nfct, alias_size;
    uint32_t delta, len, data_len, users, truesize, tail, end, dataref;
    uint8_t extensions, cloned_flags, nr_frags, shinfo_flags;
    uint64_t frag_list, shared_info;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!skb || (skb & 7U) ||
        guest->gpr[DRIVER_COMPAT_X64_RSI] > INT32_MAX)
        return -1;
    delta = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation || allocation->owner_kind !=
            DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE)
        return -1;
    layout = &runner->guest_skb_layout;
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset, &head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset, &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_next_offset, &next) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_refdst_offset, &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_nfct_offset, &nfct) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset, &users) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &cloned_flags, sizeof(cloned_flags)) != 0 ||
        head != allocation->head_address || next || destructor || refdst || nfct ||
        extensions || cloned_flags || users != 1U || data_len || end < tail ||
        data < head || data - head > tail ||
        len != tail - (uint32_t)(data - head) ||
        allocation->head_allocation_size < layout->shared_info_size ||
        end != allocation->head_allocation_size - layout->shared_info_size ||
        truesize != end + 256U + layout->shared_info_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, allocation->head_address, &alias_size) != 0 ||
        alias_size != allocation->head_allocation_size) {
        return -1;
    }
    if (delta != 0U) return -1; /* Nonlinear copy path is not represented. */
    if (head > UINT64_MAX - end) return -1;
    shared_info = head + end;
    if (!guest_span_ok(guest, shared_info, layout->shared_info_size, 0U) ||
        linux_guest_read_u32(
            guest, shared_info + layout->shared_info_dataref_offset,
            &dataref) != 0 || dataref != 1U ||
        linux_guest_read_u64(
            guest, shared_info + layout->shared_info_frag_list_offset,
            &frag_list) != 0 || frag_list ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info + layout->shared_info_nr_frags_offset,
            &nr_frags, sizeof(nr_frags)) != 0 || nr_frags ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info + layout->shared_info_flags_offset,
            &shinfo_flags, sizeof(shinfo_flags)) != 0 || shinfo_flags ||
        head > UINT64_MAX - tail)
        return -1;
    *return_value = head + tail;
    (void)shim_id;
    return 0;
}

static int shim_skb_trim(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint64_t skb, head, data, dev, next, destructor, refdst, nfct, alias_size;
    uint32_t len, data_len, users, truesize, tail, end, requested, data_offset;
    uint32_t dataref = 0U;
    uint8_t extensions, clone_flags, shared_state[320];
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!skb || (skb & 7U) ||
        guest->gpr[DRIVER_COMPAT_X64_RSI] > UINT32_MAX)
        return -1;
    requested = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation) return -1;
    layout = &runner->guest_skb_layout;
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset, &head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset, &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_dev_offset, &dev) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_next_offset, &next) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_refdst_offset,
                               &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_nfct_offset, &nfct) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset, &users) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &clone_flags, sizeof(clone_flags)) != 0 ||
        head != allocation->head_address ||
        (allocation->dev_address && dev != allocation->dev_address) ||
        next || destructor || refdst || nfct || extensions || clone_flags ||
        users != 1U || data_len != 0U || end < tail ||
        allocation->head_allocation_size < layout->shared_info_size ||
        end != allocation->head_allocation_size - layout->shared_info_size ||
        data < head || data - head > tail ||
        len != tail - (data - head) ||
        truesize != end + 256U + layout->shared_info_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, allocation->head_address, &alias_size) != 0 ||
        alias_size != allocation->head_allocation_size)
        return -1;
    data_offset = (uint32_t)(data - head);
    if (data_offset > end || len > end - data_offset) return -1;
    uint64_t shared_info = head + end;
    if (shared_info < head || layout->shared_info_size > sizeof(shared_state) ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info, shared_state, layout->shared_info_size) != 0 ||
        linux_guest_read_u32(
            guest, shared_info + layout->shared_info_dataref_offset,
            &dataref) != 0 || dataref != 1U)
        return -1;
    for (uint32_t i = 0; i < layout->shared_info_size; ++i) {
        uint8_t expected =
            (i >= layout->shared_info_dataref_offset &&
             i < layout->shared_info_dataref_offset + sizeof(dataref))
                ? (uint8_t)(dataref >> ((i -
                    layout->shared_info_dataref_offset) * 8U)) : 0U;
        if (shared_state[i] != expected) return -1;
    }
    /* Linux skb_trim is linear-only in this supported profile: it leaves
     * requests >= len unchanged and otherwise moves tail back to data+len.
     * Nonlinear, shared, cloned, GSO, or externally-owned objects fail closed. */
    if (requested < len) {
        uint32_t new_tail = data_offset + requested;
        if (linux_skb_guest_write32(
                guest, skb, layout->skb_len_offset, requested) != 0)
            return -1;
        if (linux_skb_guest_write32(
                guest, skb, layout->skb_tail_offset, new_tail) != 0) {
            (void)linux_skb_guest_write32(
                guest, skb, layout->skb_len_offset, len);
            return -1;
        }
    }
    *return_value = 0U;
    return 0;
}

/* Pinned Ubuntu 6.8 e1000 jumbo-RX callsite: ___pskb_trim(skb, len - 4)
 * removes only the Ethernet FCS from the last tracked order-0 page fragment.
 * This narrow branch mirrors v6.8's partial-fragment path and rejects cloned,
 * frag-list, GSO, mapped-DMA, unowned-page, and condense-to-linear cases. */
static int shim_pskb_trim(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint32_t page_slots[17];
    uint64_t skb, head, data, dev, sk, next, destructor, refdst, nfct;
    uint64_t alias_size, shared_info, frag_list;
    uint32_t len, data_len, users, truesize, tail, end, requested;
    uint32_t base_truesize, total_frag_bytes = 0U, head_len, data_offset;
    uint32_t page_refcount, page_mapcount;
    uint8_t extensions, clone_flags, nr_frags, flags;
    uint8_t shared_state[320], frag_bytes[16];
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!skb || (skb & 7U) || guest->gpr[DRIVER_COMPAT_X64_RSI] > UINT32_MAX)
        return -1;
    requested = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation || allocation->owner_kind !=
            DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE)
        return -1;
    layout = &runner->guest_skb_layout;
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset, &head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset, &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_dev_offset, &dev) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_sk_offset, &sk) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_next_offset, &next) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_refdst_offset, &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_nfct_offset, &nfct) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset, &users) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &clone_flags, sizeof(clone_flags)) != 0 ||
        head != allocation->head_address || !dev || sk || next || destructor ||
        refdst || nfct || extensions || clone_flags || users != 1U ||
        data_len == 0U || len <= 4U || requested != len - 4U || end < tail ||
        data < head || data - head > tail ||
        !linux_netdev_lifecycle_find(runner, dev) ||
        linux_netdev_lifecycle_find(runner, dev)->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        allocation->head_allocation_size < layout->shared_info_size ||
        end != allocation->head_allocation_size - layout->shared_info_size ||
        truesize < end + 256U + layout->shared_info_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, head, &alias_size) != 0 ||
        alias_size != allocation->head_allocation_size)
        return -1;
    data_offset = (uint32_t)(data - head);
    if (tail < data_offset || end < tail) return -1;
    head_len = tail - data_offset;
    if (head_len > len || data_len != len - head_len || requested <= head_len ||
        end - tail >= data_len || /* skb_condense would pull/linearize */
        head > UINT64_MAX - end)
        return -1;
    shared_info = head + end;
    if (!guest_span_ok(guest, shared_info, layout->shared_info_size, 0U) ||
        linux_guest_read_u64(
            guest, shared_info + layout->shared_info_frag_list_offset,
            &frag_list) != 0 || frag_list ||
        linux_guest_read_u32(
            guest, shared_info + layout->shared_info_dataref_offset,
            &base_truesize) != 0 || base_truesize != 1U ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info + layout->shared_info_nr_frags_offset,
            &nr_frags, sizeof(nr_frags)) != 0 ||
        !nr_frags || nr_frags > layout->max_skb_frags ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info + layout->shared_info_flags_offset,
            &flags, sizeof(flags)) != 0 || flags ||
        layout->shared_info_size > sizeof(shared_state) ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info, shared_state, layout->shared_info_size) != 0)
        return -1;
    for (uint32_t i = 0; i < layout->shared_info_size; ++i) {
        int allowed =
            (i == layout->shared_info_nr_frags_offset) ||
            (i >= layout->shared_info_dataref_offset &&
             i < layout->shared_info_dataref_offset + sizeof(uint32_t));
        for (uint32_t frag = 0; frag < nr_frags && !allowed; ++frag) {
            uint32_t begin = layout->shared_info_frags_offset +
                frag * layout->skb_frag_size;
            if (i >= begin && i < begin + layout->skb_frag_size) allowed = 1;
        }
        if (!allowed && shared_state[i] != 0U) return -1;
    }
    base_truesize = end + 256U + layout->shared_info_size;
    if (nr_frags > (UINT32_MAX - base_truesize) / runner->guest_page_size ||
        truesize != base_truesize + nr_frags * runner->guest_page_size)
        return -1;
    for (uint32_t i = 0; i < nr_frags; ++i) {
        uint64_t frag_address = shared_info + layout->shared_info_frags_offset +
            i * layout->skb_frag_size;
        uint64_t page_handle;
        uint32_t frag_len, frag_offset, page_slot;
        if (driver_compat_x64_guest_copy_from(
                guest, frag_address, frag_bytes, sizeof(frag_bytes)) != 0 ||
            driver_compat_x64_guest_copy_from(
                guest, frag_address + layout->skb_frag_page_offset,
                &page_handle, sizeof(page_handle)) != 0 ||
            linux_guest_read_u32(
                guest, frag_address + layout->skb_frag_len_offset,
                &frag_len) != 0 ||
            linux_guest_read_u32(
                guest, frag_address + layout->skb_frag_offset_offset,
                &frag_offset) != 0 || !page_handle || !frag_len ||
            frag_offset > runner->guest_page_size ||
            frag_len > runner->guest_page_size - frag_offset ||
            frag_len > UINT32_MAX - total_frag_bytes)
            return -1;
        page_slot = linux_page_allocation_find_handle(runner, page_handle);
        if (page_slot == UINT32_MAX ||
            runner->page_allocations[page_slot].order != 0U ||
            runner->page_allocations[page_slot].size != runner->guest_page_size ||
            runner->page_allocations[page_slot].dma_state != LINUX_PAGE_DMA_CPU ||
            runner->page_allocations[page_slot].dma_direction !=
                LINUX_DMA_FROM_DEVICE ||
            runner->page_allocations[page_slot].skb_frag_refs != 0U ||
            frag_offset < runner->page_allocations[page_slot].dma_offset ||
            frag_offset + frag_len >
                runner->page_allocations[page_slot].dma_offset +
                    runner->page_allocations[page_slot].dma_size ||
            linux_guest_read_u32(
                guest, page_handle + runner->guest_struct_page_refcount_offset,
                &page_refcount) != 0 || page_refcount != 1U ||
            linux_guest_read_u32(
                guest, page_handle + runner->guest_struct_page_mapcount_offset,
                &page_mapcount) != 0 || page_mapcount != UINT32_MAX)
            return -1;
        for (uint32_t prior = 0; prior < i; ++prior)
            if (page_slots[prior] == page_slot) return -1;
        page_slots[i] = page_slot;
        total_frag_bytes += frag_len;
    }
    if (total_frag_bytes != data_len) return -1;
    uint64_t last_frag = shared_info + layout->shared_info_frags_offset +
        (nr_frags - 1U) * layout->skb_frag_size;
    uint32_t last_len;
    if (linux_guest_read_u32(
            guest, last_frag + layout->skb_frag_len_offset, &last_len) != 0 ||
        last_len < 4U)
        return -1;
    /* Prepare page owner pins before changing guest-visible packet metadata. */
    for (uint32_t i = 0; i < nr_frags; ++i)
        runner->page_allocations[page_slots[i]].skb_frag_refs = 1U;
    if (linux_guest_write_u32(guest, last_frag + layout->skb_frag_len_offset,
                              last_len - 4U) != 0 ||
        linux_skb_guest_write32(guest, skb, layout->skb_data_len_offset,
                                data_len - 4U) != 0 ||
        linux_skb_guest_write32(guest, skb, layout->skb_len_offset,
                                requested) != 0) {
        (void)linux_guest_write_u32(
            guest, last_frag + layout->skb_frag_len_offset, last_len);
        (void)linux_skb_guest_write32(
            guest, skb, layout->skb_data_len_offset, data_len);
        (void)linux_skb_guest_write32(guest, skb, layout->skb_len_offset, len);
        for (uint32_t i = 0; i < nr_frags; ++i)
            runner->page_allocations[page_slots[i]].skb_frag_refs = 0U;
        return -1;
    }
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

static int shim_eth_type_trans(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint64_t skb, dev, head, data, old_dev, dev_addr, shared_info;
    uint64_t return_protocol;
    uint32_t len, data_len, tail, end, truesize, users, dataref = 0U;
    uint32_t data_offset, mac_header;
    uint16_t protocol, old_protocol, old_mac_header;
    uint8_t address_length, header[14], destination[6], device_address[6];
    uint8_t broadcast[6], pkt_type_byte, new_pkt_type, shared_state[320];
    uint8_t clone_flags, extensions;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    dev = guest->gpr[DRIVER_COMPAT_X64_RSI];
    layout = &runner->guest_skb_layout;
    if (!skb || (skb & 7U) || !dev || (dev & 7U) ||
        !guest_span_ok(guest, dev, layout->net_device_size, 0U) ||
        driver_compat_x64_guest_copy_from(
            guest, dev + layout->net_device_addr_len_offset,
            &address_length, sizeof(address_length)) != 0 ||
        address_length != 6U ||
        linux_guest_read_u64(guest, dev + layout->net_device_dev_addr_offset,
                             &dev_addr) != 0 || !dev_addr ||
        !guest_span_ok(guest, dev_addr, sizeof(device_address), 0U) ||
        !guest_span_ok(guest, dev + layout->net_device_broadcast_offset,
                       sizeof(broadcast), 0U) ||
        driver_compat_x64_guest_copy_from(
            guest, dev_addr, device_address, sizeof(device_address)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, dev + layout->net_device_broadcast_offset,
            broadcast, sizeof(broadcast)) != 0)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation) return -1;
    uint64_t head_alias_size = 0U;
    int head_owner_ok = linux_skb_head_owner_valid(
        runner, guest, allocation, skb, &head_alias_size);
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset, &head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset, &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_dev_offset, &old_dev) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset, &users) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &clone_flags, sizeof(clone_flags)) != 0 ||
        head != allocation->head_address ||
        (allocation->dev_address && allocation->dev_address != dev) ||
        (old_dev && old_dev != dev) || data_len || extensions ||
        !linux_skb_head_flags_ok(allocation, clone_flags) ||
        users != 1U || end < tail || end + layout->shared_info_size !=
            allocation->head_allocation_size || data < head || data - head > tail ||
        len != tail - (data - head) ||
        truesize != end + 256U + layout->shared_info_size ||
        !guest_span_ok(guest, data, len, 0U) || len < sizeof(header) ||
        !head_owner_ok)
        return -1;
    data_offset = (uint32_t)(data - head);
    if (data_offset > UINT16_MAX || data_offset > UINT32_MAX - sizeof(header) ||
        data_offset + sizeof(header) > tail ||
        driver_compat_x64_guest_copy_from(
            guest, data, header, sizeof(header)) != 0)
        return -1;
    shared_info = head + end;
    if (shared_info < head || layout->shared_info_size > sizeof(shared_state) ||
        driver_compat_x64_guest_copy_from(
            guest, shared_info, shared_state, layout->shared_info_size) != 0 ||
        linux_guest_read_u32(
            guest, shared_info + layout->shared_info_dataref_offset,
            &dataref) != 0 || dataref != 1U)
        return -1;
    for (uint32_t i = 0; i < layout->shared_info_size; ++i) {
        uint8_t expected =
            (i >= layout->shared_info_dataref_offset &&
             i < layout->shared_info_dataref_offset + sizeof(dataref))
                ? (uint8_t)(dataref >> ((i -
                    layout->shared_info_dataref_offset) * 8U)) : 0U;
        if (shared_state[i] != expected) return -1;
    }
    /* The network core path here supports only complete linear Ethernet-II
     * frames. VLAN and IEEE 802.3/LLC parsing require additional state and are
     * rejected without changing the skb. */
    uint16_t wire_type = ((uint16_t)header[12] << 8) | header[13];
    if (wire_type <= 1500U || wire_type == 0x8100U || wire_type == 0x88A8U)
        return -1;
    for (uint32_t i = 0; i < sizeof(destination); ++i)
        destination[i] = header[i];
    int is_broadcast = 1;
    int is_device_address = 1;
    for (uint32_t i = 0; i < sizeof(destination); ++i) {
        if (destination[i] != broadcast[i]) is_broadcast = 0;
        if (destination[i] != device_address[i]) is_device_address = 0;
    }
    if (destination[0] & 1U)
        new_pkt_type = is_broadcast
            ? 1U /* PACKET_BROADCAST */ : 2U /* PACKET_MULTICAST */;
    else
        new_pkt_type = is_device_address
            ? 0U /* PACKET_HOST */ : 3U /* PACKET_OTHERHOST */;
    if (driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_pkt_type_offset,
            &pkt_type_byte, sizeof(pkt_type_byte)) != 0 ||
        linux_guest_read_u16(guest, skb + layout->skb_protocol_offset,
                             &old_protocol) != 0 ||
        linux_guest_read_u16(guest, skb + layout->skb_mac_header_offset,
                             &old_mac_header) != 0)
        return -1;
    protocol = (uint16_t)header[12] | ((uint16_t)header[13] << 8);
    return_protocol = protocol;
    mac_header = data_offset;
    if (data > UINT64_MAX - sizeof(header)) return -1;
    if (linux_guest_write_u64(guest, skb + layout->skb_dev_offset, dev) != 0 ||
        linux_guest_write_u16(guest, skb + layout->skb_protocol_offset,
                              protocol) != 0 ||
        linux_guest_write_u16(guest, skb + layout->skb_mac_header_offset,
                              (uint16_t)mac_header) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, skb + layout->skb_pkt_type_offset,
            &(uint8_t){(uint8_t)((pkt_type_byte & 0xF8U) | new_pkt_type)},
            sizeof(pkt_type_byte)) != 0 ||
        linux_guest_write_u64(guest, skb + layout->skb_data_offset,
                              data + sizeof(header)) != 0 ||
        linux_skb_guest_write32(
            guest, skb, layout->skb_len_offset, len - sizeof(header)) != 0) {
        (void)linux_guest_write_u64(
            guest, skb + layout->skb_dev_offset, old_dev);
        (void)linux_guest_write_u64(
            guest, skb + layout->skb_data_offset, data);
        (void)linux_guest_write_u16(
            guest, skb + layout->skb_protocol_offset, old_protocol);
        (void)linux_guest_write_u16(
            guest, skb + layout->skb_mac_header_offset, old_mac_header);
        (void)driver_compat_x64_guest_copy_to(
            guest, skb + layout->skb_pkt_type_offset, &pkt_type_byte,
            sizeof(pkt_type_byte));
        (void)linux_skb_guest_write32(guest, skb, layout->skb_len_offset, len);
        return -1;
    }
    *return_value = return_protocol;
    return 0;
}

static int shim_napi_gro_receive(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_napi_layout_t *napi_layout;
    const driver_compat_linux_skb_layout_t *skb_layout;
    driver_compat_linux_skb_allocation_t *allocation = NULL;
    uint64_t napi, skb, napi_dev, skb_dev, head, data, next, destructor;
    uint64_t refdst, nfct, frame_start, alias_size = 0U, frame_length;
    uint32_t len, data_len, users, truesize, tail, end;
    uint16_t mac_header = 0U;
    uint8_t extensions, clone_flags;
    static uint8_t frame[OS_NETDEV_ETHERNET_MAX_FRAME];
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    skb = guest->gpr[DRIVER_COMPAT_X64_RSI];
    napi_layout = &runner->guest_napi_layout;
    skb_layout = &runner->guest_skb_layout;
    if (!napi || (napi & 7U) || !skb || (skb & 7U) ||
        !guest_span_ok(guest, napi, napi_layout->napi_size, 0U) ||
        !guest_span_ok(guest, skb, skb_layout->skb_size, 0U) ||
        linux_guest_read_u64(
            guest, napi + napi_layout->napi_dev_offset, &napi_dev) != 0 ||
        linux_guest_read_u64(
            guest, skb + skb_layout->skb_dev_offset, &skb_dev) != 0 ||
        !napi_dev || !skb_dev || napi_dev != skb_dev)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation) return -1;
    if (linux_skb_guest_read64(guest, skb, skb_layout->skb_head_offset,
                               &head) != 0 ||
        linux_skb_guest_read64(guest, skb, skb_layout->skb_data_offset,
                               &data) != 0 ||
        linux_skb_guest_read64(guest, skb, skb_layout->skb_next_offset,
                               &next) != 0 ||
        linux_skb_guest_read64(guest, skb, skb_layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, skb_layout->skb_refdst_offset,
                               &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, skb_layout->skb_nfct_offset,
                               &nfct) != 0 ||
        linux_skb_guest_read32(guest, skb, skb_layout->skb_len_offset,
                               &len) != 0 ||
        linux_skb_guest_read32(guest, skb, skb_layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, skb_layout->skb_users_offset,
                               &users) != 0 ||
        linux_skb_guest_read32(guest, skb, skb_layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read32(guest, skb, skb_layout->skb_tail_offset,
                               &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, skb_layout->skb_end_offset,
                               &end) != 0 ||
        linux_guest_read_u16(
            guest, skb + skb_layout->skb_mac_header_offset,
            &mac_header) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + skb_layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + skb_layout->skb_cloned_flags_offset,
            &clone_flags, sizeof(clone_flags)) != 0)
        return -1;
    int head_owner_ok = linux_skb_head_owner_valid(
        runner, guest, allocation, skb, &alias_size);
    if (head_owner_ok &&
        allocation->owner_kind == DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG) {
        /* This skb is about to be delivered and consumed. The page-frag must
         * already be in CPU ownership, not still DMA/device-owned. */
        uint32_t slot = allocation->page_frag_slot;
        if (slot >= DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX ||
            runner->page_frags[slot].state !=
                DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED)
            head_owner_ok = 0;
    }
    if (head != allocation->head_address ||
        (allocation->dev_address && skb_dev != allocation->dev_address) ||
        next || destructor || refdst || nfct || extensions || data_len ||
        users != 1U || end < tail ||
        end + skb_layout->shared_info_size !=
            allocation->head_allocation_size ||
        data < head || data - head > tail ||
        len > tail - (data - head) ||
        truesize != end + 256U + skb_layout->shared_info_size ||
        !linux_skb_head_flags_ok(allocation, clone_flags) ||
        !head_owner_ok)
        return -1;
    /* eth_type_trans() has already validated the Ethernet-II header and pulled
     * exactly 14 bytes. Recover the complete on-wire frame from mac_header so
     * the OS network stack sees the same bytes the NIC delivered. */
    frame_length = (uint64_t)len + 14U;
    if (frame_length < OS_NETDEV_ETHERNET_MIN_FRAME ||
        frame_length > OS_NETDEV_ETHERNET_MAX_FRAME ||
        head > UINT64_MAX - mac_header ||
        (frame_start = head + mac_header) > UINT64_MAX - 14U ||
        data != frame_start + 14U ||
        mac_header > tail ||
        frame_length > (uint64_t)tail - mac_header ||
        !guest_span_ok(guest, frame_start,
                       (uint32_t)frame_length, 0U) ||
        driver_compat_x64_guest_copy_from(
            guest, frame_start, frame, (uint32_t)frame_length) != 0)
        return -1;
            int rx_result = driver_compat_linux_netdev_bridge_rx(
        &runner->netdev_bridge, napi_dev, frame, (uint32_t)frame_length);
        if (rx_result != 0) return -1;
    if (linux_skb_consume(runner, guest, skb) != 0) return -1;
    *return_value = 3U; /* GRO_NORMAL: delivered to the OS network stack. */
    return 0;
}

static int shim_napi_consume_skb(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t budget;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    budget = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (budget > INT32_MAX || linux_skb_consume(
            runner, guest, guest->gpr[DRIVER_COMPAT_X64_RDI]) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

static int shim_consume_skb(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        linux_skb_consume(
            runner, guest, guest->gpr[DRIVER_COMPAT_X64_RDI]) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

static int shim_pskb_expand_head(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_skb_allocation_t *allocation = 0;
    uint64_t skb, old_head, data, dev, alias_size, new_head = 0U;
    uint32_t end, tail, len, data_len, users, truesize;
    uint64_t destructor, refdst, nfct;
    uint8_t extensions, clone_flags;
    uint8_t shared_state[320], buffer[SHIM_COPY_CHUNK];
    uint32_t dataref;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return -1;
    skb = guest->gpr[DRIVER_COMPAT_X64_RDI];
    /* The supported callgraph edge is e1000_tso.isra.0: (skb,0,0,0x820).
     * Other expansion shapes can rebase headers, pull fragments, invoke
     * destructors, or fail allocation and remain closed. */
    if (guest->gpr[DRIVER_COMPAT_X64_RSI] != 0U ||
        guest->gpr[DRIVER_COMPAT_X64_RDX] != 0U ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] != UINT64_C(0x820))
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation) return -1;
    layout = &runner->guest_skb_layout;
    if (linux_skb_guest_read64(guest, skb, layout->skb_head_offset,
                               &old_head) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_data_offset,
                               &data) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_dev_offset,
                               &dev) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_end_offset, &end) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_tail_offset, &tail) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_len_offset, &len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_data_len_offset,
                               &data_len) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_users_offset,
                               &users) != 0 ||
        linux_skb_guest_read32(guest, skb, layout->skb_truesize_offset,
                               &truesize) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_destructor_offset,
                               &destructor) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_refdst_offset,
                               &refdst) != 0 ||
        linux_skb_guest_read64(guest, skb, layout->skb_nfct_offset,
                               &nfct) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_active_extensions_offset,
            &extensions, sizeof(extensions)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, skb + layout->skb_cloned_flags_offset,
            &clone_flags, sizeof(clone_flags)) != 0 ||
        old_head != allocation->head_address || users != 1U ||
        (allocation->dev_address && dev != allocation->dev_address) ||
        destructor || refdst || nfct || extensions || clone_flags ||
        data_len || end + layout->shared_info_size !=
            allocation->head_allocation_size || end > allocation->head_allocation_size ||
        tail > end || data < old_head || data - old_head > tail ||
        len > tail - (data - old_head) ||
        truesize != end + 256U + layout->shared_info_size ||
        driver_compat_x64_guest_heap_alias_size(
            guest, allocation->head_address, &alias_size) != 0 ||
        alias_size != allocation->head_allocation_size)
        return -1;
    uint64_t shinfo = old_head + end;
    if (shinfo < old_head || layout->shared_info_size > sizeof(shared_state) ||
        driver_compat_x64_guest_copy_from(
            guest, shinfo, shared_state, layout->shared_info_size) != 0 ||
        linux_guest_read_u32(guest,
            shinfo + layout->shared_info_dataref_offset, &dataref) != 0 ||
        dataref != 1U)
        return -1;
    for (uint32_t i = 0; i < layout->shared_info_size; ++i) {
        uint8_t expected =
            (i >= layout->shared_info_dataref_offset &&
             i < layout->shared_info_dataref_offset + sizeof(dataref))
                ? (uint8_t)(dataref >> ((i -
                    layout->shared_info_dataref_offset) * 8U)) : 0U;
        if (shared_state[i] != expected) return -1;
    }
    int allocation_result = driver_compat_x64_guest_heap_alloc_alias(
        guest, allocation->head_allocation_size,
        runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &new_head);
    if (allocation_result > 0) {
        *return_value = (uint64_t)(int64_t)-12; /* -ENOMEM */
        return 0;
    }
    if (allocation_result != 0 || !new_head) return -1;
    for (uint32_t offset = 0; offset < allocation->head_allocation_size;) {
        uint32_t chunk = allocation->head_allocation_size - offset;
        if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
        if (driver_compat_x64_guest_copy_from(
                guest, old_head + offset, buffer, chunk) != 0 ||
            driver_compat_x64_guest_copy_to(
                guest, new_head + offset, buffer, chunk) != 0) {
            (void)driver_compat_x64_guest_heap_free_alias(guest, new_head);
            return -1;
        }
        offset += chunk;
    }
    uint64_t new_data = new_head + (data - old_head);
    if (new_data < new_head ||
        linux_skb_guest_write64(guest, skb, layout->skb_head_offset,
                                new_head) != 0 ||
        linux_skb_guest_write64(guest, skb, layout->skb_data_offset,
                                new_data) != 0) {
        (void)linux_skb_guest_write64(guest, skb, layout->skb_head_offset,
                                      old_head);
        (void)linux_skb_guest_write64(guest, skb, layout->skb_data_offset,
                                      data);
        (void)driver_compat_x64_guest_heap_free_alias(guest, new_head);
        return -1;
    }
    if (driver_compat_x64_guest_heap_free_alias(guest, old_head) != 0) {
        (void)linux_skb_guest_write64(guest, skb, layout->skb_head_offset,
                                      old_head);
        (void)linux_skb_guest_write64(guest, skb, layout->skb_data_offset,
                                      data);
        (void)driver_compat_x64_guest_heap_free_alias(guest, new_head);
        return -1;
    }
    allocation->head_address = new_head;
    *return_value = 0U;
    return 0;
}

#define LINUX_DQL_MAX_LIMIT \
    ((UINT32_MAX / 2U) - (UINT32_MAX / 16U))

/* Linux's netdev_init_one_queue() calls dql_init(&queue->dql, HZ) for every
 * transmit queue. The driver never imports dql_init, so an isolated driver
 * runner must seed the per-queue BQL configuration itself before the first
 * xmit/completion pair. */
static int linux_dql_init_guest(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t address) {
    const driver_compat_linux_dql_layout_t *layout;
    uint64_t jiffies;
    if (!runner || !guest || !linux_dql_profile_valid(runner))
        return -1;
    layout = &runner->guest_dql_layout;
    if (!address || (address & 3U) ||
        !guest_span_ok(guest, address, layout->size, 1U))
        return -1;
    jiffies = linux_target_jiffies_from_os_ticks(
        runner, runner->monotonic_ticks);
    if (linux_guest_write_u32(
            guest, address + layout->num_queued_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->adj_limit_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->last_obj_cnt_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->limit_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->num_completed_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->prev_ovlimit_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->prev_num_queued_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->prev_last_obj_cnt_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->lowest_slack_offset,
            UINT32_MAX) != 0 ||
        linux_guest_write_u64(
            guest, address + layout->slack_start_time_offset,
            jiffies) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->max_limit_offset,
            LINUX_DQL_MAX_LIMIT) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->min_limit_offset, 0U) != 0 ||
        linux_guest_write_u32(
            guest, address + layout->slack_hold_time_offset,
            (uint32_t)runner->kernel_hz) != 0)
        return -1;
    return 0;
}

static int shim_dql_reset(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t address, jiffies;
    const driver_compat_linux_dql_layout_t *layout;
    (void)shim_id;
    if (!runner || !guest || !return_value || !linux_dql_profile_valid(runner))
        return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    layout = &runner->guest_dql_layout;
    if (!address || (address & 3U) ||
        !guest_span_ok(guest, address, layout->size, 1U))
        return -1;
    const uint32_t offsets[] = {
        layout->num_queued_offset, layout->last_obj_cnt_offset,
        layout->limit_offset, layout->num_completed_offset,
        layout->prev_ovlimit_offset, layout->prev_num_queued_offset,
        layout->prev_last_obj_cnt_offset, layout->lowest_slack_offset,
    };
    for (uint32_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i)
        if ((offsets[i] & 3U) || offsets[i] > layout->size - 4U ||
            !guest_span_ok(guest, address + offsets[i], sizeof(uint32_t), 1U))
            return -1;
    if ((layout->slack_start_time_offset & 7U) ||
        layout->slack_start_time_offset > layout->size - 8U ||
        !guest_span_ok(guest, address + layout->slack_start_time_offset,
                       sizeof(uint64_t), 1U))
        return -1;
    jiffies = linux_target_jiffies_from_os_ticks(
        runner, runner->monotonic_ticks);
    const uint32_t zero = 0U;
    const uint32_t lowest_slack = UINT32_MAX;
    if (linux_skb_guest_write32(guest, address, layout->limit_offset, zero) != 0 ||
        linux_skb_guest_write32(guest, address,
            layout->num_queued_offset, zero) != 0 ||
        linux_skb_guest_write32(guest, address,
            layout->num_completed_offset, zero) != 0 ||
        linux_skb_guest_write32(guest, address,
            layout->last_obj_cnt_offset, zero) != 0 ||
        linux_skb_guest_write32(guest, address,
            layout->prev_num_queued_offset, zero) != 0 ||
        linux_skb_guest_write32(guest, address,
            layout->prev_last_obj_cnt_offset, zero) != 0 ||
        linux_skb_guest_write32(guest, address,
            layout->prev_ovlimit_offset, zero) != 0 ||
        linux_skb_guest_write32(guest, address,
            layout->lowest_slack_offset, lowest_slack) != 0 ||
        linux_guest_write_u64(guest,
            address + layout->slack_start_time_offset, jiffies) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

static uint32_t linux_dql_posdiff(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) > 0 ? a - b : 0U;
}

static int linux_dql_after_eq(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) >= 0;
}

static int shim_dql_completed(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_dql_layout_t *layout;
    uint64_t address, jiffies, slack_start;
    uint32_t count, num_queued, num_completed, limit, prev_ovlimit;
    uint32_t prev_num_queued, prev_last_obj_cnt, last_obj_cnt;
    uint32_t lowest_slack, max_limit, min_limit, slack_hold_time;
    uint32_t completed, inprogress, prev_inprogress, ovlimit;
    uint32_t original_limit;
    int all_prev_completed;
    (void)shim_id;
    if (!runner || !guest || !return_value || !linux_dql_profile_valid(runner))
        return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!address || (address & 3U) ||
        guest->gpr[DRIVER_COMPAT_X64_RSI] > UINT32_MAX ||
        !guest_span_ok(guest, address, runner->guest_dql_layout.size, 1U))
        return -1;
    layout = &runner->guest_dql_layout;
    count = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
#define DQL_READ(field, out) \
    (linux_guest_read_u32(guest, address + layout->field##_offset, &(out)) == 0)
    if (!DQL_READ(num_queued, num_queued) ||
        !DQL_READ(num_completed, num_completed) ||
        !DQL_READ(limit, limit) ||
        !DQL_READ(prev_ovlimit, prev_ovlimit) ||
        !DQL_READ(prev_num_queued, prev_num_queued) ||
        !DQL_READ(prev_last_obj_cnt, prev_last_obj_cnt) ||
        !DQL_READ(last_obj_cnt, last_obj_cnt) ||
        !DQL_READ(lowest_slack, lowest_slack) ||
        !DQL_READ(max_limit, max_limit) ||
        !DQL_READ(min_limit, min_limit) ||
        !DQL_READ(slack_hold_time, slack_hold_time) ||
        linux_guest_read_u64(guest,
            address + layout->slack_start_time_offset, &slack_start) != 0) {
                return -1;
    }
#undef DQL_READ
                                        if (num_completed > num_queued || count > num_queued - num_completed ||
        min_limit > max_limit) {
                return -1;
    }
    original_limit = limit;
    completed = num_completed + count;
    ovlimit = linux_dql_posdiff(num_queued - num_completed, limit);
    inprogress = num_queued - completed;
    prev_inprogress = prev_num_queued - num_completed;
    all_prev_completed = linux_dql_after_eq(completed, prev_num_queued);
    jiffies = linux_target_jiffies_from_os_ticks(
        runner, runner->monotonic_ticks);
    if ((ovlimit && !inprogress) || (prev_ovlimit && all_prev_completed)) {
        limit += linux_dql_posdiff(completed, prev_num_queued) + prev_ovlimit;
        slack_start = jiffies;
        lowest_slack = UINT32_MAX;
    } else if (inprogress && prev_inprogress && !all_prev_completed) {
        uint32_t slack = linux_dql_posdiff(
            limit + prev_ovlimit, 2U * (completed - num_completed));
        uint32_t slack_last_objs = prev_ovlimit
            ? linux_dql_posdiff(prev_last_obj_cnt, prev_ovlimit) : 0U;
        if (slack_last_objs > slack) slack = slack_last_objs;
        if (slack < lowest_slack) lowest_slack = slack;
        if ((int64_t)(jiffies - (slack_start + slack_hold_time)) > 0) {
            limit = linux_dql_posdiff(limit, lowest_slack);
            slack_start = jiffies;
            lowest_slack = UINT32_MAX;
        }
    }
    if (limit < min_limit) limit = min_limit;
    if (limit > max_limit) limit = max_limit;
    if (limit != original_limit) ovlimit = 0U;
    if (linux_guest_write_u32(guest,
            address + layout->limit_offset, limit) != 0 ||
        linux_guest_write_u32(guest,
            address + layout->adj_limit_offset, limit + completed) != 0 ||
        linux_guest_write_u32(guest,
            address + layout->prev_ovlimit_offset, ovlimit) != 0 ||
        linux_guest_write_u32(guest,
            address + layout->prev_last_obj_cnt_offset, last_obj_cnt) != 0 ||
        linux_guest_write_u32(guest,
            address + layout->num_completed_offset, completed) != 0 ||
        linux_guest_write_u32(guest,
            address + layout->prev_num_queued_offset, num_queued) != 0 ||
        linux_guest_write_u32(guest,
            address + layout->lowest_slack_offset, lowest_slack) != 0 ||
        linux_guest_write_u64(guest,
            address + layout->slack_start_time_offset, slack_start) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

static int linux_qdisc_schedule_table_valid(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest) {
    uint32_t count = 0U;
    const driver_compat_linux_qdisc_layout_t *layout;
    if (!runner || !guest || !linux_qdisc_profile_valid(runner)) return 0;
    layout = &runner->guest_qdisc_layout;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX; ++i) {
        const driver_compat_linux_qdisc_schedule_t *item =
            &runner->qdisc_schedules[i];
        if (!item->active) {
            if (item->txq_address || item->qdisc_address || item->reserved)
                return 0;
            continue;
        }
        uint64_t qdisc, state, next;
        if (item->active != 1U || item->reserved || !item->txq_address ||
            !item->qdisc_address ||
            !guest_span_ok(guest, item->txq_address,
                           layout->netdev_queue_size, 0U) ||
            !guest_span_ok(guest, item->qdisc_address,
                           layout->qdisc_size, 0U) ||
            linux_guest_read_u64(
                guest, item->txq_address + layout->netdev_queue_qdisc_offset,
                &qdisc) != 0 || qdisc != item->qdisc_address ||
            linux_guest_read_u64(
                guest, item->qdisc_address + layout->qdisc_state_offset,
                &state) != 0 ||
            !(state & layout->qdisc_scheduled_bit) ||
            linux_guest_read_u64(
                guest, item->qdisc_address + layout->qdisc_next_sched_offset,
                &next) != 0 || next)
            return 0;
        count++;
        for (uint32_t j = 0; j < i; ++j)
            if (runner->qdisc_schedules[j].active == 1U &&
                (runner->qdisc_schedules[j].qdisc_address ==
                     item->qdisc_address ||
                 runner->qdisc_schedules[j].txq_address ==
                     item->txq_address))
                return 0;
    }
    return count == runner->qdisc_schedule_count;
}

static int shim_netif_schedule_queue(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_qdisc_layout_t *layout;
    uint64_t txq, qdisc, qdisc_state, next_sched;
    uint32_t queue_state;
    uint32_t free_slot = DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_qdisc_schedule_table_valid(runner, guest))
        return -1;
    layout = &runner->guest_qdisc_layout;
    txq = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!txq || (txq & 7U) ||
        !guest_span_ok(guest, txq, layout->netdev_queue_size, 0U) ||
        linux_guest_read_u32(
            guest, txq + layout->netdev_queue_state_offset,
            &queue_state) != 0)
        return -1;
    /* Linux's netif_xmit_stopped() returns before dereferencing qdisc if
     * either the driver or network stack has stopped this tx queue. */
    if (queue_state & layout->xmit_stopped_mask) {
        *return_value = 0U;
        return 0;
    }
    if (linux_guest_read_u64(
            guest, txq + layout->netdev_queue_qdisc_offset, &qdisc) != 0 ||
        !qdisc || (qdisc & 7U) ||
        !guest_span_ok(guest, qdisc, layout->qdisc_size, 0U) ||
        linux_guest_read_u64(
            guest, qdisc + layout->qdisc_state_offset, &qdisc_state) != 0 ||
        linux_guest_read_u64(
            guest, qdisc + layout->qdisc_next_sched_offset,
            &next_sched) != 0)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX; ++i) {
        const driver_compat_linux_qdisc_schedule_t *item =
            &runner->qdisc_schedules[i];
        if (item->active == 1U && item->qdisc_address == qdisc) {
            if (!(qdisc_state & layout->qdisc_scheduled_bit) || next_sched)
                return -1;
            *return_value = 0U;
            return 0;
        }
        if (!item->active && free_slot ==
                DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX)
            free_slot = i;
    }
    if (qdisc_state & layout->qdisc_scheduled_bit) return -1;
    if (next_sched || free_slot == DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX ||
        runner->qdisc_schedule_count >=
            DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX)
        return -1;
    /* This bounded runner queue is the isolated guest equivalent of Linux's
     * per-CPU output_queue. qdisc state bit 0 and next_sched are the exact
     * guest ABI transition; the host does not claim that packet TX occurred. */
    if (linux_guest_write_u64(
            guest, qdisc + layout->qdisc_state_offset,
            qdisc_state | layout->qdisc_scheduled_bit) != 0 ||
        linux_guest_write_u64(
            guest, qdisc + layout->qdisc_next_sched_offset, 0U) != 0) {
        (void)linux_guest_write_u64(
            guest, qdisc + layout->qdisc_state_offset, qdisc_state);
        return -1;
    }
    runner->qdisc_schedules[free_slot] =
        (driver_compat_linux_qdisc_schedule_t){
            .txq_address = txq,
            .qdisc_address = qdisc,
            .active = 1U,
        };
    runner->qdisc_schedule_count++;
    *return_value = 0U;
    return 0;
}

static int shim_netif_tx_wake_queue(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_qdisc_layout_t *layout;
    uint64_t txq, qdisc, qdisc_state, next_sched;
    uint32_t queue_state;
    uint32_t free_slot = DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_qdisc_profile_valid(runner) ||
        !linux_qdisc_schedule_table_valid(runner, guest))
        return -1;
    layout = &runner->guest_qdisc_layout;
    txq = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!txq || (txq & 7U) ||
        !guest_span_ok(guest, txq, layout->netdev_queue_size, 0U) ||
        linux_guest_read_u32(
            guest, txq + layout->netdev_queue_state_offset,
            &queue_state) != 0)
        return -1;
    /* Linux's test_and_clear_bit(DRV_XOFF) is the gate: a wake with no
     * driver-owned stop bit has no effect, even if STACK_XOFF remains set. */
    if (!(queue_state & 1U)) {
        *return_value = 0U;
        return 0;
    }
    if (linux_guest_read_u64(
            guest, txq + layout->netdev_queue_qdisc_offset, &qdisc) != 0 ||
        !qdisc || (qdisc & 7U) ||
        !guest_span_ok(guest, qdisc, layout->qdisc_size, 0U) ||
        linux_guest_read_u64(
            guest, qdisc + layout->qdisc_state_offset, &qdisc_state) != 0 ||
        linux_guest_read_u64(
            guest, qdisc + layout->qdisc_next_sched_offset,
            &next_sched) != 0)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX; ++i) {
        const driver_compat_linux_qdisc_schedule_t *item =
            &runner->qdisc_schedules[i];
        if (item->active == 1U && item->qdisc_address == qdisc) {
            if (!(qdisc_state & layout->qdisc_scheduled_bit) || next_sched)
                return -1;
            if (linux_guest_write_u32(
                    guest, txq + layout->netdev_queue_state_offset,
                    queue_state & ~1U) != 0)
                return -1;
            *return_value = 0U;
            return 0;
        }
        if (!item->active && free_slot ==
                DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX)
            free_slot = i;
    }
    if ((qdisc_state & layout->qdisc_scheduled_bit) || next_sched ||
        free_slot == DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX ||
        runner->qdisc_schedule_count >=
            DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX)
        return -1;
    /* This models Linux's test-and-set of QDISC_STATE_SCHED and enqueue on
     * the isolated per-runner output queue. It does not claim softirq/TX. */
    if (linux_guest_write_u64(
            guest, qdisc + layout->qdisc_state_offset,
            qdisc_state | layout->qdisc_scheduled_bit) != 0 ||
        linux_guest_write_u64(
            guest, qdisc + layout->qdisc_next_sched_offset, 0U) != 0) {
        (void)linux_guest_write_u64(
            guest, qdisc + layout->qdisc_state_offset, qdisc_state);
        return -1;
    }
    if (linux_guest_write_u32(
            guest, txq + layout->netdev_queue_state_offset,
            queue_state & ~1U) != 0) {
        (void)linux_guest_write_u64(
            guest, qdisc + layout->qdisc_state_offset, qdisc_state);
        return -1;
    }
    runner->qdisc_schedules[free_slot] =
        (driver_compat_linux_qdisc_schedule_t){
            .txq_address = txq,
            .qdisc_address = qdisc,
            .active = 1U,
        };
    runner->qdisc_schedule_count++;
    *return_value = 0U;
    return 0;
}

static void linux_qdisc_schedule_forget(
    driver_compat_linux_runner_context_t *runner, uint64_t qdisc) {
    if (!runner || !qdisc) return;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_QDISC_SCHEDULE_MAX; ++i) {
        driver_compat_linux_qdisc_schedule_t *item =
            &runner->qdisc_schedules[i];
        if (item->active == 1U && item->qdisc_address == qdisc) {
            *item = (driver_compat_linux_qdisc_schedule_t){0};
            if (runner->qdisc_schedule_count)
                runner->qdisc_schedule_count--;
        }
    }
}

static int shim_napi_complete_done(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_napi_layout_t *layout;
    uint64_t napi, state, gro_bitmask, dev, poll_next, poll_prev;
    uint64_t rx_list_address, rx_next, rx_prev, timeout = 0U;
    uint32_t work_done, defer_count, rx_count, list_owner;
    int32_t signed_defer;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner))
        return -1;
    layout = &runner->guest_napi_layout;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    work_done = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    if ((int32_t)work_done < 0 || work_done > 4096U || !napi ||
        (napi & 7U) || !guest_span_ok(guest, napi, layout->napi_size, 0U) ||
        linux_guest_read_u64(
            guest, napi + layout->napi_state_offset, &state) != 0)
        return -1;
    /* Linux returns false without changing NAPI state for netpoll service or
     * busy-poll ownership. These contexts aren't runnable in this profile. */
    if (state & layout->state_early_return_mask) {
        *return_value = 0U;
        return 0;
    }
    /* A missed poll must be requeued on Linux's per-CPU NAPI list. That queue
     * is outside the isolated guest, so fail closed before mutating anything. */
    if ((state & layout->state_missed_mask) || (state & ~UINT64_C(0x3FF)))
        return -1;
    if (linux_guest_read_u64(
            guest, napi + layout->napi_gro_bitmask_offset,
            &gro_bitmask) != 0 || gro_bitmask != 0U ||
        linux_guest_read_u32(
            guest, napi + layout->napi_rx_count_offset, &rx_count) != 0 ||
        rx_count != 0U ||
        linux_guest_read_u64(
            guest, napi + layout->napi_skb_offset, &dev) != 0 || dev != 0U ||
        linux_guest_read_u32(
            guest, napi + layout->napi_defer_hard_irqs_count_offset,
            &defer_count) != 0)
        return -1;
    /* Support only already-empty intrusive lists. Removing a NAPI node linked
     * to an external softirq list would cross the per-driver memory boundary. */
    if (linux_guest_read_u64(guest,
            napi + layout->napi_poll_list_offset, &poll_next) != 0 ||
        linux_guest_read_u64(guest,
            napi + layout->napi_poll_list_offset + 8U, &poll_prev) != 0 ||
        poll_next != napi || poll_prev != napi ||
        (rx_list_address = napi + layout->napi_rx_list_offset,
         linux_guest_read_u64(guest, rx_list_address, &rx_next) != 0) ||
        linux_guest_read_u64(guest, rx_list_address + 8U, &rx_prev) != 0 ||
        rx_next != rx_list_address || rx_prev != rx_list_address ||
        linux_guest_read_u32(
            guest, napi + layout->napi_list_owner_offset, &list_owner) != 0 ||
        list_owner != UINT32_MAX)
        return -1;

    if (work_done != 0U) {
        uint32_t netdev_defer;
        if (linux_guest_read_u64(
                guest, napi + layout->napi_dev_offset, &dev) != 0 || !dev ||
            (dev & 7U) ||
            !guest_span_ok(guest, dev, layout->net_device_size, 0U) ||
            linux_guest_read_u32(
                guest, dev + layout->net_device_napi_defer_hard_irqs_offset,
                &netdev_defer) != 0 || (int32_t)netdev_defer < 0)
            return -1;
        defer_count = netdev_defer;
    } else {
        if (linux_guest_read_u64(
                guest, napi + layout->napi_dev_offset, &dev) != 0 || !dev ||
            (dev & 7U) ||
            !guest_span_ok(guest, dev, layout->net_device_size, 0U))
            return -1;
    }
    signed_defer = (int32_t)defer_count;
    if (signed_defer < 0) return -1;
    if (signed_defer > 0) {
        signed_defer--;
        if (linux_guest_read_u64(
                guest, dev + layout->net_device_gro_flush_timeout_offset,
                &timeout) != 0 || timeout != 0U)
            return -1;
    }
    if (linux_guest_write_u32(
            guest, napi + layout->napi_defer_hard_irqs_count_offset,
            (uint32_t)signed_defer) != 0 ||
        linux_guest_write_u32(
            guest, napi + layout->napi_list_owner_offset, UINT32_MAX) != 0 ||
        linux_guest_write_u64(
            guest, napi + layout->napi_state_offset,
            state & ~((uint64_t)layout->state_clear_mask)) != 0)
        return -1;
    *return_value = 1U;
    return 0;
}

static int linux_netdev_bridge_identity_valid(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t netdev,
    uint8_t mac[6]) {
    const driver_compat_linux_pci_layout_t *pci;
    uint64_t netdev_dev, parent, expected_parent, address;
    uint8_t addr_len, mac_or = 0U;
    if (!runner || !guest || !mac || !netdev ||
        !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner) ||
        !runner->pci_device_bound || !runner->pci_synthetic_device ||
        !runner->active_binding || !binding_valid(runner->active_binding) ||
        !linux_pci_layout_valid(
            &runner->active_binding->profile->kernel_pci_layout))
        return -1;
    pci = &runner->active_binding->profile->kernel_pci_layout;
    if (!guest_span_ok(guest, netdev,
            runner->guest_skb_layout.net_device_size, 0U) ||
        netdev > UINT64_MAX - runner->guest_skb_layout.net_device_dev_offset)
        return -1;
    netdev_dev = netdev + runner->guest_skb_layout.net_device_dev_offset;
    if (!guest_span_ok(guest, netdev_dev, pci->device.size, 0U) ||
        netdev_dev > UINT64_MAX - pci->device.parent ||
        linux_guest_read_u64(
            guest, netdev_dev + pci->device.parent, &parent) != 0 ||
        runner->pci_synthetic_device > UINT64_MAX - pci->pci_dev.dev)
        return -1;
    expected_parent = runner->pci_synthetic_device + pci->pci_dev.dev;
    if (parent != expected_parent ||
        linux_guest_read_u64(
            guest, netdev + runner->guest_skb_layout.net_device_dev_addr_offset,
            &address) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest,
            netdev + runner->guest_skb_layout.net_device_addr_len_offset,
            &addr_len, sizeof(addr_len)) != 0 || addr_len != 6U ||
        !guest_span_ok(guest, address, 6U, 0U) ||
        driver_compat_x64_guest_copy_from(guest, address, mac, 6U) != 0)
        return -1;
    for (uint32_t i = 0; i < 6U; ++i) mac_or |= mac[i];
    return mac_or && !(mac[0] & 1U) ? 0 : -1;
}

/* Validate the single allocator-owned LAN address created by Linux's
 * dev_addr_init(). This is deliberately a singleton RB tree/list model: any
 * extra address, altered link, unexpected refcount, or changed shadow fails
 * closed rather than being treated as a generic netdev address database. */
static int linux_netdev_address_owner_valid(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest,
    const driver_compat_linux_netdev_lifecycle_t *owner) {
    const driver_compat_linux_skb_layout_t *layout;
    uint64_t object, data, node, list_entry, dev_head, dev_tree;
    uint64_t value, expected_alias_size;
    uint32_t count, addr_type, refcount, addr_len;
    uint8_t address[32], shadow[32];
    if (!runner || !guest || !owner || owner->active != 1U ||
        !linux_skb_profile_valid(runner))
        return -1;
    layout = &runner->guest_skb_layout;
    object = owner->dev_addr_address;
    if (!object || layout->netdev_hw_addr_size != 104U ||
        layout->netdev_hw_addr_addr_size != sizeof(address) ||
        layout->netdev_hw_addr_addr_offset > UINT64_MAX - object ||
        layout->netdev_hw_addr_node_offset > UINT64_MAX - object ||
        layout->netdev_hw_addr_list_offset > UINT64_MAX - object ||
        owner->netdev_address > UINT64_MAX -
            layout->net_device_dev_addr_offset ||
        owner->netdev_address > UINT64_MAX -
            layout->net_device_dev_addr_shadow_offset ||
        owner->netdev_address > UINT64_MAX -
            layout->net_device_dev_addrs_offset)
        return -1;
    data = object + layout->netdev_hw_addr_addr_offset;
    node = object + layout->netdev_hw_addr_node_offset;
    list_entry = object + layout->netdev_hw_addr_list_offset;
    dev_head = owner->netdev_address + layout->net_device_dev_addrs_offset +
        layout->netdev_hw_addr_list_offset;
    dev_tree = owner->netdev_address + layout->net_device_dev_addrs_offset +
        layout->netdev_hw_addr_list_tree_offset;
    expected_alias_size = (layout->netdev_hw_addr_size + 15U) & ~UINT64_C(15);
    if (!guest_span_ok(guest, object, layout->netdev_hw_addr_size, 0U) ||
        !guest_span_ok(guest, owner->netdev_address,
                       layout->net_device_size, 0U) ||
        driver_compat_x64_guest_heap_alias_size(
            guest, object, &value) != 0 || value != expected_alias_size ||
        linux_guest_read_u64(guest,
            owner->netdev_address + layout->net_device_dev_addr_offset,
            &value) != 0 || value != data ||
        linux_guest_read_u64(guest, dev_head, &value) != 0 ||
            value != list_entry ||
        linux_guest_read_u64(guest, dev_head + 8U, &value) != 0 ||
            value != list_entry ||
        linux_guest_read_u32(guest,
            owner->netdev_address + layout->net_device_dev_addrs_offset +
                layout->netdev_hw_addr_list_count_offset, &count) != 0 ||
            count != 1U ||
        linux_guest_read_u64(guest, dev_tree, &value) != 0 || value != node ||
        linux_guest_read_u64(guest, list_entry, &value) != 0 ||
            value != dev_head ||
        linux_guest_read_u64(guest, list_entry + 8U, &value) != 0 ||
            value != dev_head ||
        linux_guest_read_u64(guest, node + layout->rb_node_parent_color_offset,
                             &value) != 0 || value != 1U || /* RB_BLACK */
        linux_guest_read_u64(guest, node + layout->rb_node_right_offset,
                             &value) != 0 || value != 0U ||
        linux_guest_read_u64(guest, node + layout->rb_node_left_offset,
                             &value) != 0 || value != 0U ||
        linux_guest_read_u32(guest,
            object + layout->netdev_hw_addr_type_offset, &addr_type) != 0 ||
            addr_type != 1U || /* NETDEV_HW_ADDR_T_LAN */
        linux_guest_read_u32(guest,
            object + layout->netdev_hw_addr_refcount_offset, &refcount) != 0 ||
            refcount != 1U ||
        driver_compat_x64_guest_copy_from(
            guest, owner->netdev_address + layout->net_device_addr_len_offset,
            &addr_len, sizeof(addr_len)) != 0 || addr_len != 6U ||
        driver_compat_x64_guest_copy_from(guest, data, address,
                                           sizeof(address)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, owner->netdev_address +
                layout->net_device_dev_addr_shadow_offset,
            shadow, sizeof(shadow)) != 0 ||
        !linux_bytes_equal(address, shadow, sizeof(address)))
        return -1;
    return 0;
}

static int shim_dev_addr_mod(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    const driver_compat_linux_skb_layout_t *layout;
    uint64_t netdev, input, data, node, tree, shadow_addr;
    uint32_t offset, length;
    uint8_t incoming[6], old_data[32], old_shadow[32];
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    offset = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    input = guest->gpr[DRIVER_COMPAT_X64_RDX];
    length = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    layout = &runner->guest_skb_layout;
    if (!owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED ||
        offset != 0U || length != 6U || !input ||
        !guest_span_ok(guest, input, length, 0U) ||
        linux_netdev_address_owner_valid(runner, guest, owner) != 0 ||
        owner->dev_addr_address > UINT64_MAX -
            layout->netdev_hw_addr_addr_offset ||
        owner->dev_addr_address > UINT64_MAX -
            layout->netdev_hw_addr_node_offset ||
        netdev > UINT64_MAX - layout->net_device_dev_addr_shadow_offset)
        return -1;
    data = owner->dev_addr_address + layout->netdev_hw_addr_addr_offset;
    node = owner->dev_addr_address + layout->netdev_hw_addr_node_offset;
    tree = netdev + layout->net_device_dev_addrs_offset +
        layout->netdev_hw_addr_list_tree_offset;
    shadow_addr = netdev + layout->net_device_dev_addr_shadow_offset;
    if (driver_compat_x64_guest_copy_from(guest, input, incoming,
                                           sizeof(incoming)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, data, old_data,
                                           sizeof(old_data)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, shadow_addr, old_shadow,
                                           sizeof(old_shadow)) != 0)
        return -1;
    /* e1000's pinned sites set a unicast MAC obtained from the authorized
     * PCI device. Reject malformed addresses before changing Linux list state. */
    uint8_t mac_or = 0U;
    for (uint32_t i = 0U; i < sizeof(incoming); ++i) mac_or |= incoming[i];
    if (!mac_or || (incoming[0] & 1U)) return -1;
    if (linux_guest_write_u64(guest, tree, 0U) != 0 ||
        driver_compat_x64_guest_copy_to(guest, data, incoming,
                                         sizeof(incoming)) != 0 ||
        driver_compat_x64_guest_copy_to(guest, shadow_addr, incoming,
                                         sizeof(incoming)) != 0 ||
        linux_guest_write_u64(guest, tree, node) != 0) {
        /* Best-effort rollback; failure to restore leaves later operations
         * rejected by the singleton owner validator. */
        (void)driver_compat_x64_guest_copy_to(
            guest, data, old_data, sizeof(old_data));
        (void)driver_compat_x64_guest_copy_to(
            guest, shadow_addr, old_shadow, sizeof(old_shadow));
        (void)linux_guest_write_u64(guest, tree, node);
        return -1;
    }
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

/* The pinned probe proves this exact alloc_etherdev_mqs(0x9b0, 1, 1)
 * profile. Model its bounded one-device ownership graph in runner-owned guest
 * memory; other queue counts/private sizes fail closed. */
/* Linux eth_validate_addr() accepts only a nonzero unicast Ethernet address.
 * Restrict the object to the allocator-owned e1000 netdev and its singleton
 * address list, so guest-controlled pointers cannot inspect arbitrary memory. */
static int shim_eth_validate_addr(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    const driver_compat_linux_skb_layout_t *layout;
    uint64_t netdev, address;
    uint8_t addr_len, mac[6], mac_or = 0U;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    layout = &runner->guest_skb_layout;
    if (!owner ||
        (owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED &&
         owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED) ||
        owner->netdev_address != netdev ||
        linux_netdev_address_owner_valid(runner, guest, owner) != 0 ||
        linux_guest_read_u64(guest,
            netdev + layout->net_device_dev_addr_offset, &address) != 0 ||
        address != owner->dev_addr_address +
            layout->netdev_hw_addr_addr_offset ||
        driver_compat_x64_guest_copy_from(guest,
            netdev + layout->net_device_addr_len_offset,
            &addr_len, sizeof(addr_len)) != 0 || addr_len != 6U ||
        driver_compat_x64_guest_copy_from(
            guest, address, mac, sizeof(mac)) != 0)
        return -1;
    for (uint32_t i = 0U; i < sizeof(mac); ++i) mac_or |= mac[i];
    *return_value = (mac_or != 0U && !(mac[0] & 1U))
        ? 0U : (uint64_t)(int64_t)-99; /* -EADDRNOTAVAIL */
    (void)shim_id;
    return 0;
}

/* Linux v6.8 ethtool_op_get_ts_info reports software-only timestamps and no
 * PHC. The UAPI ethtool_ts_info layout is 44 bytes: so_timestamping at +4 and
 * phc_index at +8. The core zeroes the structure and sets cmd before invoking
 * this callback; match the helper by writing only its two output fields. */
static int shim_ethtool_op_get_ts_info(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    uint64_t netdev, info;
    const uint32_t result_fields[2] = {26U, UINT32_MAX};
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    info = guest->gpr[DRIVER_COMPAT_X64_RSI];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    if (!owner || owner->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->netdev_address != netdev ||
        !guest_span_ok(guest, netdev,
            runner->guest_skb_layout.net_device_size, 0U) ||
        !info || (info & 3U) || !guest_span_ok(guest, info, 44U, 1U))
        return -1;
    if (driver_compat_x64_guest_copy_to(
            guest, info + 4U, result_fields, sizeof(result_fields)) != 0)
        return -1;
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

static int shim_alloc_etherdev_mqs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner = NULL;
    uint64_t netdev = 0U, txq = 0U, rxq = 0U, addr = 0U, qdisc = 0U;
    uint64_t allocation_size = 2528U + 0x9b0U;
    uint64_t txq_size = 384U, rxq_size = 192U;
    uint32_t private_size, tx_count, rx_count, dql_offset;
    const uint8_t name_template[5] = {'e','t','h','%','d'};
    const uint8_t broadcast[6] = {0xFFU,0xFFU,0xFFU,0xFFU,0xFFU,0xFFU};
    const uint8_t addr_len = 6U;
    const uint32_t one = 1U, mtu = 1500U, ether_type = 1U;
    const uint32_t tx_queue_len = 1000U, flags = 0x1002U;
    int allocated_netdev = 0, allocated_txq = 0, allocated_rxq = 0;
    int allocated_addr = 0;
    int allocated_qdisc = 0;
    int fatal_setup_error = 0;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner) ||
        !runner->guest_page_offset_base ||
        runner->guest_skb_layout.net_device_size != 2512U ||
        runner->guest_skb_layout.netdev_hw_addr_size != 104U ||
        (runner->guest_page_offset_base & 4095U) != 0U)
        return -1;
    private_size = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    tx_count = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    rx_count = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    *return_value = 0U;
    if (guest->gpr[DRIVER_COMPAT_X64_RDI] != 0x9b0U ||
        guest->gpr[DRIVER_COMPAT_X64_RSI] != 1U ||
        guest->gpr[DRIVER_COMPAT_X64_RDX] != 1U ||
        private_size != 0x9b0U || tx_count != 1U || rx_count != 1U) {
        return 0;
    }
    if (!linux_qdisc_profile_valid(runner) ||
        !linux_dql_profile_valid(runner) ||
        runner->guest_qdisc_layout.netdev_queue_size <
            runner->guest_dql_layout.size)
        return -1;
    /* The pinned 6.8 profile has dql as the final cacheline-aligned member of
     * struct netdev_queue at +0x100 (384-byte queue, 128-byte dql). */
    dql_offset = runner->guest_qdisc_layout.netdev_queue_size -
        runner->guest_dql_layout.size;
    if (dql_offset != 0x100U || (dql_offset & 63U) != 0U)
        return -1;
    if (runner->netdev_lifecycle_count >=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (!runner->netdev_lifecycles[i].active) {
            owner = &runner->netdev_lifecycles[i];
            break;
        }
    if (!owner) return 0;
    int result = driver_compat_x64_guest_heap_alloc_alias_aligned(
        guest, allocation_size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        32U, &netdev);
    if (result < 0) { fatal_setup_error = 1; goto rollback; }
    if (result > 0 || !netdev) goto rollback;
    allocated_netdev = 1;
    result = driver_compat_x64_guest_heap_alloc_alias_aligned(
        guest, txq_size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        16U, &txq);
    if (result < 0) { fatal_setup_error = 1; goto rollback; }
    if (result > 0 || !txq) goto rollback;
    allocated_txq = 1;
    result = driver_compat_x64_guest_heap_alloc_alias_aligned(
        guest, rxq_size, runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        16U, &rxq);
    if (result < 0) { fatal_setup_error = 1; goto rollback; }
    if (result > 0 || !rxq) goto rollback;
    allocated_rxq = 1;
    result = driver_compat_x64_guest_heap_alloc_alias(
        guest, runner->guest_skb_layout.netdev_hw_addr_size,
        runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        &addr);
    if (result < 0) { fatal_setup_error = 1; goto rollback; }
    if (result > 0 || !addr) goto rollback;
    allocated_addr = 1;
    result = driver_compat_x64_guest_heap_alloc_alias_aligned(
        guest, runner->guest_qdisc_layout.qdisc_size,
        runner->guest_page_offset_base,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        16U, &qdisc);
    if (result < 0) { fatal_setup_error = 1; goto rollback; }
    if (result > 0 || !qdisc) goto rollback;
    allocated_qdisc = 1;
    if (linux_zero_guest_range(guest, netdev, allocation_size) != 0 ||
        linux_zero_guest_range(guest, txq, txq_size) != 0 ||
        linux_zero_guest_range(guest, rxq, rxq_size) != 0 ||
        linux_zero_guest_range(
            guest, addr,
            runner->guest_skb_layout.netdev_hw_addr_size) != 0 ||
        linux_zero_guest_range(
            guest, qdisc, runner->guest_qdisc_layout.qdisc_size) != 0 ||
        linux_dql_init_guest(runner, guest, txq + dql_offset) != 0)
        { fatal_setup_error = 1; goto rollback; }
    const uint64_t private_offset = 2528U;
    const driver_compat_linux_skb_layout_t *layout =
        &runner->guest_skb_layout;
    const uint64_t hw_addr_data = addr + layout->netdev_hw_addr_addr_offset;
    const uint64_t hw_addr_list = addr + layout->netdev_hw_addr_list_offset;
    const uint64_t hw_addr_node = addr + layout->netdev_hw_addr_node_offset;
    const uint64_t netdev_hw_addr_head =
        netdev + layout->net_device_dev_addrs_offset +
        layout->netdev_hw_addr_list_offset;
    const uint64_t netdev_hw_addr_tree =
        netdev + layout->net_device_dev_addrs_offset +
        layout->netdev_hw_addr_list_tree_offset;
    const uint32_t lan_addr_type = 1U; /* NETDEV_HW_ADDR_T_LAN */
    const uint32_t addr_refcount = 1U;
    if (linux_guest_write_u64(guest, netdev + 24U, txq) != 0 ||
        linux_guest_write_u32(guest, netdev + 40U, one) != 0 ||
        linux_guest_write_u32(guest, netdev + 220U, one) != 0 ||
        linux_guest_write_u64(guest, netdev + 224U, rxq) != 0 ||
        linux_guest_write_u32(guest, netdev + 1080U, one) != 0 ||
        linux_guest_write_u32(guest, netdev + 1160U, one) != 0 ||
        linux_guest_write_u32(guest, netdev + 1176U, tx_queue_len) != 0 ||
        linux_guest_write_u32(guest, netdev + 56U, mtu) != 0 ||
        linux_guest_write_u32(guest, netdev + 168U, flags) != 0 ||
        linux_guest_write_u32(guest, netdev + 88U, ether_type) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, netdev + 296U, name_template, sizeof(name_template)) != 0 ||
        linux_guest_write_u64(
            guest, netdev + layout->net_device_dev_addr_offset,
            hw_addr_data) != 0 ||
        linux_guest_write_u64(guest, netdev_hw_addr_head, hw_addr_list) != 0 ||
        linux_guest_write_u64(guest, netdev_hw_addr_head + 8U,
                              hw_addr_list) != 0 ||
        linux_guest_write_u32(
            guest, netdev + layout->net_device_dev_addrs_offset +
                layout->netdev_hw_addr_list_count_offset, 1U) != 0 ||
        linux_guest_write_u64(guest, netdev_hw_addr_tree, hw_addr_node) != 0 ||
        linux_guest_write_u64(
            guest, hw_addr_node + layout->rb_node_parent_color_offset,
            1U) != 0 || /* RB_BLACK for the singleton root */
        linux_guest_write_u64(
            guest, hw_addr_list + layout->netdev_hw_addr_list_offset,
            netdev_hw_addr_head) != 0 ||
        linux_guest_write_u64(
            guest, hw_addr_list + layout->netdev_hw_addr_list_offset + 8U,
            netdev_hw_addr_head) != 0 ||
        linux_guest_write_u32(
            guest, addr + layout->netdev_hw_addr_type_offset,
            lan_addr_type) != 0 ||
        linux_guest_write_u32(
            guest, addr + layout->netdev_hw_addr_refcount_offset,
            addr_refcount) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, netdev + 1104U, broadcast, sizeof(broadcast)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, netdev + 853U, &addr_len, sizeof(addr_len)) != 0 ||
        linux_guest_write_u64(guest, netdev + 360U, netdev + 360U) != 0 ||
        linux_guest_write_u64(guest, netdev + 368U, netdev + 360U) != 0 ||
        linux_guest_write_u64(guest, netdev + 376U, netdev + 376U) != 0 ||
        linux_guest_write_u64(guest, netdev + 384U, netdev + 376U) != 0 ||
        /* Empty uc and mc netdev_hw_addr lists in the pinned Linux 6.8
         * struct net_device (offsets 872 and 904). Their list heads must be
         * self-linked; zeroed list heads make drivers such as e1000 walk
         * garbage during set_rx_mode. */
        linux_guest_write_u64(guest, netdev + 872U, netdev + 872U) != 0 ||
        linux_guest_write_u64(guest, netdev + 880U, netdev + 872U) != 0 ||
        linux_guest_write_u64(guest, netdev + 904U, netdev + 904U) != 0 ||
        linux_guest_write_u64(guest, netdev + 912U, netdev + 904U) != 0 ||
        linux_guest_write_u64(guest, txq, netdev) != 0 ||
        linux_guest_write_u64(
            guest, txq + runner->guest_qdisc_layout.netdev_queue_qdisc_offset,
            qdisc) != 0 ||
        linux_guest_write_u64(guest, rxq + 144U, netdev) != 0 ||
        netdev > UINT64_MAX - private_offset ||
        !guest_span_ok(guest, netdev, allocation_size, 1U))
        goto rollback;
    *owner = (driver_compat_linux_netdev_lifecycle_t){
        .netdev_address = netdev,
        .state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED,
        .active = 1U,
        .allocation_address = netdev,
        .tx_queue_address = txq,
        .rx_queue_address = rxq,
        .qdisc_address = qdisc,
        .dev_addr_address = addr,
        .allocation_size = (uint32_t)allocation_size,
        .private_size = private_size,
        .tx_queue_count = tx_count,
        .rx_queue_count = rx_count,
    };
    runner->netdev_lifecycle_count++;
    if (!linux_netdev_lifecycle_table_valid(runner)) {
        runner->netdev_lifecycle_count--;
        *owner = (driver_compat_linux_netdev_lifecycle_t){0};
        goto rollback;
    }
    *return_value = netdev;
    (void)shim_id;
    return 0;

rollback:
    if (allocated_addr && driver_compat_x64_guest_heap_free_alias(
            guest, addr) != 0) return -1;
    if (allocated_rxq && driver_compat_x64_guest_heap_free_alias(
            guest, rxq) != 0) return -1;
    if (allocated_qdisc && driver_compat_x64_guest_heap_free_alias(
            guest, qdisc) != 0) return -1;
    if (allocated_txq && driver_compat_x64_guest_heap_free_alias(
            guest, txq) != 0) return -1;
    if (allocated_netdev && driver_compat_x64_guest_heap_free_alias(
            guest, netdev) != 0) return -1;
    *return_value = 0U;
    return fatal_setup_error ? -1 : 0;
}

static int shim_netif_napi_add_weight(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    uint64_t netdev, napi, poll, expected_napi, head_next, head_prev;
    uint32_t weight;
    const uint32_t list_owner = UINT32_MAX;
    const uint64_t initial_state = UINT64_C(1) | UINT64_C(8) | UINT64_C(16);
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    weight = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    napi = guest->gpr[DRIVER_COMPAT_X64_RSI];
    poll = guest->gpr[DRIVER_COMPAT_X64_RDX];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    if (!owner ||
        owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED ||
        owner->allocation_address != netdev || owner->private_size != 0x9b0U ||
        owner->tx_queue_count != 1U || owner->rx_queue_count != 1U ||
        owner->napi_address || owner->napi_poll_address || owner->napi_weight ||
        weight != 64U ||
        netdev > UINT64_MAX - (2528U + 0x2b0U) ||
        (expected_napi = netdev + 2528U + 0x2b0U) != napi ||
        (napi & 7U) || !poll || (poll & 15U) ||
        !guest_span_ok(guest, napi, runner->guest_napi_layout.napi_size, 1U) ||
        !driver_compat_x64_is_verified_entry(guest, poll) ||
        driver_compat_x64_guest_copy_from(
            guest, netdev + 376U, &head_next, sizeof(head_next)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, netdev + 384U, &head_prev, sizeof(head_prev)) != 0 ||
        head_next != netdev + 376U || head_prev != netdev + 376U)
        return -1;
    /* This runner supports the serialized, non-threaded NAPI poll profile.
     * Timed/deferred GRO work remains closed by the exact device defaults. */
    const uint8_t zeroes[256] = {0};
    for (uint32_t offset = 0U; offset < runner->guest_napi_layout.napi_size;) {
        uint32_t part = runner->guest_napi_layout.napi_size - offset;
        if (part > sizeof(zeroes)) part = sizeof(zeroes);
        if (driver_compat_x64_guest_copy_to(
                guest, napi + offset, zeroes, part) != 0)
            return -1;
        offset += part;
    }
    if (linux_guest_write_u64(guest, napi, napi) != 0 ||
        linux_guest_write_u64(guest, napi + 8U, napi) != 0 ||
        linux_guest_write_u64(guest, napi + 16U, initial_state) != 0 ||
        linux_guest_write_u32(guest, napi + 24U, weight) != 0 ||
        linux_guest_write_u32(
            guest, napi + runner->guest_napi_layout.napi_list_owner_offset,
            list_owner) != 0 ||
        linux_guest_write_u64(guest, napi + 40U, poll) != 0 ||
        linux_guest_write_u64(guest, napi + 56U, netdev) != 0 ||
        linux_guest_write_u64(guest, napi + 264U, napi + 264U) != 0 ||
        linux_guest_write_u64(guest, napi + 272U, napi + 264U) != 0 ||
        linux_guest_write_u32(guest, napi + 280U, 0U) != 0 ||
        linux_guest_write_u32(guest, napi + 284U, 1U) != 0 ||
        linux_guest_write_u64(guest, napi + 360U, netdev + 376U) != 0 ||
        linux_guest_write_u64(guest, napi + 368U, netdev + 376U) != 0 ||
        linux_guest_write_u64(guest, netdev + 376U, napi + 360U) != 0 ||
        linux_guest_write_u64(guest, netdev + 384U, napi + 360U) != 0 ||
        linux_guest_write_u32(guest, napi + 392U, UINT32_MAX) != 0)
        return -1;
    owner->napi_address = napi;
    owner->napi_poll_address = poll;
    owner->napi_weight = weight;
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

static int shim_napi_schedule_prep(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner = NULL;
    uint64_t napi, state, poll_next, poll_prev, dev_next, dev_prev;
    const uint64_t sched = UINT64_C(1), missed = UINT64_C(2);
    const uint64_t disable = UINT64_C(4), npsvc = UINT64_C(8);
    const uint64_t listed = UINT64_C(16);
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            runner->netdev_lifecycles[i].napi_address == napi) {
            owner = &runner->netdev_lifecycles[i];
            break;
        }
    if (!owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->napi_weight != 64U || !napi || (napi & 7U) ||
        !guest_span_ok(guest, napi, runner->guest_napi_layout.napi_size, 1U) ||
        linux_guest_read_u64(guest, napi + 16U, &state) != 0 ||
        linux_guest_read_u64(guest, napi, &poll_next) != 0 ||
        linux_guest_read_u64(guest, napi + 8U, &poll_prev) != 0 ||
        linux_guest_read_u64(guest, napi + 360U, &dev_next) != 0 ||
        linux_guest_read_u64(guest, napi + 368U, &dev_prev) != 0 ||
        !state || !(state & listed) ||
        (state & ~(sched | missed | disable | npsvc | listed)) ||
        poll_next != napi || poll_prev != napi ||
        dev_next != owner->netdev_address + 376U ||
        dev_prev != owner->netdev_address + 376U)
        return -1;
    if (state & disable) {
        *return_value = 0U;
        return 0;
    }
    if (state & sched) {
        if (linux_guest_write_u64(guest, napi + 16U, state | missed) != 0)
            return -1;
        *return_value = 0U;
        return 0;
    }
    if (linux_guest_write_u64(guest, napi + 16U, state | sched) != 0)
        return -1;
    *return_value = 1U;
    (void)shim_id;
    return 0;
}

/* Ubuntu 6.8 netif_napi_add_weight() starts this exact e1000 NAPI object in
 * LISTED|SCHED|NPSVC (25). napi_enable() clears SCHED|NPSVC; the serialized
 * runner only accepts a quiescent queue so it never has to emulate Linux's
 * blocking wait for a concurrently executing poll callback. */
static int shim_napi_enable(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner = NULL;
    uint64_t napi, state, poll_next, poll_prev, dev_next, dev_prev;
    const uint64_t initial_state = UINT64_C(25);
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            runner->netdev_lifecycles[i].napi_address == napi) {
            owner = &runner->netdev_lifecycles[i];
            break;
        }
    if (!owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->napi_weight != 64U || owner->napi_poll_address == 0U ||
        owner->napi_queue_state != 0U || owner->napi_queue_reserved ||
        !napi || (napi & 7U) ||
        !guest_span_ok(guest, napi, runner->guest_napi_layout.napi_size, 1U) ||
        linux_guest_read_u64(guest, napi + 16U, &state) != 0 ||
        linux_guest_read_u64(guest, napi, &poll_next) != 0 ||
        linux_guest_read_u64(guest, napi + 8U, &poll_prev) != 0 ||
        linux_guest_read_u64(guest, napi + 360U, &dev_next) != 0 ||
        linux_guest_read_u64(guest, napi + 368U, &dev_prev) != 0 ||
        state != initial_state || poll_next != napi || poll_prev != napi ||
        dev_next != owner->netdev_address + 376U ||
        dev_prev != owner->netdev_address + 376U ||
        runner->irq_dispatch_depth != 0U)
        return -1;
    if (linux_guest_write_u64(guest, napi + 16U, UINT64_C(16)) != 0)
        return -1;
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

/* Exact serialized counterpart for napi_disable(): only an enabled,
 * idle, listed e1000 NAPI may transition back to SCHED|NPSVC. Pending work
 * and IRQ-context waits fail closed instead of pretending to synchronize. */
static int shim_napi_disable(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner = NULL;
    uint64_t napi, state, poll_next, poll_prev, dev_next, dev_prev;
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            runner->netdev_lifecycles[i].napi_address == napi) {
            owner = &runner->netdev_lifecycles[i];
            break;
        }
    if (!owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->napi_weight != 64U || owner->napi_poll_address == 0U ||
        owner->napi_queue_state != 0U || owner->napi_queue_reserved ||
        !napi || (napi & 7U) ||
        !guest_span_ok(guest, napi, runner->guest_napi_layout.napi_size, 1U) ||
        linux_guest_read_u64(guest, napi + 16U, &state) != 0 ||
        linux_guest_read_u64(guest, napi, &poll_next) != 0 ||
        linux_guest_read_u64(guest, napi + 8U, &poll_prev) != 0 ||
        linux_guest_read_u64(guest, napi + 360U, &dev_next) != 0 ||
        linux_guest_read_u64(guest, napi + 368U, &dev_prev) != 0 ||
        state != UINT64_C(16) || poll_next != napi || poll_prev != napi ||
        dev_next != owner->netdev_address + 376U ||
        dev_prev != owner->netdev_address + 376U ||
        runner->irq_dispatch_depth != 0U)
        return -1;
    if (linux_guest_write_u64(guest, napi + 16U, UINT64_C(25)) != 0)
        return -1;
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

/* The pinned e1000 only reaches this helper from its suspend/resume
 * callbacks. Reproduce the PRESENT-bit transition for the tracked device.
 * When START is set Linux additionally wakes all TX queues and starts the
 * watchdog; those paths are not modeled by this runner, so reject that case
 * instead of claiming an attachment with incomplete queue semantics. */
static int shim_netif_device_attach(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    uint64_t netdev, state;
    const uint64_t link_state_present = UINT64_C(1) << 1;
    const uint64_t link_state_start = UINT64_C(1) << 0;
    const uint64_t known_link_state_mask = UINT64_C(0x3f);
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    if (!owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->netdev_address != netdev ||
        !guest_span_ok(guest, netdev, runner->guest_napi_layout.net_device_size, 1U) ||
        linux_guest_read_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            &state) != 0 || (state & ~known_link_state_mask))
        return -1;
    if (!(state & link_state_present)) {
        if (state & link_state_start) return -1;
        if (linux_guest_write_u64(guest,
                netdev + runner->guest_napi_layout.net_device_state_offset,
                state | link_state_present) != 0)
            return -1;
    }
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

/* The pinned Ubuntu e1000 calls detach only from its PCI error and shutdown
 * callbacks. Linux clears PRESENT and, when START is set, stops every TX
 * queue. This profile has exactly one tracked TX queue; no qdisc execution is
 * implied by setting its driver-XOFF bit. */
static int shim_netif_device_detach(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    const driver_compat_linux_qdisc_layout_t *qdisc_layout;
    uint64_t netdev, state;
    uint32_t queue_state = 0U;
    int stop_queue = 0;
    const uint64_t link_state_start = UINT64_C(1) << 0;
    const uint64_t link_state_present = UINT64_C(1) << 1;
    const uint64_t known_link_state_mask = UINT64_C(0x3f);
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_qdisc_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    qdisc_layout = &runner->guest_qdisc_layout;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    if (!owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->netdev_address != netdev || owner->tx_queue_count != 1U ||
        !owner->tx_queue_address ||
        !guest_span_ok(guest, netdev,
                       runner->guest_napi_layout.net_device_size, 1U) ||
        !guest_span_ok(guest, owner->tx_queue_address,
                       qdisc_layout->netdev_queue_size, 1U) ||
        linux_guest_read_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            &state) != 0 || (state & ~known_link_state_mask))
        return -1;
    if ((state & (link_state_present | link_state_start)) ==
        (link_state_present | link_state_start)) {
        if (linux_guest_read_u32(
                guest, owner->tx_queue_address +
                    qdisc_layout->netdev_queue_state_offset,
                &queue_state) != 0 || (queue_state & ~3U))
            return -1;
        stop_queue = !(queue_state & 1U);
    }
    if (!(state & link_state_present)) {
        *return_value = 0U;
        return 0;
    }
    if (linux_guest_write_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            state & ~link_state_present) != 0)
        return -1;
    /* Linux clears PRESENT before netif_tx_stop_all_queues(). All ranges and
     * state were validated above; restore PRESENT if the subsequent bounded
     * queue-state write nevertheless fails. */
    if (stop_queue && linux_guest_write_u32(
            guest, owner->tx_queue_address +
                qdisc_layout->netdev_queue_state_offset,
            queue_state | 1U) != 0) {
        (void)linux_guest_write_u64(
            guest, netdev + runner->guest_napi_layout.net_device_state_offset,
            state);
        return -1;
    }
    *return_value = 0U;
    return 0;
}

/* The pinned e1000 calls this after register_netdev from probe, and later
 * from its serialized down/open/watchdog paths. Linkwatch is asynchronous in
 * Linux; the endpoint syscall queues the matching lwIP link update. We only
 * accept the exact registered, runner-owned net_device and increment the
 * pinned atomic counter on the NOCARRIER 0->1 transition. */
static int shim_netif_carrier_off(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    uint64_t netdev, state;
    uint32_t down_count;
    const uint64_t no_carrier = UINT64_C(1) << 2;
    const uint64_t known_link_state_mask = UINT64_C(0x3f);
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    if (!owner || owner->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->netdev_address != netdev || !runner->active_binding ||
        runner->active_binding->driver_context != runner ||
        runner->netdev_bridge.netdev_identity != netdev ||
        !guest_span_ok(guest, netdev,
            runner->guest_napi_layout.net_device_size, 1U) ||
        !guest_span_ok(guest, netdev +
            runner->guest_napi_layout.net_device_carrier_down_count_offset,
            sizeof(uint32_t), 1U) ||
        linux_guest_read_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            &state) != 0 || (state & ~known_link_state_mask) ||
        linux_guest_read_u32(guest,
            netdev + runner->guest_napi_layout.
                net_device_carrier_down_count_offset,
            &down_count) != 0)
        return -1;
            if (state & no_carrier) {
        *return_value = 0U;
        (void)shim_id;
        return 0;
    }
    /* The ABI call is a no-return Linux helper. If the assigned endpoint
     * cannot accept the state change, leave guest state and count untouched. */
    if (driver_compat_linux_netdev_bridge_set_link_state(
            &runner->netdev_bridge, netdev, 0U) != 0)
        return -1;
    if (linux_guest_write_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            state | no_carrier) != 0 ||
        linux_guest_write_u32(guest,
            netdev + runner->guest_napi_layout.
                net_device_carrier_down_count_offset,
            down_count + 1U) != 0) {
        /* Best-effort compensation is itself identity-bound. */
        (void)driver_compat_linux_netdev_bridge_set_link_state(
            &runner->netdev_bridge, netdev, 1U);
        return -1;
    }
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

/* Carrier changes are applied synchronously by the runner's link bridge.
 * Read the registered device's NOCARRIER bit for ethtool's default callback. */
static int shim_ethtool_op_get_link(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    uint64_t netdev, state;
    if (!runner || !guest || !return_value ||
        shim_id != DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    if (!owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->netdev_address != netdev || !runner->active_binding ||
        runner->active_binding->driver_context != runner ||
        runner->netdev_bridge.netdev_identity != netdev ||
        !guest_span_ok(guest, netdev, runner->guest_napi_layout.net_device_size, 0U) ||
        linux_guest_read_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            &state) != 0)
        return -1;
    *return_value = (state & (UINT64_C(1) << 2)) ? 0U : 1U;
    return 0;
}

/* Symmetric pinned 6.8 linkwatch transition for e1000_watchdog: clear
 * NOCARRIER, increment carrier_up_count only on a 1->0 edge, and submit the
 * link-up event through the same capability-bound endpoint before committing
 * guest state. A duplicate carrier-on is a Linux no-op. */
static int shim_netif_carrier_on(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner;
    uint64_t netdev, state;
    uint32_t up_count;
    const uint64_t no_carrier = UINT64_C(1) << 2;
    const uint64_t known_link_state_mask = UINT64_C(0x3f);
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    owner = linux_netdev_lifecycle_find(runner, netdev);
    if (!owner || owner->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->netdev_address != netdev || !runner->active_binding ||
        runner->active_binding->driver_context != runner ||
        runner->netdev_bridge.netdev_identity != netdev ||
        !guest_span_ok(guest, netdev,
            runner->guest_napi_layout.net_device_size, 1U) ||
        !guest_span_ok(guest, netdev +
            runner->guest_napi_layout.net_device_carrier_up_count_offset,
            sizeof(uint32_t), 1U) ||
        linux_guest_read_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            &state) != 0 || (state & ~known_link_state_mask) ||
        linux_guest_read_u32(guest,
            netdev + runner->guest_napi_layout.
                net_device_carrier_up_count_offset,
            &up_count) != 0)
        return -1;
            if (!(state & no_carrier)) {
        *return_value = 0U;
        (void)shim_id;
        return 0;
    }
    if (driver_compat_linux_netdev_bridge_set_link_state(
            &runner->netdev_bridge, netdev, 1U) != 0)
        return -1;
    if (linux_guest_write_u64(guest,
            netdev + runner->guest_napi_layout.net_device_state_offset,
            state & ~no_carrier) != 0 ||
        linux_guest_write_u32(guest,
            netdev + runner->guest_napi_layout.
                net_device_carrier_up_count_offset,
            up_count + 1U) != 0) {
        (void)driver_compat_linux_netdev_bridge_set_link_state(
            &runner->netdev_bridge, netdev, 0U);
        return -1;
    }
    *return_value = 0U;
    (void)shim_id;
    return 0;
}

/* The Ubuntu e1000 module uses the exported static-call trampoline at three
 * bounded EEPROM loop backedges. In this serial DBT executor, cond_resched's
 * Linux meaning is “yield only if a runnable Linux task needs the CPU”; no
 * guest task scheduler exists here, so return the exact no-reschedule value
 * (0) only for process context at those sites. Runner execution remains
 * instruction-fuel bounded and host-schedulable. */
static int shim___sct_cond_resched(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_kernel_symbol_crc_t *symbol;
    const driver_compat_linux_kernel_symbol_crc_t *pcpu_hot;
    uint64_t return_address, pcpu_base;
    uint32_t preempt_count, cpu_number;
    uint64_t stack = guest ? guest->gpr[DRIVER_COMPAT_X64_RSP] : 0U;
    (void)shim_id;
    if (!runner || !guest || !return_value || !runner->active_binding ||
        !binding_valid(runner->active_binding) ||
        runner->active_binding->driver_context != runner ||
        runner->active_binding->profile->profile_id != UINT64_C(0x680031) ||
        runner->irq_dispatch_depth != 0U || runner->virtual_irq_enabled != 1U ||
        !guest_span_ok(guest, stack, sizeof(uint64_t), 0U) ||
        linux_guest_read_u64(guest, stack, &return_address) != 0 ||
        (return_address != LINUX_E1000_COND_RESCHED_SITE_1 &&
         return_address != LINUX_E1000_COND_RESCHED_SITE_2 &&
         return_address != LINUX_E1000_COND_RESCHED_SITE_3))
        return -1;
    symbol = profile_find_symbol(runner->active_binding->profile,
        "__SCT__cond_resched",
        (uint32_t)(sizeof("__SCT__cond_resched") - 1U));
    pcpu_hot = profile_find_symbol(runner->active_binding->profile,
        "pcpu_hot", (uint32_t)(sizeof("pcpu_hot") - 1U));
    if (!symbol || symbol->crc != UINT32_C(0xc07351b3) ||
        symbol->percpu_offset != DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU ||
        !pcpu_hot || pcpu_hot->percpu_offset != LINUX_E1000_PCPU_HOT_OFFSET ||
        guest->gs_base == 0U ||
        guest->gs_base > UINT64_MAX - pcpu_hot->percpu_offset)
        return -1;
    pcpu_base = guest->gs_base + pcpu_hot->percpu_offset;
    if (linux_guest_read_u32(guest, pcpu_base + 8U, &preempt_count) != 0 ||
        linux_guest_read_u32(guest, pcpu_base + 12U, &cpu_number) != 0 ||
        preempt_count != UINT32_C(0x80000000) || cpu_number != 0U)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            (runner->netdev_lifecycles[i].napi_queue_state != 0U ||
             runner->netdev_lifecycles[i].napi_queue_reserved != 0U))
            return -1;
    *return_value = 0U;
    return 0;
}

/* Exact paired local_bh_enable_ip call in the pinned e1000_down path. Linux
 * would run pending softirqs here; this runner has no Linux softirq engine, so
 * only the serialized, no-pending, balanced 0x200 transition is accepted. */
static int shim___local_bh_enable_ip(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_kernel_symbol_crc_t *pcpu_hot;
    uint64_t pcpu_base, preempt_count_address, cpu_number_address;
    uint64_t callsite = guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint32_t preempt_count;
    uint32_t cnt = guest ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI] : 0U;
    uint32_t cpu_number;
    (void)shim_id;
    if (!runner || !guest || !return_value || !runner->active_binding ||
        !binding_valid(runner->active_binding) ||
        runner->active_binding->driver_context != runner ||
        runner->active_binding->profile->profile_id != UINT64_C(0x680031) ||
        runner->active_binding->profile->kernel_percpu_size != 0x38000U ||
        runner->irq_dispatch_depth != 0U ||
        runner->virtual_irq_enabled != 1U || cnt != 0x200U ||
        callsite != LINUX_E1000_BH_ENABLE_CALLSITE ||
        callsite >= guest->code_size)
        return -1;
    pcpu_hot = profile_find_symbol(
        runner->active_binding->profile, "pcpu_hot",
        (uint32_t)(sizeof("pcpu_hot") - 1U));
    if (!pcpu_hot ||
        pcpu_hot->percpu_offset != LINUX_E1000_PCPU_HOT_OFFSET ||
        guest->gs_base == 0U ||
        guest->gs_base > UINT64_MAX - pcpu_hot->percpu_offset ||
        pcpu_hot->percpu_offset + 16U >
            runner->active_binding->profile->kernel_percpu_size)
        return -1;
    pcpu_base = guest->gs_base + pcpu_hot->percpu_offset;
    preempt_count_address = pcpu_base + 8U;
    cpu_number_address = pcpu_base + 12U;
    if (!guest_span_ok(guest, preempt_count_address, sizeof(uint32_t), 1U) ||
        !guest_span_ok(guest, cpu_number_address, sizeof(uint32_t), 0U) ||
        linux_guest_read_u32(guest, preempt_count_address,
                             &preempt_count) != 0 ||
        linux_guest_read_u32(guest, cpu_number_address, &cpu_number) != 0 ||
        preempt_count != UINT32_C(0x80000200) || cpu_number != 0U)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            (runner->netdev_lifecycles[i].napi_queue_state != 0U ||
             runner->netdev_lifecycles[i].napi_queue_reserved != 0U))
            return -1;
    if (linux_guest_write_u32(guest, preempt_count_address,
                              UINT32_C(0x80000000)) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

/* Queue, but do not invoke, the exact e1000 NAPI poll callback. The runner
 * consumes this one-entry-per-device queue after the interrupt callback has
 * returned, preserving Linux's non-reentrant softirq scheduling boundary. */
static int shim___napi_schedule(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner = NULL;
    uint64_t napi, state, poll, next, prev;
    const uint64_t expected_state = UINT64_C(1) | UINT64_C(16);
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    napi = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            runner->netdev_lifecycles[i].napi_address == napi) {
            owner = &runner->netdev_lifecycles[i];
            break;
        }
    if (!owner || owner->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->napi_queue_state != 0U || owner->napi_weight != 64U ||
        owner->napi_queue_reserved || !napi || (napi & 7U) ||
        !guest_span_ok(guest, napi, runner->guest_napi_layout.napi_size, 0U) ||
        linux_guest_read_u64(guest, napi + 16U, &state) != 0 ||
        state != expected_state ||
        linux_guest_read_u64(guest, napi + 40U, &poll) != 0 ||
        poll != owner->napi_poll_address ||
        !driver_compat_x64_is_verified_entry(guest, poll) ||
        linux_guest_read_u64(guest, napi, &next) != 0 ||
        linux_guest_read_u64(guest, napi + 8U, &prev) != 0 ||
        next != napi || prev != napi)
        return -1;
    owner->napi_queue_state = 1U;
    *return_value = 0U;
    return 0;
}

/* e1000_netpoll invokes this only through ndo_poll_controller. The runner has
 * no synchronous hard-IRQ disable primitive for guest Linux IRQ numbers, so
 * accept the pinned symbol at load time but fail the invocation closed. */
static int shim_disable_hardirq(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint32_t irq;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner))
        return -1;
    irq = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!irq || irq != runner->linux_irq_number) return -1;
    return -1;
}

/* Paired with the netpoll-only disable_hardirq import above. Until the runner
 * can mask and restore the exact IRQ capability, neither half may claim
 * Linux IRQ state changed successfully. */
static int shim_enable_irq(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint32_t irq;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner))
        return -1;
    irq = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!irq || irq != runner->linux_irq_number) return -1;
    return -1;
}

/* The runner serializes all guest execution. A synchronize_irq call for this
 * runner's assigned PCI interrupt therefore has no peer action in flight; the
 * pending endpoint message, if any, is not an active handler yet. Reject a
 * call made from the same IRQ callback, where Linux would wait on itself. */
static int shim_synchronize_irq(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint32_t irq;
    int has_lease = 0;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        !runner->pci_device_bound || !runner->pci_synthetic_device)
        return -1;
    irq = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!irq) return -1;
    if (runner->irq_cap_handle < CAP_HANDLE_LIMIT &&
        runner->linux_irq_number == irq)
        has_lease = 1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX; ++i) {
        const driver_compat_linux_irq_vector_t *vector =
            &runner->pci_irq_vectors[i];
        if (vector->allocated == 1U &&
            vector->irq_cap_handle < CAP_HANDLE_LIMIT &&
            vector->linux_irq_number == irq) {
            has_lease = 1;
            break;
        }
    }
    if (!has_lease ||
        (runner->irq_dispatch_depth != 0U &&
         runner->irq_dispatch_number == irq) ||
        runner->irq_dispatch_depth > 1U)
        return -1;
    *return_value = 0U;
    return 0;
}

/* The pinned callsites enter this helper only for ZONE_DEVICE/devmap pages.
 * This runner's page allocator creates ordinary tracked RAM pages and has no
 * dev_pagemap/IOMMU page ownership contract, so any invocation is rejected. */
static int shim_put_devmap_managed_page_refs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t page = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint32_t refs = guest
        ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI] : 0U;
    (void)shim_id;
    (void)return_value;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner))
        return -1;
    if (!page || refs != 1U) return -1;
    return -1;
}

static int shim_register_netdev(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *lifecycle;
    uint64_t netdev, netdev_ops;
    uint8_t mac[6];
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_skb_profile_valid(runner) ||
        runner->netdev_lifecycle_reserved != 0U ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    netdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    lifecycle = linux_netdev_lifecycle_find(runner, netdev);
    if (!lifecycle || lifecycle->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED ||
        lifecycle->allocation_address != netdev ||
        lifecycle->allocation_size != 5008U ||
        lifecycle->private_size != 0x9b0U ||
        lifecycle->tx_queue_count != 1U || lifecycle->rx_queue_count != 1U ||
        !lifecycle->napi_address || lifecycle->napi_weight != 64U ||
        linux_netdev_address_owner_valid(runner, guest, lifecycle) != 0 ||
        (netdev & 7U) ||
        linux_guest_read_u64(guest, netdev + 8U, &netdev_ops) != 0 ||
        !netdev_ops || (netdev_ops & 7U) ||
        !guest_span_ok(guest, netdev_ops, sizeof(uint64_t), 0U) ||
        linux_netdev_bridge_identity_valid(runner, guest, netdev, mac) != 0 ||
        runner->dma_device_cap_handle >= CAP_HANDLE_LIMIT ||
        runner->netdev_bridge.assigned_device_cap_handle !=
            runner->dma_device_cap_handle ||
        runner->netdev_bridge.state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY)
        return -1;
    if (driver_compat_linux_netdev_bridge_register(
            &runner->netdev_bridge, netdev,
            runner->dma_device_cap_handle, mac) != 0) {
        *return_value = (uint64_t)(int64_t)-5; /* -EIO */
        return 0;
    }
    lifecycle->state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED;
    *return_value = 0U;
    return 0;
}

static int shim_unregister_netdev(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *lifecycle;
    uint64_t dev, netdev_ops;
    (void)shim_id;
    if (!runner || !guest || !linux_skb_profile_valid(runner) ||
        !return_value ||
        runner->netdev_lifecycle_reserved != 0U ||
        runner->netdev_lifecycle_state >
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_UNREGISTERING)
        return -1;
    if (!linux_netdev_lifecycle_table_valid(runner))
        return -1;
    dev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    lifecycle = linux_netdev_lifecycle_find(runner, dev);
    /* Only a net_device created by the profile allocator and explicitly
     * registered through the OS endpoint bridge may enter teardown. */
    if (!lifecycle || lifecycle->state !=
            DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED)
        return -1;
    if (lifecycle->napi_queue_state != 0U) return -1;
    if (lifecycle->allocation_address != dev ||
        lifecycle->allocation_size != 5008U ||
        lifecycle->private_size != 0x9b0U ||
        lifecycle->tx_queue_count != 1U || lifecycle->rx_queue_count != 1U ||
        !lifecycle->napi_address || lifecycle->napi_weight != 64U)
        return -1;
    if (!dev || (dev & 7U) ||
        !guest_span_ok(guest, dev, runner->guest_skb_layout.net_device_size, 0U) ||
        linux_guest_read_u64(guest, dev + 8U, &netdev_ops) != 0 ||
        !netdev_ops || (netdev_ops & 7U) ||
        !guest_span_ok(guest, netdev_ops, sizeof(uint64_t), 0U))
        return -1;
    if (runner->netdev_bridge.state !=
            DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        runner->netdev_bridge.netdev_identity != dev ||
        driver_compat_linux_netdev_bridge_unregister(
            &runner->netdev_bridge, dev) != 0)
        return -1;
    lifecycle->state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED;
    *return_value = 0U;
    return 0;
}

static int shim_free_netdev(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *lifecycle;
    uint64_t dev;
    (void)shim_id;
    (void)return_value;
    if (!runner || !guest || !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    dev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    lifecycle = linux_netdev_lifecycle_find(runner, dev);
    if (!lifecycle || !dev || (dev & 31U) ||
        lifecycle->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED ||
        lifecycle->allocation_address != dev ||
        lifecycle->allocation_size != 5008U ||
        lifecycle->private_size != 0x9b0U ||
        lifecycle->tx_queue_count != 1U || lifecycle->rx_queue_count != 1U ||
        !lifecycle->tx_queue_address || !lifecycle->rx_queue_address ||
        !lifecycle->dev_addr_address || lifecycle->napi_queue_state != 0U ||
        !guest_span_ok(guest, dev, lifecycle->allocation_size, 1U))
        return -1;
    if (linux_netdev_address_owner_valid(runner, guest, lifecycle) != 0)
        return -1;
    if (lifecycle->qdisc_address) {
        uint64_t attached_qdisc = 0U;
        if (!linux_qdisc_profile_valid(runner) ||
            (lifecycle->qdisc_address & 7U) ||
            lifecycle->qdisc_address >
                UINT64_MAX - runner->guest_qdisc_layout.qdisc_size ||
            !guest_span_ok(guest, lifecycle->qdisc_address,
                           runner->guest_qdisc_layout.qdisc_size, 1U) ||
            linux_guest_read_u64(
                guest, lifecycle->tx_queue_address +
                    runner->guest_qdisc_layout.netdev_queue_qdisc_offset,
                &attached_qdisc) != 0 ||
            attached_qdisc != lifecycle->qdisc_address)
            return -1;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].dev_address == dev)
            return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX; ++i)
        if (runner->vmalloc_allocations[i].active == 1U &&
            runner->vmalloc_allocations[i].netdev_address == dev)
            return -1;
    if (lifecycle->napi_address) {
        uint64_t napi_state, skb, list_next, list_prev, owner_dev;
        uint32_t napi_rx_count;
        const uint64_t expected_state = UINT64_C(1) | UINT64_C(8) | UINT64_C(16);
        if (lifecycle->napi_weight != 64U ||
            lifecycle->napi_address != dev + 2528U + 0x2b0U ||
            linux_guest_read_u64(
                guest, lifecycle->napi_address + 16U, &napi_state) != 0 ||
            napi_state != expected_state ||
            linux_guest_read_u64(
                guest, lifecycle->napi_address + 56U, &owner_dev) != 0 ||
            owner_dev != dev ||
            linux_guest_read_u64(
                guest, lifecycle->napi_address + 256U, &skb) != 0 || skb ||
            linux_guest_read_u32(
                guest, lifecycle->napi_address + 280U, &napi_rx_count) != 0 ||
            napi_rx_count != 0U ||
            linux_guest_read_u64(
                guest, lifecycle->napi_address + 360U, &list_next) != 0 ||
            linux_guest_read_u64(
                guest, lifecycle->napi_address + 368U, &list_prev) != 0 ||
            list_next != dev + 376U || list_prev != dev + 376U)
            return -1;
        if (linux_guest_write_u64(guest, dev + 376U, dev + 376U) != 0 ||
            linux_guest_write_u64(guest, dev + 384U, dev + 376U) != 0 ||
            driver_compat_x64_guest_copy_to(
                guest, lifecycle->napi_address, (const uint8_t[400]){0},
                400U) != 0)
            return -1;
    }
    uint64_t alias_size;
    if (driver_compat_x64_guest_heap_alias_size(
            guest, lifecycle->dev_addr_address, &alias_size) != 0 ||
        alias_size != ((runner->guest_skb_layout.netdev_hw_addr_size + 15U) &
                       ~UINT64_C(15)) ||
        driver_compat_x64_guest_heap_alias_size(
            guest, lifecycle->tx_queue_address, &alias_size) != 0 ||
        alias_size != 384U ||
        driver_compat_x64_guest_heap_alias_size(
            guest, lifecycle->rx_queue_address, &alias_size) != 0 ||
        alias_size != 192U ||
        (lifecycle->qdisc_address &&
         (driver_compat_x64_guest_heap_alias_size(
              guest, lifecycle->qdisc_address, &alias_size) != 0 ||
          alias_size != runner->guest_qdisc_layout.qdisc_size)) ||
        driver_compat_x64_guest_heap_alias_size(
            guest, lifecycle->allocation_address, &alias_size) != 0 ||
        alias_size != lifecycle->allocation_size)
        return -1;
    linux_qdisc_schedule_forget(runner, lifecycle->qdisc_address);
    /* Any partial alias release poisons this owner record. Subsequent calls
     * then fail closed instead of double-freeing a subset. */
    if (driver_compat_x64_guest_heap_free_alias(
            guest, lifecycle->dev_addr_address) != 0 ||
        driver_compat_x64_guest_heap_free_alias(
            guest, lifecycle->rx_queue_address) != 0 ||
        (lifecycle->qdisc_address &&
         driver_compat_x64_guest_heap_free_alias(
             guest, lifecycle->qdisc_address) != 0) ||
        driver_compat_x64_guest_heap_free_alias(
            guest, lifecycle->tx_queue_address) != 0 ||
        driver_compat_x64_guest_heap_free_alias(
            guest, lifecycle->allocation_address) != 0) {
        lifecycle->active = 2U;
        return -1;
    }
    *lifecycle = (driver_compat_linux_netdev_lifecycle_t){0};
    if (!runner->netdev_lifecycle_count) return -1;
    runner->netdev_lifecycle_count--;
    *return_value = 0U;
    return linux_netdev_lifecycle_table_valid(runner) ? 0 : -1;
}

static int linux_vmalloc_table_valid(
    driver_compat_linux_runner_context_t *runner) {
    uint32_t active_count = 0U;
    uint64_t next = runner && runner->vmalloc_next_address
        ? runner->vmalloc_next_address : LINUX_UBUNTU_680031_VMALLOC_START;
    if (!runner || runner->vmalloc_reserved ||
        runner->vmalloc_allocation_count >
            DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX ||
        next < LINUX_UBUNTU_680031_VMALLOC_START ||
        next > LINUX_UBUNTU_680031_VMALLOC_END || (next & 4095U))
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_vmalloc_allocation_t *item =
            &runner->vmalloc_allocations[i];
        if (!item->active) {
            if (item->guest_address || item->requested_size ||
                item->mapped_size || item->netdev_address || item->reserved)
                return 0;
            continue;
        }
        if (item->active != 1U || item->reserved || !item->guest_address ||
            !item->requested_size ||
            item->requested_size > DRIVER_COMPAT_LINUX_VMALLOC_MAX_BYTES ||
            item->mapped_size != ((item->requested_size + 4095U) &
                                  ~UINT64_C(4095)) ||
            (item->guest_address & 4095U) ||
            item->guest_address < LINUX_UBUNTU_680031_VMALLOC_START ||
            item->guest_address > LINUX_UBUNTU_680031_VMALLOC_END ||
            item->mapped_size > LINUX_UBUNTU_680031_VMALLOC_END -
                                    item->guest_address + 1U)
            return 0;
        if (item->netdev_address) {
            driver_compat_linux_netdev_lifecycle_t *owner =
                linux_netdev_lifecycle_find(runner, item->netdev_address);
            if ((item->requested_size != 4096U && item->requested_size != 10240U) ||
                !owner || owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED)
                return 0;
        }
        active_count++;
        for (uint32_t j = 0; j < i; ++j) {
            const driver_compat_linux_vmalloc_allocation_t *other =
                &runner->vmalloc_allocations[j];
            if (other->active &&
                ((other->guest_address < item->guest_address + item->mapped_size &&
                  item->guest_address < other->guest_address + other->mapped_size) ||
                 (item->netdev_address && other->netdev_address == item->netdev_address &&
                  other->requested_size == item->requested_size)))
                return 0;
        }
    }
    return active_count == runner->vmalloc_allocation_count;
}

static int linux_vmalloc_allocate(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t requested,
    uint64_t netdev_address, uint64_t *return_value) {
    driver_compat_linux_vmalloc_allocation_t *slot = NULL;
    uint64_t mapped, address, next, alias_size;
    int result;
    if (!runner || !guest || !return_value || !linux_vmalloc_table_valid(runner))
        return -1;
    *return_value = 0U;
    if (!requested || requested > DRIVER_COMPAT_LINUX_VMALLOC_MAX_BYTES ||
        runner->vmalloc_allocation_count >= DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX; ++i)
        if (runner->vmalloc_allocations[i].active == 0U) {
            slot = &runner->vmalloc_allocations[i];
            break;
        }
    if (!slot) return -1;
    mapped = (requested + 4095U) & ~UINT64_C(4095);
    next = runner->vmalloc_next_address
        ? runner->vmalloc_next_address : LINUX_UBUNTU_680031_VMALLOC_START;
    if (next < LINUX_UBUNTU_680031_VMALLOC_START ||
        next > LINUX_UBUNTU_680031_VMALLOC_END ||
        mapped > LINUX_UBUNTU_680031_VMALLOC_END - next + 1U ||
        mapped + 4096U > LINUX_UBUNTU_680031_VMALLOC_END - next + 1U)
        return 0;
    result = driver_compat_x64_guest_heap_alloc_alias_at(
        guest, mapped, next,
        DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE,
        4096U, &address);
    if (result != 0) return result < 0 ? -1 : 0;
    if (!address || address != next ||
        driver_compat_x64_guest_heap_alias_size(
            guest, address, &alias_size) != 0 || alias_size != mapped) {
        if (address)
            (void)driver_compat_x64_guest_heap_free_alias(guest, address);
        return -1;
    }
    const uint8_t zeroes[256] = {0};
    for (uint64_t offset = 0; offset < mapped;) {
        uint32_t part = (uint32_t)(mapped - offset);
        if (part > sizeof(zeroes)) part = sizeof(zeroes);
        if (driver_compat_x64_guest_copy_to(
                guest, address + offset, zeroes, part) != 0) {
            (void)driver_compat_x64_guest_heap_free_alias(guest, address);
            return -1;
        }
        offset += part;
    }
    *slot = (driver_compat_linux_vmalloc_allocation_t){
        .guest_address = address,
        .requested_size = requested,
        .mapped_size = mapped,
        .netdev_address = netdev_address,
        .active = 1U,
    };
    runner->vmalloc_allocation_count++;
    runner->vmalloc_next_address = next + mapped + 4096U;
    if (!linux_vmalloc_table_valid(runner)) {
        runner->vmalloc_allocation_count--;
        *slot = (driver_compat_linux_vmalloc_allocation_t){0};
        runner->vmalloc_next_address = next;
        (void)driver_compat_x64_guest_heap_free_alias(guest, address);
        return -1;
    }
    *return_value = address;
    return 0;
}

static int shim_vmalloc(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    if (!guest) return -1;
    return linux_vmalloc_allocate(runner_context_from(context), guest,
        guest->gpr[DRIVER_COMPAT_X64_RDI], 0U, return_value);
}

static int shim_vzalloc(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_linux_netdev_lifecycle_t *owner = NULL;
    uint64_t requested;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    requested = guest->gpr[DRIVER_COMPAT_X64_RDI];
    /* Preserve ownership of the pinned NIC's ring metadata until it is freed.
     * Other allocations have the ordinary per-runner vmalloc lifetime. */
    if ((requested == 4096U || requested == 10240U) &&
        linux_skb_profile_valid(runner) && linux_netdev_lifecycle_table_valid(runner)) {
        for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i) {
            driver_compat_linux_netdev_lifecycle_t *candidate =
                &runner->netdev_lifecycles[i];
            if (candidate->active == 1U &&
                candidate->state == DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED) {
                if (owner) return -1;
                owner = candidate;
            }
        }
    }
    return linux_vmalloc_allocate(runner, guest, requested,
                                   owner ? owner->netdev_address : 0U, return_value);
}

static int shim_vfree(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t address, alias_size;
    (void)shim_id;
    if (!runner || !guest || !return_value || !linux_vmalloc_table_valid(runner))
        return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!address) {
        *return_value = 0U;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX; ++i) {
        driver_compat_linux_vmalloc_allocation_t *item =
            &runner->vmalloc_allocations[i];
        if (!item->active || item->guest_address != address) continue;
        if (driver_compat_x64_guest_heap_alias_size(
                guest, address, &alias_size) != 0 ||
            alias_size != item->mapped_size ||
            driver_compat_x64_guest_heap_free_alias(guest, address) != 0)
            return -1;
        *item = (driver_compat_linux_vmalloc_allocation_t){0};
        if (!runner->vmalloc_allocation_count) return -1;
        runner->vmalloc_allocation_count--;
        *return_value = 0U;
        return linux_vmalloc_table_valid(runner) ? 0 : -1;
    }
    return -1;
}

static int linux_delayed_timer_node_address(
    const driver_compat_linux_runner_context_t *runner,
    uint64_t delayed_work_address, uint64_t *node_out) {
    uint64_t offset;
    if (!runner || !node_out) return -1;
    /* Both profile offsets are bounded 32-bit values validated against the
     * exact 88-byte target structure, so their sum cannot overflow uint64. */
    offset = (uint64_t)runner->delayed_work_timer_offset +
             (uint64_t)runner->timer_list_entry_offset;
    if (delayed_work_address + offset < delayed_work_address) return -1;
    *node_out = delayed_work_address + offset;
    return 0;
}

static int linux_timer_list_insert(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t node) {
    uint64_t first, next_address, pprev_address, node_next, node_pprev;
    if (!runner || !guest || !runner->guest_timer_list_head ||
        !guest_span_ok(guest, runner->guest_timer_list_head,
                       sizeof(uint64_t), 1) ||
        !guest_span_ok(guest, node, runner->hlist_node_size, 1) ||
        linux_guest_read_u64(guest, runner->guest_timer_list_head,
                             &first) != 0 ||
        node > UINT64_MAX - runner->hlist_node_next_offset ||
        node > UINT64_MAX - runner->hlist_node_pprev_offset)
        return -1;
    next_address = node + runner->hlist_node_next_offset;
    pprev_address = node + runner->hlist_node_pprev_offset;
    if (linux_guest_read_u64(guest, next_address, &node_next) != 0 ||
        linux_guest_read_u64(guest, pprev_address, &node_pprev) != 0 ||
        node_next || node_pprev || first == node)
        return -1;
    if (first) {
        uint64_t first_pprev;
        if (first > UINT64_MAX - runner->hlist_node_pprev_offset ||
            linux_guest_read_u64(
                guest, first + runner->hlist_node_pprev_offset,
                &first_pprev) != 0 || first_pprev != runner->guest_timer_list_head)
            return -1;
    }
    if (linux_guest_write_u64(guest, next_address, first) != 0 ||
        linux_guest_write_u64(guest, pprev_address,
                             runner->guest_timer_list_head) != 0 ||
        linux_guest_write_u64(guest, runner->guest_timer_list_head, node) != 0)
        return -1;
    if (first) {
        uint64_t first_pprev;
        if (first > UINT64_MAX - runner->hlist_node_pprev_offset ||
            linux_guest_read_u64(
                guest, first + runner->hlist_node_pprev_offset,
                &first_pprev) != 0 || first_pprev != runner->guest_timer_list_head ||
            linux_guest_write_u64(
                guest, first + runner->hlist_node_pprev_offset,
                next_address) != 0)
            return -1;
    }
    return 0;
}

static int linux_timer_list_remove(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t node) {
    uint64_t next, pprev, linked;
    if (!runner || !guest || !runner->guest_timer_list_head ||
        node > UINT64_MAX - runner->hlist_node_next_offset ||
        node > UINT64_MAX - runner->hlist_node_pprev_offset ||
        linux_guest_read_u64(
            guest, node + runner->hlist_node_next_offset, &next) != 0 ||
        linux_guest_read_u64(
            guest, node + runner->hlist_node_pprev_offset, &pprev) != 0 ||
        !pprev || (pprev & 7U) ||
        linux_guest_read_u64(guest, pprev, &linked) != 0 || linked != node)
        return -1;
    if (linux_guest_write_u64(guest, pprev, next) != 0) return -1;
    if (next) {
        if (next > UINT64_MAX - runner->hlist_node_pprev_offset ||
            linux_guest_write_u64(
                guest, next + runner->hlist_node_pprev_offset, pprev) != 0)
            return -1;
    }
    return linux_guest_write_u64(
        guest, node + runner->hlist_node_next_offset, 0U) != 0 ||
        linux_guest_write_u64(
            guest, node + runner->hlist_node_pprev_offset, 0U) != 0
        ? -1 : 0;
}

static int linux_delayed_timer_list_insert(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t delayed_work_address) {
    uint64_t node;
    return linux_delayed_timer_node_address(runner, delayed_work_address, &node)
        != 0 ? -1 : linux_timer_list_insert(runner, guest, node);
}

static int linux_delayed_timer_list_remove(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t delayed_work_address) {
    uint64_t node;
    return linux_delayed_timer_node_address(runner, delayed_work_address, &node)
        != 0 ? -1 : linux_timer_list_remove(runner, guest, node);
}

static int linux_delayed_work_runtime_init(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest) {
    uint64_t head;
    if (!runner || !guest || !guest->image_generation ||
        !linux_delayed_work_profile_valid(runner))
        return -1;
    if (runner->delayed_work_runtime_active)
        return linux_generation_owned(
            runner->timer_runtime_owner_generation, guest) ? 0 : -1;
    if (driver_compat_x64_guest_heap_alloc(
            guest, sizeof(uint64_t), &head) != 0 ||
        !guest_span_ok(guest, head, sizeof(uint64_t), 1) ||
        linux_guest_write_u64(guest, head, 0U) != 0)
        return -1;
    runner->guest_timer_list_head = head;
    runner->timer_runtime_owner_generation = guest->image_generation;
    runner->delayed_work_count = 0U;
    runner->delayed_work_runtime_active = 1U;
    if (runner->work_sequence_next == 0U)
        runner->work_sequence_next = 1U;
    return 0;
}

static uint32_t linux_timer_find(
    const driver_compat_linux_runner_context_t *runner, uint64_t address) {
    if (!runner || !address) return UINT32_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TIMER_MAX; ++i)
        if (runner->timers[i].state && runner->timers[i].address == address)
            return i;
    return UINT32_MAX;
}

/* Only verified guest functions may be scheduled. The delayed-work timer
 * thunk is handled separately and can never be used as a normal callback. */
static int linux_timer_callback_valid(
    const driver_compat_x64_instance_t *guest, uint64_t callback) {
    return guest && callback <= UINT32_MAX &&
        (!guest->hostcall_count || callback < guest->hostcall_thunk_start) &&
        driver_compat_x64_is_verified_entry(guest, (uint32_t)callback);
}

static int linux_timer_read_callback(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t timer,
    uint64_t *callback_out) {
    uint32_t flags;
    if (!linux_delayed_work_profile_valid(runner) || !guest || !callback_out ||
        (timer & 7U) ||
        !guest_span_ok(guest, timer, runner->timer_list_size, 1) ||
        driver_compat_x64_guest_copy_from(guest,
            timer + runner->timer_list_function_offset,
            callback_out, sizeof(*callback_out)) != 0 ||
        driver_compat_x64_guest_copy_from(guest,
            timer + runner->timer_list_flags_offset, &flags, sizeof(flags)) != 0 ||
        (flags != 0U && flags != 0x00200000U) ||
        !linux_timer_callback_valid(guest, *callback_out))
        return -1;
    return 0;
}

static int shim_init_timer_key(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    uint64_t timer = guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint64_t callback = guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : 0U;
    uint64_t flags = guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX;
    uint8_t zero[40] = {0};
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !linux_delayed_work_profile_valid(runner) ||
        !guest_span_ok(guest, timer, runner->timer_list_size, 1) ||
        linux_timer_find(runner, timer) != UINT32_MAX ||
        (flags != 0U && flags != 0x00200000U))
        return -1;
    if (!linux_timer_callback_valid(guest, callback)) {
        if (timer < runner->delayed_work_timer_offset ||
            !guest_span_ok(guest, timer - runner->delayed_work_timer_offset,
                           runner->delayed_work_size, 1) ||
            flags != 0x00200000U || callback > UINT32_MAX ||
            !linux_guest_has_hostcall(
                guest, DRIVER_COMPAT_LINUX_SHIM_DELAYED_WORK_TIMER_FN) ||
            callback < guest->hostcall_thunk_start ||
            (callback - guest->hostcall_thunk_start) %
                DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE != 0U)
            return -1;
        uint32_t thunk_index = (uint32_t)(callback -
            guest->hostcall_thunk_start) / DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        if (thunk_index >= guest->hostcall_count ||
            guest->hostcall_ids[thunk_index] !=
                DRIVER_COMPAT_LINUX_SHIM_DELAYED_WORK_TIMER_FN)
            return -1;
    } else if (timer & 7U) return -1;
    if (linux_delayed_work_runtime_init(runner, guest) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, timer, zero, runner->timer_list_size) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, timer + runner->timer_list_function_offset,
            &callback, sizeof(callback)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, timer + runner->timer_list_flags_offset,
            &flags, sizeof(uint32_t)) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

/* Linux mod_timer() uses an absolute jiffies deadline and returns whether
 * the timer was already pending. A running callback may rearm itself. */
static int shim_mod_timer(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    uint64_t timer = guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint64_t expires = guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : 0U;
    uint64_t callback, now, delta, scaled, ticks;
    uint32_t index;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        linux_timer_read_callback(runner, guest, timer, &callback) != 0 ||
        linux_delayed_work_runtime_init(runner, guest) != 0)
        return -1;
    now = linux_timer_read_ticks();
    /* Linux time comparisons use signed differences across jiffies wrap. */
    delta = expires - linux_target_jiffies_from_os_ticks(runner, now);
    if ((int64_t)delta <= 0) delta = 0U;
    if (delta > UINT64_MAX / KERNEL_CLOCK_TICK_HZ) return -1;
    scaled = delta * KERNEL_CLOCK_TICK_HZ;
    ticks = scaled / runner->kernel_hz + ((scaled % runner->kernel_hz) != 0U);
    if (now > UINT64_MAX - ticks) return -1;
    index = linux_timer_find(runner, timer);
    if (index != UINT32_MAX) {
        driver_compat_linux_timer_t *item = &runner->timers[index];
        if (!linux_generation_owned(item->owner_generation, guest) ||
            item->callback_entry != callback ||
            (item->state != DRIVER_COMPAT_LINUX_TIMER_PENDING &&
             item->state != DRIVER_COMPAT_LINUX_TIMER_RUNNING) ||
            item->rearmed > 1U)
            return -1;
        *return_value = item->state == DRIVER_COMPAT_LINUX_TIMER_PENDING ||
                        item->rearmed;
    } else {
        for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TIMER_MAX; ++i)
            if (!runner->timers[i].state) { index = i; break; }
        if (index == UINT32_MAX) return -1;
        *return_value = 0U;
    }
    if (!*return_value &&
        linux_timer_list_insert(runner, guest,
            timer + runner->timer_list_entry_offset) != 0)
        return -1;
    if (linux_guest_write_u64(
            guest, timer + runner->timer_list_expires_offset, expires) != 0)
        return -1;
    driver_compat_linux_timer_t *item = &runner->timers[index];
    if (!item->state) {
        *item = (driver_compat_linux_timer_t){
            .owner_generation = guest->image_generation,
            .address = timer, .callback_entry = (uint32_t)callback,
            .state = DRIVER_COMPAT_LINUX_TIMER_PENDING,
        };
    } else if (item->state == DRIVER_COMPAT_LINUX_TIMER_RUNNING) {
        item->rearmed = 1U;
    }
    item->deadline_ticks = now + ticks;
    return 0;
}

static int shim_timer_delete_sync(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t timer = guest ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    uint64_t callback;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->delayed_work_runtime_active ||
        !linux_generation_owned(runner->timer_runtime_owner_generation, guest) ||
        linux_timer_read_callback(runner, guest, timer, &callback) != 0)
        return -1;
    uint32_t index = linux_timer_find(runner, timer);
    *return_value = 0U;
    if (index == UINT32_MAX) return 0;
    driver_compat_linux_timer_t *item = &runner->timers[index];
    /* A synchronous wait cannot complete from inside the serialized callback. */
    if (!linux_generation_owned(item->owner_generation, guest) ||
        item->state != DRIVER_COMPAT_LINUX_TIMER_PENDING ||
        item->callback_entry != callback || item->rearmed ||
        linux_timer_list_remove(runner, guest,
            timer + runner->timer_list_entry_offset) != 0)
        return -1;
    *item = (driver_compat_linux_timer_t){0};
    *return_value = 1U;
    return 0;
}

static int linux_delayed_work_queue_common(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, int64_t cpu, uint64_t queue_handle,
    uint64_t delayed_work, uint64_t delay, int modify,
    uint64_t *return_value) {
    uint64_t work, timer, callback, timer_callback;
    uint32_t timer_flags;
    uint64_t now, delta, deadline;
    uint64_t wq_offset, cpu_offset, expires_offset, function_offset;
    uint32_t queue_index;
    if (!runner || !guest || !return_value ||
        !linux_delayed_work_profile_valid(runner) ||
        !runner->delayed_work_runtime_active ||
        !linux_generation_owned(runner->timer_runtime_owner_generation, guest) ||
        (cpu != 0 && cpu != (int64_t)runner->workqueue_nr_cpus) ||
        linux_workqueue_lookup(runner, guest, queue_handle, &queue_index) != 0 ||
        !guest_span_ok(guest, delayed_work, runner->delayed_work_size, 1) ||
        delayed_work > UINT64_MAX - runner->delayed_work_work_offset)
        return -1;
    work = delayed_work + runner->delayed_work_work_offset;
    if (work > UINT64_MAX - runner->work_struct_size ||
        runner->delayed_work_timer_offset > UINT64_MAX - delayed_work)
        return -1;
    timer = delayed_work + runner->delayed_work_timer_offset;
    if (runner->delayed_work_wq_offset > UINT64_MAX - delayed_work ||
        runner->delayed_work_cpu_offset > UINT64_MAX - delayed_work ||
        runner->timer_list_expires_offset > UINT64_MAX - timer ||
        runner->timer_list_function_offset > UINT64_MAX - timer)
        return -1;
    wq_offset = delayed_work + runner->delayed_work_wq_offset;
    cpu_offset = delayed_work + runner->delayed_work_cpu_offset;
    expires_offset = timer + runner->timer_list_expires_offset;
    function_offset = timer + runner->timer_list_function_offset;
    if (driver_compat_x64_guest_copy_from(
            guest, work + runner->work_struct_func_offset,
            &callback, sizeof(callback)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, function_offset, &timer_callback,
            sizeof(timer_callback)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, timer + runner->timer_list_flags_offset,
            &timer_flags, sizeof(uint32_t)) != 0 ||
        callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(guest, (uint32_t)callback) ||
        (guest->hostcall_count && callback >= guest->hostcall_thunk_start) ||
        timer_callback < guest->hostcall_thunk_start ||
        timer_callback > UINT32_MAX ||
        (timer_callback - guest->hostcall_thunk_start) %
            DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE != 0U ||
        timer_flags != 0x00200000U ||
        guest->hostcall_count == 0U)
        return -1;
    uint32_t callback_thunk = (uint32_t)(timer_callback -
        guest->hostcall_thunk_start) / DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    if (callback_thunk >= guest->hostcall_count ||
        guest->hostcall_ids[callback_thunk] !=
            DRIVER_COMPAT_LINUX_SHIM_DELAYED_WORK_TIMER_FN)
        return -1;
    uint32_t item_index = linux_work_item_find(runner, work);
    if (item_index != UINT32_MAX) {
        driver_compat_linux_work_item_t *item =
            &runner->work_items[item_index];
        if (!linux_generation_owned(item->owner_generation, guest))
            return -1;
        if (modify && item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED) {
            if (delay == 0U) {
                if (linux_delayed_timer_list_remove(
                        runner, guest, delayed_work) != 0 ||
                    runner->delayed_work_count == 0U)
                    return -1;
                item->state = DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING;
                item->deadline_ticks = 0U;
                item->delayed = 0U;
                runner->delayed_work_count--;
                *return_value = 1U;
                return 0;
            }
            now = syscall1(SYS_CLOCK_TICKS, 0U);
            if (delay > UINT64_MAX / KERNEL_CLOCK_TICK_HZ) return -1;
            uint64_t scaled = delay * KERNEL_CLOCK_TICK_HZ;
            delta = scaled / runner->kernel_hz +
                ((scaled % runner->kernel_hz) != 0U);
            if (!delta) delta = 1U;
            if (now > UINT64_MAX - delta ||
                runner->work_sequence_next == UINT64_MAX ||
                linux_delayed_timer_list_remove(
                    runner, guest, delayed_work) != 0)
                return -1;
            deadline = now + delta;
            item->deadline_ticks = deadline;
            item->sequence = runner->work_sequence_next++;
            item->queue_index = queue_index;
            uint64_t expires =
                linux_target_jiffies_from_os_ticks(runner, now) + delay;
            if (driver_compat_x64_guest_copy_to(
                    guest, wq_offset, &queue_handle,
                    sizeof(queue_handle)) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, cpu_offset, &cpu, sizeof(uint32_t)) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, expires_offset, &expires, sizeof(expires)) != 0 ||
                linux_delayed_timer_list_insert(
                    runner, guest, delayed_work) != 0)
                return -1;
            *return_value = 1U;
            return 0;
        }
        *return_value = 0U;
        return 0;
    }
    if (modify) *return_value = 0U;
    else *return_value = 0U;
    if (delay == 0U) {
        driver_compat_x64_instance_t *mutable_guest = guest;
        uint64_t saved_rdi = mutable_guest->gpr[DRIVER_COMPAT_X64_RDI];
        uint64_t saved_rsi = mutable_guest->gpr[DRIVER_COMPAT_X64_RSI];
        uint64_t saved_rdx = mutable_guest->gpr[DRIVER_COMPAT_X64_RDX];
        mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = (uint64_t)cpu;
        mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = queue_handle;
        mutable_guest->gpr[DRIVER_COMPAT_X64_RDX] = work;
        int result = shim_queue_work_on(
            runner, DRIVER_COMPAT_LINUX_SHIM_QUEUE_WORK_ON,
            mutable_guest, return_value);
        mutable_guest->gpr[DRIVER_COMPAT_X64_RDI] = saved_rdi;
        mutable_guest->gpr[DRIVER_COMPAT_X64_RSI] = saved_rsi;
        mutable_guest->gpr[DRIVER_COMPAT_X64_RDX] = saved_rdx;
        if (modify && result == 0) *return_value = 0U;
        return result;
    }
    if (runner->delayed_work_count >= DRIVER_COMPAT_LINUX_WORK_ITEM_MAX ||
        runner->work_sequence_next == UINT64_MAX)
        return -1;
    item_index = UINT32_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i)
        if (runner->work_items[i].state ==
            DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE) {
            item_index = i;
            break;
        }
    if (item_index == UINT32_MAX || runner->work_sequence_next == UINT64_MAX)
        return -1;
    now = syscall1(SYS_CLOCK_TICKS, 0U);
    /* Convert the target's 1000 Hz jiffies to this kernel's monotonic ticks
     * with ceiling division, so a timer is never delivered early. */
    if (delay > UINT64_MAX / KERNEL_CLOCK_TICK_HZ) return -1;
    uint64_t scaled = delay * KERNEL_CLOCK_TICK_HZ;
    delta = scaled / runner->kernel_hz +
        ((scaled % runner->kernel_hz) != 0U);
    if (!delta) delta = 1U;
    if (now > UINT64_MAX - delta) return -1;
    deadline = now + delta;
    if (linux_work_struct_pending_update(
            runner, guest, work, 0U, 1U) != 0)
        return -1;
    runner->work_items[item_index] = (driver_compat_linux_work_item_t){
        .owner_generation = guest->image_generation,
        .guest_work_address = work,
        .sequence = runner->work_sequence_next++,
        .deadline_ticks = deadline,
        .delayed_work_address = delayed_work,
        .callback_entry = (uint32_t)callback,
        .queue_index = queue_index,
        .state = DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED,
        .delayed = 1U,
    };
    runner->delayed_work_count++;
    uint64_t wq_value = queue_handle;
    uint32_t cpu_value = (uint32_t)cpu;
    uint64_t expires =
        linux_target_jiffies_from_os_ticks(runner, now) + delay;
    if (driver_compat_x64_guest_copy_to(
            guest, wq_offset, &wq_value, sizeof(wq_value)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, cpu_offset, &cpu_value, sizeof(cpu_value)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, expires_offset, &expires, sizeof(expires)) != 0 ||
        linux_delayed_timer_list_insert(
            runner, guest, delayed_work) != 0) {
        (void)linux_work_struct_pending_update(
            runner, guest, work, 1U, 0U);
        runner->work_items[item_index] =
            (driver_compat_linux_work_item_t){0};
        runner->delayed_work_count--;
        return -1;
    }
    *return_value = modify ? 0U : 1U;
    return 0;
}

static int shim_queue_delayed_work_on(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    (void)shim_id;
    if (!guest) return -1;
    return linux_delayed_work_queue_common(
        runner, guest, (int64_t)guest->gpr[DRIVER_COMPAT_X64_RDI],
        guest->gpr[DRIVER_COMPAT_X64_RSI],
        guest->gpr[DRIVER_COMPAT_X64_RDX],
        guest->gpr[DRIVER_COMPAT_X64_RCX], 0, return_value);
}

static int shim_mod_delayed_work_on(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest_const, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest_const;
    (void)shim_id;
    if (!guest) return -1;
    return linux_delayed_work_queue_common(
        runner, guest, (int64_t)guest->gpr[DRIVER_COMPAT_X64_RDI],
        guest->gpr[DRIVER_COMPAT_X64_RSI],
        guest->gpr[DRIVER_COMPAT_X64_RDX],
        guest->gpr[DRIVER_COMPAT_X64_RCX], 1, return_value);
}

static int shim_cancel_delayed_work_sync(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest,
    uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    (void)shim_id;
    uint64_t delayed_work = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDI] : 0U;
    if (!runner || !guest || !return_value ||
        !linux_delayed_work_profile_valid(runner) ||
        !guest_span_ok(guest, delayed_work, runner->delayed_work_size, 1))
        return -1;
    uint64_t work = delayed_work + runner->delayed_work_work_offset;
    uint32_t index = linux_work_item_find(runner, work);
    if (index == UINT32_MAX) {
        *return_value = 0U;
        return 0;
    }
    driver_compat_linux_work_item_t *item = &runner->work_items[index];
    if (!linux_generation_owned(item->owner_generation, guest) ||
        !runner->delayed_work_runtime_active ||
        !linux_generation_owned(runner->timer_runtime_owner_generation, guest))
        return -1;
    if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED &&
        item->delayed_work_address == delayed_work) {
        if (linux_delayed_timer_list_remove(
                runner, guest, delayed_work) != 0 ||
            linux_work_struct_pending_update(
                runner, guest, work, 1U, 0U) != 0 ||
            runner->delayed_work_count == 0U)
            return -1;
        runner->delayed_work_count--;
        *item = (driver_compat_linux_work_item_t){0};
        *return_value = 1U;
        return 0;
    }
    if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING)
        return shim_cancel_work_sync(
            context, DRIVER_COMPAT_LINUX_SHIM_CANCEL_WORK_SYNC,
            guest, return_value);
    return -1; /* Cannot synchronously cancel the active serialized callback. */
}

static int shim_delayed_work_timer_fn(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    (void)guest;
    (void)return_value;
    /* Linux invokes this callback from its timer core. The isolated runner's
     * timer service performs that exact transition at the pinned deadline. A
     * module cannot invoke the core callback directly. */
    return -1;
}

int driver_compat_linux_shim_service_timers(
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest) {
    return driver_compat_linux_shim_service_timers_at(
        binding, guest, syscall1(SYS_CLOCK_TICKS, 0U));
}

int driver_compat_linux_shim_service_timers_at(
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t now) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(
        binding ? binding->driver_context : 0);
    if (!runner || !guest || !binding_valid(binding))
        return -1;
    if (!runner->delayed_work_runtime_active) return 0;
    if (!linux_delayed_work_profile_valid(runner) ||
        !linux_generation_owned(runner->timer_runtime_owner_generation, guest))
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i) {
        driver_compat_linux_work_item_t *item = &runner->work_items[i];
        if (item->state != DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED) continue;
        if (!linux_generation_owned(item->owner_generation, guest) ||
            !item->delayed || !item->delayed_work_address ||
            item->deadline_ticks == 0U || item->sequence == 0U)
            return -1;
        if (now < item->deadline_ticks) continue;
        if (linux_delayed_timer_list_remove(
                runner, guest, item->delayed_work_address) != 0 ||
            runner->delayed_work_count == 0U)
            return -1;
        runner->delayed_work_count--;
        item->state = DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING;
        item->deadline_ticks = 0U;
        item->delayed = 0U;
    }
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

    if (!runner || !guest || !guest->image_generation || !return_value ||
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
        .owner_generation = guest->image_generation,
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
        (queue_index = linux_workqueue_find(runner, handle)) == UINT32_MAX ||
        !linux_generation_owned(
            runner->workqueues[queue_index].owner_generation, guest))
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
        linux_workqueue_lookup(runner, guest, handle, &queue_index) != 0 ||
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
        if (!linux_generation_owned(item->owner_generation, guest))
            return -1;
        if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING) {
            if (linux_work_struct_pending_update(
                    runner, guest, work_address, 1U, 1U) != 0)
                return -1;
            *return_value = 0;
            return 0;
        }
        if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED) {
            if (linux_work_struct_pending_update(
                    runner, guest, work_address, 1U, 1U) != 0)
                return -1;
            *return_value = 0U;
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
        .owner_generation = guest->image_generation,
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
    if (!linux_generation_owned(item->owner_generation, guest))
        return -1;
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
    if (!linux_generation_owned(item->owner_generation, guest))
        return -1;
    if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING) {
        if (item->rerun || !pending) return -1;
        *return_value = LINUX_WORK_BUSY_PENDING;
        return 0;
    }
    if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED) {
        if (!pending || !item->delayed || !item->deadline_ticks)
            return -1;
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
        runner->active_work_address || runner->active_work_generation ||
        !(binding = runner->active_binding) ||
        !binding_valid(binding) || binding->driver_context != context ||
        linux_workqueue_lookup(runner, guest, handle, &queue_index) != 0)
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
            if (item->state > DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED ||
                item->rerun > 1U)
                goto done;
            if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE) {
                if (item->owner_generation || item->guest_work_address || item->sequence ||
                    item->callback_entry || item->queue_index ||
                    item->rerun || item->rerun_callback_entry ||
                    item->rerun_queue_index)
                    goto done;
                continue;
            }
            if (!item->owner_generation) goto done;
            if (!linux_generation_owned(item->owner_generation, guest))
                continue;
            /* Guest code offset zero can be a valid function address.  The
             * item state, queue ownership, and the verified function pointer
             * read before invocation establish liveness, not callback_entry. */
            if (!item->guest_work_address || !item->sequence ||
                !linux_workqueue_index_owned(runner, guest, item->queue_index) ||
                (item->rerun &&
                 !linux_workqueue_index_owned(
                     runner, guest, item->rerun_queue_index)))
                goto done;
            if (item->state == DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED) {
                if (!item->delayed || !item->delayed_work_address ||
                    !item->deadline_ticks || item->rerun)
                    goto done;
                continue; /* flush_workqueue does not wait for timers. */
            }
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
        runner->active_work_generation = guest->image_generation;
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
/* The pinned legacy e1000 module contains the ICH8 configuration-RAM path
 * which calls ioread16_rep/iowrite16_rep on PAGE_OFFSET + 0x60000 + offset.
 * That address is not the leased PCI BAR and this runner has no capability
 * for the legacy configuration aperture. Resolve the static imports so the
 * unrelated 8086:100e path can proceed, but fault closed if either unsupported
 * operation is actually invoked. These void APIs cannot report an errno. */
static int shim_unleased_eeprom_rep_io_denied(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    (void)guest;
    (void)return_value;
    return -1;
}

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

/* pci_ioremap_bar() maps the entire memory BAR, returning NULL when the BAR
 * is absent, is an I/O-port BAR, or is not fully covered by one MMIO grant.
 * Reuse the capability-scoped mapper so this API cannot widen the manifest
 * grant or silently truncate the mapping. */
static int shim_pci_ioremap_bar(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pci_iomap_common(
        context, guest,
        guest ? guest->gpr[DRIVER_COMPAT_X64_RSI] : UINT64_MAX,
        0U, 0U, 0, return_value);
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
#define LINUX_PCI_COMMAND_INTX_DISABLE (1U << 10)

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
        int has_memory_bar = 0;
        int has_io_bar = 0;
        for (uint32_t i = 0; i < 6U; ++i) {
            if (!(device_info.bars[i].flags & KERNEL_DEVICE_BAR_PRESENT))
                continue;
            if (device_info.bars[i].flags & KERNEL_DEVICE_BAR_IO)
                has_io_bar = 1;
            else
                has_memory_bar = 1;
        }
        /* A full Linux pci_enable_device() enables I/O and memory decode.
         * This runner has no port-I/O capability grant, so it cannot enable
         * I/O decode. Drivers that also expose at least one memory BAR (for
         * example the Intel e1000, which has an MMIO BAR0 plus a legacy I/O
         * BAR1) can proceed on the memory path; the I/O BAR stays disabled
         * and any actual port-I/O instruction still fails closed through the
         * Ring 3 TSS bitmap. A device with only I/O BARs cannot be enabled
         * here and keeps the explicit -EOPNOTSUPP result. */
        if (has_io_bar && !has_memory_bar) {
            *return_value = (uint64_t)(int64_t)-95; /* -EOPNOTSUPP */
            return 0;
        }
    }
    if (!runner->pci_enable_references) {
        /* Firmware commonly leaves PCI_COMMAND_INTX_DISABLE set after
         * assigning the BARs. Linux pci_enable_device() replaces that
         * firmware resource state; the guest driver will not see any INTx
         * until the command register's interrupt-disable bit is cleared. */
        if (driver_pci_command_update(
                runner->mmio_device_cap_handle,
                LINUX_PCI_COMMAND_MEMORY_ENABLE,
                LINUX_PCI_COMMAND_INTX_DISABLE) != 0) {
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

/* PCI Express capability registers depend on the port type and version.
 * Return 1 for an implemented register, 2 for the hardwired slot-presence
 * bit, and 0 for a register that reads as zero. */
static int linux_pcie_register_action(uint16_t flags, int32_t pos) {
    uint32_t type = (flags >> 4) & 0xFU;
    int link = type == 0U || type == 1U || type == 4U || type == 5U ||
               type == 6U || type == 7U || type == 8U;
    int downstream = type == 4U || type == 6U || type == 8U;
    switch (pos) {
    case 0x02: case 0x04: case 0x08: case 0x0a:
        return 1;
    case 0x0c: case 0x10: case 0x12:
        return link;
    case 0x14: case 0x18: case 0x1a:
        if (downstream && (flags & 0x100U)) return 1;
        return downstream && pos == 0x1a ? 2 : 0;
    case 0x1c: case 0x1e: case 0x20:
        return type == 4U || type == 10U;
    case 0x24: case 0x28:
        return (flags & 0xFU) > 1U;
    case 0x2c: case 0x30: case 0x32:
        return link && (flags & 0xFU) > 1U;
    default:
        return 0;
    }
}

typedef int (*linux_pcie_config_read_fn)(uint64_t, uint16_t, uint8_t, uint32_t *);

static uint32_t linux_pcie_read_register(
    uint64_t device, uint8_t cap, uint16_t flags, int32_t pos, uint8_t width,
    linux_pcie_config_read_fn read_config, uint32_t *value) {
    *value = 0U;
    if (pos & (int32_t)(width / 8U - 1U))
        return LINUX_PCIBIOS_BAD_REGISTER_NUMBER;
    int action = linux_pcie_register_action(flags, pos);
    if (action == 2) {
        *value = 0x40U;
    } else if (action == 1) {
        uint32_t data = 0U;
        if (pos < 0 || (uint32_t)cap + (uint32_t)pos + width / 8U > 0x100U ||
            read_config(device, (uint16_t)(cap + pos), width, &data) != 0)
            return LINUX_PCIBIOS_DEVICE_NOT_FOUND;
        *value = data;
    }
    return 0U;
}

static int shim_pcie_capability_read(
    void *context, const driver_compat_x64_instance_t *guest,
    uint8_t width, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev, output;
    int32_t pos;
    uint32_t value = 0U, flags = 0U;
    uint8_t cap = 0U;
    if (!runner || !guest || !return_value) return -1;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    pos = (int32_t)guest->gpr[DRIVER_COMPAT_X64_RSI];
    output = guest->gpr[DRIVER_COMPAT_X64_RDX];
    *return_value = LINUX_PCIBIOS_DEVICE_NOT_FOUND;
    if (!output || !guest_span_ok(guest, output, width / 8U, 1)) {
        *return_value = LINUX_PCIBIOS_BAD_REGISTER_NUMBER;
        return 0;
    }
    if (driver_compat_x64_guest_copy_to(guest, output, &value, width / 8U) != 0)
        return -1;
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev) ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;
    if (pos & (int32_t)(width / 8U - 1U)) {
        *return_value = LINUX_PCIBIOS_BAD_REGISTER_NUMBER;
        return 0;
    }
    int found = driver_pci_find_capability(runner->mmio_device_cap_handle,
                                           0x10U, &cap);
    if (found < 0) return 0;
    if (found == 0) {
        if (driver_pci_config_read(runner->mmio_device_cap_handle,
                (uint16_t)(cap + 2U), 16U, &flags) != 0)
            return 0;
        *return_value = linux_pcie_read_register(runner->mmio_device_cap_handle,
            cap, (uint16_t)flags, pos, width, driver_pci_config_read, &value);
        if (*return_value != 0U) return 0;
    }
    *return_value = 0U;
    return driver_compat_x64_guest_copy_to(guest, output, &value, width / 8U);
}

static int shim_pcie_capability_read_word(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pcie_capability_read(context, guest, 16U, return_value);
}

static int shim_pcie_capability_read_dword(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)shim_id;
    return shim_pcie_capability_read(context, guest, 32U, return_value);
}

static int shim_pci_set_mwi(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev))
        return -1;
    int rc = driver_pci_mwi_update(runner->mmio_device_cap_handle, 1);
    *return_value = (uint64_t)(int64_t)rc;
    return 0;
}

static int shim_pci_clear_mwi(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = 0U;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev) ||
        driver_pci_mwi_update(runner->mmio_device_cap_handle, 0) != 0)
        return -1;
    return 0;
}

static int shim_pci_pcix_mmrbc(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev;
    uint32_t requested_bytes;
    (void)shim_id;
    if (!runner || !guest || !return_value) return -1;
    *return_value = (uint64_t)(int64_t)-19; /* -ENODEV */
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!linux_pci_device_pointer_valid(runner, guest, pdev) ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        (runner->pci_guest_device && runner->pci_guest_device != pdev) ||
        (runner->pci_resource_guest_device &&
         runner->pci_resource_guest_device != pdev))
        return -1;
    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_PCIX_SET_MMRBC &&
        guest->gpr[DRIVER_COMPAT_X64_RSI] > UINT32_MAX) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    requested_bytes = shim_id == DRIVER_COMPAT_LINUX_SHIM_PCIX_SET_MMRBC
        ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RSI] : 0U;
    *return_value = (uint64_t)(int64_t)driver_pci_pcix_mmrbc(
        runner->mmio_device_cap_handle, requested_bytes);
    return 0;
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
    /* I/O BARs are claimable for Linux resource bookkeeping; actual port
     * access is governed by the manifest-derived Ring 3 TSS bitmap. */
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

static int linux_dma_allocation_owned_by(
    const driver_compat_linux_dma_allocation_t *allocation,
    const driver_compat_x64_instance_t *guest) {
    return allocation && guest && guest->image_generation &&
           allocation->owner_generation == guest->image_generation;
}

static driver_compat_linux_dma_allocation_t *linux_dma_allocation_find(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t guest_base) {
    if (!runner || !guest || !guest_base) return NULL;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        if (allocation->active && allocation->guest_base == guest_base &&
            linux_dma_allocation_owned_by(allocation, guest))
            return allocation;
    }
    return NULL;
}

static driver_compat_linux_dma_allocation_t *linux_dma_allocation_find_iova(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t iova) {
    if (!runner || !guest || !iova || iova == UINT64_MAX) return NULL;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        if (allocation->active && allocation->iova == iova &&
            linux_dma_allocation_owned_by(allocation, guest))
            return allocation;
    }
    return NULL;
}

static driver_compat_linux_dma_allocation_t *
linux_dma_allocation_find_iova_range(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t iova,
    uint64_t length, uint64_t *offset_out) {
    if (!runner || !guest || !iova || iova == UINT64_MAX || !offset_out)
        return NULL;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        uint64_t offset;
        if (!allocation->active || !linux_dma_allocation_owned_by(allocation, guest) ||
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
    if (!runner || !runner->virtual_irq_enabled)
        return 0;
    /* Process-context callbacks such as ndo_open may allocate DMA. Atomic
     * IRQ callbacks run with virtual interrupts disabled, and any held guest
     * mutex/spinlock/rwlock still fails the checks below. */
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

#define LINUX_DMA_TX_POOL_HOST_BASE UINT64_C(0x400000000)

static int linux_dma_tx_pool_alloc(
    driver_compat_linux_runner_context_t *runner, uint64_t pages,
    uint32_t *start_page_out) {
    driver_compat_linux_dma_tx_pool_t *pool;
    if (!runner || !start_page_out || !pages ||
        pages > DRIVER_COMPAT_LINUX_DMA_TX_POOL_MAX_PAGES)
        return -1;
    pool = &runner->dma_tx_pool;
    if (!pool->pages || pages > pool->pages) return -1;
    for (uint32_t start = 0; start + pages <= pool->pages; ++start) {
        uint64_t bits = pages == 64U
            ? UINT64_MAX
            : ((UINT64_C(1) << pages) - 1U) << start;
        if (!(pool->used_mask & bits)) {
            pool->used_mask |= bits;
            *start_page_out = start;
            return 0;
        }
    }
    return -1;
}

static int linux_dma_tx_pool_release(
    driver_compat_linux_runner_context_t *runner, uint64_t host_base,
    uint64_t iova, uint64_t pages) {
    driver_compat_linux_dma_tx_pool_t *pool;
    uint64_t host_delta, iova_delta, bits;
    if (!runner || !pages || pages > DRIVER_COMPAT_LINUX_DMA_TX_POOL_MAX_PAGES)
        return -1;
    pool = &runner->dma_tx_pool;
    if (!pool->pages || pages > pool->pages) return -1;
    if (host_base < pool->host_base || iova < pool->iova) return -1;
    host_delta = host_base - pool->host_base;
    iova_delta = iova - pool->iova;
    if ((host_delta & 4095U) || (iova_delta & 4095U) ||
        host_delta != iova_delta)
        return -1;
    uint64_t start = host_delta / 4096U;
    if (start >= pool->pages || pages > pool->pages - start) return -1;
    bits = pages == 64U
        ? UINT64_MAX
        : ((UINT64_C(1) << pages) - 1U) << start;
    if ((pool->used_mask & bits) != bits) return -1;
    pool->used_mask &= ~bits;
    return 0;
}

static int linux_dma_tx_pool_destroy(
    driver_compat_linux_runner_context_t *runner) {
    driver_compat_linux_dma_tx_pool_t *pool;
    driver_dma_buffer_t buffer;
    if (!runner) return -1;
    pool = &runner->dma_tx_pool;
    if (!pool->pages) return 0;
    if (pool->used_mask) return -1;
    buffer = (driver_dma_buffer_t){
        .object_cap = pool->object_cap,
        .device_cap = runner->dma_device_cap_handle,
        .virtual_base = pool->host_base,
        .iova = pool->iova,
        .pages = pool->pages,
        .alignment_pages = 1U,
        .dma_offset_pages = 0U,
        .dma_pages = pool->pages,
        .cpu_map_flags = MEMOBJ_MAP_WRITE,
        .cpu_mapped = pool->cpu_mapped,
        .dma_mapped = pool->dma_mapped,
    };
    if (driver_dma_buffer_destroy(runner->dma_device_cap_handle,
                                  &buffer) != 0)
        return -1;
    *pool = (driver_compat_linux_dma_tx_pool_t){0};
    return 0;
}

int driver_compat_linux_shim_dma_tx_pool_init(
    driver_compat_linux_runner_context_t *runner, uint32_t pages) {
    driver_dma_buffer_t buffer = DRIVER_DMA_BUFFER_INITIALIZER;
    driver_compat_linux_runner_context_t *validated;
    if (!runner || !pages ||
        pages > DRIVER_COMPAT_LINUX_DMA_TX_POOL_MAX_PAGES)
        return -1;
    validated = runner_context_from(runner);
    if (!validated || !linux_dma_profile_valid(validated) ||
        validated->dma_tx_pool.pages)
        return -1;
    if (driver_dma_buffer_create_direction_ex(
            validated->dma_broker_cap_handle,
            validated->dma_device_cap_handle,
            LINUX_DMA_TX_POOL_HOST_BASE, pages, 1U, 0U, pages,
            MEMOBJ_MAP_WRITE, DRIVER_DMA_BIDIRECTIONAL,
            (uint8_t)validated->dma_streaming_address_bits, &buffer) != 0) {
        if (buffer.object_cap != UINT64_MAX)
            (void)driver_dma_buffer_destroy(
                validated->dma_device_cap_handle, &buffer);
        return -1;
    }
    validated->dma_tx_pool = (driver_compat_linux_dma_tx_pool_t){
        .object_cap = buffer.object_cap,
        .host_base = buffer.virtual_base,
        .iova = buffer.iova,
        .used_mask = 0U,
        .pages = (uint32_t)buffer.pages,
        .cpu_mapped = buffer.cpu_mapped,
        .dma_mapped = buffer.dma_mapped,
    };
    return 0;
}

/* SYS_DMA_UNMAP stops PCI bus mastering before invalidating the IOMMU.
 * Re-enable it for the remaining mappings only after the unmap completes. */
static int linux_dma_resume_after_unmap(
    driver_compat_linux_runner_context_t *runner, int was_enabled) {
    if (!was_enabled) return 0;
    runner->dma_bus_master_enabled = 0U;
    if (!runner->dma_bus_master_requested || !runner->dma_active_count) return 0;
    if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          runner->dma_device_cap_handle, 1U) != 0)
        return -1;
    runner->dma_bus_master_enabled = 1U;
    return 0;
}

static int linux_dma_record_release(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest,
    driver_compat_linux_dma_allocation_t *allocation) {
    driver_dma_buffer_t buffer;
    if (!runner || !guest || !allocation || !allocation->active ||
        !linux_dma_allocation_owned_by(allocation, guest))
        return -1;
    if (allocation->pooled) {
        if (allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING ||
            allocation->direction != LINUX_DMA_TO_DEVICE ||
            allocation->object_cap != 0U || allocation->cpu_mapped ||
            allocation->dma_mapped || allocation->region_installed ||
            !allocation->pages || !allocation->requested_size ||
            !allocation->guest_buffer ||
            allocation->ownership_state != LINUX_DMA_OWNER_DEVICE ||
            allocation->pages > DRIVER_COMPAT_LINUX_DMA_MAX_PAGES ||
            linux_dma_tx_pool_release(
                runner, allocation->host_base, allocation->iova,
                allocation->pages) != 0)
            return -1;
        if (!runner->dma_active_count) return -1;
        runner->dma_active_count--;
        *allocation = (driver_compat_linux_dma_allocation_t){0};
        return 0;
    }
    if (allocation->object_cap == UINT64_MAX || !allocation->pages ||
        (allocation->mapping_kind != LINUX_DMA_MAPPING_COHERENT &&
         allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING) ||
        allocation->pages > DRIVER_COMPAT_LINUX_DMA_MAX_PAGES ||
        allocation->cpu_mapped > 1U || allocation->dma_mapped > 1U ||
        allocation->region_installed > 1U ||
        (allocation->mapping_kind == LINUX_DMA_MAPPING_COHERENT &&
         allocation->ownership_state != LINUX_DMA_OWNER_COHERENT) ||
        (allocation->mapping_kind == LINUX_DMA_MAPPING_STREAMING &&
         allocation->ownership_state != LINUX_DMA_OWNER_DEVICE &&
         allocation->ownership_state != LINUX_DMA_OWNER_CPU))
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
    int resume_master = runner->dma_bus_master_enabled && allocation->dma_mapped;
    if (resume_master) runner->dma_bus_master_enabled = 0U;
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
    return linux_dma_resume_after_unmap(runner, resume_master);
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
    if (!guest->image_generation || attributes != 0 || !linux_dma_profile_valid(runner) ||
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
            buffer.iova,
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
        .owner_generation = guest->image_generation,
        .guest_base = guest_base,
        .host_base = host_base,
        .iova = buffer.iova,
        .requested_size = requested_size,
        .pages = pages,
        .mapping_kind = LINUX_DMA_MAPPING_COHERENT,
        .ownership_state = LINUX_DMA_OWNER_COHERENT,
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
        !(allocation = linux_dma_allocation_find(runner, guest, guest_base)) ||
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
    uint32_t linux_direction, slot, page_frag_slot = UINT32_MAX;
    driver_dma_direction_t direction;

    if (!runner || !guest || !return_value) return -1;
    *return_value = UINT64_MAX;
    if (!guest->image_generation || !linux_dma_profile_valid(runner) ||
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
    /* Bind only the measured e1000 RX fragment tuple to this DMA lease. */
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        const driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (frag->active != 1U || frag->base_address > UINT64_MAX - 64U ||
            frag->base_address + 64U != guest_buffer)
            continue;
        if (!linux_page_frag_profile_valid(runner) ||
            !linux_page_frag_table_valid(runner) ||
            frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED ||
            requested_size != 1522U ||
            linux_direction != LINUX_DMA_FROM_DEVICE || attributes != 0U)
            return 0;
        page_frag_slot = i;
    }
    if ((linux_direction != LINUX_DMA_FROM_DEVICE &&
         !guest_span_ok(guest, guest_buffer, requested_size, 0)) ||
        (linux_direction != LINUX_DMA_TO_DEVICE &&
         !guest_span_ok(guest, guest_buffer, requested_size, 1)))
        return 0;

    pages = (requested_size + DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE - 1U) /
            DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    if (linux_direction == LINUX_DMA_TO_DEVICE &&
        runner->dma_tx_pool.pages != 0U &&
        pages <= runner->dma_tx_pool.pages) {
        uint32_t start_page = 0U;
        uint64_t pool_iova;
        for (slot = 0; slot < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++slot)
            if (!runner->dma_allocations[slot].active) break;
        if (slot == DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX) return 0;
        if (linux_dma_tx_pool_alloc(runner, pages, &start_page) != 0)
            return 0;
        host_base = runner->dma_tx_pool.host_base +
            (uint64_t)start_page * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
        pool_iova = runner->dma_tx_pool.iova +
            (uint64_t)start_page * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
        if (driver_compat_x64_guest_copy_from(
                guest, guest_buffer, (void *)(uintptr_t)host_base,
                (uint32_t)requested_size) != 0) {
            (void)linux_dma_tx_pool_release(
                runner, host_base, pool_iova, pages);
            return 0;
        }
        allocation = &runner->dma_allocations[slot];
        *allocation = (driver_compat_linux_dma_allocation_t){
            .owner_generation = guest->image_generation,
            .host_base = host_base,
            .iova = pool_iova,
            .requested_size = requested_size,
            .pages = pages,
            .guest_buffer = guest_buffer,
            .active = 1U,
            .mapping_kind = LINUX_DMA_MAPPING_STREAMING,
            .direction = linux_direction,
            .ownership_state = LINUX_DMA_OWNER_DEVICE,
            .pooled = 1U,
        };
        runner->dma_active_count++;
        if (enable_bus_master && runner->dma_bus_master_requested &&
            !runner->dma_bus_master_enabled) {
            if ((int64_t)syscall2(
                    SYS_DEVICE_BUS_MASTER,
                    runner->dma_device_cap_handle, 1U) != 0) {
                (void)linux_dma_record_release(runner, guest, allocation);
                return 0;
            }
            runner->dma_bus_master_enabled = 1U;
        }
                        *return_value = pool_iova;
        return 0;
    }
    for (slot = 0; slot < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++slot)
        if (!runner->dma_allocations[slot].active) break;
    if (slot == DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX) return 0;
    host_base = DRIVER_COMPAT_LINUX_DMA_HOST_BASE +
        (uint64_t)slot * DRIVER_COMPAT_LINUX_DMA_SLOT_STRIDE;

    int create_result = driver_dma_buffer_create_cpu_ex(
            runner->dma_broker_cap_handle,
            runner->dma_device_cap_handle, host_base, pages, 1U, 0, pages,
            MEMOBJ_MAP_WRITE, &buffer);
    if (create_result != 0) {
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
        .owner_generation = guest->image_generation,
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
        .ownership_state = LINUX_DMA_OWNER_DEVICE,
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
    if (page_frag_slot != UINT32_MAX) {
        if (driver_compat_linux_page_frag_dma_map(
                runner, runner->page_frags[page_frag_slot].base_address,
                buffer.iova, 64U, 1522U, LINUX_DMA_FROM_DEVICE, 0U) != 0) {
            if (linux_dma_record_release(runner, guest, allocation) != 0)
                return -1;
            return -1;
        }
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
    uint32_t page_frag_slot = UINT32_MAX;
    uint32_t page_allocation_slot = UINT32_MAX;
    int copy_back_failed = 0;
    int resume_master = 0;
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
        !(allocation = linux_dma_allocation_find_iova(runner, guest, iova)) ||
        allocation->mapping_kind != LINUX_DMA_MAPPING_STREAMING ||
        allocation->requested_size != requested_size ||
        direction_argument > LINUX_DMA_FROM_DEVICE ||
        allocation->direction != linux_direction)
        return -1;

    if (allocation->pooled) {
        if (allocation->direction != LINUX_DMA_TO_DEVICE ||
            attributes != 0U)
            return -1;
        int last_active = runner->dma_active_count == 1U;
        if (linux_dma_record_release(runner, guest, allocation) != 0)
            return -1;
        if (last_active && runner->dma_bus_master_enabled) {
            if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                                  runner->dma_device_cap_handle, 0U) != 0)
                return -1;
            runner->dma_bus_master_enabled = 0U;
        }
        return 0;
    }

    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX; ++i) {
        driver_compat_linux_page_allocation_t *page =
            &runner->page_allocations[i];
        if (page->active != 1U || page->dma_iova != iova) continue;
        if (page->dma_state != LINUX_PAGE_DMA_DEVICE ||
            page->dma_size != requested_size ||
            page->dma_direction != linux_direction ||
            page->dma_offset > page->size ||
            page->dma_size > page->size - page->dma_offset ||
            page->guest_address > UINT64_MAX - page->dma_offset ||
            allocation->guest_buffer != page->guest_address + page->dma_offset)
            return -1;
        page_allocation_slot = i;
    }

    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_FRAG_MAX; ++i) {
        driver_compat_linux_page_frag_t *frag = &runner->page_frags[i];
        if (frag->active != 1U || frag->dma_address != iova) continue;
        if (!linux_page_frag_table_valid(runner) ||
            (frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_DMA_DEVICE &&
             frag->state != DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA) ||
            allocation->guest_buffer != frag->base_address + 64U ||
            requested_size != 1522U ||
            linux_direction != LINUX_DMA_FROM_DEVICE || attributes != 0U)
            return -1;
        page_frag_slot = i;
    }

    if (runner->dma_active_count == 1U &&
        runner->dma_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              runner->dma_device_cap_handle, 0U) != 0)
            return -1;
        runner->dma_bus_master_enabled = 0U;
    }
    if (allocation->dma_mapped) {
        resume_master = runner->dma_bus_master_enabled;
        if (resume_master) runner->dma_bus_master_enabled = 0U;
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
        allocation->ownership_state == LINUX_DMA_OWNER_DEVICE &&
        driver_compat_x64_guest_copy_to(
            guest, allocation->guest_buffer,
            (const void *)(uintptr_t)allocation->host_base,
            (uint32_t)allocation->requested_size) != 0)
        copy_back_failed = 1;
    if (linux_dma_record_release(runner, guest, allocation) != 0) return -1;
    if (copy_back_failed) {
        if (page_frag_slot != UINT32_MAX)
            runner->page_frags[page_frag_slot].active = 2U;
        if (page_allocation_slot != UINT32_MAX)
            runner->page_allocations[page_allocation_slot].dma_state = 3U;
        return -1;
    }
    if (page_frag_slot != UINT32_MAX) {
        if (driver_compat_linux_page_frag_dma_unmap(runner, iova) != 0)
            return -1;
    }
    if (page_allocation_slot != UINT32_MAX)
        runner->page_allocations[page_allocation_slot].dma_state =
            LINUX_PAGE_DMA_CPU;
    return linux_dma_resume_after_unmap(runner, resume_master);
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

static int linux_skb_private_head_contains(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest,
    uint64_t buffer, uint64_t size) {
    if (!runner || !guest || !buffer || !size ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid(runner, guest))
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_skb_allocation_t *item =
            &runner->skb_allocations[i];
        if (item->active != 1U ||
            item->owner_kind != DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE ||
            !item->head_address || !item->head_allocation_size ||
            item->head_address > UINT64_MAX - item->head_allocation_size)
            continue;
        if (buffer >= item->head_address &&
            buffer - item->head_address <= item->head_allocation_size &&
            size <= item->head_allocation_size -
                        (buffer - item->head_address))
            return 1;
    }
    return 0;
}

static int shim_dma_map_page_attrs(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner =
        runner_context_from(context);
    uint64_t page, offset, pfn, physical_offset, guest_buffer;
    uint64_t device, size, direction, attributes;
    uint32_t page_slot;
    int result;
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
        offset >= runner->guest_page_size ||
        size == 0U || size > runner->guest_page_size - offset ||
        direction > LINUX_DMA_FROM_DEVICE || attributes != 0U ||
        !linux_dma_device_matches(runner, device, 1))
        return 0;
    page_slot = linux_page_allocation_find_handle(runner, page);
    if (page_slot != UINT32_MAX &&
        (runner->page_allocations[page_slot].order != 0U ||
         runner->page_allocations[page_slot].size != runner->guest_page_size ||
         runner->page_allocations[page_slot].dma_state != LINUX_PAGE_DMA_NONE ||
         runner->page_allocations[page_slot].skb_frag_refs != 0U))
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
    if (page_slot == UINT32_MAX) {
        /* e1000_tx_map() converts skb->data to a struct page and calls
         * dma_map_page_attrs(). A private linear skb head is a direct-map
         * guest heap alias rather than a separately tracked page allocation;
         * map it only when the translated range lies inside such a live skb
         * head. The streaming bounce buffer preserves ownership on unmap. */
        int contains = linux_skb_private_head_contains(
            runner, guest, guest_buffer, size);
        if (!contains) return 0;
        result = shim_dma_map_guest_buffer(
            context, guest, device, guest_buffer, size, direction,
            attributes, 1, return_value);
        return result;
    }
    result = shim_dma_map_guest_buffer(
        context, guest, device, guest_buffer, size, direction, attributes,
        1, return_value);
    if (result != 0 || *return_value == UINT64_MAX) return result;
    if (!*return_value ||
        runner->page_allocations[page_slot].dma_state != LINUX_PAGE_DMA_NONE)
        return -1;
    runner->page_allocations[page_slot].dma_iova = *return_value;
    runner->page_allocations[page_slot].dma_offset = (uint32_t)offset;
    runner->page_allocations[page_slot].dma_size = (uint32_t)size;
    runner->page_allocations[page_slot].dma_direction = (uint32_t)direction;
    runner->page_allocations[page_slot].dma_state = LINUX_PAGE_DMA_DEVICE;
    return 0;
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
                linux_dma_allocation_find_iova(runner, guest, mapped_iovas[i]);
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
                  runner, guest, entry.dma_address)) ||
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
        runner, guest, iova, length, &offset);
    if (direction > LINUX_DMA_FROM_DEVICE ||
        !linux_dma_device_matches(runner, device, 0) || !allocation ||
        allocation->direction != direction || !allocation->dma_mapped ||
        !allocation->cpu_mapped ||
        (allocation->ownership_state != LINUX_DMA_OWNER_CPU &&
         allocation->ownership_state != LINUX_DMA_OWNER_DEVICE) ||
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
        if (allocation->ownership_state == LINUX_DMA_OWNER_CPU) {
            linux_dma_sync_barrier();
            return 0;
        }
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
        allocation->ownership_state = LINUX_DMA_OWNER_CPU;
        return 0;
    }
    if (allocation->ownership_state == LINUX_DMA_OWNER_DEVICE) {
        linux_dma_sync_barrier();
        return 0;
    }
    if (direction != LINUX_DMA_FROM_DEVICE) {
        if (!guest_span_ok(guest, guest_address, length, 0)) return -1;
        if (driver_compat_x64_guest_copy_from(
                guest, guest_address, (void *)(uintptr_t)host_address,
                (uint32_t)length) != 0)
            return -1;
    }
    linux_dma_sync_barrier();
    allocation->ownership_state = LINUX_DMA_OWNER_DEVICE;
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
                  runner, guest, entry.dma_address)) ||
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

/* The pinned e1000 object has four pci_enable_wake() relocations and every
 * call is a disable for D3hot/D3cold from its resume/reset callbacks. This
 * runner never enables system wake or invokes platform PM hooks, so its
 * wakeup_prepared state is pinned false; Linux's disable operation is
 * idempotent in that state. Do not generalize to enable=true or other states. */
static int shim_pci_enable_wake(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev, state, enable;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->pci_device_bound || runner->pci_wakeup_prepared != 0U ||
        !runner->pci_synthetic_device || !runner->pci_guest_device ||
        runner->pci_guest_device != runner->pci_synthetic_device)
        return -1;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    state = guest->gpr[DRIVER_COMPAT_X64_RSI];
    enable = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (pdev != runner->pci_guest_device ||
        !linux_pci_device_pointer_valid(runner, guest, pdev) ||
        (state != 3U && state != 4U) || enable != 0U)
        return -1;
    *return_value = 0U;
    return 0;
}

/* e1000 calls pci_wake_from_d3 only from its system-power-off shutdown
 * callback. Linux chooses D3cold when the device supports PME from D3cold,
 * otherwise D3hot, then delegates to pci_enable_wake. For this runner's
 * exact leased device, disabling wake while wakeup_prepared is false is the
 * Linux idempotent no-op already modeled by pci_enable_wake. Enabling wake
 * requires PME/platform power policy and remains fail-closed. */
static int shim_pci_wake_from_d3(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev, enable;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->pci_device_bound || runner->pci_wakeup_prepared != 0U ||
        !runner->pci_synthetic_device || !runner->pci_guest_device ||
        runner->pci_guest_device != runner->pci_synthetic_device)
        return -1;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    enable = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (pdev != runner->pci_guest_device ||
        !linux_pci_device_pointer_valid(runner, guest, pdev) ||
        enable > 1U || enable != 0U)
        return -1;
    *return_value = 0U;
    return 0;
}

static int linux_pci_power_config_read(
    driver_compat_linux_runner_context_t *runner, uint16_t offset,
    uint8_t width, uint32_t *value) {
    if (!runner || !value || (width != 8U && width != 16U) ||
        offset > 256U - width / 8U || (offset & (width / 8U - 1U))) return -1;
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
    uint32_t word = runner->pci_test_config_space[offset / 4U];
    *value = (word >> ((offset & 3U) * 8U)) & (width == 8U ? 0xffU : 0xffffU);
    return 0;
#else
    return driver_pci_config_read(runner->mmio_device_cap_handle, offset, width, value);
#endif
}

/* Return 1 only when the assigned function is observably in D0. A device
 * without a PCI PM capability has no PCI-managed D-state transition. */
static int linux_pci_power_is_d0(driver_compat_linux_runner_context_t *runner) {
    uint32_t vendor, status, pointer;
    if (linux_pci_power_config_read(runner, 0U, 16U, &vendor) != 0 ||
        vendor == 0U || vendor == 0xffffU ||
        linux_pci_power_config_read(runner, 6U, 16U, &status) != 0) return -1;
    if (!(status & 0x10U)) return 1;
    if (linux_pci_power_config_read(runner, 0x34U, 8U, &pointer) != 0 || !pointer)
        return -1;
    uint64_t visited = 0;
    for (uint32_t count = 0; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xfcU || (pointer & 3U)) return -1;
        uint64_t bit = 1ULL << ((pointer - 0x40U) / 4U);
        if (visited & bit) return -1;
        visited |= bit;
        uint32_t header;
        if (linux_pci_power_config_read(runner, (uint16_t)pointer, 16U, &header) != 0)
            return -1;
        if ((header & 0xffU) == 1U) {
            uint32_t control;
            if (pointer > 0xf8U || linux_pci_power_config_read(
                    runner, (uint16_t)(pointer + 4U), 16U, &control) != 0) return -1;
            return (control & 3U) == 0U;
        }
        pointer = (header >> 8U) & 0xffU;
    }
    return pointer ? -1 : 1;
}

/* Only an already-D0 request can succeed. No PCI power transition or platform
 * suspend authority is provided to the guest. */
static int shim_pci_set_power_state(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev, state;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->pci_device_bound || !runner->pci_guest_device ||
        !runner->pci_synthetic_device ||
        runner->pci_guest_device != runner->pci_synthetic_device)
        return -1;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    state = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (pdev != runner->pci_guest_device ||
        !linux_pci_device_pointer_valid(runner, guest, pdev))
        return -1;
    if (state != 0U || runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT)
        return -1;
    int d0 = linux_pci_power_is_d0(runner);
    *return_value = d0 > 0 ? 0U : (uint64_t)(int64_t)(d0 < 0 ? -5 : -95);
    return 0;
}

/* The pinned e1000 probe calls pci_save_state once immediately after
 * enabling the assigned device. Linux v6.8 snapshots config DWORDs 0..15
 * before saving optional capability-specific state. This runner snapshots
 * those exact 64 bytes from the device-capability config-read API; optional
 * PCIe/PCI-X capability restore is outside this non-suspend profile. */
static int shim_pci_save_state(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t pdev;
    uint32_t snapshot[16];
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->pci_device_bound || !runner->pci_synthetic_device ||
        !runner->pci_guest_device ||
        runner->pci_guest_device != runner->pci_synthetic_device ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT)
        return -1;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (pdev != runner->pci_guest_device ||
        !linux_pci_device_pointer_valid(runner, guest, pdev))
        return -1;
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
    for (uint32_t i = 0U; i < 16U; ++i)
        snapshot[i] = runner->pci_test_config_space[i];
#else
    for (uint32_t i = 0U; i < 16U; ++i) {
        if ((int64_t)syscall4(SYS_DEVICE_PCI_CONFIG_READ,
                runner->mmio_device_cap_handle, i * 4U, 32U,
                (uint64_t)(uintptr_t)&snapshot[i]) != 0) {
            *return_value = (uint64_t)(int64_t)-5; /* -EIO */
            return 0;
        }
    }
#endif
    for (uint32_t i = 0U; i < 16U; ++i)
        runner->pci_saved_config_space[i] = snapshot[i];
    runner->pci_saved_config_device = pdev;
    runner->pci_saved_config_valid = 1U;
    *return_value = 0U;
    return 0;
}

/* The exact e1000 calls pass the embedded PCI device's struct device. The
 * runner has no host wake-source integration: false is the real disabled
 * policy transition; true reports -EOPNOTSUPP and never claims WOL works. */
static int shim_device_set_wakeup_enable(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t device, enable;
    const uint64_t pci_dev_device_offset = 192U; /* pinned 6.8 PCI layout */
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !runner->pci_device_bound || !runner->pci_synthetic_device ||
        !runner->pci_guest_device ||
        runner->pci_guest_device != runner->pci_synthetic_device ||
        runner->pci_synthetic_device > UINT64_MAX - pci_dev_device_offset)
        return -1;
    device = guest->gpr[DRIVER_COMPAT_X64_RDI];
    enable = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (device != runner->pci_synthetic_device + pci_dev_device_offset ||
        !guest_span_ok(guest, device, 1U, 0U) || enable > 1U)
        return -1;
    if (enable) {
        *return_value = (uint64_t)(int64_t)-95; /* -EOPNOTSUPP */
        return 0;
    }
    if (runner->pci_wakeup_enabled != 0U) return -1;
    *return_value = 0U;
    return 0;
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

static int linux_pci_format_device_name(char *output, uint32_t capacity,
                                        uint32_t bus, uint32_t device,
                                        uint32_t function) {
    static const char digits[] = "0123456789abcdef";
    if (!output || capacity < 13U || bus > 0xFFU || device > 0x1FU ||
        function > 7U)
        return -1;
    output[0] = '0'; output[1] = '0'; output[2] = '0'; output[3] = '0';
    output[4] = ':';
    output[5] = digits[(bus >> 4) & 0xFU];
    output[6] = digits[bus & 0xFU];
    output[7] = ':';
    output[8] = digits[(device >> 4) & 0xFU];
    output[9] = digits[device & 0xFU];
    output[10] = '.';
    output[11] = digits[function & 0x7U];
    output[12] = '\0';
    return 0;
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
    char device_name[16] = {0};
    uint64_t pdev_address = 0, bus_address = 0, name_address = 0;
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
        !bus_address ||
        linux_pci_format_device_name(device_name, sizeof(device_name),
                                     info->bus, info->device,
                                     info->function) != 0 ||
        driver_compat_x64_guest_heap_alloc(
            guest, sizeof(device_name), &name_address) != 0 ||
        !name_address ||
        driver_compat_x64_guest_copy_to(guest, name_address, device_name,
                                        sizeof(device_name)) != 0) {
        if (name_address)
            (void)driver_compat_x64_guest_heap_free(guest, name_address);
        if (bus_address)
            (void)driver_compat_x64_guest_heap_free(guest, bus_address);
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
        (void)driver_compat_x64_guest_heap_free(guest, name_address);
        (void)driver_compat_x64_guest_heap_free(guest, bus_address);
        (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
        return -1;
    }
    {
        uint64_t device_base = (uint64_t)pdev_layout->dev;
        uint64_t kobject_name_offset =
            device_base + layout->device.kobj + layout->kobject.name;
        uint64_t init_name_offset =
            device_base + layout->device.init_name;
        if (kobject_name_offset > UINT32_MAX ||
            init_name_offset > UINT32_MAX ||
            linux_pci_store_scalar(pdev_bytes, pdev_layout->size,
                                   (uint32_t)kobject_name_offset, 8U,
                                   name_address) != 0 ||
            linux_pci_store_scalar(pdev_bytes, pdev_layout->size,
                                   (uint32_t)init_name_offset, 8U,
                                   name_address) != 0) {
            (void)driver_compat_x64_guest_heap_free(guest, name_address);
            (void)driver_compat_x64_guest_heap_free(guest, bus_address);
            (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
            return -1;
        }
    }

    for (uint32_t i = 0; i < 6U; ++i) {
        const kernel_device_bar_info_t *bar = &info->bars[i];
        uint64_t entry_offset =
            (uint64_t)pdev_layout->resource +
            (uint64_t)i * resource_layout->size;
        uint64_t end = 0;
        uint64_t start = 0;
        uint64_t flags = 0;
        if (bar->flags & KERNEL_DEVICE_BAR_PRESENT) {
            if (!bar->size || bar->base > UINT64_MAX - (bar->size - 1U)) {
                (void)driver_compat_x64_guest_heap_free(guest, name_address);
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
            (void)driver_compat_x64_guest_heap_free(guest, name_address);
            (void)driver_compat_x64_guest_heap_free(guest, bus_address);
            (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
            return -1;
        }
    }
    if (driver_compat_x64_guest_copy_to(
            guest, pdev_address, pdev_bytes, pdev_layout->size) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, bus_address, bus_bytes, bus_layout->size) != 0) {
        (void)driver_compat_x64_guest_heap_free(guest, name_address);
        (void)driver_compat_x64_guest_heap_free(guest, bus_address);
        (void)driver_compat_x64_guest_heap_free(guest, pdev_address);
        return -1;
    }
    runner->pci_synthetic_device = pdev_address;
    runner->pci_synthetic_bus = bus_address;
    *pdev_out = pdev_address;
    return 0;
}

static int shim_pci_select_bars(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    const driver_compat_linux_shim_binding_t *binding;
    const driver_compat_linux_pci_layout_t *layout;
    kernel_device_info_t info = {0};
    uint64_t pdev, flags;
    uint32_t selected = 0U;
    (void)shim_id;
    if (!runner || !guest || !return_value ||
        !(binding = runner->active_binding) ||
        binding->driver_context != runner || !binding_valid(binding) ||
        runner->pci_layout_version != 1U ||
        runner->mmio_device_cap_handle >= CAP_HANDLE_LIMIT ||
        binding->profile->kernel_pci_layout.version != 1U ||
        !linux_pci_device_pointer_valid(
            runner, guest, guest->gpr[DRIVER_COMPAT_X64_RDI]))
        return -1;
    if (driver_pci_get_info(runner->mmio_device_cap_handle, &info) != 0 ||
        info.size < sizeof(info))
        return -1;
    layout = &binding->profile->kernel_pci_layout;
    pdev = guest->gpr[DRIVER_COMPAT_X64_RDI];
    flags = guest->gpr[DRIVER_COMPAT_X64_RSI];
    for (uint32_t bar = 0; bar < 6U; ++bar) {
        uint64_t resource_offset = (uint64_t)layout->pci_dev.resource +
            (uint64_t)bar * layout->resource.size;
        uint64_t resource_flags = 0U, actual_flags = 0U;
        int selectable = 0;
        if (resource_offset > UINT32_MAX ||
            resource_offset + layout->resource.flags > UINT32_MAX ||
            linux_pci_guest_scalar(
                guest, pdev,
                (uint32_t)(resource_offset + layout->resource.flags),
                sizeof(uint64_t), &resource_flags) != 0)
            return -1;
        if (info.bars[bar].flags & KERNEL_DEVICE_BAR_PRESENT) {
            actual_flags = linux_pci_linux_resource_flags(
                &info.bars[bar]);
            if (info.bars[bar].flags & KERNEL_DEVICE_BAR_IO) {
                /* Port access itself is enforced by the Ring 3 TSS bitmap
                 * from the manifest's io_port grant. */
                selectable = 1;
            } else if (linux_mmio_bar_has_grant(runner, &info, bar)) {
                selectable = 1;
            }
        }
        if (resource_flags != actual_flags) return -1;
        if (selectable && (actual_flags & flags)) selected |= 1U << bar;
    }
    *return_value = selected & LINUX_PCI_BAR_MASK;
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
        /* Linux sets pci_dev->driver before invoking probe; helpers the probe
         * calls (pci_save_state, netdev identity checks, ...) observe the
         * device as bound. Clear the binding again if probe rejects it. */
        runner->pci_device_bound = 1U;
        if (linux_pci_call_callback(
                runner, binding, guest, probe, callback_arguments,
                &callback_result) != 0) {
            runner->pci_device_bound = 0U;
            runner->pci_driver_registered = 0U;
            runner->pci_driver_guest_address = 0U;
            runner->pci_id_table_guest_address = 0U;
            runner->pci_probe_entry = 0U;
            runner->pci_remove_entry = 0U;
            runner->pci_matched_id_guest_address = 0U;
            return -1;
        }
        if ((int32_t)(uint32_t)callback_result != 0) {
            uint64_t device_address;
            runner->pci_device_bound = 0U;
            if (linux_devm_expected_device(runner, &device_address) != 0 ||
                linux_devm_release_device(
                    runner, guest, device_address, 0) != 0)
                return -1;
        }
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
    if (runner->pci_device_bound) {
        uint64_t device_address;
        if (linux_devm_expected_device(runner, &device_address) != 0 ||
            linux_devm_release_device(
                runner, guest, device_address, 0) != 0)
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

/* x86-64 Linux struct ts_ops. The registry stores a bounded name snapshot
 * and the owning image generation. Guest pointers never cross runner contexts.
 * The textsearch front-end is not yet provided by this registry. */
typedef struct {
    uint64_t name, init, find, destroy, get_pattern, get_pattern_len, owner;
    uint64_t list_next, list_prev;
} linux_guest_ts_ops_t;
_Static_assert(sizeof(linux_guest_ts_ops_t) == 72U, "ts_ops x64 layout");

static int linux_textsearch_callback_valid(
    const driver_compat_x64_instance_t *guest, uint64_t address) {
    return address && driver_compat_x64_is_verified_entry(guest, address) &&
        (!guest->hostcall_count || address < guest->hostcall_thunk_start);
}

static int linux_textsearch_name(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    char name[DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX], uint32_t *length) {
    if (!address || !length) return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX; ++i) {
        if (address > UINT64_MAX - i || !guest_span_ok(guest, address + i, 1U, 0) ||
            driver_compat_x64_guest_copy_from(guest, address + i, &name[i], 1U) != 0)
            return -1;
        if (!name[i]) {
            *length = i;
            return i ? 0 : -1;
        }
    }
    return -1;
}

static int linux_textsearch_table_valid(
    const driver_compat_linux_runner_context_t *runner) {
    if (!runner || runner->textsearch_callback_active > 1U) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        const driver_compat_linux_textsearch_registration_t *entry =
            &runner->textsearch[i];
        if (!entry->guest_ops && !entry->owner_generation && !entry->name_length)
            continue;
        if (!entry->guest_ops || !entry->owner_generation ||
            !entry->name_length ||
            entry->name_length >= DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX ||
            entry->name[entry->name_length] != '\0')
            return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        const driver_compat_linux_textsearch_config_t *config =
            &runner->textsearch_configs[i];
        if (!config->owner_generation && !config->config_address &&
            !config->ops_address) continue;
        if (!config->owner_generation || !config->config_address || !config->ops_address)
            return 0;
        uint32_t found = 0;
        for (uint32_t j = 0; j < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++j)
            if (runner->textsearch[j].owner_generation == config->owner_generation &&
                runner->textsearch[j].guest_ops == config->ops_address)
                ++found;
        if (found != 1U) return 0;
    }
    return 1;
}

static int shim_textsearch_register(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    linux_guest_ts_ops_t ops;
    char name[DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX];
    uint32_t length;
    uint64_t address;
    uint32_t empty = DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX;
    (void)shim_id;
    if (!guest || !return_value || !guest->image_generation ||
        !linux_textsearch_table_valid(runner)) return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!address || !guest_span_ok(guest, address, sizeof(ops), 0) ||
        driver_compat_x64_guest_copy_from(guest, address, &ops, sizeof(ops)) != 0 ||
        linux_textsearch_name(guest, ops.name, name, &length) != 0 ||
        !linux_textsearch_callback_valid(guest, ops.init) ||
        !linux_textsearch_callback_valid(guest, ops.find) ||
        !linux_textsearch_callback_valid(guest, ops.get_pattern) ||
        !linux_textsearch_callback_valid(guest, ops.get_pattern_len) ||
        (ops.destroy && !linux_textsearch_callback_valid(guest, ops.destroy))) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        const driver_compat_linux_textsearch_registration_t *entry =
            &runner->textsearch[i];
        if (entry->guest_ops &&
            ((entry->owner_generation == guest->image_generation &&
              entry->guest_ops == address) ||
             (entry->name_length == length &&
              linux_bytes_equal((const uint8_t *)entry->name,
                                (const uint8_t *)name, length)))) {
            *return_value = (uint64_t)(int64_t)-17; /* -EEXIST */
            return 0;
        }
        if (!entry->guest_ops &&
            empty == DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX)
            empty = i;
    }
    if (empty == DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX) {
        *return_value = (uint64_t)(int64_t)-28; /* -ENOSPC */
        return 0;
    }
    driver_compat_linux_textsearch_registration_t *entry = &runner->textsearch[empty];
    entry->owner_generation = guest->image_generation;
    entry->guest_ops = address;
    entry->name_length = length;
    for (uint32_t i = 0; i <= length; ++i) entry->name[i] = name[i];
    *return_value = 0;
    return 0;
}

static int shim_textsearch_unregister(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t ops;
    (void)shim_id;
    if (!guest || !return_value || !guest->image_generation ||
        !linux_textsearch_table_valid(runner)) return -1;
    if (runner->textsearch_callback_active) {
        *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
        return 0;
    }
    ops = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        driver_compat_linux_textsearch_registration_t *entry = &runner->textsearch[i];
        if (entry->guest_ops == ops && entry->owner_generation == guest->image_generation) {
            for (uint32_t j = 0; j < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++j)
                if (runner->textsearch_configs[j].owner_generation ==
                        guest->image_generation &&
                    runner->textsearch_configs[j].ops_address == ops) {
                    *return_value = (uint64_t)(int64_t)-16; /* -EBUSY */
                    return 0;
                }
            *entry = (driver_compat_linux_textsearch_registration_t){0};
            *return_value = 0;
            return 0;
        }
    }
    *return_value = (uint64_t)(int64_t)-2; /* -ENOENT */
    return 0;
}

static int linux_textsearch_read_ops(
    const driver_compat_x64_instance_t *guest,
    const driver_compat_linux_textsearch_registration_t *entry,
    linux_guest_ts_ops_t *ops) {
    char name[DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX];
    uint32_t length = 0;
    if (!entry || !entry->guest_ops ||
        entry->owner_generation != guest->image_generation ||
        !guest_span_ok(guest, entry->guest_ops, sizeof(*ops), 0) ||
        driver_compat_x64_guest_copy_from(guest, entry->guest_ops, ops,
                                            sizeof(*ops)) != 0 ||
        linux_textsearch_name(guest, ops->name, name, &length) != 0 ||
        length != entry->name_length ||
        !linux_bytes_equal((const uint8_t *)name, (const uint8_t *)entry->name, length) ||
        !linux_textsearch_callback_valid(guest, ops->init) ||
        !linux_textsearch_callback_valid(guest, ops->find) ||
        !linux_textsearch_callback_valid(guest, ops->get_pattern) ||
        !linux_textsearch_callback_valid(guest, ops->get_pattern_len) ||
        (ops->destroy && !linux_textsearch_callback_valid(guest, ops->destroy)))
        return -1;
    return 0;
}

static int linux_textsearch_call(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t entry,
    const uint64_t arguments[6], uint64_t *result) {
    const driver_compat_linux_shim_binding_t *binding = runner->active_binding;
    uint64_t stack = 0;
    int status;
    if (!binding_valid(binding) || binding->driver_context != runner ||
        runner->textsearch_callback_active ||
        !linux_textsearch_callback_valid(guest, entry) ||
        driver_compat_x64_guest_heap_alloc(guest, LINUX_WORK_CALLBACK_STACK_SIZE,
                                            &stack) != 0)
        return -1;
    if (stack > UINT32_MAX) {
        (void)driver_compat_x64_guest_heap_free(guest, stack);
        return -1;
    }
    runner->textsearch_callback_active = 1U;
    status = driver_compat_x64_call_nested(
        (driver_compat_x64_instance_t *)(uintptr_t)guest, (uint32_t)entry,
        arguments, (uint32_t)stack, LINUX_WORK_CALLBACK_STACK_SIZE,
        LINUX_WORK_CALLBACK_FUEL,
        linux_callback_deadline_after_ticks(LINUX_WORK_CALLBACK_MAX_TICKS),
        invoke_shim, (void *)binding, result);
    runner->textsearch_callback_active = 0U;
    if (driver_compat_x64_guest_heap_free(guest, stack) != 0) status = -1;
    return status;
}

static int shim_textsearch_prepare(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    linux_guest_ts_ops_t ops;
    char name[DRIVER_COMPAT_LINUX_TEXTSEARCH_NAME_MAX];
    uint32_t length = 0, slot = DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX;
    uint32_t free_slot = DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX;
    uint64_t result = 0, allocation_size = 0, args[6] = {0};
    (void)shim_id;
    if (!guest || !return_value || !guest->image_generation ||
        !linux_textsearch_table_valid(runner) || runner->textsearch_callback_active ||
        runner->shared_heap)
        return -1;
    uint32_t pattern_length = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!pattern_length || !guest->gpr[DRIVER_COMPAT_X64_RSI] ||
        !guest_span_ok(guest, guest->gpr[DRIVER_COMPAT_X64_RSI], pattern_length, 0) ||
        linux_textsearch_name(guest, guest->gpr[DRIVER_COMPAT_X64_RDI],
                              name, &length) != 0) {
        *return_value = (uint64_t)(int64_t)-22;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        const driver_compat_linux_textsearch_registration_t *entry = &runner->textsearch[i];
        if (entry->owner_generation == guest->image_generation &&
            entry->name_length == length &&
            linux_bytes_equal((const uint8_t *)entry->name, (const uint8_t *)name, length))
            slot = i;
        if (!runner->textsearch_configs[i].config_address &&
            free_slot == DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX)
            free_slot = i;
    }
    if (slot == DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX) {
        *return_value = (uint64_t)(int64_t)-2;
        return 0;
    }
    if (free_slot == DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX) {
        *return_value = (uint64_t)(int64_t)-12;
        return 0;
    }
    driver_compat_linux_textsearch_registration_t *entry = &runner->textsearch[slot];
    if (linux_textsearch_read_ops(guest, entry, &ops) != 0) return -1;
    args[0] = guest->gpr[DRIVER_COMPAT_X64_RSI];
    args[1] = pattern_length;
    args[2] = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    args[3] = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    if (linux_textsearch_call(runner, guest, ops.init, args, &result) != 0) return -1;
    if (result >= UINT64_MAX - 4094U) {
        *return_value = result;
        return 0;
    }
    if (!result) {
        *return_value = (uint64_t)(int64_t)-12;
        return 0;
    }
    if (driver_compat_x64_guest_heap_alias_size(guest, result, &allocation_size) != 0 ||
        allocation_size < 32U || !guest_span_ok(guest, result, 32U, 1))
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i)
        if (runner->textsearch_configs[i].config_address == result) return -1;
    if (driver_compat_x64_guest_copy_to(guest, result, &entry->guest_ops,
                                        sizeof(entry->guest_ops)) != 0)
        return -1;
    runner->textsearch_configs[free_slot] =
        (driver_compat_linux_textsearch_config_t){
            guest->image_generation, result, entry->guest_ops
        };
    *return_value = result;
    return 0;
}

static int shim_textsearch_destroy(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    uint64_t address, config_ops = 0, result = 0, args[6] = {0};
    linux_guest_ts_ops_t ops;
    (void)shim_id;
    if (!guest || !return_value || !guest->image_generation ||
        !linux_textsearch_table_valid(runner) || runner->textsearch_callback_active ||
        runner->shared_heap)
        return -1;
    address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        driver_compat_linux_textsearch_config_t *config = &runner->textsearch_configs[i];
        if (config->owner_generation != guest->image_generation ||
            config->config_address != address) continue;
        if (driver_compat_x64_guest_copy_from(guest, address, &config_ops,
                                               sizeof(config_ops)) != 0 ||
            config_ops != config->ops_address)
            return -1;
        const driver_compat_linux_textsearch_registration_t *entry = NULL;
        for (uint32_t j = 0; j < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++j)
            if (runner->textsearch[j].owner_generation == guest->image_generation &&
                runner->textsearch[j].guest_ops == config_ops)
                entry = &runner->textsearch[j];
        if (!entry || linux_textsearch_read_ops(guest, entry, &ops) != 0) return -1;
        args[0] = address;
        if (ops.destroy &&
            linux_textsearch_call(runner, guest, ops.destroy, args, &result) != 0)
            return -1;
        if (driver_compat_x64_guest_heap_free_alias(guest, address) != 0) return -1;
        *config = (driver_compat_linux_textsearch_config_t){0};
        *return_value = 0;
        return 0;
    }
    return -1;
}

static uint64_t linux_textsearch_linear_thunk(
    const driver_compat_x64_instance_t *guest) {
    if (!guest || guest->hostcall_count > DRIVER_COMPAT_X64_HOSTCALL_MAX) return 0;
    for (uint32_t i = 0; i < guest->hostcall_count; ++i) {
        uint64_t address = (uint64_t)guest->hostcall_thunk_start +
            (uint64_t)i * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        if (guest->hostcall_ids[i] == DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_LINEAR_DATA &&
            address && address + DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE <= guest->code_size)
            return address;
    }
    return 0;
}

static int linux_textsearch_config_ops(
    const driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t address,
    linux_guest_ts_ops_t *ops) {
    uint64_t guest_ops = 0;
    if (!address || !guest->image_generation ||
        driver_compat_x64_guest_copy_from(guest, address, &guest_ops,
                                            sizeof(guest_ops)) != 0)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        const driver_compat_linux_textsearch_config_t *config =
            &runner->textsearch_configs[i];
        if (config->owner_generation != guest->image_generation ||
            config->config_address != address || config->ops_address != guest_ops)
            continue;
        for (uint32_t j = 0; j < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++j)
            if (runner->textsearch[j].owner_generation == guest->image_generation &&
                runner->textsearch[j].guest_ops == guest_ops)
                return linux_textsearch_read_ops(guest, &runner->textsearch[j], ops);
    }
    return -1;
}

/* Linux's get_linear_data callback. The thunk remains valid after find returns
 * because textsearch_next may call the algorithm directly from guest code. */
static int shim_textsearch_linear_data(
    void *context, const driver_compat_x64_instance_t *guest,
    uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    linux_guest_ts_ops_t ops;
    uint64_t consumed, destination, config, state, data = 0, thunk, callback = 0;
    uint32_t length = 0;
    if (!guest || !return_value || !linux_textsearch_table_valid(runner)) return -1;
    consumed = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    destination = guest->gpr[DRIVER_COMPAT_X64_RSI];
    config = guest->gpr[DRIVER_COMPAT_X64_RDX];
    state = guest->gpr[DRIVER_COMPAT_X64_RCX];
    thunk = linux_textsearch_linear_thunk(guest);
    if (!thunk || !destination || !state ||
        linux_textsearch_config_ops(runner, guest, config, &ops) != 0 ||
        !guest_span_ok(guest, config, 32U, 0) ||
        !guest_span_ok(guest, state, 52U, 0) ||
        driver_compat_x64_guest_copy_from(guest, config + 16U, &callback,
                                            sizeof(callback)) != 0 ||
        callback != thunk ||
        driver_compat_x64_guest_copy_from(guest, state + 4U, &length,
                                            sizeof(length)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, state + 12U, &data,
                                            sizeof(data)) != 0)
        return -1;
    *return_value = 0;
    if (consumed >= length) return 0;
    if (!data || !guest_span_ok(guest, data, length, 0) ||
        !guest_span_ok(guest, destination, sizeof(data), 1) ||
        driver_compat_x64_guest_copy_to(guest, destination,
                                         &(uint64_t){data + consumed},
                                         sizeof(data)) != 0)
        return -1;
    *return_value = length - consumed;
    return 0;
}

static int shim_textsearch_find_continuous(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    linux_guest_ts_ops_t ops;
    uint64_t config, state, data, thunk, finish = 0, result = 0, args[6] = {0};
    uint32_t length, offset = 0;
    (void)shim_id;
    if (!guest || !return_value || !linux_textsearch_table_valid(runner) ||
        runner->textsearch_callback_active) return -1;
    config = guest->gpr[DRIVER_COMPAT_X64_RDI];
    state = guest->gpr[DRIVER_COMPAT_X64_RSI];
    data = guest->gpr[DRIVER_COMPAT_X64_RDX];
    length = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    thunk = linux_textsearch_linear_thunk(guest);
    if (!thunk || !state || !guest_span_ok(guest, config, 32U, 1) ||
        !guest_span_ok(guest, state, 52U, 1) ||
        (length && (!data || !guest_span_ok(guest, data, length, 0))) ||
        linux_textsearch_config_ops(runner, guest, config, &ops) != 0 ||
        driver_compat_x64_guest_copy_to(guest, config + 16U, &thunk,
                                         sizeof(thunk)) != 0 ||
        driver_compat_x64_guest_copy_to(guest, state, &offset, sizeof(offset)) != 0 ||
        driver_compat_x64_guest_copy_to(guest, state + 4U, &length, sizeof(length)) != 0 ||
        driver_compat_x64_guest_copy_to(guest, state + 12U, &data, sizeof(data)) != 0)
        return -1;
    args[0] = config;
    args[1] = state;
    if (linux_textsearch_call(runner, guest, ops.find, args, &result) != 0 ||
        driver_compat_x64_guest_copy_from(guest, config + 24U, &finish,
                                           sizeof(finish)) != 0)
        return -1;
    if (finish) {
        uint64_t ignored = 0;
        if (linux_textsearch_call(runner, guest, finish, args, &ignored) != 0)
            return -1;
    }
    *return_value = (uint32_t)result;
    return 0;
}

int driver_compat_linux_shim_cleanup_textsearch(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) || !instance || !instance->image_generation ||
        instance->hostcall_profile_id != binding->profile_id ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)) ||
        !linux_textsearch_table_valid(runner) || runner->textsearch_callback_active)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        driver_compat_linux_textsearch_config_t *config = &runner->textsearch_configs[i];
        if (config->owner_generation != instance->image_generation) continue;
        if (driver_compat_x64_guest_heap_free_alias_quiescent(
                instance, config->config_address) != 0)
            return -1;
        *config = (driver_compat_linux_textsearch_config_t){0};
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TEXTSEARCH_MAX; ++i) {
        driver_compat_linux_textsearch_registration_t *entry = &runner->textsearch[i];
        if (entry->owner_generation == instance->image_generation)
            *entry = (driver_compat_linux_textsearch_registration_t){0};
    }
    return 0;
}

/* The NLS conversion front-end is not modeled. These shims support the
 * registration/teardown calls used by charset modules such as
 * nls_iso8859-1; the opaque nls_table pointer is stored without
 * dereferencing guest memory. */
#define DRIVER_COMPAT_LINUX_NLS_MAX 32U
static uint64_t linux_nls_tables[DRIVER_COMPAT_LINUX_NLS_MAX];

static int shim_nls_register(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t table;
    uint32_t empty = DRIVER_COMPAT_LINUX_NLS_MAX;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    table = guest->gpr[DRIVER_COMPAT_X64_RDI];
    *return_value = 0;
    if (!table) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NLS_MAX; ++i) {
        if (linux_nls_tables[i] == table) {
            *return_value = (uint64_t)(int64_t)-17; /* -EEXIST */
            return 0;
        }
        if (linux_nls_tables[i] == 0 &&
            empty == DRIVER_COMPAT_LINUX_NLS_MAX)
            empty = i;
    }
    if (empty == DRIVER_COMPAT_LINUX_NLS_MAX) {
        *return_value = (uint64_t)(int64_t)-28; /* -ENOSPC */
        return 0;
    }
    linux_nls_tables[empty] = table;
    return 0;
}

static int shim_nls_unregister(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t table;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    table = guest->gpr[DRIVER_COMPAT_X64_RDI];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NLS_MAX; ++i) {
        if (linux_nls_tables[i] == table) {
            linux_nls_tables[i] = 0;
            break;
        }
    }
    *return_value = 0;
    return 0;
}

/* The crypto algorithm registration front-end is not modeled. These shims
 * accept opaque algorithm descriptors used by modules such as md4,
 * blake2b_generic and fcrypt; guest memory is not dereferenced. */
#define DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX 32U
typedef struct linux_crypto_registration {
    uint64_t pointer;
    uint64_t count;
} linux_crypto_registration_t;
static linux_crypto_registration_t
    linux_crypto_shash_registrations[DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX];
static linux_crypto_registration_t
    linux_crypto_shashes_registrations[DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX];
static linux_crypto_registration_t
    linux_crypto_alg_registrations[DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX];

static int shim_crypto_registration_add(
    linux_crypto_registration_t *registrations, uint64_t pointer,
    uint64_t count, uint64_t *return_value) {
    uint32_t empty = DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX;
    if (!registrations || !return_value) return -1;
    *return_value = 0;
    if (!pointer) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX; ++i) {
        if (registrations[i].pointer == pointer) {
            *return_value = (uint64_t)(int64_t)-17; /* -EEXIST */
            return 0;
        }
        if (registrations[i].pointer == 0 &&
            empty == DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX)
            empty = i;
    }
    if (empty == DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX) {
        *return_value = (uint64_t)(int64_t)-28; /* -ENOSPC */
        return 0;
    }
    registrations[empty].pointer = pointer;
    registrations[empty].count = count;
    return 0;
}

static void shim_crypto_registration_remove(
    linux_crypto_registration_t *registrations, uint64_t pointer) {
    if (!registrations) return;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_CRYPTO_REGISTRATION_MAX; ++i) {
        if (registrations[i].pointer == pointer) {
            registrations[i].pointer = 0;
            registrations[i].count = 0;
            break;
        }
    }
}

static int shim_crypto_register_shash(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_crypto_registration_add(
        linux_crypto_shash_registrations, guest->gpr[DRIVER_COMPAT_X64_RDI],
        1U, return_value);
}

static int shim_crypto_unregister_shash(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    shim_crypto_registration_remove(
        linux_crypto_shash_registrations, guest->gpr[DRIVER_COMPAT_X64_RDI]);
    *return_value = 0;
    return 0;
}

static int shim_crypto_register_shashes(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t count;
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    count = guest->gpr[DRIVER_COMPAT_X64_RSI];
    if (!count) {
        *return_value = (uint64_t)(int64_t)-22; /* -EINVAL */
        return 0;
    }
    return shim_crypto_registration_add(
        linux_crypto_shashes_registrations,
        guest->gpr[DRIVER_COMPAT_X64_RDI], count, return_value);
}

static int shim_crypto_unregister_shashes(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    shim_crypto_registration_remove(
        linux_crypto_shashes_registrations, guest->gpr[DRIVER_COMPAT_X64_RDI]);
    *return_value = 0;
    return 0;
}

static int shim_crypto_register_alg(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    return shim_crypto_registration_add(
        linux_crypto_alg_registrations, guest->gpr[DRIVER_COMPAT_X64_RDI],
        1U, return_value);
}

static int shim_crypto_unregister_alg(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    shim_crypto_registration_remove(
        linux_crypto_alg_registrations, guest->gpr[DRIVER_COMPAT_X64_RDI]);
    *return_value = 0;
    return 0;
}

/* The OS clock advances at KERNEL_CLOCK_TICK_HZ. Boot time shares its
 * monotonic epoch while the OS has no suspend-time offset. */
static int linux_clock_read_realtime(kernel_timespec64_t *value) {
#ifdef DRIVER_COMPAT_LINUX_CLOCK_TEST
    extern int driver_compat_linux_test_clock_realtime(kernel_timespec64_t *);
    return driver_compat_linux_test_clock_realtime(value);
#else
    return (int64_t)syscall1(SYS_CLOCK_GET_REALTIME,
                           (uint64_t)(uintptr_t)value) == 0 ? 0 : -1;
#endif
}

static uint64_t linux_clock_read_ticks(void) {
#ifdef DRIVER_COMPAT_LINUX_CLOCK_TEST
    extern uint64_t driver_compat_linux_test_clock_ticks(void);
    return driver_compat_linux_test_clock_ticks();
#else
    return syscall1(SYS_CLOCK_TICKS, 0U);
#endif
}

static int shim_ktime_get_real_ts64(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    kernel_timespec64_t value;
    (void)context;
    if (!guest || !return_value ||
        shim_id != DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_REAL_TS64)
        return -1;
    uint64_t output = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!guest_span_ok(guest, output, sizeof(value), 1) ||
        linux_clock_read_realtime(&value) != 0 ||
        value.tv_nsec < 0 || value.tv_nsec >= INT64_C(1000000000) ||
        driver_compat_x64_guest_copy_to(guest, output, &value,
                                        sizeof(value)) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

static int shim_ktime_get_with_offset(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    kernel_timespec64_t value;
    uint32_t offset;
    (void)context;
    if (!guest || !return_value ||
        shim_id != DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_WITH_OFFSET)
        return -1;
    offset = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (offset == 0U) { /* TK_OFFS_REAL */
        if (linux_clock_read_realtime(&value) != 0 || value.tv_sec < 0 ||
            value.tv_nsec < 0 || value.tv_nsec >= INT64_C(1000000000) ||
            value.tv_sec > (INT64_MAX - value.tv_nsec) / INT64_C(1000000000))
            return -1;
        *return_value = (uint64_t)(value.tv_sec * INT64_C(1000000000) +
                                   value.tv_nsec);
    } else if (offset == 1U) { /* TK_OFFS_BOOT */
        uint64_t ticks = linux_clock_read_ticks();
        if (ticks > (uint64_t)INT64_MAX / KERNEL_CLOCK_TICK_INCREMENT_NS)
            return -1;
        *return_value = ticks * KERNEL_CLOCK_TICK_INCREMENT_NS;
    } else {
        /* The OS does not maintain a TAI offset. */
        return -1;
    }
    return 0;
}

/* x86-64 SysV returns struct timespec64 in RAX and RDX. Normalize signed
 * nanoseconds so tv_nsec is in [0, 1e9), including for INT64_MIN. */
static int shim_ns_to_timespec64(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    int64_t nanoseconds, seconds, remainder;
    driver_compat_x64_instance_t *mutable_guest;
    (void)context;
    if (!guest || !return_value ||
        shim_id != DRIVER_COMPAT_LINUX_SHIM_NS_TO_TIMESPEC64 ||
        guest->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL)
        return -1;
    nanoseconds = (int64_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    seconds = nanoseconds / INT64_C(1000000000);
    remainder = nanoseconds % INT64_C(1000000000);
    if (remainder < 0) {
        --seconds;
        remainder += INT64_C(1000000000);
    }
    mutable_guest = (driver_compat_x64_instance_t *)(uintptr_t)guest;
    mutable_guest->gpr[DRIVER_COMPAT_X64_RDX] = (uint64_t)remainder;
    *return_value = (uint64_t)seconds;
    return 0;
}

/* Linux 6.8 x86-64 cyclecounter/timecounter layout. The read function is
 * guest code and runs with a verified entry, private stack and finite fuel.
 * Cycle conversion uses Linux's unsigned wraparound arithmetic. */
typedef struct {
    uint64_t read;
    uint64_t mask;
    uint32_t mult;
    uint32_t shift;
} linux_guest_cyclecounter_t;

typedef struct {
    uint64_t cc;
    uint64_t cycle_last;
    uint64_t nsec;
    uint64_t mask;
    uint64_t frac;
} linux_guest_timecounter_t;

_Static_assert(sizeof(linux_guest_cyclecounter_t) == 24U &&
               sizeof(linux_guest_timecounter_t) == 40U,
               "Linux x64 timecounter layout mismatch");

static int linux_timecounter_read_cc(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    linux_guest_cyclecounter_t *cc) {
    if (!address || !guest_span_ok(guest, address, sizeof(*cc), 0) ||
        driver_compat_x64_guest_copy_from(guest, address, cc, sizeof(*cc)) != 0 ||
        cc->shift >= 64U || !cc->mask || (cc->mask & (cc->mask + 1U)))
        return -1;
    return 0;
}

static int linux_timecounter_sample(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_x64_instance_t *guest, uint64_t cc_address,
    uint64_t callback, uint64_t *sample) {
    uint64_t stack = 0U, arguments[6] = {cc_address, 0U, 0U, 0U, 0U, 0U};
    uint64_t deadline;
    int status;
    const driver_compat_linux_shim_binding_t *binding =
        runner ? runner->active_binding : NULL;
    if (!runner || !guest || !sample || !binding ||
        runner->timecounter_callback_active || !callback || callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(guest, callback) ||
        (guest->hostcall_count && callback >= guest->hostcall_thunk_start))
        return -1;
    if (driver_compat_x64_guest_heap_alloc(
            guest, LINUX_WORK_CALLBACK_STACK_SIZE, &stack) != 0)
        return -1;
    if (stack > UINT32_MAX) {
        (void)driver_compat_x64_guest_heap_free(guest, stack);
        return -1;
    }
#ifdef DRIVER_COMPAT_LINUX_TIMECOUNTER_TEST
    deadline = 0U;
#else
    deadline = linux_callback_deadline_after_ticks(LINUX_WORK_CALLBACK_MAX_TICKS);
#endif
    runner->timecounter_callback_active = 1U;
    status = driver_compat_x64_call_nested(
        (driver_compat_x64_instance_t *)(uintptr_t)guest, (uint32_t)callback,
        arguments, (uint32_t)stack, LINUX_WORK_CALLBACK_STACK_SIZE,
        LINUX_WORK_CALLBACK_FUEL, deadline, invoke_shim, (void *)binding, sample);
    runner->timecounter_callback_active = 0U;
    if (driver_compat_x64_guest_heap_free(guest, stack) != 0) status = -1;
    return status;
}

static int shim_timecounter(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    driver_compat_linux_runner_context_t *runner = runner_context_from(context);
    linux_guest_timecounter_t tc;
    linux_guest_cyclecounter_t cc;
    uint64_t tc_address, delta, scaled, sample;
    if (!runner || !guest || !return_value) return -1;
    tc_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    if (!tc_address || !guest_span_ok(guest, tc_address, sizeof(tc),
            shim_id != DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_CYC2TIME))
        return -1;
    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_INIT) {
        tc.cc = guest->gpr[DRIVER_COMPAT_X64_RSI];
        if (linux_timecounter_read_cc(guest, tc.cc, &cc) != 0 ||
            linux_timecounter_sample(runner, guest, tc.cc, cc.read, &sample) != 0)
            return -1;
        tc.cycle_last = sample;
        tc.nsec = guest->gpr[DRIVER_COMPAT_X64_RDX];
        tc.mask = (UINT64_C(1) << cc.shift) - 1U;
        tc.frac = 0U;
        if (driver_compat_x64_guest_copy_to(guest, tc_address, &tc, sizeof(tc)) != 0)
            return -1;
        *return_value = 0U;
        return 0;
    }
    if (driver_compat_x64_guest_copy_from(guest, tc_address, &tc, sizeof(tc)) != 0 ||
        linux_timecounter_read_cc(guest, tc.cc, &cc) != 0 ||
        tc.mask != ((UINT64_C(1) << cc.shift) - 1U) || (tc.frac & ~tc.mask))
        return -1;
    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_READ) {
        if (linux_timecounter_sample(runner, guest, tc.cc, cc.read, &sample) != 0)
            return -1;
        delta = (sample - tc.cycle_last) & cc.mask;
        scaled = delta * cc.mult + tc.frac;
        tc.frac = scaled & tc.mask;
        tc.cycle_last = sample;
        tc.nsec += scaled >> cc.shift;
        if (driver_compat_x64_guest_copy_to(guest, tc_address, &tc, sizeof(tc)) != 0)
            return -1;
        *return_value = tc.nsec;
        return 0;
    }
    if (shim_id != DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_CYC2TIME) return -1;
    sample = guest->gpr[DRIVER_COMPAT_X64_RSI];
    delta = (sample - tc.cycle_last) & cc.mask;
    if (delta > cc.mask / 2U) {
        delta = (tc.cycle_last - sample) & cc.mask;
        *return_value = tc.nsec - ((delta * cc.mult - tc.frac) >> cc.shift);
    } else {
        *return_value = tc.nsec + ((delta * cc.mult + tc.frac) >> cc.shift);
    }
    return 0;
}

/* Linux crc32_le() is the raw reflected CRC-32 update with caller-supplied
 * seed and no implicit initial/final XOR. The 0xedb88320 polynomial and
 * byte-wise update match Linux 6.8. Guest buffers are bounded and copied
 * through the checked guest-memory helpers. */
#define DRIVER_COMPAT_LINUX_CRC32_POLY_LE 0xEDB88320U
static int shim_crc32_le(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t address;
    uint64_t length;
    uint32_t crc;
    uint8_t chunk[1024];
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    crc = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDI];
    address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    length = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!length) {
        *return_value = crc;
        return 0;
    }
    if (length > LINUX_SHIM_SCAN_MAX ||
        !guest_span_ok(guest, address, length, 0))
        return -1;
    while (length) {
        uint32_t chunk_length = length < sizeof(chunk)
            ? (uint32_t)length : (uint32_t)sizeof(chunk);
        if (driver_compat_x64_guest_copy_from(
                guest, address, chunk, chunk_length) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk_length; ++i) {
            crc ^= chunk[i];
            for (uint32_t bit = 0; bit < 8U; ++bit)
                crc = (crc >> 1) ^
                    ((crc & 1U) ? DRIVER_COMPAT_LINUX_CRC32_POLY_LE : 0U);
        }
        address += chunk_length;
        length -= chunk_length;
    }
    *return_value = crc;
    return 0;
}

static uint32_t shim_load_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
        ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static void shim_store_le32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static uint32_t shim_rotate_left32(uint32_t value, unsigned int bits) {
    return (value << bits) | (value >> (32U - bits));
}

static void shim_chacha_quarter_round(
    uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    *a += *b;
    *d = shim_rotate_left32(*d ^ *a, 16U);
    *c += *d;
    *b = shim_rotate_left32(*b ^ *c, 12U);
    *a += *b;
    *d = shim_rotate_left32(*d ^ *a, 8U);
    *c += *d;
    *b = shim_rotate_left32(*b ^ *c, 7U);
}

/* Linux __crypto_xor writes src1[i] ^ src2[i] to dst[i]. The kernel contract
 * permits dst to alias one of the sources, so each chunk is read fully before
 * it is written. The shim validates all guest spans and bounds the operation
 * to LINUX_SHIM_SCAN_MAX bytes. */
static int shim_crypto_xor(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t destination;
    uint64_t source1;
    uint64_t source2;
    uint64_t length;
    uint8_t chunk1[1024];
    uint8_t chunk2[1024];
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    destination = guest->gpr[DRIVER_COMPAT_X64_RDI];
    source1 = guest->gpr[DRIVER_COMPAT_X64_RSI];
    source2 = guest->gpr[DRIVER_COMPAT_X64_RDX];
    length = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!length) {
        *return_value = 0U;
        return 0;
    }
    if (length > LINUX_SHIM_SCAN_MAX ||
        !guest_span_ok(guest, source1, length, 0) ||
        !guest_span_ok(guest, source2, length, 0) ||
        !guest_span_ok(guest, destination, length, 1))
        return -1;
    while (length) {
        uint32_t chunk_length = length < (uint64_t)sizeof(chunk1)
            ? (uint32_t)length : (uint32_t)sizeof(chunk1);
        if (driver_compat_x64_guest_copy_from(
                guest, source1, chunk1, chunk_length) != 0 ||
            driver_compat_x64_guest_copy_from(
                guest, source2, chunk2, chunk_length) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk_length; ++i)
            chunk1[i] ^= chunk2[i];
        if (driver_compat_x64_guest_copy_to(
                guest, destination, chunk1, chunk_length) != 0)
            return -1;
        destination += chunk_length;
        source1 += chunk_length;
        source2 += chunk_length;
        length -= chunk_length;
    }
    *return_value = 0U;
    return 0;
}

static void shim_chacha_permute(uint32_t x[16], uint32_t rounds) {
    for (uint32_t round = 0; round < rounds; round += 2U) {
        shim_chacha_quarter_round(&x[0], &x[4], &x[8], &x[12]);
        shim_chacha_quarter_round(&x[1], &x[5], &x[9], &x[13]);
        shim_chacha_quarter_round(&x[2], &x[6], &x[10], &x[14]);
        shim_chacha_quarter_round(&x[3], &x[7], &x[11], &x[15]);
        shim_chacha_quarter_round(&x[0], &x[5], &x[10], &x[15]);
        shim_chacha_quarter_round(&x[1], &x[6], &x[11], &x[12]);
        shim_chacha_quarter_round(&x[2], &x[7], &x[8], &x[13]);
        shim_chacha_quarter_round(&x[3], &x[4], &x[9], &x[14]);
    }
}

/* Linux chacha_block_generic() permutes the 16-word state, writes the
 * 64-byte little-endian keystream (permuted_state + original_state), then
 * increments state[12] in place. Linux's generic helper accepts 12 or 20
 * rounds; the shim fails closed for other round counts. */
static int shim_chacha_block_generic(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    uint64_t state_address;
    uint64_t stream_address;
    int32_t rounds;
    uint8_t state_bytes[64];
    uint8_t stream_bytes[64];
    uint8_t counter_bytes[4];
    uint32_t state_words[16];
    uint32_t x[16];
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    state_address = guest->gpr[DRIVER_COMPAT_X64_RDI];
    stream_address = guest->gpr[DRIVER_COMPAT_X64_RSI];
    rounds = (int32_t)(uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (rounds != 12 && rounds != 20) return -1;
    if (state_address > UINT64_MAX - 64U ||
        stream_address > UINT64_MAX - 64U)
        return -1;
    /* Linux reads the full state and increments state[12]. */
    if (!guest_span_ok(guest, state_address, 64U, 0) ||
        !guest_span_ok(guest, state_address + 48U, 4U, 1) ||
        !guest_span_ok(guest, stream_address, 64U, 1))
        return -1;
    if (driver_compat_x64_guest_copy_from(
            guest, state_address, state_bytes, 64U) != 0)
        return -1;
    for (uint32_t i = 0; i < 16U; ++i) {
        state_words[i] = shim_load_le32(&state_bytes[i * 4U]);
        x[i] = state_words[i];
    }
    shim_chacha_permute(x, (uint32_t)rounds);
    for (uint32_t i = 0; i < 16U; ++i)
        shim_store_le32(&stream_bytes[i * 4U], x[i] + state_words[i]);
    if (driver_compat_x64_guest_copy_to(
            guest, stream_address, stream_bytes, 64U) != 0)
        return -1;
    state_words[12] += 1U;
    shim_store_le32(counter_bytes, state_words[12]);
    if (driver_compat_x64_guest_copy_to(
            guest, state_address + 48U, counter_bytes, 4U) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

/* Linux hchacha_block_generic() returns the first and last rows of the
 * permutation without feed-forward or a counter update. */
static int shim_hchacha_block_generic(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    (void)context;
    (void)shim_id;
    if (!guest || !return_value) return -1;
    uint64_t state = guest->gpr[DRIVER_COMPAT_X64_RDI];
    uint64_t stream = guest->gpr[DRIVER_COMPAT_X64_RSI];
    int32_t rounds = (int32_t)(uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint8_t input[64], output[32];
    uint32_t x[16];
    if ((rounds != 12 && rounds != 20) ||
        state > UINT64_MAX - sizeof(input) ||
        stream > UINT64_MAX - sizeof(output) ||
        !guest_span_ok(guest, state, sizeof(input), 0) ||
        !guest_span_ok(guest, stream, sizeof(output), 1) ||
        driver_compat_x64_guest_copy_from(guest, state, input, sizeof(input)) != 0)
        return -1;
    for (uint32_t i = 0; i < 16U; ++i)
        x[i] = shim_load_le32(&input[i * 4U]);
    shim_chacha_permute(x, (uint32_t)rounds);
    for (uint32_t i = 0; i < 4U; ++i) {
        shim_store_le32(&output[i * 4U], x[i]);
        shim_store_le32(&output[(i + 4U) * 4U], x[i + 12U]);
    }
    if (driver_compat_x64_guest_copy_to(guest, stream, output, sizeof(output)) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

#define SHIM_EXPORT(name_literal, id, function) \
    {name_literal, (uint32_t)(sizeof(name_literal) - 1U), id, function}

static const driver_compat_linux_shim_export_t builtin_exports[] = {
    SHIM_EXPORT("ethtool_convert_legacy_u32_to_link_mode",
                DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_LEGACY_U32_TO_LINK_MODE,
                shim_ethtool_convert_legacy_u32_to_link_mode),
    SHIM_EXPORT("ethtool_convert_link_mode_to_legacy_u32",
                DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_LINK_MODE_TO_LEGACY_U32,
                shim_ethtool_convert_link_mode_to_legacy_u32),
    SHIM_EXPORT("msleep", DRIVER_COMPAT_LINUX_SHIM_MSLEEP,
                shim_msleep),
    SHIM_EXPORT("msleep_interruptible",
                DRIVER_COMPAT_LINUX_SHIM_MSLEEP_INTERRUPTIBLE,
                shim_msleep_interruptible),
    SHIM_EXPORT("usleep_range_state",
                DRIVER_COMPAT_LINUX_SHIM_USLEEP_RANGE_STATE,
                shim_usleep_range_state),
    SHIM_EXPORT("__udelay", DRIVER_COMPAT_LINUX_SHIM_UDELAY,
                shim_udelay),
    SHIM_EXPORT("__const_udelay", DRIVER_COMPAT_LINUX_SHIM_CONST_UDELAY,
                shim_const_udelay),
    SHIM_EXPORT("memcpy", DRIVER_COMPAT_LINUX_SHIM_MEMCPY, shim_memcpy),
    SHIM_EXPORT("memmove", DRIVER_COMPAT_LINUX_SHIM_MEMMOVE, shim_memmove),
    SHIM_EXPORT("memset", DRIVER_COMPAT_LINUX_SHIM_MEMSET, shim_memset),
    SHIM_EXPORT("memcmp", DRIVER_COMPAT_LINUX_SHIM_MEMCMP, shim_memcmp),
    SHIM_EXPORT("kmalloc", DRIVER_COMPAT_LINUX_SHIM_KMALLOC, shim_kmalloc),
    SHIM_EXPORT("kzalloc", DRIVER_COMPAT_LINUX_SHIM_KMALLOC, shim_kmalloc),
    SHIM_EXPORT("__kmalloc", DRIVER_COMPAT_LINUX_SHIM_KMALLOC, shim_kmalloc),
    SHIM_EXPORT("kmalloc_trace",
                DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
                shim_kmalloc_trace),
    SHIM_EXPORT("kfree", DRIVER_COMPAT_LINUX_SHIM_KFREE, shim_kfree),
    SHIM_EXPORT("devm_kmalloc", DRIVER_COMPAT_LINUX_SHIM_DEVM_KMALLOC,
                shim_devm_kmalloc),
    SHIM_EXPORT("__devm_kmalloc", DRIVER_COMPAT_LINUX_SHIM_DEVM_KMALLOC,
                shim_devm_kmalloc),
    SHIM_EXPORT("devm_kmalloc_array",
                DRIVER_COMPAT_LINUX_SHIM_DEVM_KMALLOC_ARRAY,
                shim_devm_kmalloc_array),
    SHIM_EXPORT("devm_kcalloc",
                DRIVER_COMPAT_LINUX_SHIM_DEVM_KMALLOC_ARRAY,
                shim_devm_kmalloc_array),
    SHIM_EXPORT("devm_kfree", DRIVER_COMPAT_LINUX_SHIM_DEVM_KFREE,
                shim_devm_kfree),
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
    SHIM_EXPORT("csum_ipv6_magic",
                DRIVER_COMPAT_LINUX_SHIM_CSUM_IPV6_MAGIC,
                shim_csum_ipv6_magic),
    SHIM_EXPORT("_find_next_bit",
                DRIVER_COMPAT_LINUX_SHIM_FIND_NEXT_BIT,
                shim_find_next_bit),
    SHIM_EXPORT("__stack_chk_fail",
                DRIVER_COMPAT_LINUX_SHIM_COMPILER_FAIL_STOP,
                shim_compiler_fail_stop),
    SHIM_EXPORT("__ubsan_handle_load_invalid_value",
                DRIVER_COMPAT_LINUX_SHIM_COMPILER_FAIL_STOP,
                shim_compiler_fail_stop),
    SHIM_EXPORT("__ubsan_handle_out_of_bounds",
                DRIVER_COMPAT_LINUX_SHIM_COMPILER_FAIL_STOP,
                shim_compiler_fail_stop),
    SHIM_EXPORT("__ubsan_handle_shift_out_of_bounds",
                DRIVER_COMPAT_LINUX_SHIM_COMPILER_FAIL_STOP,
                shim_compiler_fail_stop),
    SHIM_EXPORT("fortify_panic",
                DRIVER_COMPAT_LINUX_SHIM_COMPILER_FAIL_STOP,
                shim_compiler_fail_stop),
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
    SHIM_EXPORT("netdev_err", DRIVER_COMPAT_LINUX_SHIM_NETDEV_DIAGNOSTIC,
                shim_netdev_diagnostic_drop),
    SHIM_EXPORT("__dynamic_netdev_dbg",
                DRIVER_COMPAT_LINUX_SHIM_DYNAMIC_NETDEV_DBG,
                shim_dynamic_netdev_dbg),
    SHIM_EXPORT("_dev_err", DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
                shim_dev_err),
    SHIM_EXPORT("_dev_info", DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
                shim_dev_err),
    SHIM_EXPORT("_dev_notice", DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
                shim_dev_err),
    SHIM_EXPORT("_dev_warn", DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
                shim_dev_err),
    SHIM_EXPORT("dev_warn", DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
                shim_dev_err),
    SHIM_EXPORT("dev_err", DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
                shim_dev_err),
    SHIM_EXPORT("dev_driver_string",
                DRIVER_COMPAT_LINUX_SHIM_DEV_DRIVER_STRING,
                shim_dev_driver_string),
    SHIM_EXPORT("__warn_printk",
                DRIVER_COMPAT_LINUX_SHIM_WARN_PRINTK,
                shim_warn_printk),
    SHIM_EXPORT("skb_clone_tx_timestamp",
                DRIVER_COMPAT_LINUX_SHIM_SKB_CLONE_TX_TIMESTAMP,
                shim_skb_clone_tx_timestamp),
    SHIM_EXPORT("skb_tstamp_tx",
                DRIVER_COMPAT_LINUX_SHIM_SKB_TSTAMP_TX,
                shim_skb_tstamp_tx),
    SHIM_EXPORT("net_ratelimit",
                DRIVER_COMPAT_LINUX_SHIM_NET_RATELIMIT,
                shim_net_ratelimit),
    SHIM_EXPORT("netdev_rss_key_fill",
                DRIVER_COMPAT_LINUX_SHIM_NETDEV_RSS_KEY_FILL,
                shim_netdev_rss_key_fill),
    SHIM_EXPORT("is_vmalloc_addr",
                DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR,
                shim_is_vmalloc_addr),
    SHIM_EXPORT("netdev_info", DRIVER_COMPAT_LINUX_SHIM_NETDEV_DIAGNOSTIC,
                shim_netdev_diagnostic_drop),
    SHIM_EXPORT("netdev_warn", DRIVER_COMPAT_LINUX_SHIM_NETDEV_DIAGNOSTIC,
                shim_netdev_diagnostic_drop),
    SHIM_EXPORT("print_hex_dump",
                DRIVER_COMPAT_LINUX_SHIM_PRINT_HEX_DUMP,
                shim_print_hex_dump),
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
    SHIM_EXPORT("iowrite16_rep",
                DRIVER_COMPAT_LINUX_SHIM_IOWRITE16_REP_DENIED,
                shim_unleased_eeprom_rep_io_denied),
    SHIM_EXPORT("ioread16_rep",
                DRIVER_COMPAT_LINUX_SHIM_IOREAD16_REP_DENIED,
                shim_unleased_eeprom_rep_io_denied),
    SHIM_EXPORT("pci_iomap", DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP,
                shim_pci_iomap),
    SHIM_EXPORT("pci_ioremap_bar",
                DRIVER_COMPAT_LINUX_SHIM_PCI_IOREMAP_BAR,
                shim_pci_ioremap_bar),
    SHIM_EXPORT("pci_set_mwi", DRIVER_COMPAT_LINUX_SHIM_PCI_SET_MWI,
                shim_pci_set_mwi),
    SHIM_EXPORT("pci_clear_mwi", DRIVER_COMPAT_LINUX_SHIM_PCI_CLEAR_MWI,
                shim_pci_clear_mwi),
    SHIM_EXPORT("pcix_get_mmrbc",
                DRIVER_COMPAT_LINUX_SHIM_PCIX_GET_MMRBC,
                shim_pci_pcix_mmrbc),
    SHIM_EXPORT("pcix_set_mmrbc",
                DRIVER_COMPAT_LINUX_SHIM_PCIX_SET_MMRBC,
                shim_pci_pcix_mmrbc),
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
    SHIM_EXPORT("pcie_capability_read_word",
                DRIVER_COMPAT_LINUX_SHIM_PCIE_CAPABILITY_READ_WORD,
                shim_pcie_capability_read_word),
    SHIM_EXPORT("pcie_capability_read_dword",
                DRIVER_COMPAT_LINUX_SHIM_PCIE_CAPABILITY_READ_DWORD,
                shim_pcie_capability_read_dword),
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
    SHIM_EXPORT("pci_select_bars",
                DRIVER_COMPAT_LINUX_SHIM_PCI_SELECT_BARS,
                shim_pci_select_bars),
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
    SHIM_EXPORT("pci_enable_wake",
                DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE,
                shim_pci_enable_wake),
    SHIM_EXPORT("pci_wake_from_d3",
                DRIVER_COMPAT_LINUX_SHIM_PCI_WAKE_FROM_D3,
                shim_pci_wake_from_d3),
    SHIM_EXPORT("pci_set_power_state",
                DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
                shim_pci_set_power_state),
    SHIM_EXPORT("pci_save_state",
                DRIVER_COMPAT_LINUX_SHIM_PCI_SAVE_STATE,
                shim_pci_save_state),
    SHIM_EXPORT("device_set_wakeup_enable",
                DRIVER_COMPAT_LINUX_SHIM_DEVICE_SET_WAKEUP_ENABLE,
                shim_device_set_wakeup_enable),
    SHIM_EXPORT("netif_carrier_off",
                DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_OFF,
                shim_netif_carrier_off),
    SHIM_EXPORT("netif_carrier_on",
                DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_ON,
                shim_netif_carrier_on),
    SHIM_EXPORT("__SCT__cond_resched",
                DRIVER_COMPAT_LINUX_SHIM_COND_RESCHED_STATIC_CALL,
                shim___sct_cond_resched),
    SHIM_EXPORT("__local_bh_enable_ip",
                DRIVER_COMPAT_LINUX_SHIM_LOCAL_BH_ENABLE_IP,
                shim___local_bh_enable_ip),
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
    SHIM_EXPORT("init_timer_key", DRIVER_COMPAT_LINUX_SHIM_INIT_TIMER_KEY,
                shim_init_timer_key),
    SHIM_EXPORT("mod_timer", DRIVER_COMPAT_LINUX_SHIM_MOD_TIMER,
                shim_mod_timer),
    SHIM_EXPORT("timer_delete_sync", DRIVER_COMPAT_LINUX_SHIM_TIMER_DELETE_SYNC,
                shim_timer_delete_sync),
    SHIM_EXPORT("delayed_work_timer_fn",
                DRIVER_COMPAT_LINUX_SHIM_DELAYED_WORK_TIMER_FN,
                shim_delayed_work_timer_fn),
    SHIM_EXPORT("queue_delayed_work_on",
                DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON,
                shim_queue_delayed_work_on),
    SHIM_EXPORT("cancel_delayed_work_sync",
                DRIVER_COMPAT_LINUX_SHIM_CANCEL_DELAYED_WORK_SYNC,
                shim_cancel_delayed_work_sync),
    SHIM_EXPORT("mod_delayed_work_on",
                DRIVER_COMPAT_LINUX_SHIM_MOD_DELAYED_WORK_ON,
                shim_mod_delayed_work_on),
    SHIM_EXPORT("__alloc_skb", DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB,
                shim_alloc_skb),
    SHIM_EXPORT("__napi_alloc_skb",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB,
                shim_alloc_skb),
    SHIM_EXPORT("__netdev_alloc_skb", DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_SKB,
                shim_netdev_alloc_skb),
    SHIM_EXPORT("napi_get_frags",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_GET_FRAGS,
                shim_napi_get_frags),
    SHIM_EXPORT("napi_gro_frags",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_GRO_FRAGS,
                shim_napi_gro_frags),
    SHIM_EXPORT("alloc_etherdev_mqs",
                DRIVER_COMPAT_LINUX_SHIM_ALLOC_ETHERDEV_MQS,
                shim_alloc_etherdev_mqs),
    SHIM_EXPORT("dev_addr_mod", DRIVER_COMPAT_LINUX_SHIM_DEV_ADDR_MOD,
                shim_dev_addr_mod),
    SHIM_EXPORT("eth_validate_addr",
                DRIVER_COMPAT_LINUX_SHIM_ETH_VALIDATE_ADDR,
                shim_eth_validate_addr),
    SHIM_EXPORT("ethtool_op_get_ts_info",
                DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_GET_TS_INFO,
                shim_ethtool_op_get_ts_info),
    SHIM_EXPORT("synchronize_irq",
                DRIVER_COMPAT_LINUX_SHIM_SYNCHRONIZE_IRQ,
                shim_synchronize_irq),
    SHIM_EXPORT("vzalloc", DRIVER_COMPAT_LINUX_SHIM_VZALLOC,
                shim_vzalloc),
    SHIM_EXPORT("vmalloc", DRIVER_COMPAT_LINUX_SHIM_VMALLOC,
                shim_vmalloc),
    SHIM_EXPORT("vfree", DRIVER_COMPAT_LINUX_SHIM_VFREE,
                shim_vfree),
    SHIM_EXPORT("netif_napi_add_weight",
                DRIVER_COMPAT_LINUX_SHIM_NETIF_NAPI_ADD_WEIGHT,
                shim_netif_napi_add_weight),
    SHIM_EXPORT("napi_enable", DRIVER_COMPAT_LINUX_SHIM_NAPI_ENABLE,
                shim_napi_enable),
    SHIM_EXPORT("napi_disable", DRIVER_COMPAT_LINUX_SHIM_NAPI_DISABLE,
                shim_napi_disable),
    SHIM_EXPORT("netif_device_attach",
                DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_ATTACH,
                shim_netif_device_attach),
    SHIM_EXPORT("netif_device_detach",
                DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_DETACH,
                shim_netif_device_detach),
    SHIM_EXPORT("napi_schedule_prep",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_SCHEDULE_PREP,
                shim_napi_schedule_prep),
    SHIM_EXPORT("__napi_schedule",
                DRIVER_COMPAT_LINUX_SHIM___NAPI_SCHEDULE,
                shim___napi_schedule),
    SHIM_EXPORT("disable_hardirq",
                DRIVER_COMPAT_LINUX_SHIM_DISABLE_HARDIRQ,
                shim_disable_hardirq),
    SHIM_EXPORT("enable_irq", DRIVER_COMPAT_LINUX_SHIM_ENABLE_IRQ,
                shim_enable_irq),
    SHIM_EXPORT("__put_devmap_managed_page_refs",
                DRIVER_COMPAT_LINUX_SHIM_PUT_DEVMAP_PAGE_REFS,
                shim_put_devmap_managed_page_refs),
    SHIM_EXPORT("__folio_put", DRIVER_COMPAT_LINUX_SHIM_FOLIO_PUT,
                shim_folio_put),
    SHIM_EXPORT("skb_put", DRIVER_COMPAT_LINUX_SHIM_SKB_PUT,
                shim_skb_put),
    SHIM_EXPORT("__skb_pad", DRIVER_COMPAT_LINUX_SHIM_SKB_PAD,
                shim_skb_pad),
    SHIM_EXPORT("skb_copy_bits", DRIVER_COMPAT_LINUX_SHIM_SKB_COPY_BITS,
                shim_skb_copy_bits),
    SHIM_EXPORT("__pskb_pull_tail",
                DRIVER_COMPAT_LINUX_SHIM_PSKB_PULL_TAIL,
                shim_pskb_pull_tail),
    SHIM_EXPORT("skb_trim", DRIVER_COMPAT_LINUX_SHIM_SKB_TRIM,
                shim_skb_trim),
    SHIM_EXPORT("___pskb_trim", DRIVER_COMPAT_LINUX_SHIM_PSKB_TRIM,
                shim_pskb_trim),
    SHIM_EXPORT("eth_type_trans",
                DRIVER_COMPAT_LINUX_SHIM_ETH_TYPE_TRANS,
                shim_eth_type_trans),
    SHIM_EXPORT("napi_gro_receive",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_GRO_RECEIVE,
                shim_napi_gro_receive),
    SHIM_EXPORT("napi_build_skb",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_BUILD_SKB,
                shim_napi_build_skb),
    SHIM_EXPORT("__netdev_alloc_frag_align",
                DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_FRAG_ALIGN,
                shim_netdev_alloc_frag_align),
    SHIM_EXPORT("page_frag_free",
                DRIVER_COMPAT_LINUX_SHIM_PAGE_FRAG_FREE,
                shim_page_frag_free),
    SHIM_EXPORT("unregister_netdev",
                DRIVER_COMPAT_LINUX_SHIM_UNREGISTER_NETDEV,
                shim_unregister_netdev),
    SHIM_EXPORT("register_netdev",
                DRIVER_COMPAT_LINUX_SHIM_REGISTER_NETDEV,
                shim_register_netdev),
    SHIM_EXPORT("free_netdev", DRIVER_COMPAT_LINUX_SHIM_FREE_NETDEV,
                shim_free_netdev),
    SHIM_EXPORT("napi_consume_skb",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB,
                shim_napi_consume_skb),
    SHIM_EXPORT("consume_skb", DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
                shim_consume_skb),
    SHIM_EXPORT("kfree_skb_reason",
                DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
                shim_consume_skb),
    SHIM_EXPORT("dev_kfree_skb_any_reason",
                DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
                shim_consume_skb),
    SHIM_EXPORT("dev_kfree_skb_irq_reason",
                DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
                shim_consume_skb),
    SHIM_EXPORT("dql_reset", DRIVER_COMPAT_LINUX_SHIM_DQL_RESET,
                shim_dql_reset),
    SHIM_EXPORT("dql_completed",
                DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED,
                shim_dql_completed),
    SHIM_EXPORT("netif_schedule_queue",
                DRIVER_COMPAT_LINUX_SHIM_NETIF_SCHEDULE_QUEUE,
                shim_netif_schedule_queue),
    SHIM_EXPORT("netif_tx_wake_queue",
                DRIVER_COMPAT_LINUX_SHIM_NETIF_TX_WAKE_QUEUE,
                shim_netif_tx_wake_queue),
    SHIM_EXPORT("napi_complete_done",
                DRIVER_COMPAT_LINUX_SHIM_NAPI_COMPLETE_DONE,
                shim_napi_complete_done),
    SHIM_EXPORT("pskb_expand_head",
                DRIVER_COMPAT_LINUX_SHIM_PSKB_EXPAND_HEAD,
                shim_pskb_expand_head),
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
    SHIM_EXPORT("dma_sync_single_for_cpu",
                DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SINGLE_FOR_CPU,
                shim_dma_sync_single_for_cpu),
    SHIM_EXPORT("dma_sync_single_for_device",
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
    SHIM_EXPORT("textsearch_register",
                DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_REGISTER,
                shim_textsearch_register),
    SHIM_EXPORT("textsearch_unregister",
                DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_UNREGISTER,
                shim_textsearch_unregister),
    SHIM_EXPORT("textsearch_prepare",
                DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_PREPARE,
                shim_textsearch_prepare),
    SHIM_EXPORT("textsearch_destroy",
                DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_DESTROY,
                shim_textsearch_destroy),
    SHIM_EXPORT("textsearch_find_continuous",
                DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_FIND_CONTINUOUS,
                shim_textsearch_find_continuous),
    SHIM_EXPORT("__register_nls",
                DRIVER_COMPAT_LINUX_SHIM_NLS_REGISTER,
                shim_nls_register),
    SHIM_EXPORT("unregister_nls",
                DRIVER_COMPAT_LINUX_SHIM_NLS_UNREGISTER,
                shim_nls_unregister),
    SHIM_EXPORT("crypto_register_shash",
                DRIVER_COMPAT_LINUX_SHIM_CRYPTO_REGISTER_SHASH,
                shim_crypto_register_shash),
    SHIM_EXPORT("crypto_unregister_shash",
                DRIVER_COMPAT_LINUX_SHIM_CRYPTO_UNREGISTER_SHASH,
                shim_crypto_unregister_shash),
    SHIM_EXPORT("crypto_register_shashes",
                DRIVER_COMPAT_LINUX_SHIM_CRYPTO_REGISTER_SHASHES,
                shim_crypto_register_shashes),
    SHIM_EXPORT("crypto_unregister_shashes",
                DRIVER_COMPAT_LINUX_SHIM_CRYPTO_UNREGISTER_SHASHES,
                shim_crypto_unregister_shashes),
    SHIM_EXPORT("crypto_register_alg",
                DRIVER_COMPAT_LINUX_SHIM_CRYPTO_REGISTER_ALG,
                shim_crypto_register_alg),
    SHIM_EXPORT("crypto_unregister_alg",
                DRIVER_COMPAT_LINUX_SHIM_CRYPTO_UNREGISTER_ALG,
                shim_crypto_unregister_alg),
    SHIM_EXPORT("crc32_le", DRIVER_COMPAT_LINUX_SHIM_CRC32_LE,
                shim_crc32_le),
    SHIM_EXPORT("ns_to_timespec64", DRIVER_COMPAT_LINUX_SHIM_NS_TO_TIMESPEC64,
                shim_ns_to_timespec64),
    SHIM_EXPORT("timecounter_init", DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_INIT,
                shim_timecounter),
    SHIM_EXPORT("timecounter_read", DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_READ,
                shim_timecounter),
    SHIM_EXPORT("timecounter_cyc2time",
                DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_CYC2TIME, shim_timecounter),
    SHIM_EXPORT("ktime_get_real_ts64",
                DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_REAL_TS64,
                shim_ktime_get_real_ts64),
    SHIM_EXPORT("ktime_get_with_offset",
                DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_WITH_OFFSET,
                shim_ktime_get_with_offset),
    SHIM_EXPORT("ethtool_op_get_link", DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
                shim_ethtool_op_get_link),
    SHIM_EXPORT("__crypto_xor", DRIVER_COMPAT_LINUX_SHIM_CRYPTO_XOR,
                shim_crypto_xor),
    SHIM_EXPORT("chacha_block_generic",
                DRIVER_COMPAT_LINUX_SHIM_CHACHA_BLOCK_GENERIC,
                shim_chacha_block_generic),
    SHIM_EXPORT("hchacha_block_generic",
                DRIVER_COMPAT_LINUX_SHIM_HCHACHA_BLOCK_GENERIC,
                shim_hchacha_block_generic),
    SHIM_EXPORT("hchacha_block_arch",
                DRIVER_COMPAT_LINUX_SHIM_HCHACHA_BLOCK_GENERIC,
                shim_hchacha_block_generic),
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
            layout->device.size, layout->device.parent, layout->device.bus,
            layout->device.driver, layout->device.driver_data,
            layout->device.class, layout->device.kobj,
            layout->device.init_name,
            layout->kobject.size, layout->kobject.name,
            layout->device_driver.size, layout->device_driver.name,
            layout->device_driver.bus,
            layout->bus_type.size, layout->bus_type.name,
            layout->class.size, layout->class.name,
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
    const uint32_t device_offsets[] = {
        device->parent, device->bus, device->driver,
        device->driver_data, device->class, device->kobj,
        device->init_name,
    };
    const uint32_t device_widths[] = {8U, 8U, 8U, 8U, 8U, 8U, 8U};
    if (!linux_layout_ranges_valid(device->size, device_offsets,
                                   device_widths, 7U))
        return 0;

    const driver_compat_linux_kobject_layout_t *kobject = &layout->kobject;
    const uint32_t kobject_offsets[] = {kobject->name};
    if (!linux_layout_ranges_valid(kobject->size, kobject_offsets,
                                   pointer_widths, 1U) ||
        device->kobj > device->size ||
        kobject->size > device->size - device->kobj)
        return 0;

    const driver_compat_linux_device_driver_layout_t *device_driver =
        &layout->device_driver;
    const uint32_t device_driver_offsets[] = {
        device_driver->name, device_driver->bus,
    };
    if (!linux_layout_ranges_valid(device_driver->size,
                                   device_driver_offsets,
                                   pointer_widths, 2U))
        return 0;
    const driver_compat_linux_bus_type_layout_t *bus_type = &layout->bus_type;
    const uint32_t bus_type_offset[] = {bus_type->name};
    if (!linux_layout_ranges_valid(bus_type->size, bus_type_offset,
                                   pointer_widths, 1U))
        return 0;
    const driver_compat_linux_class_layout_t *class_layout = &layout->class;
    const uint32_t class_offset[] = {class_layout->name};
    if (!linux_layout_ranges_valid(class_layout->size, class_offset,
                                   pointer_widths, 1U))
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

static int linux_profile_delayed_work_layout_valid(
    const driver_compat_linux_shim_profile_t *profile) {
    if (!profile) return 0;
    if (profile->kernel_hz == 0U &&
        profile->kernel_delayed_work_size == 0U &&
        profile->kernel_timer_list_size == 0U &&
        profile->kernel_hlist_node_size == 0U &&
        profile->kernel_delayed_work_work_offset == UINT32_MAX &&
        profile->kernel_delayed_work_timer_offset == UINT32_MAX &&
        profile->kernel_delayed_work_wq_offset == UINT32_MAX &&
        profile->kernel_delayed_work_cpu_offset == UINT32_MAX &&
        profile->kernel_timer_list_entry_offset == UINT32_MAX &&
        profile->kernel_timer_list_expires_offset == UINT32_MAX &&
        profile->kernel_timer_list_function_offset == UINT32_MAX &&
        profile->kernel_timer_list_flags_offset == UINT32_MAX &&
        profile->kernel_hlist_node_next_offset == UINT32_MAX &&
        profile->kernel_hlist_node_pprev_offset == UINT32_MAX)
        return 1;
    return profile->kernel_hz == 1000U &&
        profile->kernel_workqueue_nr_cpus == 8192U &&
        profile->kernel_work_struct_size == 32U &&
        profile->kernel_work_struct_data_offset == 0U &&
        profile->kernel_work_struct_func_offset == 24U &&
        profile->kernel_delayed_work_size == 88U &&
        profile->kernel_delayed_work_work_offset == 0U &&
        profile->kernel_delayed_work_timer_offset == 32U &&
        profile->kernel_delayed_work_wq_offset == 72U &&
        profile->kernel_delayed_work_cpu_offset == 80U &&
        profile->kernel_timer_list_size == 40U &&
        profile->kernel_timer_list_entry_offset == 0U &&
        profile->kernel_timer_list_expires_offset == 16U &&
        profile->kernel_timer_list_function_offset == 24U &&
        profile->kernel_timer_list_flags_offset == 32U &&
        profile->kernel_hlist_node_size == 16U &&
        profile->kernel_hlist_node_next_offset == 0U &&
        profile->kernel_hlist_node_pprev_offset == 8U;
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
        profile->weak_absent_symbol_count > DRIVER_COMPAT_ELF64_IMPORT_MAX ||
        (profile->weak_absent_symbol_count &&
         !profile->weak_absent_symbols) ||
        profile->kernel_percpu_size >
            DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
        profile->kernel_page_offset_base == 0U ||
        profile->kernel_vmemmap_base == 0U ||
        !linux_x64_canonical_address(profile->kernel_page_offset_base) ||
        !linux_x64_canonical_address(profile->kernel_vmemmap_base) ||
        (profile->kernel_page_offset_base & 0xFFFU) ||
        (profile->kernel_vmemmap_base & 0xFFFU) ||
        profile->kernel_page_offset_base == profile->kernel_vmemmap_base ||
        profile->kernel_phys_base !=
            DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE ||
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
        !linux_profile_delayed_work_layout_valid(profile) ||
        (profile->kernel_ethtool_link_mode_mask_nbits != 0U &&
         (profile->kernel_ethtool_link_mode_mask_nbits < 32U ||
          profile->kernel_ethtool_link_mode_mask_nbits > 4096U)) ||
        !linux_skb_layout_profile_field_valid(&profile->kernel_skb_layout) ||
        !linux_dql_layout_profile_field_valid(&profile->kernel_dql_layout) ||
        !linux_qdisc_layout_profile_field_valid(&profile->kernel_qdisc_layout) ||
        !linux_napi_layout_profile_field_valid(&profile->kernel_napi_layout) ||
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
    if (profile->weak_absent_symbol_count) {
        uint8_t module_hash_nonzero = 0U;
        uint8_t symvers_hash_nonzero = 0U;
        for (uint32_t i = 0; i < 32U; ++i) {
            module_hash_nonzero |= profile->module_image_sha256[i];
            symvers_hash_nonzero |= profile->module_symvers_sha256[i];
        }
        if (!module_hash_nonzero || !symvers_hash_nonzero) return 0;
        for (uint32_t i = 0; i < profile->weak_absent_symbol_count; ++i) {
            const driver_compat_linux_weak_absent_symbol_t *entry =
                &profile->weak_absent_symbols[i];
            if (!entry->name || !entry->name_length ||
                entry->name_length >= DRIVER_COMPAT_LINUX_SHIM_NAME_MAX ||
                entry->name[entry->name_length] != '\0' ||
                profile_find_symbol(profile, entry->name,
                                    entry->name_length))
                return 0;
            for (uint32_t j = 0; j < entry->name_length; ++j)
                if (entry->name[j] == '\0') return 0;
            if (i && compare_symbol_names(
                         profile->weak_absent_symbols[i - 1U].name,
                         profile->weak_absent_symbols[i - 1U].name_length,
                         entry->name, entry->name_length) >= 0)
                return 0;
        }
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
    runner->guest_phys_base = profile->kernel_phys_base;
    runner->guest_page_size = DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE;
    runner->guest_struct_page_size = profile->kernel_struct_page_size;
    runner->guest_struct_page_flags_offset =
        profile->kernel_struct_page_flags_offset;
    runner->guest_struct_page_mapcount_offset =
        profile->kernel_struct_page_mapcount_offset;
    runner->guest_struct_page_refcount_offset =
        profile->kernel_struct_page_refcount_offset;
    runner->guest_scatterlist_size = profile->kernel_scatterlist_size;
    runner->guest_sg_dma_length_offset =
        profile->kernel_sg_dma_length_offset;
    runner->guest_sg_chain_enabled = profile->kernel_sg_chain_enabled;
    runner->guest_ethtool_link_mode_mask_nbits =
        profile->kernel_ethtool_link_mode_mask_nbits;
    runner->guest_skb_layout = profile->kernel_skb_layout;
    runner->guest_dql_layout = profile->kernel_dql_layout;
    runner->guest_qdisc_layout = profile->kernel_qdisc_layout;
    runner->guest_napi_layout = profile->kernel_napi_layout;
    runner->pci_layout_version = profile->kernel_pci_layout.version;
    runner->work_struct_size = profile->kernel_work_struct_size;
    runner->work_struct_data_offset =
        profile->kernel_work_struct_data_offset;
    runner->work_struct_func_offset =
        profile->kernel_work_struct_func_offset;
    runner->workqueue_nr_cpus = profile->kernel_workqueue_nr_cpus;
    runner->kernel_hz = profile->kernel_hz;
    runner->delayed_work_size = profile->kernel_delayed_work_size;
    runner->delayed_work_work_offset =
        profile->kernel_delayed_work_work_offset;
    runner->delayed_work_timer_offset =
        profile->kernel_delayed_work_timer_offset;
    runner->delayed_work_wq_offset =
        profile->kernel_delayed_work_wq_offset;
    runner->delayed_work_cpu_offset = profile->kernel_delayed_work_cpu_offset;
    runner->timer_list_size = profile->kernel_timer_list_size;
    runner->timer_list_entry_offset =
        profile->kernel_timer_list_entry_offset;
    runner->timer_list_expires_offset =
        profile->kernel_timer_list_expires_offset;
    runner->timer_list_function_offset =
        profile->kernel_timer_list_function_offset;
    runner->timer_list_flags_offset = profile->kernel_timer_list_flags_offset;
    runner->hlist_node_size = profile->kernel_hlist_node_size;
    runner->hlist_node_next_offset = profile->kernel_hlist_node_next_offset;
    runner->hlist_node_pprev_offset = profile->kernel_hlist_node_pprev_offset;
    binding->profile = profile;
    binding->driver_context = driver_context;
    binding->profile_id = profile->profile_id;
    binding->registry_abi_version = profile->registry_abi_version;
    return 0;
}

int driver_compat_linux_shim_set_kmalloc_seed(
    driver_compat_linux_runner_context_t *runner, uint64_t seed,
    int64_t bytes_received) {
    if (!runner || runner->abi_version !=
                       DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION ||
        runner->random_kmalloc_seed_ready ||
        runner->random_kmalloc_seed_reserved ||
        bytes_received != (int64_t)sizeof(seed))
        return -1;
    runner->random_kmalloc_seed = seed;
    runner->random_kmalloc_seed_ready = 1U;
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

/* Keep module-load failures attributable without making the resolver permissive.
 * The name comes from a bounds-checked ELF string table and is copied into a
 * short stack buffer because SYS_DEBUG_LOG expects a NUL-terminated string. */
static void log_import_resolution_rejection(
    const char *symbol_name, uint32_t symbol_name_length,
    const char *reason) {
    static const char prefix[] = "linux-ko import rejected (";
    char message[160];
    uint32_t output = 0U;
    if (!symbol_name || !symbol_name_length || !reason) return;
    for (uint32_t i = 0U; i < sizeof(prefix) - 1U; ++i)
        message[output++] = prefix[i];
    while (*reason && output < sizeof(message) - 4U)
        message[output++] = *reason++;
    if (output < sizeof(message) - 2U) message[output++] = ')';
    if (output < sizeof(message) - 2U) message[output++] = ':';
    if (output < sizeof(message) - 2U) message[output++] = ' ';
    for (uint32_t i = 0U; i < symbol_name_length &&
                         output < sizeof(message) - 1U; ++i) {
        uint8_t value = (uint8_t)symbol_name[i];
        message[output++] = value >= 0x20U && value <= 0x7eU
            ? (char)value : '?';
    }
    message[output] = '\0';
    (void)syscall1(SYS_DEBUG_LOG, (uint64_t)(uintptr_t)message);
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
            group_entry->symbol_type !=
                DRIVER_COMPAT_LINUX_GROUP_SYMBOL_FUNCTION ||
            !group_import_policy_valid(binding, group_entry,
                                       module_metadata))
            return -1;
        *shim_id = group_entry->shim_id;
        return 0;
    }
    if (!profile_find_symbol(binding->profile, symbol_name,
                             symbol_name_length)) {
        if (weak_absence_contains(binding, symbol_name,
                                  symbol_name_length))
            return DRIVER_COMPAT_ELF64_RESOLVE_ABSENT;
        log_import_resolution_rejection(
            symbol_name, symbol_name_length,
            "not present in verified target export profile");
        return -1;
    }
    if (!module_import_policy_valid(binding, symbol_name,
                                    symbol_name_length, module_metadata))
    {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "export policy");
        return -1;
    }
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
    {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "workqueue ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "netif_schedule_queue",
            sizeof("netif_schedule_queue") - 1U) &&
        !linux_qdisc_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "qdisc ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "netif_tx_wake_queue",
            sizeof("netif_tx_wake_queue") - 1U) &&
        !linux_qdisc_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "qdisc ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "napi_complete_done",
            sizeof("napi_complete_done") - 1U) &&
        !linux_napi_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "NAPI ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "skb_put",
            sizeof("skb_put") - 1U) &&
        !linux_skb_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "skb ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "skb_trim",
            sizeof("skb_trim") - 1U) &&
        !linux_skb_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "skb ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "eth_type_trans",
            sizeof("eth_type_trans") - 1U) &&
        !linux_skb_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "skb/net_device ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "napi_gro_receive",
            sizeof("napi_gro_receive") - 1U) &&
        (!linux_napi_profile_valid(
             (const driver_compat_linux_runner_context_t *)
                 binding->driver_context) ||
         !linux_skb_profile_valid(
             (const driver_compat_linux_runner_context_t *)
                 binding->driver_context))) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "NAPI/SKB ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "napi_get_frags",
            sizeof("napi_get_frags") - 1U) &&
        (!linux_napi_profile_valid(
             (const driver_compat_linux_runner_context_t *)
                 binding->driver_context) ||
         !linux_skb_profile_valid(
             (const driver_compat_linux_runner_context_t *)
                 binding->driver_context))) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "NAPI/SKB ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "__napi_schedule",
            sizeof("__napi_schedule") - 1U) &&
        !linux_napi_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "NAPI scheduling profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "napi_gro_frags",
            sizeof("napi_gro_frags") - 1U) &&
        (!linux_napi_profile_valid(
             (const driver_compat_linux_runner_context_t *)
                 binding->driver_context) ||
         !linux_skb_profile_valid(
             (const driver_compat_linux_runner_context_t *)
                 binding->driver_context))) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "NAPI/SKB ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length,
            "__put_devmap_managed_page_refs",
            sizeof("__put_devmap_managed_page_refs") - 1U) &&
        !linux_skb_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "struct page ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "__folio_put",
            sizeof("__folio_put") - 1U) &&
        !linux_skb_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "folio/struct page profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "register_netdev",
            sizeof("register_netdev") - 1U) &&
        (!linux_skb_profile_valid(
             (const driver_compat_linux_runner_context_t *)
                 binding->driver_context) ||
         !linux_pci_layout_valid(
             &binding->profile->kernel_pci_layout))) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "netdev/PCI ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "unregister_netdev",
            sizeof("unregister_netdev") - 1U) &&
        !linux_skb_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "netdev ABI profile");
        return -1;
    }
    if (bounded_string_matches(
            symbol_name, symbol_name_length, "free_netdev",
            sizeof("free_netdev") - 1U) &&
        !linux_skb_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "netdev ABI profile");
        return -1;
    }
#ifdef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
    if ((bounded_string_matches(symbol_name, symbol_name_length,
                                "__pci_register_driver",
                                sizeof("__pci_register_driver") - 1U) ||
         bounded_string_matches(symbol_name, symbol_name_length,
                                "pci_unregister_driver",
                                sizeof("pci_unregister_driver") - 1U)) &&
        binding->profile->kernel_pci_layout.version != 1U)
    {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length, "PCI ABI layout profile");
        return -1;
    }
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
    if (selected_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID) {
        uint32_t data_slot = UINT32_MAX;
        uint64_t data_value = 0U;
        const driver_compat_linux_kernel_symbol_crc_t *symbol =
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
        if (symbol && symbol->percpu_offset !=
                DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU)
            return -1; /* The loader's per-CPU resolver handles this import. */
        if (resolve_kernel_data_import(
                (void *)binding, symbol_name, symbol_name_length,
                module_metadata, &data_slot, &data_value) != 0)
            log_import_resolution_rejection(
                symbol_name, symbol_name_length, "no implemented shim");
        return -1;
    }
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
        !percpu_offset || !module_metadata)
        return -1;
    if (!profile_find_symbol(binding->profile, symbol_name,
                             symbol_name_length))
        return weak_absence_contains(binding, symbol_name, symbol_name_length)
            ? DRIVER_COMPAT_ELF64_RESOLVE_ABSENT : -1;
    if (!module_import_policy_valid(binding, symbol_name,
                                    symbol_name_length, module_metadata)) {
        log_import_resolution_rejection(symbol_name, symbol_name_length,
                                        "per-CPU symbol policy rejected");
        return -1;
    }
    entry = profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
    if (!entry) return -1;
    if (entry->percpu_offset ==
            DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU) {
        if (bounded_string_matches(symbol_name, symbol_name_length,
                                   "softnet_data",
                                   sizeof("softnet_data") - 1U))
            log_import_resolution_rejection(
                symbol_name, symbol_name_length,
                "softnet_data missing per-CPU allowlist entry");
        return -1;
    }
    if (entry->percpu_offset >= binding->profile->kernel_percpu_size) {
        log_import_resolution_rejection(symbol_name, symbol_name_length,
                                        "per-CPU offset outside profile");
        return -1;
    }
    *percpu_offset = entry->percpu_offset;
    return 0;
}

static int resolve_kernel_data_import(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *slot_out, uint64_t *value_out) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    if (!binding || !symbol_name || !symbol_name_length ||
        !slot_out || !value_out || !module_metadata)
        return -1;
    const driver_compat_linux_group_export_t *group_entry =
        group_find_export(binding, symbol_name, symbol_name_length);
    if (group_entry && group_entry->symbol_type ==
            DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT) {
        if (!binding_valid(binding) || !group_entry->shared_guest_address ||
            group_entry->shared_guest_address > UINT32_MAX ||
            (group_entry->provider_index != binding->group_module_index &&
             (!group_entry->resolved ||
              !group_import_policy_valid(binding, group_entry,
                                         module_metadata))))
            return -1;
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_SHARED_ADDRESS;
        *value_out = group_entry->shared_guest_address;
        return 0;
    }
    if (!binding_valid(binding) ||
        !profile_find_symbol(binding->profile, symbol_name,
                             symbol_name_length))
        return weak_absence_contains(binding, symbol_name, symbol_name_length)
            ? DRIVER_COMPAT_ELF64_RESOLVE_ABSENT : -1;
    if (!module_import_policy_valid(binding, symbol_name,
                                    symbol_name_length, module_metadata))
        return -1;
    /* Each DBT instance currently executes on one virtual CPU. Its pcpu_hot
     * shadow reports CPU 0 and the workqueue service accepts CPU 0 only.
     * Publish that topology for the pinned 8192-bit Ubuntu cpumask ABI.
     * CPU hotplug and cross-vCPU execution are not implemented here. */
    if ((symbol_name_length == sizeof("__cpu_online_mask") - 1U &&
         bounded_string_matches(symbol_name, symbol_name_length,
                                "__cpu_online_mask",
                                sizeof("__cpu_online_mask") - 1U)) ||
        (symbol_name_length == sizeof("nr_cpu_ids") - 1U &&
         bounded_string_matches(symbol_name, symbol_name_length,
                                "nr_cpu_ids", sizeof("nr_cpu_ids") - 1U))) {
        const driver_compat_linux_runner_context_t *runner =
            runner_context_from(binding->driver_context);
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
        int is_mask = bounded_string_matches(
            symbol_name, symbol_name_length, "__cpu_online_mask",
            sizeof("__cpu_online_mask") - 1U);
        uint32_t expected_crc = is_mask ? UINT32_C(0x5a5a2271)
                                        : UINT32_C(0x017de3d5);
        if (binding->group_module_count ||
            binding->profile->profile_id != UINT64_C(0x680031) ||
            !entry || entry->crc != expected_crc ||
            entry->percpu_offset !=
                DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU ||
            !linux_workqueue_profile_valid(runner) ||
            runner->workqueue_nr_cpus != 8192U)
            return -1;
        *slot_out = is_mask ? DRIVER_COMPAT_ELF64_KERNEL_DATA_CPU_ONLINE_MASK
                            : DRIVER_COMPAT_ELF64_KERNEL_DATA_NR_CPU_IDS;
        *value_out = 1U;
        return 0;
    }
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
    /* This runner has a synthetic direct-map/vmemmap but no mapped guest
     * Linux kernel image. In pinned x86-64 __phys_addr_nodebug, direct-map
     * addresses take (__START_KERNEL_map - PAGE_OFFSET), so phys_base is not
     * consulted for tracked pages. The 4 GiB synthetic base places absent
     * kernel-image pages outside the mapped vmemmap/page-allocation window;
     * the DMA lease gate rejects them. */
    if (symbol_name_length == sizeof("phys_base") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length,
                               "phys_base", sizeof("phys_base") - 1U)) {
        const driver_compat_linux_runner_context_t *runner =
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context;
        if (!runner || runner->guest_phys_base !=
                DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE ||
            binding->profile->kernel_phys_base !=
                DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE ||
            runner->guest_page_offset_base !=
                UINT64_C(0xffff888000000000) ||
            runner->guest_vmemmap_base !=
                UINT64_C(0xffffea0000000000) ||
            !linux_skb_profile_valid(runner))
            return -1;
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_PHYS_BASE;
        *value_out = runner->guest_phys_base;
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
    if (symbol_name_length == sizeof("jiffies") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length, "jiffies",
                               sizeof("jiffies") - 1U) &&
        linux_delayed_work_profile_valid(
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context)) {
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_JIFFIES;
        *value_out = 0U; /* Host refreshes this read-only slot per guest step. */
        return 0;
    }
    /* Ubuntu 6.8.0-31 exports system_state at System.map KVA
     * ffffffff83842c04 (enum system_states, sizeof(int)); the module reads
     * it only in e1000_shutdown to compare against SYSTEM_POWER_OFF=5. The
     * guest has no kernel direct-map image, so use a private read-only data
     * slot whose value reflects this runner's supported current state: the
     * OS is running. Suspend/power-off transitions remain unsupported. */
    if (symbol_name_length == sizeof("system_state") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length,
                               "system_state",
                               sizeof("system_state") - 1U)) {
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
        if (binding->profile->profile_id != UINT64_C(0x680031) ||
            !entry || entry->crc != UINT32_C(0xf7370f56) ||
            entry->percpu_offset !=
                DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU)
            return -1;
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_SYSTEM_STATE;
        *value_out = 3U; /* SYSTEM_RUNNING; no power transition supported. */
        return 0;
    }
    /* This pinned e1000 build has module_param descriptors in __param and
     * rodata, but this runner has no module-argument parser. Preserve the
     * exact 32-byte const kernel_param_ops metadata object as inert zeroed
     * storage. The ELF loader permits these imports only from read-only,
     * non-executable sections; no set/get callback is provided or implied. */
    if ((symbol_name_length == sizeof("param_ops_int") - 1U &&
         bounded_string_matches(symbol_name, symbol_name_length,
                                "param_ops_int",
                                sizeof("param_ops_int") - 1U)) ||
        (symbol_name_length == sizeof("param_ops_uint") - 1U &&
         bounded_string_matches(symbol_name, symbol_name_length,
                                "param_ops_uint",
                                sizeof("param_ops_uint") - 1U)) ||
        (symbol_name_length == sizeof("param_array_ops") - 1U &&
         bounded_string_matches(symbol_name, symbol_name_length,
                                "param_array_ops",
                                sizeof("param_array_ops") - 1U))) {
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
        uint32_t expected_crc;
        uint32_t slot;
        if (bounded_string_matches(symbol_name, symbol_name_length,
                                   "param_ops_int",
                                   sizeof("param_ops_int") - 1U)) {
            expected_crc = UINT32_C(0x50e8195b);
            slot = DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT;
        } else if (bounded_string_matches(
                       symbol_name, symbol_name_length, "param_ops_uint",
                       sizeof("param_ops_uint") - 1U)) {
            expected_crc = UINT32_C(0xe22453ec);
            slot = DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_UINT;
        } else {
            expected_crc = UINT32_C(0x337bcf92);
            slot = DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_ARRAY_OPS;
        }
        if (binding->group_module_count ||
            binding->profile->profile_id != UINT64_C(0x680031) ||
            !entry || entry->crc != expected_crc ||
            entry->percpu_offset !=
                DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU ||
            !module_import_policy_valid(binding, symbol_name,
                                        symbol_name_length,
                                        module_metadata))
            return -1;
        *slot_out = slot;
        *value_out = 0U;
        return 0;
    }
    /* CONFIG_HUGETLB_PAGE_OPTIMIZE_VMEMMAP is enabled in the pinned kernel,
     * but DEFAULT_ON is disabled. This module references the key only from
     * six __jump_table records; every corresponding static-branch site is
     * emitted as its default-false NOP. The OS has no huge-page vmemmap
     * facility and will never enable this key. Store the exact false key
     * initializer (enabled=0,type=0) for metadata relocation only. */
    if (symbol_name_length ==
            sizeof("hugetlb_optimize_vmemmap_key") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length,
                                "hugetlb_optimize_vmemmap_key",
                                sizeof("hugetlb_optimize_vmemmap_key") - 1U)) {
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
        if (binding->group_module_count ||
            binding->profile->profile_id != UINT64_C(0x680031) ||
            !entry || entry->crc != UINT32_C(0xbcb36fe4) ||
            entry->percpu_offset !=
                DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU ||
            !module_import_policy_valid(binding, symbol_name,
                                        symbol_name_length,
                                        module_metadata)) {
            log_import_resolution_rejection(
                symbol_name, symbol_name_length,
                "hugetlb static-key profile/CRC/policy");
            return -1;
        }
        *slot_out =
            DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY;
        *value_out = 0U;
        return 0;
    }
    /* CONFIG_ZONE_DEVICE and CONFIG_FS_DAX are enabled in the target, but
     * this OS exposes neither ZONE_DEVICE pages nor DAX. Linux declares this
     * key false; e1000 references it only from two __jump_table records. */
    if (symbol_name_length == sizeof("devmap_managed_key") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length,
                                "devmap_managed_key",
                                sizeof("devmap_managed_key") - 1U)) {
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
        if (binding->group_module_count ||
            binding->profile->profile_id != UINT64_C(0x680031) ||
            !entry || entry->crc != UINT32_C(0x587f22d7) ||
            entry->percpu_offset !=
                DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU ||
            !module_import_policy_valid(binding, symbol_name,
                                        symbol_name_length,
                                        module_metadata)) {
            log_import_resolution_rejection(
                symbol_name, symbol_name_length,
                "devmap static-key profile/CRC/policy");
            return -1;
        }
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY;
        *value_out = 0U;
        return 0;
    }
    if ((symbol_name_length == sizeof("random_kmalloc_seed") - 1U &&
         bounded_string_matches(symbol_name, symbol_name_length,
                                "random_kmalloc_seed",
                                sizeof("random_kmalloc_seed") - 1U)) ||
        (symbol_name_length == sizeof("kmalloc_caches") - 1U &&
         bounded_string_matches(symbol_name, symbol_name_length,
                                "kmalloc_caches",
                                sizeof("kmalloc_caches") - 1U))) {
        const driver_compat_linux_runner_context_t *runner =
            (const driver_compat_linux_runner_context_t *)
                binding->driver_context;
        if (!runner || !runner->random_kmalloc_seed_ready ||
            runner->random_kmalloc_seed_reserved ||
            !linux_skb_profile_valid(runner) ||
            runner->guest_struct_page_size != 64U ||
            runner->guest_page_offset_base !=
                UINT64_C(0xffff888000000000) ||
            runner->guest_vmemmap_base !=
                UINT64_C(0xffffea0000000000))
            return -1;
        if (bounded_string_matches(symbol_name, symbol_name_length,
                                   "random_kmalloc_seed",
                                   sizeof("random_kmalloc_seed") - 1U)) {
            *slot_out =
                DRIVER_COMPAT_ELF64_KERNEL_DATA_RANDOM_KMALLOC_SEED;
            *value_out = runner->random_kmalloc_seed;
            return 0;
        }
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_KMALLOC_CACHES;
        *value_out = 0U;
        return 0;
    }
    /* Linux exports its character-classification table as data. The loader
     * keeps a read-only guest copy of the exact Linux 6.8 encoding; modules
     * such as ts_kmp import it directly. The module CRC is still checked by
     * the loader's version validator after this resolution. */
    if (symbol_name_length == sizeof("_ctype") - 1U &&
        bounded_string_matches(symbol_name, symbol_name_length, "_ctype",
                               sizeof("_ctype") - 1U)) {
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            profile_find_symbol(binding->profile, symbol_name,
                                symbol_name_length);
        if (!entry ||
            entry->percpu_offset !=
                DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU ||
            !module_import_policy_valid(binding, symbol_name,
                                        symbol_name_length,
                                        module_metadata))
            return -1;
        *slot_out = DRIVER_COMPAT_ELF64_KERNEL_DATA_CTYPE;
        *value_out = 0U;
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
    if (!profile_symbol) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length,
            "module CRC symbol absent from target profile");
        return -1;
    }
    if (profile_symbol->crc != module_crc) {
        log_import_resolution_rejection(
            symbol_name, symbol_name_length,
            "module CRC differs from target profile");
        return -1;
    }
    return 0;
}

static int link_kernel_has_symbol(void *context, const char *name, uint32_t size) {
    const driver_compat_linux_shim_binding_t *binding = context;
    if (!binding_valid(binding) || !name || !size) return -1;
    return profile_find_symbol(binding->profile, name, size) != 0;
}

static int link_validate_module(void *context, const uint8_t *file, uint64_t size,
                                const uint8_t digest[32]) {
    const driver_compat_linux_shim_binding_t *binding = context;
    if (!binding_valid(binding) || !file || !size || size > SIZE_MAX || !digest) return -1;
    const driver_compat_linux_shim_profile_t *profile = binding->profile;
    /* The special e1000 layout slots and weak-absence evidence are bound to
     * the exact module image, even when a separate group manifest is supplied. */
    if (profile->profile_id == UINT64_C(0x680031) &&
        !linux_bytes_equal(digest, profile->module_image_sha256, 32U)) return -1;
    if (profile->weak_absent_symbol_count && driver_compat_linux_weak_absence_verify(
            file, size, profile->module_image_sha256, profile->module_symvers_sha256,
            profile->weak_absent_symbols, profile->weak_absent_symbol_count)) return -1;
    return 0;
}

int driver_compat_linux_shim_link_policy_init(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_linux_link_policy_t *policy) {
    if (!policy || !binding_valid(binding) || !profile_valid(binding->profile) ||
        module_range_overlaps(policy, sizeof(*policy), binding, sizeof(*binding)) ||
        module_range_overlaps(policy, sizeof(*policy), binding->profile, sizeof(*binding->profile)))
        return -1;
    *policy = (driver_compat_linux_link_policy_t){
        .vermagic = binding->profile->vermagic,
        .kernel_percpu_size = binding->profile->kernel_percpu_size,
        .context = (void *)binding,
        .resolve_import = resolve_import,
        .resolve_percpu = resolve_percpu_import,
        .resolve_kernel_data = resolve_kernel_data_import,
        .validate_crc = validate_symbol_crc,
        .kernel_has_symbol = link_kernel_has_symbol,
        .helpers = linux_hostcall_dependencies,
        .helper_count = sizeof(linux_hostcall_dependencies) / sizeof(linux_hostcall_dependencies[0]),
        .validate_module = link_validate_module,
    };
    return 0;
}

static int invoke_shim(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    const driver_compat_linux_shim_binding_t *binding =
        (const driver_compat_linux_shim_binding_t *)context;
    if (!binding_valid(binding) || !guest || !return_value ||
        guest->hostcall_profile_id != binding->profile_id)
        return -1;
    if (shim_id == DRIVER_COMPAT_LINUX_SHIM_TEXTSEARCH_LINEAR_DATA)
        return shim_textsearch_linear_data(binding->driver_context, guest, return_value);
    for (uint32_t i = 0; i < BUILTIN_EXPORT_COUNT; ++i) {
        const driver_compat_linux_shim_export_t *entry = &builtin_exports[i];
        if (entry->shim_id == shim_id) {
            int status = entry->handler(binding->driver_context, shim_id, guest,
                                        return_value);
#ifndef DRIVER_COMPAT_LINUX_HOST_TEST
            if (status != 0) {
                char message[] = "linux-ko: rejected shim 0x00000000";
                static const char hex[] = "0123456789abcdef";
                for (uint32_t j = 0; j < 8U; ++j)
                    message[sizeof(message) - 2U - j] = hex[(shim_id >> (j * 4U)) & 15U];
                (void)syscall1(SYS_DEBUG_LOG, (uint64_t)message);
            }
#endif
            return status;
        }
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
    /* The inert param_ops metadata slots below are only valid for the exact
     * Ubuntu 6.8.0-31 e1000 object whose __param references were audited.
     * Bind that narrow data-object compatibility to the actual input bytes,
     * even for profiles with no weak-absence entries. */
    if (binding->profile->profile_id == UINT64_C(0x680031) &&
        !binding->group_module_count) {
        uint8_t module_digest[32];
        if (!file || !file_size || file_size > SIZE_MAX ||
            driver_compat_sha256_digest(file, (size_t)file_size,
                                        module_digest) != 0 ||
            !linux_bytes_equal(module_digest,
                               binding->profile->module_image_sha256,
                               sizeof(module_digest))) {
            (void)syscall1(SYS_DEBUG_LOG,
                           (uint64_t)"linux-ko: module SHA-256 mismatch");
            return -1;
        }
    }
    if (binding->profile->weak_absent_symbol_count) {
        if (driver_compat_linux_weak_absence_verify(
                file, file_size, binding->profile->module_image_sha256,
                binding->profile->module_symvers_sha256,
                binding->profile->weak_absent_symbols,
                binding->profile->weak_absent_symbol_count) != 0) {
            (void)syscall1(SYS_DEBUG_LOG,
                           (uint64_t)"linux-ko: weak-absence manifest rejected");
            return -1;
        }
    }
    if (driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
            instance, file, file_size, binding->profile->vermagic,
            resolve_import, resolve_percpu_import, resolve_kernel_data_import,
            binding->profile->kernel_percpu_size, validate_symbol_crc,
            binding->group_module_count ? group_export_filter : 0,
            binding->group_module_count ? (void *)binding : 0,
            (void *)binding, code_scratch, code_capacity, data_scratch,
            data_capacity, image_info, linux_hostcall_dependencies,
            sizeof(linux_hostcall_dependencies) / sizeof(linux_hostcall_dependencies[0])) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"linux-ko: ELF relocation/profile validation failed");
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

    if (runner->dev_driver_string_empty) {
        if (driver_compat_x64_guest_heap_free_alias_quiescent(
                instance, runner->dev_driver_string_empty) != 0)
            return -1;
        runner->dev_driver_string_empty = 0U;
    }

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
    /* Bus mastering is device-wide. Reject mixed ownership before changing
     * hardware state or releasing any mappings. */
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX; ++i) {
        const driver_compat_linux_dma_allocation_t *allocation =
            &runner->dma_allocations[i];
        if (!allocation->active) continue;
        if (!linux_dma_allocation_owned_by(allocation, instance)) return -1;
        active_count++;
    }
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
    if (linux_dma_tx_pool_destroy(runner) != 0) return -1;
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

int driver_compat_linux_shim_cleanup_devm(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)))
        return -1;
    return linux_devm_release_device(runner, instance, 0U, 1);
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
    if ((image_info.init_offset != DRIVER_COMPAT_ELF64_ENTRY_ABSENT &&
         image_info.init_offset >= instance->code_size) ||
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
        module->instance->state != DRIVER_COMPAT_X64_READY) {
        if (module && module->state == DRIVER_COMPAT_LINUX_MODULE_LOADED)
            module->state = DRIVER_COMPAT_LINUX_MODULE_FAILED;
        return -1;
    }
    if (module->init_entry == DRIVER_COMPAT_ELF64_ENTRY_ABSENT) {
        /* Linux modules without module_init() become active after relocation.
         * Leave the DBT instance idle (halted) so later callback services and
         * an optional cleanup_module can run without a synthetic init call. */
        module->init_status = 0;
        module->instance->state = DRIVER_COMPAT_X64_HALTED;
        module->state = DRIVER_COMPAT_LINUX_MODULE_ACTIVE;
        return 0;
    }
    if (driver_compat_x64_start(module->instance, module->init_entry,
                                fuel) != 0) {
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
    if (module && module->state == DRIVER_COMPAT_LINUX_MODULE_ACTIVE &&
        module->init_entry == DRIVER_COMPAT_ELF64_ENTRY_ABSENT)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_INITIALIZED;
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
            (void)syscall1(SYS_DEBUG_LOG,
                (uint64_t)"driver-compat: guest hostcall rejected");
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
                char message[] = "driver-compat: init returned 0x00000000";
                static const char hex[] = "0123456789abcdef";
                uint32_t value = (uint32_t)module->init_status;
                for (uint32_t i = 0; i < 8U; ++i)
                    message[sizeof(message) - 2U - i] = hex[(value >> (i * 4U)) & 15U];
                (void)syscall1(SYS_DEBUG_LOG, (uint64_t)message);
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
    (void)syscall1(SYS_DEBUG_LOG,
        (uint64_t)"driver-compat: guest execution faulted");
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

int driver_compat_linux_shim_take_timer_at(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t now,
    uint64_t *timer_address_out, uint32_t *callback_entry_out) {
    driver_compat_linux_runner_context_t *runner;
    uint32_t selected = UINT32_MAX;
    if (!binding_valid(binding) || !instance || !timer_address_out ||
        !callback_entry_out ||
        !(runner = runner_context_from(binding->driver_context)) ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        runner->active_work_address || runner->active_work_generation ||
        (runner->delayed_work_runtime_active &&
         !linux_generation_owned(
             runner->timer_runtime_owner_generation, instance)))
        return -1;
    *timer_address_out = 0U;
    *callback_entry_out = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TIMER_MAX; ++i) {
        const driver_compat_linux_timer_t *item = &runner->timers[i];
        if (!item->state) continue;
        if (!item->owner_generation) return -1;
        if (!linux_generation_owned(item->owner_generation, instance)) continue;
        if (item->state == DRIVER_COMPAT_LINUX_TIMER_RUNNING) return -1;
        if (item->state != DRIVER_COMPAT_LINUX_TIMER_PENDING || item->rearmed ||
            item->reserved || !item->address ||
            !linux_timer_callback_valid(instance, item->callback_entry))
            return -1;
        if (item->deadline_ticks <= now &&
            (selected == UINT32_MAX ||
             item->deadline_ticks < runner->timers[selected].deadline_ticks))
            selected = i;
    }
    if (selected == UINT32_MAX) return 0;
    driver_compat_linux_timer_t *item = &runner->timers[selected];
    uint64_t callback;
    if (linux_timer_read_callback(runner, instance, item->address, &callback) != 0 ||
        callback != item->callback_entry ||
        linux_timer_list_remove(runner, instance,
            item->address + runner->timer_list_entry_offset) != 0)
        return -1;
    item->state = DRIVER_COMPAT_LINUX_TIMER_RUNNING;
    *timer_address_out = item->address;
    *callback_entry_out = item->callback_entry;
    return 1;
}

int driver_compat_linux_shim_complete_timer(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t timer_address) {
    driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) || !instance || !timer_address ||
        !(runner = runner_context_from(binding->driver_context)) ||
        (instance->state != DRIVER_COMPAT_X64_HALTED &&
         instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL))
        return -1;
    uint32_t index = linux_timer_find(runner, timer_address);
    if (index == UINT32_MAX) return -1;
    driver_compat_linux_timer_t *item = &runner->timers[index];
    if (!linux_generation_owned(item->owner_generation, instance) ||
        item->state != DRIVER_COMPAT_LINUX_TIMER_RUNNING || item->rearmed > 1U)
        return -1;
    /* The callback may have freed its containing object unless it rearmed. */
    if (item->rearmed) {
        item->state = DRIVER_COMPAT_LINUX_TIMER_PENDING;
        item->rearmed = 0U;
    } else {
        *item = (driver_compat_linux_timer_t){0};
    }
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
        runner->active_work_address != 0U || runner->active_work_generation ||
        instance->state != DRIVER_COMPAT_X64_HALTED)
        return -1;
    *work_address_out = 0;
    *callback_entry_out = 0;
    /* A profile that does not describe struct work_struct/workqueue CPU
     * layout cannot register or queue work through the shim registry. Treat
     * its idle work service as empty instead of failing every otherwise
     * valid module immediately after init. Partially populated/invalid
     * layouts still fail closed below. */
    if (!runner->work_struct_size &&
        runner->work_struct_data_offset == UINT32_MAX &&
        runner->work_struct_func_offset == UINT32_MAX &&
        !runner->workqueue_nr_cpus)
        return 0;
    if (!linux_workqueue_profile_valid(runner)) return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i) {
        const driver_compat_linux_work_item_t *item =
            &runner->work_items[i];
        if (item->state != DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE &&
            !item->owner_generation)
            return -1;
        if (!linux_generation_owned(item->owner_generation, instance))
            continue;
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
        !linux_workqueue_index_owned(runner, instance, item->queue_index))
        return -1;
    if (linux_work_struct_pending_update(
            runner, instance, item->guest_work_address, 1U, 0U) != 0)
        return -1;
    item->state = DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING;
    runner->active_work_address = item->guest_work_address;
    runner->active_work_generation = instance->image_generation;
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
        !linux_generation_owned(runner->active_work_generation, instance) ||
        (instance->state != DRIVER_COMPAT_X64_HALTED &&
         instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL) ||
        (item_index = linux_work_item_find(runner, work_address)) ==
            UINT32_MAX)
        return -1;
    driver_compat_linux_work_item_t *item = &runner->work_items[item_index];
    if (!linux_generation_owned(item->owner_generation, instance) ||
        item->state != DRIVER_COMPAT_LINUX_WORK_ITEM_RUNNING ||
        item->rerun > 1U)
        return -1;
    if (item->rerun) {
        if (!linux_workqueue_index_owned(
                runner, instance, item->rerun_queue_index) ||
            linux_work_struct_pending_update(
                runner, instance, work_address, 1U, 1U) != 0)
            return -1;
    }
    /* A callback may free its containing work object before returning. */
    runner->active_work_address = 0U;
    runner->active_work_generation = 0U;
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

int driver_compat_linux_shim_take_napi(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t *napi_address_out,
    uint32_t *poll_entry_out, uint32_t *budget_out) {
    driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) || !instance || !napi_address_out ||
        !poll_entry_out || !budget_out ||
        !(runner = runner_context_from(binding->driver_context)) ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner)) {
                return -1;
    }
    *napi_address_out = 0U;
    *poll_entry_out = 0U;
    *budget_out = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i) {
        driver_compat_linux_netdev_lifecycle_t *owner =
            &runner->netdev_lifecycles[i];
        uint64_t state, next, prev, poll;
        if (owner->active != 0U && owner->napi_queue_state != 0U &&
            owner->napi_address &&
            owner->napi_address <= UINT64_MAX - 48U) {
            uint64_t dn_state = 0U, dn_next = 0U, dn_prev = 0U, dn_poll = 0U;
            (void)linux_guest_read_u64(instance, owner->napi_address + 16U,
                                       &dn_state);
            (void)linux_guest_read_u64(instance, owner->napi_address,
                                       &dn_next);
            (void)linux_guest_read_u64(instance, owner->napi_address + 8U,
                                       &dn_prev);
            (void)linux_guest_read_u64(instance, owner->napi_address + 40U,
                                       &dn_poll);
                                                                                            }
        if (owner->active == 0U || owner->napi_queue_state == 0U) continue;
        if (owner->active != 1U || owner->napi_queue_state != 1U ||
            owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
            owner->napi_weight != 64U || !owner->napi_address ||
            !owner->napi_poll_address || owner->napi_queue_reserved ||
            !guest_span_ok(instance, owner->napi_address,
                           runner->guest_napi_layout.napi_size, 0U) ||
            linux_guest_read_u64(instance, owner->napi_address + 16U,
                                 &state) != 0 ||
            state != (UINT64_C(1) | UINT64_C(16)) ||
            linux_guest_read_u64(instance, owner->napi_address + 40U,
                                 &poll) != 0 ||
            poll != owner->napi_poll_address ||
            linux_guest_read_u64(instance, owner->napi_address,
                                 &next) != 0 ||
            linux_guest_read_u64(instance, owner->napi_address + 8U,
                                 &prev) != 0 ||
            next != owner->napi_address || prev != owner->napi_address ||
            !driver_compat_x64_is_verified_entry(instance, poll) ||
            poll >= instance->hostcall_thunk_start)
            return -1;
        owner->napi_queue_state = 2U;
        *napi_address_out = owner->napi_address;
        *poll_entry_out = (uint32_t)poll;
        *budget_out = owner->napi_weight;
        return 1;
    }
    return 0;
}

int driver_compat_linux_shim_complete_napi(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t napi_address,
    uint32_t work_done) {
    driver_compat_linux_runner_context_t *runner;
    driver_compat_linux_netdev_lifecycle_t *owner = NULL;
    uint64_t state, next, prev;
    if (!binding_valid(binding) || !instance || !napi_address ||
        work_done > 64U ||
        !(runner = runner_context_from(binding->driver_context)) ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !linux_napi_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner)) {
                        return -1;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i)
        if (runner->netdev_lifecycles[i].active == 1U &&
            runner->netdev_lifecycles[i].napi_address == napi_address) {
            owner = &runner->netdev_lifecycles[i];
            break;
        }
    if (!owner) {
                return -1;
    }
    if (owner->state != DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED ||
        owner->napi_queue_state != 2U || owner->napi_weight != 64U) {
                                return -1;
    }
    if (linux_guest_read_u64(instance, napi_address + 16U, &state) != 0 ||
        linux_guest_read_u64(instance, napi_address, &next) != 0 ||
        linux_guest_read_u64(instance, napi_address + 8U, &prev) != 0) {
                return -1;
    }
                        if (next != napi_address || prev != napi_address) {
                return -1;
    }
    if (work_done == owner->napi_weight) {
        if (state != (UINT64_C(1) | UINT64_C(16))) {
                        return -1;
        }
        owner->napi_queue_state = 1U;
        return 0;
    }
    /* A short Linux poll must have called napi_complete_done and cleared
     * SCHED/MISSED before returning. Preserve only the registered-list bit. */
    if (state != UINT64_C(16)) {
                return -1;
    }
    owner->napi_queue_state = 0U;
    return 0;
}

static int linux_skb_discard_private_quiescent(
    driver_compat_linux_runner_context_t *runner,
    driver_compat_x64_instance_t *guest, uint64_t skb_address) {
    driver_compat_linux_skb_allocation_t *allocation = 0;
    if (!runner || !guest || !skb_address ||
        guest->state != DRIVER_COMPAT_X64_HALTED ||
        runner->skb_reserved ||
        runner->skb_allocation_count > DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb_address) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation ||
        allocation->owner_kind != DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE ||
        !allocation->head_address || !allocation->head_allocation_size ||
        !allocation->skb_address)
        return -1;
    if (driver_compat_x64_guest_heap_free_alias_quiescent(
            guest, allocation->head_address) != 0 ||
        driver_compat_x64_guest_heap_free_alias_quiescent(
            guest, allocation->skb_address) != 0)
        return -1;
    *allocation = (driver_compat_linux_skb_allocation_t){0};
    runner->skb_allocation_count--;
    return 0;
}

int driver_compat_linux_shim_build_tx_skb(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t netdev_address,
    const uint8_t *frame, uint32_t length, uint64_t *skb_address_out) {
    driver_compat_linux_runner_context_t *runner = 0;
    const driver_compat_linux_skb_layout_t *layout;
    driver_compat_linux_netdev_lifecycle_t *owner = 0;
    uint64_t skb = 0U, head = 0U;
    uint32_t capacity;
    int allocation_result;

    if (!binding_valid(binding) || !instance || !frame ||
        !skb_address_out || !netdev_address || (netdev_address & 7U) ||
        length < OS_NETDEV_ETHERNET_MIN_FRAME ||
        length > OS_NETDEV_ETHERNET_MAX_FRAME ||
        !(runner = runner_context_from(binding->driver_context)) ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !linux_skb_profile_valid(runner) ||
        !linux_netdev_lifecycle_table_valid(runner))
        return -1;
    *skb_address_out = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_MAX; ++i) {
        driver_compat_linux_netdev_lifecycle_t *candidate =
            &runner->netdev_lifecycles[i];
        if (candidate->active == 1U &&
            candidate->state ==
                DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED &&
            candidate->netdev_address == netdev_address) {
            owner = candidate;
            break;
        }
    }
    if (!owner) {
                return -1;
    }

    /* e1000's ndo_start_xmit calls __skb_pad() for frames shorter than
     * ETH_ZLEN; reserve that tailroom so the tracked private linear skb can
     * take the fast zero-only pad path. */
    capacity = length < 60U ? 60U : length;
    allocation_result = linux_skb_allocate(
        runner, instance, capacity, 0U, 0U, 0U, 0U, 0U, 0, &skb, 1);
    if (allocation_result != 0 || !skb) {
                                                return -1;
    }
    layout = &runner->guest_skb_layout;
    /* skb->protocol is stored in network byte order. The private linear
     * buffer starts at the Ethernet header. */
    uint16_t protocol = (uint16_t)frame[12] | ((uint16_t)frame[13] << 8);
    if (linux_skb_guest_read64(instance, skb, layout->skb_head_offset,
                               &head) != 0) {
        (void)linux_skb_discard_private_quiescent(runner, instance, skb);
        return -1;
    }
    if (driver_compat_x64_guest_copy_to(
            instance, head, frame, length) != 0 ||
        linux_skb_guest_write64(
            instance, skb, layout->skb_dev_offset, netdev_address) != 0 ||
        linux_guest_write_u16(
            instance, skb + layout->skb_protocol_offset, protocol) != 0 ||
        linux_guest_write_u16(
            instance, skb + layout->skb_mac_header_offset, 0U) != 0 ||
        linux_skb_guest_write32(
            instance, skb, layout->skb_tail_offset, length) != 0 ||
        linux_skb_guest_write32(
            instance, skb, layout->skb_len_offset, length) != 0) {
        (void)linux_skb_guest_write32(
            instance, skb, layout->skb_tail_offset, 0U);
        (void)linux_skb_guest_write32(
            instance, skb, layout->skb_len_offset, 0U);
        if (linux_skb_discard_private_quiescent(
                runner, instance, skb) != 0) return -1;
        return -1;
    }
    *skb_address_out = skb;
    return 0;
}

int driver_compat_linux_shim_discard_tx_skb(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, uint64_t skb_address) {
    driver_compat_linux_runner_context_t *runner;
    driver_compat_linux_skb_allocation_t *allocation = 0;
    if (!binding_valid(binding) || !instance || !skb_address ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)) ||
        !linux_skb_profile_valid(runner) ||
        !linux_skb_allocation_table_valid_state(runner, instance, 1))
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SKB_ALLOCATION_MAX; ++i)
        if (runner->skb_allocations[i].active == 1U &&
            runner->skb_allocations[i].skb_address == skb_address) {
            allocation = &runner->skb_allocations[i];
            break;
        }
    if (!allocation || allocation->owner_kind !=
            DRIVER_COMPAT_LINUX_SKB_OWNER_PRIVATE)
        return -1;
    return linux_skb_discard_private_quiescent(
        runner, instance, skb_address);
}

int driver_compat_linux_shim_workqueues_quiescent(
    const driver_compat_linux_shim_binding_t *binding) {
    const driver_compat_linux_runner_context_t *runner;
    if (!binding_valid(binding) ||
        !(runner = (const driver_compat_linux_runner_context_t *)
              binding->driver_context) ||
        runner->active_work_address != 0U || runner->active_work_generation ||
        runner->delayed_work_count)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORKQUEUE_MAX; ++i)
        if (runner->workqueues[i].active != 0U ||
            runner->workqueues[i].guest_handle != 0U ||
            runner->workqueues[i].owner_generation != 0U)
            return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_WORK_ITEM_MAX; ++i)
        if (runner->work_items[i].state !=
                DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE ||
            runner->work_items[i].owner_generation)
            return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_TIMER_MAX; ++i)
        if (runner->timers[i].state || runner->timers[i].address ||
            runner->timers[i].owner_generation)
            return 0;
    return 1;
}

int driver_compat_linux_shim_cleanup_timer_runtime(
    const driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *instance) {
    driver_compat_linux_runner_context_t *runner;
    uint64_t head;
    if (!binding_valid(binding) || !instance ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(runner = runner_context_from(binding->driver_context)) ||
        !driver_compat_linux_shim_workqueues_quiescent(binding))
        return -1;
    if (!runner->delayed_work_runtime_active)
        return !runner->guest_timer_list_head &&
            !runner->timer_runtime_owner_generation ? 0 : -1;
    if (!linux_generation_owned(
            runner->timer_runtime_owner_generation, instance) ||
        !runner->guest_timer_list_head ||
        linux_guest_read_u64(instance, runner->guest_timer_list_head, &head) != 0 ||
        head != 0U ||
        driver_compat_x64_guest_heap_free_quiescent(
            instance, runner->guest_timer_list_head) != 0)
        return -1;
    runner->guest_timer_list_head = 0U;
    runner->timer_runtime_owner_generation = 0U;
    runner->delayed_work_runtime_active = 0U;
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
