#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver_compat_linux_shims.h"

int main(void) {
    static const char vermagic[] =
        "6.8.0-31-generic SMP preempt mod_unload modversions ";
    static const char module_layout_name[] = "module_layout";
    static const char empty_namespace[] = "";
    static driver_compat_linux_kernel_symbol_crc_t symbol = {
        .name = module_layout_name,
        .name_length = sizeof(module_layout_name) - 1U,
        .flags = 0U,
        .name_space = empty_namespace,
        .namespace_length = 0U,
        .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU,
    };
    static driver_compat_linux_shim_profile_t profile = {
        .struct_size = sizeof(profile),
        .registry_abi_version =
            DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
        .profile_id = 0x680031U,
        .vermagic = vermagic,
        .vermagic_length = sizeof(vermagic) - 1U,
        .kernel_symbol_crcs = &symbol,
        .kernel_symbol_crc_count = 1U,
        .kernel_page_offset_base = 0xFFFF888000000000ULL,
        .kernel_vmemmap_base = 0xFFFFEA0000000000ULL,
        .kernel_phys_base = DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE,
        .kernel_struct_page_flags_offset = UINT32_MAX,
        .kernel_struct_page_mapcount_offset = UINT32_MAX,
        .kernel_struct_page_refcount_offset = UINT32_MAX,
        .kernel_work_struct_data_offset = UINT32_MAX,
        .kernel_work_struct_func_offset = UINT32_MAX,
        .kernel_delayed_work_work_offset = UINT32_MAX,
        .kernel_delayed_work_timer_offset = UINT32_MAX,
        .kernel_delayed_work_wq_offset = UINT32_MAX,
        .kernel_delayed_work_cpu_offset = UINT32_MAX,
        .kernel_timer_list_entry_offset = UINT32_MAX,
        .kernel_timer_list_expires_offset = UINT32_MAX,
        .kernel_timer_list_function_offset = UINT32_MAX,
        .kernel_timer_list_flags_offset = UINT32_MAX,
        .kernel_hlist_node_next_offset = UINT32_MAX,
        .kernel_hlist_node_pprev_offset = UINT32_MAX,
    };
    static driver_compat_linux_runner_context_t context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t binding = {0};
    static driver_compat_x64_instance_t guest = DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_x64_instance_t mapped_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static uint8_t mapped_image[11] = {
        0xE9U, 0x06U, 0x00U, 0x00U, 0x00U, /* jmp to memcpy hostcall */
        0U, 0U, 0U, 'x', 'y', 'z',
    };
    static const driver_compat_x64_code_range_t mapped_code[] = {
        { .guest_offset = 0U, .size = 5U },
    };
    static const driver_compat_x64_memory_region_t mapped_regions[] = {
        { .guest_offset = 0U, .size = 5U,
          .permissions = DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_EXECUTE },
        { .guest_offset = 5U, .size = 6U,
          .permissions = DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_WRITE },
    };
    static const uint32_t mapped_hostcalls[] = {
        DRIVER_COMPAT_LINUX_SHIM_MEMCPY,
    };
    uint64_t work_address = UINT64_MAX;
    uint32_t callback_entry = UINT32_MAX;
    uint8_t mapped_result[3] = {0};

    if (driver_compat_linux_shim_binding_init(
            &binding, &profile, &context) != 0) {
        fputs("FAIL absent work-layout profile binding\n", stderr);
        return 1;
    }
    guest.state = DRIVER_COMPAT_X64_HALTED;
    if (driver_compat_linux_shim_take_work(
            &binding, &guest, &work_address, &callback_entry) != 0 ||
        work_address != 0U || callback_entry != 0U) {
        fputs("FAIL absent work layout did not report an empty queue\n",
              stderr);
        return 2;
    }
    puts("PASS absent work-layout profile is idle");

    context.workqueue_nr_cpus = 1U;
    if (driver_compat_linux_shim_take_work(
            &binding, &guest, &work_address, &callback_entry) != -1) {
        fputs("FAIL partial work-layout profile was not rejected\n", stderr);
        return 3;
    }
    puts("PASS partial work-layout profile fails closed");

    context.workqueue_nr_cpus = 0U;
    context.work_struct_size = 32U;
    context.work_struct_data_offset = UINT32_MAX;
    context.work_struct_func_offset = UINT32_MAX;
    if (driver_compat_linux_shim_take_work(
            &binding, &guest, &work_address, &callback_entry) != -1) {
        fputs("FAIL malformed work_struct layout was not rejected\n", stderr);
        return 4;
    }
    puts("PASS malformed work_struct layout fails closed");

    profile.kernel_workqueue_nr_cpus = 8192U;
    profile.kernel_work_struct_size = 32U;
    profile.kernel_work_struct_data_offset = 0U;
    profile.kernel_work_struct_func_offset = 24U;
    profile.kernel_hz = 1000U;
    profile.kernel_delayed_work_size = 88U;
    profile.kernel_delayed_work_work_offset = 0U;
    profile.kernel_delayed_work_timer_offset = 32U;
    profile.kernel_delayed_work_wq_offset = 72U;
    profile.kernel_delayed_work_cpu_offset = 80U;
    profile.kernel_timer_list_size = 40U;
    profile.kernel_timer_list_entry_offset = 0U;
    profile.kernel_timer_list_expires_offset = 16U;
    profile.kernel_timer_list_function_offset = 24U;
    profile.kernel_timer_list_flags_offset = 32U;
    profile.kernel_hlist_node_size = 16U;
    profile.kernel_hlist_node_next_offset = 0U;
    profile.kernel_hlist_node_pprev_offset = 8U;
    if (driver_compat_linux_shim_binding_init(
            &binding, &profile, &context) != 0) {
        fputs("FAIL exact Ubuntu delayed-work profile rejected\n", stderr);
        return 9;
    }
    puts("PASS exact Ubuntu delayed-work profile accepted");
    profile.kernel_timer_list_expires_offset = 17U;
    if (driver_compat_linux_shim_binding_init(
            &binding, &profile, &context) == 0) {
        fputs("FAIL shifted timer_list layout accepted\n", stderr);
        return 10;
    }
    profile.kernel_timer_list_expires_offset = 16U;
    if (driver_compat_linux_shim_binding_init(
            &binding, &profile, &context) != 0) {
        fputs("FAIL restored delayed-work profile rejected\n", stderr);
        return 11;
    }
    puts("PASS delayed-work profile fails closed on field drift");

    if (driver_compat_x64_init_mapped(
            &mapped_guest, mapped_image, sizeof(mapped_image),
            mapped_code, sizeof(mapped_code) / sizeof(mapped_code[0]),
            mapped_regions, sizeof(mapped_regions) / sizeof(mapped_regions[0]),
            mapped_hostcalls,
            sizeof(mapped_hostcalls) / sizeof(mapped_hostcalls[0])) != 0) {
        fputs("FAIL mapped guest image initialization\n", stderr);
        return 5;
    }
    mapped_guest.hostcall_profile_id = binding.profile_id;
    if (driver_compat_x64_start(&mapped_guest, 0U, 32U) != 0) {
        fputs("FAIL mapped guest entry start\n", stderr);
        return 6;
    }
    for (uint32_t i = 0; i < 4U &&
         mapped_guest.state == DRIVER_COMPAT_X64_RUNNING; ++i)
        (void)driver_compat_x64_step(&mapped_guest);
    if (mapped_guest.state != DRIVER_COMPAT_X64_WAITING_HOSTCALL ||
        mapped_guest.pending_hostcall_id != DRIVER_COMPAT_LINUX_SHIM_MEMCPY) {
        fputs("FAIL mapped guest did not reach memcpy hostcall\n", stderr);
        return 7;
    }
    mapped_guest.gpr[DRIVER_COMPAT_X64_RDI] = 5U;
    mapped_guest.gpr[DRIVER_COMPAT_X64_RSI] = 8U;
    mapped_guest.gpr[DRIVER_COMPAT_X64_RDX] = 3U;
    if (driver_compat_linux_shim_dispatch_hostcall(
            &binding, &mapped_guest) != 0 ||
        driver_compat_x64_guest_copy_from(
            &mapped_guest, 5U, mapped_result, sizeof(mapped_result)) != 0 ||
        mapped_result[0] != 'x' || mapped_result[1] != 'y' ||
        mapped_result[2] != 'z' ||
        driver_compat_x64_guest_range_accessible(
            &mapped_guest, 0U, 1U,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            &mapped_guest, 0U, 1U,
            DRIVER_COMPAT_X64_MEMORY_READ)) {
        fputs("FAIL mapped writable data hostcall\n", stderr);
        return 8;
    }
    puts("PASS mapped guest writable data follows region permissions");
    driver_compat_x64_destroy(&mapped_guest);
    return 0;
}
