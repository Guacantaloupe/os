#include <stdint.h>
#include <stdio.h>

#include "driver_compat_linux_shims.h"
#include "../include/abi/syscall.h"

static kernel_timespec64_t test_realtime = {1700000000, 123456789};
static uint64_t test_ticks = 12345U;
static int test_realtime_status;

int driver_compat_linux_test_clock_realtime(kernel_timespec64_t *value) {
    if (test_realtime_status) return test_realtime_status;
    *value = test_realtime;
    return 0;
}

uint64_t driver_compat_linux_test_clock_ticks(void) {
    return test_ticks;
}

static int call_clock(driver_compat_linux_shim_binding_t *binding,
                      driver_compat_x64_instance_t *guest, uint32_t thunk,
                      uint64_t argument) {
    if (driver_compat_x64_restart(guest, thunk, 32U) != 0) return -1;
    guest->gpr[DRIVER_COMPAT_X64_RDI] = argument;
    if (driver_compat_x64_step(guest) != DRIVER_COMPAT_X64_STEP_HOSTCALL)
        return -1;
    return driver_compat_linux_shim_dispatch_hostcall(binding, guest);
}

int main(void) {
    static const char vermagic[] =
        "6.8.0-31-generic SMP preempt mod_unload modversions ";
    static const driver_compat_linux_kernel_symbol_crc_t symbols[] = {
        {.name = "ktime_get_real_ts64", .name_length = 19U,
         .crc = UINT32_C(0x9ec6ca96), .name_space = "",
         .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
        {.name = "ktime_get_with_offset", .name_length = 21U,
         .crc = UINT32_C(0xc4f0da12), .name_space = "",
         .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
        {.name = "ns_to_timespec64", .name_length = 16U,
         .crc = UINT32_C(0x65929cae), .name_space = "",
         .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
    };
    static const driver_compat_linux_shim_profile_t profile = {
        .struct_size = sizeof(profile),
        .registry_abi_version = DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
        .profile_id = UINT64_C(0x680031),
        .vermagic = vermagic, .vermagic_length = sizeof(vermagic) - 1U,
        .kernel_symbol_crcs = symbols, .kernel_symbol_crc_count = 3U,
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
    static const uint32_t imports[] = {
        DRIVER_COMPAT_LINUX_SHIM_NS_TO_TIMESPEC64,
        DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_REAL_TS64,
        DRIVER_COMPAT_LINUX_SHIM_KTIME_GET_WITH_OFFSET,
    };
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
    for (uint32_t n = 0; n < 3U; ++n) {
        uint32_t at = thunk + n * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        code[at] = 0x0fU;
        code[at + 1U] = 0x0bU;
        for (uint32_t i = 0; i < 4U; ++i)
            code[at + 2U + i] = (uint8_t)(imports[n] >> (8U * i));
        code[at + 6U] = 0xc3U;
    }
    if (driver_compat_x64_init_protected(
            &guest, code, thunk + 3U * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE,
            data, sizeof(data), 0U, imports, 3U) != 0 ||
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
    const uint32_t realtime_thunk =
        thunk + DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    const uint32_t offset_thunk =
        thunk + 2U * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    const uint64_t output = guest.code_size + 32U;
    kernel_timespec64_t result = {0};
    if (call_clock(&binding, &guest, realtime_thunk, output) != 0 ||
        driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HALTED ||
        driver_compat_x64_guest_copy_from(&guest, output, &result,
                                          sizeof(result)) != 0 ||
        result.tv_sec != test_realtime.tv_sec ||
        result.tv_nsec != test_realtime.tv_nsec)
        return 5;
    if (call_clock(&binding, &guest, offset_thunk, 0U) != 0 ||
        driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HALTED ||
        guest.gpr[DRIVER_COMPAT_X64_RAX] != UINT64_C(1700000000123456789))
        return 6;
    if (call_clock(&binding, &guest, offset_thunk, 1U) != 0 ||
        driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HALTED ||
        guest.gpr[DRIVER_COMPAT_X64_RAX] != test_ticks * KERNEL_CLOCK_TICK_INCREMENT_NS)
        return 7;
    if (call_clock(&binding, &guest, offset_thunk, 2U) == 0)
        return 8;
    test_realtime.tv_sec = INT64_MAX;
    if (call_clock(&binding, &guest, offset_thunk, 0U) == 0)
        return 9;
    test_realtime.tv_nsec = 1000000000;
    if (call_clock(&binding, &guest, realtime_thunk, output) == 0)
        return 10;
    test_ticks = UINT64_MAX;
    if (call_clock(&binding, &guest, offset_thunk, 1U) == 0)
        return 11;
    test_realtime_status = -1;
    if (call_clock(&binding, &guest, realtime_thunk, output) == 0 ||
        call_clock(&binding, &guest, offset_thunk, 0U) == 0 ||
        call_clock(&binding, &guest, realtime_thunk, UINT64_MAX) == 0)
        return 12;
    driver_compat_x64_destroy(&guest);
    puts("PASS ns_to_timespec64 SysV register returns and signed boundaries");
    puts("PASS realtime and boot clock shims with invalid and overflow rejection");
    return 0;
}
