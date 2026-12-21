#include <stdint.h>
#include <stdio.h>

#include "driver_compat_linux_shims.h"

int main(void) {
    static const char vermagic[] =
        "6.8.0-31-generic SMP preempt mod_unload modversions ";
    static const driver_compat_linux_kernel_symbol_crc_t symbol = {
        .name = "ns_to_timespec64", .name_length = 16U,
        .crc = UINT32_C(0x65929cae), .name_space = "",
        .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU,
    };
    static const driver_compat_linux_shim_profile_t profile = {
        .struct_size = sizeof(profile),
        .registry_abi_version = DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
        .profile_id = UINT64_C(0x680031),
        .vermagic = vermagic, .vermagic_length = sizeof(vermagic) - 1U,
        .kernel_symbol_crcs = &symbol, .kernel_symbol_crc_count = 1U,
        .kernel_page_offset_base = UINT64_C(0xffff888000000000),
        .kernel_vmemmap_base = UINT64_C(0xffffea0000000000),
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
    static driver_compat_linux_runner_context_t runner = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
    };
    static driver_compat_x64_instance_t guest = DRIVER_COMPAT_X64_INSTANCE_INIT;
    static uint8_t code[0x200], data[0x1000];
    static const uint32_t imports[] = {DRIVER_COMPAT_LINUX_SHIM_NS_TO_TIMESPEC64};
    static const struct {
        int64_t ns, sec, remainder;
    } cases[] = {
        {0, 0, 0}, {1, 0, 1}, {-1, -1, 999999999},
        {1000000000, 1, 0}, {-1000000000, -1, 0},
        {-1000000001, -2, 999999999},
        {INT64_MIN, -9223372037LL, 145224192},
        {INT64_MAX, 9223372036LL, 854775807},
    };
    driver_compat_linux_shim_binding_t binding = {0};
    const uint32_t thunk = 0x100U;
    if (driver_compat_linux_shim_binding_init(&binding, &profile, &runner) != 0)
        return 1;
    for (uint32_t i = 0; i < sizeof(code); ++i) code[i] = 0x90U;
    code[1] = 0xc3U;
    code[thunk] = 0x0fU;
    code[thunk + 1U] = 0x0bU;
    for (uint32_t i = 0; i < 4U; ++i)
        code[thunk + 2U + i] = (uint8_t)(imports[0] >> (8U * i));
    code[thunk + 6U] = 0xc3U;
    if (driver_compat_x64_init_protected(
            &guest, code, thunk + DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE,
            data, sizeof(data), 0U, imports, 1U) != 0 ||
        driver_compat_x64_start(&guest, 1U, 32U) != 0 ||
        driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HALTED)
        return 2;
    guest.hostcall_profile_id = binding.profile_id;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        if (driver_compat_x64_restart(&guest, thunk, 32U) != 0) return 3;
        guest.gpr[DRIVER_COMPAT_X64_RDI] = (uint64_t)cases[i].ns;
        if (driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HOSTCALL ||
            driver_compat_linux_shim_dispatch_hostcall(&binding, &guest) != 0 ||
            driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HALTED ||
            (int64_t)guest.gpr[DRIVER_COMPAT_X64_RAX] != cases[i].sec ||
            (int64_t)guest.gpr[DRIVER_COMPAT_X64_RDX] != cases[i].remainder) {
            fprintf(stderr, "FAIL timespec64 case %u\n", i);
            return 4;
        }
    }
    driver_compat_x64_destroy(&guest);
    puts("PASS ns_to_timespec64 SysV register returns and signed boundaries");
    return 0;
}
