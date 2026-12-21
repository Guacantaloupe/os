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

#define XOR_LENGTH 1088U

static const uint8_t chacha_state[64] = {
    0x65, 0x78, 0x70, 0x61, 0x6e, 0x64, 0x20, 0x33,
    0x32, 0x2d, 0x62, 0x79, 0x74, 0x65, 0x20, 0x6b,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
    0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09,
    0x00, 0x00, 0x00, 0x4a, 0x00, 0x00, 0x00, 0x00,
};

static const uint8_t chacha20_block[64] = {
    0x10, 0xf1, 0xe7, 0xe4, 0xd1, 0x3b, 0x59, 0x15,
    0x50, 0x0f, 0xdd, 0x1f, 0xa3, 0x20, 0x71, 0xc4,
    0xc7, 0xd1, 0xf4, 0xc7, 0x33, 0xc0, 0x68, 0x03,
    0x04, 0x22, 0xaa, 0x9a, 0xc3, 0xd4, 0x6c, 0x4e,
    0xd2, 0x82, 0x64, 0x46, 0x07, 0x9f, 0xaa, 0x09,
    0x14, 0xc2, 0xd7, 0x05, 0xd9, 0x8b, 0x02, 0xa2,
    0xb5, 0x12, 0x9c, 0xd1, 0xde, 0x16, 0x4e, 0xb9,
    0xcb, 0xd0, 0x83, 0xe8, 0xa2, 0x50, 0x3c, 0x4e,
};

static const uint8_t chacha12_block[64] = {
    0x7f, 0x8b, 0x13, 0x66, 0x77, 0xc7, 0x37, 0x99,
    0xe3, 0xe7, 0x77, 0x7d, 0x16, 0xe6, 0xd8, 0xcc,
    0xc7, 0x87, 0xce, 0x39, 0x69, 0x49, 0x90, 0xc6,
    0x28, 0xe0, 0x87, 0x02, 0x9c, 0xe9, 0x19, 0x0b,
    0xda, 0x4b, 0xe3, 0x1a, 0xc3, 0xfe, 0x21, 0x02,
    0xa9, 0xad, 0x73, 0x7c, 0xf8, 0x2f, 0xa3, 0xb0,
    0x6e, 0x68, 0xb6, 0x33, 0x71, 0xc6, 0x5c, 0x82,
    0x72, 0x99, 0x04, 0x0a, 0xde, 0x1b, 0xa8, 0xa0,
};

/* draft-irtf-cfrg-xchacha-03, section 2.2.1. */
static const uint8_t hchacha20_output[32] = {
    0x82, 0x41, 0x3b, 0x42, 0x27, 0xb2, 0x7b, 0xfe,
    0xd3, 0x0e, 0x42, 0x50, 0x8a, 0x87, 0x7d, 0x73,
    0xa0, 0xf9, 0xe4, 0xd5, 0x8a, 0x74, 0xa8, 0x53,
    0xc1, 0x2e, 0xc4, 0x13, 0x26, 0xd3, 0xec, 0xdc,
};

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

static int run_xor_case(
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest,
    uint64_t destination, uint64_t source1, uint64_t source2,
    uint64_t verify_address, uint32_t length,
    const uint8_t *input1, const uint8_t *input2,
    const uint8_t *expected) {
    static uint8_t observed[XOR_LENGTH];
    uint64_t result = UINT64_MAX;
    if (driver_compat_x64_guest_copy_to(
            guest, source1, input1, length) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, source2, input2, length) != 0)
        return -1;
    if (guest_call(binding, guest, DRIVER_COMPAT_LINUX_SHIM_CRYPTO_XOR,
            (const uint64_t[6]){destination, source1, source2,
                                 length, 0U, 0U}, &result) != 0)
        return -1;
    if (driver_compat_x64_guest_copy_from(
            guest, verify_address, observed, length) != 0)
        return -1;
    return memcmp(observed, expected, length) == 0 ? 0 : -1;
}

static int run_chacha_case(
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest,
    uint64_t state_address, uint64_t stream_address, uint32_t rounds,
    const uint8_t expected_block[64]) {
    static uint8_t prefill[64];
    static uint8_t observed_block[64];
    static uint8_t observed_state[64];
    static uint8_t expected_state[64];
    uint64_t result = UINT64_MAX;
    for (uint32_t i = 0; i < 64U; ++i) prefill[i] = 0xa5U;
    for (uint32_t i = 0; i < 64U; ++i) expected_state[i] = chacha_state[i];
    expected_state[48] = 0x02U;
    expected_state[49] = 0x00U;
    expected_state[50] = 0x00U;
    expected_state[51] = 0x00U;
    if (driver_compat_x64_guest_copy_to(
            guest, state_address, chacha_state, 64U) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, stream_address, prefill, 64U) != 0)
        return -1;
    if (guest_call(binding, guest,
            DRIVER_COMPAT_LINUX_SHIM_CHACHA_BLOCK_GENERIC,
            (const uint64_t[6]){state_address, stream_address,
                                 rounds, 0U, 0U, 0U}, &result) != 0)
        return -1;
    if (driver_compat_x64_guest_copy_from(
            guest, stream_address, observed_block, 64U) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, state_address, observed_state, 64U) != 0)
        return -1;
    if (memcmp(observed_block, expected_block, 64U) != 0 ||
        memcmp(observed_state, expected_state, 64U) != 0)
        return -1;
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
    static uint8_t code[0x400] = {0};
    static uint8_t data[0x2000] = {0};
    static uint8_t source1[XOR_LENGTH];
    static uint8_t source2[XOR_LENGTH];
    static uint8_t expected[XOR_LENGTH];
    const uint32_t hostcall_thunk_start = 0x100U;
    const uint32_t import_count = 3U;
    const uint32_t code_size = hostcall_thunk_start + import_count *
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    static const uint32_t imports[] = {
        DRIVER_COMPAT_LINUX_SHIM_CRYPTO_XOR,
        DRIVER_COMPAT_LINUX_SHIM_CHACHA_BLOCK_GENERIC,
        DRIVER_COMPAT_LINUX_SHIM_HCHACHA_BLOCK_GENERIC,
    };
    const uint64_t data_address = code_size + 2U;
    const uint64_t xor_source1 = data_address + 0x000U;
    const uint64_t xor_source2 = data_address + 0x800U;
    const uint64_t xor_destination = data_address + 0x1000U;
    const uint64_t chacha_state_address = data_address + 0x1800U;
    const uint64_t chacha_stream_address = data_address + 0x1840U;
    uint64_t result = UINT64_MAX;

    CHECK(driver_compat_linux_shim_binding_init(
              &binding, &profile, &context) == 0,
          "bind minimal crypto-utils profile");
    for (uint32_t offset = 0; offset < code_size; ++offset)
        code[offset] = 0x90U;
    code[0] = 0x90U;
    code[1] = 0xC3U;
    for (uint32_t i = 0; i < import_count; ++i) {
        uint32_t offset = hostcall_thunk_start +
            i * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        code[offset] = 0x0FU;
        code[offset + 1U] = 0x0BU;
        for (uint32_t byte = 0; byte < sizeof(uint32_t); ++byte)
            code[offset + 2U + byte] =
                (uint8_t)(imports[i] >> (byte * 8U));
        code[offset + 6U] = 0xC3U;
    }
    CHECK(driver_compat_x64_init_protected(
              &guest, code, code_size, data, sizeof(data), 0U,
              imports, import_count) == 0,
          "initialize guest with crypto_xor and chacha imports");
    CHECK(guest.hostcall_count == import_count &&
          guest.hostcall_thunk_start == hostcall_thunk_start,
          "crypto-utils hostcall thunk geometry");
    guest.hostcall_profile_id = binding.profile_id;
    CHECK(driver_compat_x64_start(&guest, 1U, 32U) == 0,
          "start crypto-utils guest setup entry");
    CHECK(driver_compat_x64_step(&guest) ==
              DRIVER_COMPAT_X64_STEP_HALTED,
          "halt crypto-utils guest setup entry");

    for (uint32_t i = 0; i < XOR_LENGTH; ++i) {
        source1[i] = (uint8_t)(i * 13U + 7U);
        source2[i] = (uint8_t)(0xA5U ^ (i * 29U));
        expected[i] = source1[i] ^ source2[i];
    }
    CHECK(run_xor_case(&binding, &guest,
              xor_destination, xor_source1, xor_source2,
              xor_destination, XOR_LENGTH,
              source1, source2, expected) == 0,
          "__crypto_xor non-overlapping 1088-byte buffer");
    CHECK(run_xor_case(&binding, &guest,
              xor_source1, xor_source1, xor_source2,
              xor_source1, XOR_LENGTH,
              source1, source2, expected) == 0,
          "__crypto_xor in-place destination equals source1");
    CHECK(run_xor_case(&binding, &guest,
              xor_source2, xor_source1, xor_source2,
              xor_source2, XOR_LENGTH,
              source1, source2, expected) == 0,
          "__crypto_xor in-place destination equals source2");
    CHECK(guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_CRYPTO_XOR,
              (const uint64_t[6]){0U, 0U, 0U, 0U, 0U, 0U},
              &result) == 0,
          "__crypto_xor accepts zero length with null buffers");
    puts("PASS __crypto_xor uses checked guest ranges and preserves alias semantics");

    CHECK(run_chacha_case(&binding, &guest,
              chacha_state_address, chacha_stream_address, 20U,
              chacha20_block) == 0,
          "chacha_block_generic 20-round RFC 8439 block and counter increment");
    CHECK(run_chacha_case(&binding, &guest,
              chacha_state_address, chacha_stream_address, 12U,
              chacha12_block) == 0,
          "chacha_block_generic 12-round block and counter increment");
    puts("PASS chacha_block_generic matches ChaCha20 and ChaCha12 vectors");

    {
        uint8_t state[64], observed[64], output[32];
        const uint8_t nonce[16] = {
            0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x4a,
            0x00, 0x00, 0x00, 0x00, 0x31, 0x41, 0x59, 0x27,
        };
        uint64_t state_address = data_address + 0x1900U;
        uint64_t output_address = data_address + 0x1940U;
        memcpy(state, chacha_state, sizeof(state));
        memcpy(state + 48U, nonce, sizeof(nonce));
        CHECK(driver_compat_x64_guest_copy_to(
                  &guest, state_address, state, sizeof(state)) == 0 &&
              guest_call(&binding, &guest,
                  DRIVER_COMPAT_LINUX_SHIM_HCHACHA_BLOCK_GENERIC,
                  (const uint64_t[6]){state_address, output_address, 20U,
                                       0U, 0U, 0U}, &result) == 0 &&
              driver_compat_x64_guest_copy_from(
                  &guest, output_address, output, sizeof(output)) == 0 &&
              driver_compat_x64_guest_copy_from(
                  &guest, state_address, observed, sizeof(observed)) == 0 &&
              memcmp(output, hchacha20_output, sizeof(output)) == 0 &&
              memcmp(state, observed, sizeof(state)) == 0,
              "hchacha_block_generic published vector and unchanged state");
        CHECK(guest_call(&binding, &guest,
                  DRIVER_COMPAT_LINUX_SHIM_HCHACHA_BLOCK_GENERIC,
                  (const uint64_t[6]){state_address, output_address, 8U,
                                       0U, 0U, 0U}, &result) != 0,
              "hchacha_block_generic rejects unsupported rounds");
    }
    puts("PASS hchacha_block_generic matches the published HChaCha20 vector");

    CHECK(guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_CHACHA_BLOCK_GENERIC,
              (const uint64_t[6]){chacha_state_address,
                                   chacha_stream_address, 8U, 0U, 0U, 0U},
              &result) != 0,
          "chacha_block_generic rejects unsupported round counts");
    puts("PASS chacha_block_generic fails closed on unsupported rounds");

    driver_compat_x64_destroy(&guest);
    return 0;
}
