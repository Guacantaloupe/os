#include <stdio.h>

/* Exercise the private import resolver with the production policy code. */
#include "../kernel/user/driver_compat_linux_shims.c"

int main(void) {
    static const char vermagic[] =
        "6.8.0-31-generic SMP preempt mod_unload modversions ";
    static driver_compat_linux_kernel_symbol_crc_t symbols[] = {
        {.name = "__cpu_online_mask", .name_length = 17U,
         .crc = UINT32_C(0x5a5a2271), .name_space = "",
         .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
        {.name = "nr_cpu_ids", .name_length = 10U,
         .crc = UINT32_C(0x017de3d5), .name_space = "",
         .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
    };
    static driver_compat_linux_shim_profile_t profile = {
        .struct_size = sizeof(profile),
        .registry_abi_version = DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
        .profile_id = UINT64_C(0x680031),
        .vermagic = vermagic, .vermagic_length = sizeof(vermagic) - 1U,
        .kernel_symbol_crcs = symbols, .kernel_symbol_crc_count = 2U,
        .kernel_page_offset_base = UINT64_C(0xffff888000000000),
        .kernel_vmemmap_base = UINT64_C(0xffffea0000000000),
        .kernel_phys_base = DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE,
        .kernel_struct_page_flags_offset = UINT32_MAX,
        .kernel_struct_page_mapcount_offset = UINT32_MAX,
        .kernel_struct_page_refcount_offset = UINT32_MAX,
        .kernel_work_struct_size = 32U,
        .kernel_work_struct_data_offset = 0U,
        .kernel_work_struct_func_offset = 24U,
        .kernel_workqueue_nr_cpus = 8192U,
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
    static driver_compat_linux_runner_context_t runner = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
    };
    driver_compat_linux_shim_binding_t binding = {0};
    driver_compat_elf64_module_metadata_t metadata = {.gpl_compatible = 1U};
    uint32_t slot;
    uint64_t value;
    if (driver_compat_linux_shim_binding_init(&binding, &profile, &runner) != 0)
        return 1;
    for (uint32_t i = 0; i < 2U; ++i) {
        if (resolve_kernel_data_import(&binding, symbols[i].name,
                symbols[i].name_length, &metadata, &slot, &value) != 0 ||
            slot != (i == 0U ? DRIVER_COMPAT_ELF64_KERNEL_DATA_CPU_ONLINE_MASK
                             : DRIVER_COMPAT_ELF64_KERNEL_DATA_NR_CPU_IDS) ||
            value != 1U)
            return 2;
    }
    runner.workqueue_nr_cpus = 4U;
    if (resolve_kernel_data_import(&binding, symbols[0].name,
            symbols[0].name_length, &metadata, &slot, &value) == 0)
        return 3;
    runner.workqueue_nr_cpus = 8192U;
    symbols[0].crc ^= 1U;
    if (resolve_kernel_data_import(&binding, symbols[0].name,
            symbols[0].name_length, &metadata, &slot, &value) == 0)
        return 4;
    symbols[0].crc ^= 1U;
    symbols[0].flags = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_GPL_ONLY;
    metadata.gpl_compatible = 0U;
    if (resolve_kernel_data_import(&binding, symbols[0].name,
            symbols[0].name_length, &metadata, &slot, &value) == 0)
        return 5;
    puts("PASS pinned virtual CPU data and profile policy gates");
    return 0;
}
