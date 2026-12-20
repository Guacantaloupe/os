#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver_compat_linux_shims.h"

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fputs("FAIL " message "\n", stderr); \
        return 1; \
    } \
} while (0)

static int guest_call(
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest, uint32_t shim_id,
    const uint64_t arguments[6], uint64_t *result_out) {
    uint32_t index = UINT32_MAX;
    for (uint32_t i = 0; i < guest->hostcall_count; ++i)
        if (guest->hostcall_ids[i] == shim_id) index = i;
    if (index == UINT32_MAX || !result_out ||
        driver_compat_x64_restart(
            guest, guest->hostcall_thunk_start +
                index * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE,
            128U) != 0) {
        return -1;
    }
    guest->gpr[DRIVER_COMPAT_X64_RDI] = arguments[0];
    guest->gpr[DRIVER_COMPAT_X64_RSI] = arguments[1];
    guest->gpr[DRIVER_COMPAT_X64_RDX] = arguments[2];
    guest->gpr[DRIVER_COMPAT_X64_RCX] = arguments[3];
    guest->gpr[DRIVER_COMPAT_X64_R8] = arguments[4];
    guest->gpr[DRIVER_COMPAT_X64_R9] = arguments[5];
    int saw_hostcall = 0;
    for (uint32_t i = 0; i < 8U; ++i) {
        driver_compat_x64_step_t step = driver_compat_x64_step(guest);
        if (step == DRIVER_COMPAT_X64_STEP_HOSTCALL) {
            saw_hostcall = 1;
            break;
        }
        if (step == DRIVER_COMPAT_X64_STEP_FAULTED ||
            step == DRIVER_COMPAT_X64_STEP_HALTED)
            return -1;
    }
    int dispatch_result = saw_hostcall
        ? driver_compat_linux_shim_dispatch_hostcall(binding, guest) : -1;
    if (!saw_hostcall || dispatch_result != 0) {
        return -1;
    }
    for (uint32_t i = 0; i < 8U &&
         guest->state == DRIVER_COMPAT_X64_RUNNING; ++i) {
        driver_compat_x64_step_t step = driver_compat_x64_step(guest);
        if (step == DRIVER_COMPAT_X64_STEP_FAULTED) return -1;
    }
    if (guest->state != DRIVER_COMPAT_X64_HALTED) return -1;
    *result_out = guest->gpr[DRIVER_COMPAT_X64_RAX];
    return 0;
}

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
    static driver_compat_x64_instance_t guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static uint8_t code[0x200] = {0};
    static uint8_t data[0x1000] = {0};
    const uint32_t hostcall_thunk_start = 0x100U;
    const uint32_t import_count = 1U;
    const uint32_t code_size = hostcall_thunk_start + import_count *
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    static const uint32_t imports[] = {
        DRIVER_COMPAT_LINUX_SHIM_CRC32_LE,
    };
    const uint64_t data_address = code_size;
    static const uint8_t vector1[] = "123456789";
    static const uint8_t vector2[] = "hello";
    uint64_t result = UINT64_MAX;

    CHECK(driver_compat_linux_shim_binding_init(
              &binding, &profile, &context) == 0,
          "bind minimal CRC32 profile");
    for (uint32_t offset = 0; offset < code_size; ++offset)
        code[offset] = 0x90U;
    code[0] = 0x90U;
    code[1] = 0xC3U;
    code[hostcall_thunk_start] = 0x0FU;
    code[hostcall_thunk_start + 1U] = 0x0BU;
    for (uint32_t byte = 0; byte < sizeof(uint32_t); ++byte)
        code[hostcall_thunk_start + 2U + byte] =
            (uint8_t)(DRIVER_COMPAT_LINUX_SHIM_CRC32_LE >> (byte * 8U));
    code[hostcall_thunk_start + 6U] = 0xC3U;
    CHECK(driver_compat_x64_init_protected(
              &guest, code, code_size, data, sizeof(data), 0U,
              imports, import_count) == 0,
          "initialize guest with crc32_le import");
    CHECK(guest.hostcall_count == import_count &&
          guest.hostcall_thunk_start == hostcall_thunk_start,
          "crc32_le hostcall thunk geometry");
    guest.hostcall_profile_id = binding.profile_id;
    CHECK(driver_compat_x64_start(&guest, 1U, 32U) == 0,
          "start CRC32 guest setup entry");
    CHECK(driver_compat_x64_step(&guest) ==
              DRIVER_COMPAT_X64_STEP_HALTED,
          "halt CRC32 guest setup entry");

    CHECK(driver_compat_x64_guest_copy_to(
              &guest, data_address, vector1,
              (uint32_t)(sizeof(vector1) - 1U)) == 0,
          "write 123456789 CRC32 vector into guest data");
    CHECK(guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_CRC32_LE,
              (const uint64_t[6]){0xFFFFFFFFU, data_address,
                                   sizeof(vector1) - 1U, 0U, 0U, 0U},
              &result) == 0 &&
          (uint32_t)result == 0x340BC6D9U,
          "crc32_le raw seed/finalization vector 123456789");

    CHECK(driver_compat_x64_guest_copy_to(
              &guest, data_address, vector2,
              (uint32_t)(sizeof(vector2) - 1U)) == 0,
          "write hello CRC32 vector into guest data");
    CHECK(guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_CRC32_LE,
              (const uint64_t[6]){0U, data_address,
                                   sizeof(vector2) - 1U, 0U, 0U, 0U},
              &result) == 0 &&
          (uint32_t)result == 0xF032519BU,
          "crc32_le zero-seed vector hello");

    CHECK(guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_CRC32_LE,
              (const uint64_t[6]){0x12345678U, 0U, 0U, 0U, 0U, 0U},
              &result) == 0 &&
          (uint32_t)result == 0x12345678U,
          "crc32_le zero-length preserves seed");
    puts("PASS crc32_le seed, length, and guest-buffer semantics");

    CHECK(guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_CRC32_LE,
              (const uint64_t[6]){0U, data_address,
                                   UINT64_C(0x1000001), 0U, 0U, 0U},
              &result) != 0,
          "crc32_le rejects oversized guest buffer");
    puts("PASS crc32_le rejects oversized guest buffer");

    driver_compat_x64_destroy(&guest);
    return 0;
}
