#include "driver_compat_linux_shims.h"
#include "driver_compat_profile_api.h"
#include "generated_linux_driver_profile.h"

#include "../include/abi/driver_control.h"
#include "../include/abi/syscall.h"
#include "../include/abi/irq.h"

#ifndef OS_LINUX_DRIVER_IRQ_CAP_HANDLE
#define OS_LINUX_DRIVER_IRQ_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_IRQ_NUMBER
#define OS_LINUX_DRIVER_IRQ_NUMBER UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE
#define OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET
#define OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_MMIO_CAP_HANDLE
#define OS_LINUX_DRIVER_MMIO_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE
#define OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE 0ULL
#endif
#ifndef OS_LINUX_DRIVER_MMIO_PAGES
#define OS_LINUX_DRIVER_MMIO_PAGES 0U
#endif
#ifndef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
#define OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE
#define OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_DMA_ADDRESS_BITS
#define OS_LINUX_DRIVER_DMA_ADDRESS_BITS 0U
#endif

#define DRIVER_COMPAT_RUNNER_FUEL (1ULL << 24)
#define DRIVER_COMPAT_RUNNER_IRQ_CALLBACK_MAX_TICKS \
    (1U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS \
    (10U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_NATIVE_STAGING 0x300000000ULL
#define DRIVER_COMPAT_RUNNER_NATIVE_CODE 0x300100000ULL

extern const uint8_t driver_compat_embedded_module_start[];
extern const uint8_t driver_compat_embedded_module_end[];

static driver_compat_x64_instance_t guest =
    DRIVER_COMPAT_X64_INSTANCE_INIT;
static driver_compat_linux_shim_binding_t binding = {0};
static driver_compat_linux_module_t module =
    DRIVER_COMPAT_LINUX_MODULE_INIT;
static driver_compat_linux_runner_context_t runner_context = {
    .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
    .irq_cap_handle = OS_LINUX_DRIVER_IRQ_CAP_HANDLE,
    .linux_irq_number = OS_LINUX_DRIVER_IRQ_NUMBER,
    .service_endpoint_cap_handle =
        OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE,
    .semaphore_count_offset = OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET,
    .virtual_irq_enabled = 1U,
    .endpoint_cap_handle = -1,
    .mmio_cap_handle = OS_LINUX_DRIVER_MMIO_CAP_HANDLE,
    .mmio_pages = OS_LINUX_DRIVER_MMIO_PAGES,
    .mmio_physical_base = OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE,
    .mmio_device_cap_handle = OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE,
    .dma_device_cap_handle = OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE,
    .dma_broker_cap_handle = OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE,
    .dma_max_address_bits = OS_LINUX_DRIVER_DMA_ADDRESS_BITS,
    .dma_streaming_address_bits = OS_LINUX_DRIVER_DMA_ADDRESS_BITS,
    .dma_coherent_address_bits =
        OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE == UINT32_MAX ? 0U : 32U,
};
static uint8_t code_scratch[DRIVER_COMPAT_X64_CODE_MAX];
static uint8_t data_scratch[DRIVER_COMPAT_X64_DATA_MAX];

#ifdef OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP
static driver_compat_code_cache_t native_cache =
    DRIVER_COMPAT_CODE_CACHE_INIT;
static uint8_t native_code_buffer[DRIVER_COMPAT_CODE_CACHE_MAX_BYTES];

static driver_compat_linux_module_step_result_t runner_module_step(void) {
    driver_compat_linux_module_step_result_t result =
        driver_compat_linux_module_step_native(
        &module, &native_cache, native_code_buffer,
        sizeof(native_code_buffer),
        OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP,
        DRIVER_COMPAT_RUNNER_NATIVE_STAGING,
        DRIVER_COMPAT_RUNNER_NATIVE_CODE);
    runner_context.virtual_irq_enabled =
        (guest.rflags & DRIVER_COMPAT_X64_RFLAGS_IF) != 0;
    return result;
}
#else
static driver_compat_linux_module_step_result_t runner_module_step(void) {
    driver_compat_linux_module_step_result_t result =
        driver_compat_linux_module_step(&module);
    runner_context.virtual_irq_enabled =
        (guest.rflags & DRIVER_COMPAT_X64_RFLAGS_IF) != 0;
    return result;
}
#endif

static int runner_destroy_native_cache(void) {
#ifdef OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP
    if (native_cache.active)
        return driver_compat_code_cache_destroy(&native_cache);
#endif
    return 0;
}

static int runner_abort_module(void) {
    if (runner_destroy_native_cache() != 0) return -1;
    return driver_compat_linux_module_abort(&module);
}

static driver_compat_linux_shim_profile_t profile = {
    .struct_size = sizeof(driver_compat_linux_shim_profile_t),
    .registry_abi_version = DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
    .profile_id = OS_LINUX_KERNEL_SYMBOLS_PROFILE_ID,
    .vermagic = OS_LINUX_KERNEL_SYMBOLS_VERMAGIC,
    .vermagic_length = OS_LINUX_KERNEL_SYMBOLS_VERMAGIC_LENGTH,
    .exports = 0,
    .export_count = 0,
    .kernel_symbol_crcs = os_linux_kernel_symbols,
    .kernel_symbol_crc_count = OS_LINUX_KERNEL_SYMBOLS_KERNEL_SYMBOL_CRC_COUNT,
    .kernel_percpu_size = OS_LINUX_KERNEL_SYMBOLS_KERNEL_PERCPU_SIZE,
    .kernel_page_offset_base =
        OS_LINUX_KERNEL_SYMBOLS_PAGE_OFFSET_BASE,
    .kernel_vmemmap_base = OS_LINUX_KERNEL_SYMBOLS_VMEMMAP_BASE,
    .kernel_struct_page_size =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_SIZE,
    .kernel_struct_page_flags_offset =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_FLAGS_OFFSET,
    .kernel_struct_page_mapcount_offset =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_MAPCOUNT_OFFSET,
    .kernel_struct_page_refcount_offset =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_REFCOUNT_OFFSET,
    .kernel_scatterlist_size =
        OS_LINUX_KERNEL_SYMBOLS_SCATTERLIST_SIZE,
    .kernel_sg_dma_length_offset =
        OS_LINUX_KERNEL_SYMBOLS_SG_DMA_LENGTH_OFFSET,
    .kernel_sg_chain_enabled =
        OS_LINUX_KERNEL_SYMBOLS_SG_CHAINING_ENABLED,
};

__attribute__((weak)) const driver_compat_linux_shim_export_t *
driver_compat_linux_profile_exports(uint32_t *count_out) {
    if (count_out) *count_out = 0;
    return 0;
}

static __attribute__((noreturn)) void runner_exit(uint64_t status) {
    if (runner_destroy_native_cache() != 0) status = 19U;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"driver-compat runner exit status", status);
    (void)syscall1(SYS_THREAD_EXIT, status);
    for (;;) (void)syscall1(SYS_YIELD, 0);
}

static uint64_t runner_deadline_after_ticks(uint64_t interval_ticks) {
    uint64_t now = syscall1(SYS_CLOCK_TICKS, 0U);
    return now > UINT64_MAX - interval_ticks
        ? UINT64_MAX
        : now + interval_ticks;
}

static int runner_deadline_expired(uint64_t deadline_ticks) {
    return syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks;
}

static int runner_run_irq_callback(uint32_t handler_offset,
                                   uint64_t *callback_result_out) {
    uint64_t arguments[6] = {0};
    uint64_t deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_IRQ_CALLBACK_MAX_TICKS);
    if (!handler_offset || !callback_result_out) return -1;
    arguments[0] = runner_context.linux_irq_number;
    arguments[1] = runner_context.dev_id;
    if (driver_compat_linux_module_invoke_callback(
            &module, handler_offset, arguments,
            DRIVER_COMPAT_RUNNER_FUEL) != 0)
        return -1;
    if (driver_compat_x64_set_virtual_irq_enabled(
            &guest, (int)runner_context.virtual_irq_enabled) != 0)
        return -1;
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) return -1;
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) return -1;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE)
            break;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR)
            return -1;
        (void)syscall1(SYS_YIELD, 0);
    }
    return driver_compat_linux_module_take_callback_result(
        &module, callback_result_out);
}

static int runner_locks_quiescent(void);

/* Consume one manifest-authorized IRQ. A threaded handler runs serially after
 * its primary handler; IRQ acknowledgement is deferred until both return. */
static int runner_service_irq(void) {
    ipc_msg_t event = {0};
    uint64_t primary_result = 2U; /* IRQ_WAKE_THREAD for a default primary. */
    uint64_t thread_result = 0;
    int64_t receive_result;

    if (!runner_context.registered || runner_context.endpoint_cap_handle < 0 ||
        !runner_context.virtual_irq_enabled)
        return 0;
    event.cap_handle = -1;
    receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, (uint32_t)runner_context.endpoint_cap_handle,
        (uint64_t)(uintptr_t)&event);
    if (receive_result == -2) return 0;
    if (receive_result != 0 || event.data[0] != 0 || event.data[1] != 0 ||
        event.data[2] != OS_ABI_IRQ_EVENT_TAG || event.cap_handle != -1 ||
        event.cap_rights || event.cap_flags || event.reserved ||
        event.sender_group_id)
        return -1;

    runner_context.callback_active = 1;
    if (runner_context.handler_offset) {
        runner_context.virtual_irq_enabled = 0U;
        if (runner_run_irq_callback(runner_context.handler_offset,
                                    &primary_result) != 0 ||
            !runner_locks_quiescent() ||
            runner_context.virtual_irq_enabled != 0U) {
            runner_context.callback_active = 0;
            return -1;
        }
    }
    if (primary_result > 2U ||
        (primary_result == 2U && !runner_context.thread_handler_offset)) {
        runner_context.callback_active = 0;
        return -1;
    }
    if (primary_result == 2U) {
        runner_context.virtual_irq_enabled = 1U;
        if (runner_run_irq_callback(runner_context.thread_handler_offset,
                                    &thread_result) != 0 ||
            thread_result > 1U || !runner_locks_quiescent() ||
            runner_context.virtual_irq_enabled != 1U) {
            runner_context.callback_active = 0;
            return -1;
        }
    }
    runner_context.callback_active = 0;
    runner_context.virtual_irq_enabled = 1U;
    if ((int64_t)syscall1(SYS_IRQ_ACK, runner_context.irq_cap_handle) != 0)
        return -1;
    return 1;
}

static int runner_poll_driver_control(void) {
    ipc_msg_t control = {0};
    int64_t receive_result;
    if (runner_context.service_endpoint_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;
    control.cap_handle = -1;
    receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, runner_context.service_endpoint_cap_handle,
        (uint64_t)(uintptr_t)&control);
    if (receive_result == -2) return 0;
    if (receive_result != 0 ||
        control.label != OS_DRIVER_CONTROL_LABEL ||
        control.data[0] != OS_DRIVER_CONTROL_ORDERLY_STOP ||
        !control.data[1] || control.data[2] ||
        control.cap_handle != -1 || control.cap_rights ||
        control.cap_flags || control.reserved || control.sender_group_id)
        return -1;
    return 1;
}

static int runner_release_irq(void) {
    if (!runner_context.registered) return 0;
    if (runner_context.callback_active ||
        runner_context.irq_cap_handle >= CAP_HANDLE_LIMIT ||
        (int64_t)syscall1(SYS_IRQ_UNBIND,
                          runner_context.irq_cap_handle) != 0)
        return -1;
    runner_context.registered = 0;
    runner_context.handler_offset = 0;
    runner_context.thread_handler_offset = 0;
    runner_context.dev_id = 0;
    return 0;
}

static int runner_locks_quiescent(void) {
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i)
        if (runner_context.mutexes[i].guest_address &&
            runner_context.mutexes[i].locked)
            return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SPINLOCK_MAX; ++i)
        if (runner_context.spinlocks[i].guest_address &&
            runner_context.spinlocks[i].locked)
            return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_RWLOCK_MAX; ++i)
        if (runner_context.rwlocks[i].guest_address &&
            (runner_context.rwlocks[i].reader_count ||
             runner_context.rwlocks[i].writer_locked))
            return 0;
    return 1;
}

static __attribute__((noreturn)) void runner_orderly_stop(void) {
    uint64_t deadline_ticks;
    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: manager requested stop");
    if (driver_compat_linux_module_stop(
            &module, DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        (void)runner_abort_module();
        runner_exit(9);
    }
    deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    while (module.state == DRIVER_COMPAT_LINUX_MODULE_STOPPING) {
        if (runner_deadline_expired(deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(14);
        }
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(14);
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR) {
            (void)runner_abort_module();
            runner_exit(10);
        }
        if (result != DRIVER_COMPAT_LINUX_MODULE_STEP_STOPPED &&
            result != DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED) {
            (void)runner_abort_module();
            runner_exit(11);
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED)
            (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_LINUX_MODULE_STOPPED ||
        !runner_locks_quiescent() ||
        runner_context.virtual_irq_enabled != 1U) {
        (void)runner_abort_module();
        runner_exit(12);
    }
    int cleanup_failed = 0;
    if (runner_release_irq() != 0) cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_dma(&binding, &guest) != 0)
        cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_mmio(&binding, &guest) != 0)
        cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_pci(&binding, &guest) != 0)
        cleanup_failed = 1;
    if (runner_destroy_native_cache() != 0) cleanup_failed = 1;
    if (cleanup_failed ||
        driver_compat_linux_module_destroy(&module) != 0) {
        (void)runner_abort_module();
        runner_exit(12);
    }
    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: orderly stop completed");
    runner_exit(0);
}

__attribute__((noreturn)) void _start(void) {
    uint32_t export_count = 0;
    uint64_t init_deadline_ticks;
    const driver_compat_linux_shim_export_t *exports =
        driver_compat_linux_profile_exports(&export_count);
    uint64_t module_start = (uint64_t)(uintptr_t)
        driver_compat_embedded_module_start;
    uint64_t module_end = (uint64_t)(uintptr_t)
        driver_compat_embedded_module_end;

    if (!exports && export_count) runner_exit(1);
    if (module_end <= module_start ||
        module_end - module_start > DRIVER_COMPAT_ELF64_FILE_MAX) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: invalid embedded module");
        runner_exit(2);
    }

    profile.exports = exports;
    profile.export_count = export_count;
    if (driver_compat_linux_shim_binding_init(
            &binding, &profile, &runner_context) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: ABI profile rejected");
        runner_exit(3);
    }
    if (driver_compat_linux_module_load(
            &module, &binding, &guest,
            driver_compat_embedded_module_start,
            module_end - module_start, code_scratch, sizeof(code_scratch),
            data_scratch, sizeof(data_scratch)) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: module rejected");
        runner_exit(4);
    }
    if (driver_compat_linux_module_start(&module,
                                        DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: init could not start");
        runner_exit(5);
    }

    init_deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    while (module.state == DRIVER_COMPAT_LINUX_MODULE_INITIALIZING) {
        if (runner_deadline_expired(init_deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(15);
        }
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(init_deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(15);
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR)
            runner_exit(6);
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_INITIALIZED) break;
        (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE ||
        !runner_locks_quiescent() ||
        runner_context.virtual_irq_enabled != 1U)
        runner_exit(7);

    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: guest init completed");
    for (;;) {
        int irq_result = runner_service_irq();
        if (irq_result < 0) runner_exit(8);
        int control_result = runner_poll_driver_control();
        if (control_result < 0) runner_exit(13);
        if (control_result > 0) runner_orderly_stop();
        if (!irq_result) (void)syscall1(SYS_YIELD, 0);
    }
}
