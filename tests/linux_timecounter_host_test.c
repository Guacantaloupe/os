#include <stdint.h>
#include <stdio.h>
#include "driver_compat_linux_shims.h"

typedef struct { uint64_t read, mask; uint32_t mult, shift; uint64_t sample; } test_cc_t;
typedef struct { uint64_t cc, last, ns, mask, frac; } test_tc_t;

static int call(driver_compat_linux_shim_binding_t *binding,
                driver_compat_x64_instance_t *guest, uint32_t index,
                uint64_t a, uint64_t b, uint64_t c, uint64_t *result) {
    uint32_t thunk = 0x100U + index * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    if (driver_compat_x64_restart(guest, thunk, 64U) != 0) return -1;
    guest->gpr[DRIVER_COMPAT_X64_RDI] = a;
    guest->gpr[DRIVER_COMPAT_X64_RSI] = b;
    guest->gpr[DRIVER_COMPAT_X64_RDX] = c;
    if (driver_compat_x64_step(guest) != DRIVER_COMPAT_X64_STEP_HOSTCALL ||
        driver_compat_linux_shim_dispatch_hostcall(binding, guest) != 0 ||
        driver_compat_x64_step(guest) != DRIVER_COMPAT_X64_STEP_HALTED) return -1;
    *result = guest->gpr[DRIVER_COMPAT_X64_RAX];
    return 0;
}

int main(void) {
    static const char magic[] = "6.8.0-31-generic SMP preempt mod_unload modversions ";
    static const driver_compat_linux_kernel_symbol_crc_t symbols[] = {
        {.name="timecounter_cyc2time", .name_length=20U, .crc=0xbc3f2cb0U, .name_space="", .percpu_offset=DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
        {.name="timecounter_init", .name_length=16U, .crc=0x862258dbU, .name_space="", .percpu_offset=DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
        {.name="timecounter_read", .name_length=16U, .crc=0x6f9e763bU, .name_space="", .percpu_offset=DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
    };
    static const driver_compat_linux_shim_profile_t profile = {
        .struct_size=sizeof(profile), .registry_abi_version=DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
        .profile_id=UINT64_C(0x680031), .vermagic=magic, .vermagic_length=sizeof(magic)-1U,
        .kernel_symbol_crcs=symbols, .kernel_symbol_crc_count=3U,
        .kernel_page_offset_base=UINT64_C(0xffff888000000000),
        .kernel_vmemmap_base=UINT64_C(0xffffea0000000000),
        .kernel_phys_base=DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE,
        .kernel_struct_page_flags_offset=UINT32_MAX, .kernel_struct_page_mapcount_offset=UINT32_MAX,
        .kernel_struct_page_refcount_offset=UINT32_MAX, .kernel_work_struct_data_offset=UINT32_MAX,
        .kernel_work_struct_func_offset=UINT32_MAX, .kernel_delayed_work_work_offset=UINT32_MAX,
        .kernel_delayed_work_timer_offset=UINT32_MAX, .kernel_delayed_work_wq_offset=UINT32_MAX,
        .kernel_delayed_work_cpu_offset=UINT32_MAX, .kernel_timer_list_entry_offset=UINT32_MAX,
        .kernel_timer_list_expires_offset=UINT32_MAX, .kernel_timer_list_function_offset=UINT32_MAX,
        .kernel_timer_list_flags_offset=UINT32_MAX, .kernel_hlist_node_next_offset=UINT32_MAX,
        .kernel_hlist_node_pprev_offset=UINT32_MAX,
    };
    static driver_compat_linux_runner_context_t runner = {.abi_version=DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION};
    static driver_compat_x64_instance_t guest = DRIVER_COMPAT_X64_INSTANCE_INIT;
    static uint8_t code[0x200], data[0x1000];
    static const uint32_t ids[] = {DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_INIT,
        DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_READ, DRIVER_COMPAT_LINUX_SHIM_TIMECOUNTER_CYC2TIME};
    driver_compat_linux_shim_binding_t binding = {0};
    uint64_t result, cc_address, tc_address;
    test_cc_t cc = {0x10U, 255U, 3U, 2U, 250U};
    test_tc_t tc = {0};
    if (driver_compat_linux_shim_binding_init(&binding, &profile, &runner) != 0) return 1;
    for (uint32_t i=0; i<sizeof(code); ++i) code[i]=0x90U;
    code[1]=0xc3U;
    /* mov rax,[rdi+24]; ret */
    code[0x10]=0x48U; code[0x11]=0x8bU; code[0x12]=0x47U; code[0x13]=0x18U; code[0x14]=0xc3U;
    for (uint32_t n=0; n<3U; ++n) {
        uint32_t at=0x100U+n*DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        code[at]=0x0fU; code[at+1U]=0x0bU;
        for (uint32_t j=0; j<4U; ++j) code[at+2U+j]=(uint8_t)(ids[n]>>(j*8U));
        code[at+6U]=0xc3U;
    }
    if (driver_compat_x64_init_protected(&guest, code, 0x100U+3U*DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE,
            data, sizeof(data), 0U, ids, 3U) != 0 ||
        driver_compat_x64_start(&guest, 1U, 32U) != 0 ||
        driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HALTED) return 2;
    guest.hostcall_profile_id=binding.profile_id;
    cc_address=guest.code_size+32U; tc_address=guest.code_size+128U;
    if (driver_compat_x64_guest_copy_to(&guest, cc_address, &cc, sizeof(cc)) != 0 ||
        call(&binding, &guest, 0U, tc_address, cc_address, 1000U, &result) != 0 ||
        driver_compat_x64_guest_copy_from(&guest, tc_address, &tc, sizeof(tc)) != 0 ||
        tc.cc != cc_address || tc.last != 250U || tc.ns != 1000U || tc.mask != 3U) return 3;
    cc.sample=254U;
    if (driver_compat_x64_guest_copy_to(&guest, cc_address, &cc, sizeof(cc)) != 0 ||
        call(&binding, &guest, 1U, tc_address, 0U, 0U, &result) != 0 || result != 1003U) return 4;
    cc.sample=1U;
    if (driver_compat_x64_guest_copy_to(&guest, cc_address, &cc, sizeof(cc)) != 0 ||
        call(&binding, &guest, 1U, tc_address, 0U, 0U, &result) != 0 || result != 1005U ||
        driver_compat_x64_guest_copy_from(&guest, tc_address, &tc, sizeof(tc)) != 0 || tc.frac != 1U) return 5;
    if (call(&binding, &guest, 2U, tc_address, 3U, 0U, &result) != 0 || result != 1006U ||
        call(&binding, &guest, 2U, tc_address, 254U, 0U, &result) != 0 || result != 1003U ||
        driver_compat_x64_guest_copy_from(&guest, tc_address, &tc, sizeof(tc)) != 0 || tc.last != 1U) return 6;
    cc.shift=64U;
    if (driver_compat_x64_guest_copy_to(&guest, cc_address, &cc, sizeof(cc)) != 0 ||
        call(&binding, &guest, 0U, tc_address, cc_address, 0U, &result) == 0) return 7;
    driver_compat_x64_destroy(&guest);
    if (driver_compat_x64_init_protected(&guest, code, 0x100U+3U*DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE,
            data, sizeof(data), 0U, ids, 3U) != 0 ||
        driver_compat_x64_start(&guest, 1U, 32U) != 0 ||
        driver_compat_x64_step(&guest) != DRIVER_COMPAT_X64_STEP_HALTED) return 8;
    guest.hostcall_profile_id=binding.profile_id;
    cc.shift=2U; cc.read=0x100U; /* Hostcall thunk is not a guest callback. */
    if (driver_compat_x64_guest_copy_to(&guest, cc_address, &cc, sizeof(cc)) != 0 ||
        call(&binding, &guest, 0U, tc_address, cc_address, 0U, &result) == 0) return 9;
    driver_compat_x64_destroy(&guest);
    puts("PASS timecounter guest callbacks, wraparound, fractions, past/future and invalid input rejection");
    return 0;
}
