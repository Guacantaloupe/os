#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_shims.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

#define TEST_SID_MAX 68U
#define TEST_ACL_HEADER 8U
#define TEST_ACE_HEADER 4U
#define TEST_SD_SIZE 40U

static void put_u16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8U);
}

static void put_u32(uint8_t *p, uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

static void put_u64(uint8_t *p, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

static uint16_t get_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8U));
}

static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static uint64_t get_u64(const uint8_t *p) {
    uint64_t value = 0U;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)p[i] << (i * 8U);
    return value;
}

static int invoke_args(driver_compat_windows_shim_binding_t *binding,
                       driver_compat_x64_instance_t *guest, uint32_t shim_id,
                       const uint64_t *args, uint32_t arg_count,
                       uint64_t *result) {
    static const uint8_t registers[4] = {
        DRIVER_COMPAT_X64_RCX, DRIVER_COMPAT_X64_RDX,
        DRIVER_COMPAT_X64_R8, DRIVER_COMPAT_X64_R9,
    };
    uint8_t stack_arg[8];
    if (!binding || !guest || !result || arg_count > 6U)
        return -1;
    for (uint32_t i = 0; i < 4U; ++i)
        guest->gpr[registers[i]] = i < arg_count ? args[i] : 0U;
    for (uint32_t i = 4U; i < arg_count; ++i) {
        uint64_t address = guest->gpr[DRIVER_COMPAT_X64_RSP] +
            0x28U + (uint64_t)(i - 4U) * 8U;
        put_u64(stack_arg, args[i]);
        if (driver_compat_x64_guest_copy_to(
                guest, address, stack_arg, sizeof(stack_arg)) != 0)
            return -1;
    }
    guest->rip = 0U;
    guest->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    guest->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    guest->hostcall_profile_id = binding->profile_id;
    guest->pending_hostcall_id = shim_id;
    guest->pending_hostcall_next_rip = 1U;
    guest->hostcall_count = 1U;
    guest->hostcall_ids[0] = shim_id;
    if (driver_compat_windows_shim_dispatch_hostcall(binding, guest) != 0)
        return -1;
    *result = guest->gpr[DRIVER_COMPAT_X64_RAX];
    return 0;
}

static void build_sid(uint8_t *sid, uint8_t revision, uint8_t subauthorities) {
    memset(sid, 0, TEST_SID_MAX);
    sid[0] = revision;
    sid[1] = subauthorities;
    sid[7] = 5U; /* SECURITY_NT_AUTHORITY */
    for (uint8_t i = 0; i < subauthorities && i < 15U; ++i)
        put_u32(sid + 8U + (uint32_t)i * 4U, 18U + i);
}

int main(void) {
    uint8_t code[8];
    memset(code, 0x90, sizeof(code));
    code[0] = 0xC3U;
    driver_compat_x64_instance_t *guest = calloc(1U, sizeof(*guest));
    CHECK(guest != NULL);
    CHECK(driver_compat_x64_init(guest, code, sizeof(code), NULL, 0U) == 0);
    guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x400U;
    driver_compat_windows_driver_context_t context = {0};
    context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    context.device_cap_handle = UINT32_MAX;
    context.mmio_cap_handle = UINT32_MAX;
    context.bar_index = UINT32_MAX;
    context.dma_broker_cap_handle = UINT32_MAX;
    context.dma_address_bits = 32U;
    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
        &binding,
        DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
        &binding, &context) == 0);

    const uint32_t ids[] = {
        DRIVER_COMPAT_WINDOWS_SHIM_MM_PAGE_ENTIRE_DRIVER,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_LENGTH_SID,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_SECURITY_DESCRIPTOR,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_OWNER_SECURITY_DESCRIPTOR,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_GROUP_SECURITY_DESCRIPTOR,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_DACL_SECURITY_DESCRIPTOR,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_SACL_SECURITY_DESCRIPTOR,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_ACL,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_ACCESS_ALLOWED_ACE,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_MANDATORY_ACE,
        DRIVER_COMPAT_WINDOWS_SHIM_OB_SET_SECURITY_OBJECT_BY_POINTER,
    };
    const char *names[] = {
        "MmPageEntireDriver", "RtlLengthSid",
        "RtlCreateSecurityDescriptor", "RtlSetOwnerSecurityDescriptor",
        "RtlSetGroupSecurityDescriptor", "RtlSetDaclSecurityDescriptor",
        "RtlSetSaclSecurityDescriptor", "RtlCreateAcl",
        "RtlAddAccessAllowedAce", "RtlAddMandatoryAce",
        "ObSetSecurityObjectByPointer",
    };
    for (uint32_t i = 0; i < 11U; ++i) {
        uint32_t found = 0U;
        CHECK(driver_compat_windows_shim_resolve(
            &binding, "ntoskrnl.exe", names[i], 0U, 0, &found) == 0);
        CHECK(found == ids[i]);
    }
    driver_compat_windows_shim_binding_t base;
    CHECK(driver_compat_windows_shim_binding_init(
        &base, DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1) == 0);
    uint32_t denied = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &base, "ntoskrnl.exe", "RtlCreateSecurityDescriptor",
        0U, 0, &denied) != 0);

    uint64_t sid_address = 0U;
    uint64_t bad_sid_address = 0U;
    uint64_t acl_address = 0U;
    uint64_t small_acl_address = 0U;
    uint64_t sd_address = 0U;
    uint64_t bad_sd_address = 0U;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x40U, &sid_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x40U, &bad_sid_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x100U, &acl_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x10U, &small_acl_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x40U, &sd_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x40U, &bad_sd_address) == 0);

    uint8_t sid[TEST_SID_MAX];
    uint8_t expected_sid[TEST_SID_MAX];
    build_sid(sid, 1U, 1U);
    memcpy(expected_sid, sid, sizeof(expected_sid));
    CHECK(driver_compat_x64_guest_copy_to(
        guest, sid_address, sid, sizeof(sid)) == 0);
    build_sid(sid, 2U, 1U);
    CHECK(driver_compat_x64_guest_copy_to(
        guest, bad_sid_address, sid, sizeof(sid)) == 0);

    uint64_t result = 0U;
    const uint64_t args[6] = {0U, 0U, 0U, 0U, 0U, 0U};
    uint64_t call[6];
    memcpy(call, args, sizeof(call));
    call[0] = sid_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_LENGTH_SID, call, 1U, &result) == 0);
    CHECK(result == 12U);
    call[0] = bad_sid_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_LENGTH_SID, call, 1U, &result) == 0);
    CHECK(result == 0U);

    memset(call, 0, sizeof(call));
    call[0] = sd_address;
    call[1] = 1U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_SECURITY_DESCRIPTOR,
        call, 2U, &result) == 0);
    CHECK(result == 0U);
    uint8_t descriptor[TEST_SD_SIZE];
    CHECK(driver_compat_x64_guest_copy_from(
        guest, sd_address, descriptor, sizeof(descriptor)) == 0);
    CHECK(descriptor[0] == 1U && get_u16(descriptor + 2U) == 0U);
    CHECK(get_u64(descriptor + 8U) == 0U &&
          get_u64(descriptor + 16U) == 0U &&
          get_u64(descriptor + 24U) == 0U &&
          get_u64(descriptor + 32U) == 0U);

    memset(call, 0, sizeof(call));
    call[0] = sd_address;
    call[1] = sid_address;
    call[2] = 0U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_OWNER_SECURITY_DESCRIPTOR,
        call, 3U, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, sd_address, descriptor, sizeof(descriptor)) == 0);
    CHECK((get_u16(descriptor + 2U) & 1U) == 0U);
    CHECK(get_u64(descriptor + 8U) == sid_address);
    call[2] = 1U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_OWNER_SECURITY_DESCRIPTOR,
        call, 3U, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, sd_address, descriptor, sizeof(descriptor)) == 0);
    CHECK((get_u16(descriptor + 2U) & 1U) != 0U);

    call[2] = 0U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_GROUP_SECURITY_DESCRIPTOR,
        call, 3U, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, sd_address, descriptor, sizeof(descriptor)) == 0);
    CHECK((get_u16(descriptor + 2U) & 2U) == 0U);
    CHECK(get_u64(descriptor + 16U) == sid_address);

    memset(call, 0, sizeof(call));
    call[0] = acl_address;
    call[1] = 0x80U;
    call[2] = 2U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_ACL, call, 3U, &result) == 0);
    CHECK(result == 0U);
    uint8_t acl[0x100];
    CHECK(driver_compat_x64_guest_copy_from(
        guest, acl_address, acl, sizeof(acl)) == 0);
    CHECK(acl[0] == 2U && get_u16(acl + 2U) == 0x80U &&
          get_u16(acl + 4U) == 0U);

    memset(call, 0, sizeof(call));
    call[0] = acl_address;
    call[1] = 2U;
    call[2] = 0x1201BFU;
    call[3] = sid_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_ACCESS_ALLOWED_ACE,
        call, 4U, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, acl_address, acl, sizeof(acl)) == 0);
    CHECK(get_u16(acl + 4U) == 1U);
    CHECK(acl[TEST_ACL_HEADER] == 0U && acl[TEST_ACL_HEADER + 1U] == 0U);
    CHECK(get_u16(acl + TEST_ACL_HEADER + 2U) == 20U);
    CHECK(get_u32(acl + TEST_ACL_HEADER + 4U) == 0x1201BFU);
    CHECK(memcmp(acl + TEST_ACL_HEADER + 8U, expected_sid, 12U) == 0);

    memset(call, 0, sizeof(call));
    call[0] = acl_address;
    call[1] = 2U;
    call[2] = 0U;
    call[3] = sid_address;
    call[4] = 0x11U;
    call[5] = 1U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_MANDATORY_ACE,
        call, 6U, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, acl_address, acl, sizeof(acl)) == 0);
    CHECK(get_u16(acl + 4U) == 2U);
    const uint32_t second = TEST_ACL_HEADER + 20U;
    CHECK(acl[second] == 0x11U && acl[second + 1U] == 0U);
    CHECK(get_u16(acl + second + 2U) == 20U);
    CHECK(get_u32(acl + second + 4U) == 1U);
    CHECK(memcmp(acl + second + 8U, expected_sid, 12U) == 0);

    memset(call, 0, sizeof(call));
    call[0] = sd_address;
    call[1] = 1U;
    call[2] = acl_address;
    call[3] = 0U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_DACL_SECURITY_DESCRIPTOR,
        call, 4U, &result) == 0);
    CHECK(result == 0U);
    call[0] = sd_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_SACL_SECURITY_DESCRIPTOR,
        call, 4U, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, sd_address, descriptor, sizeof(descriptor)) == 0);
    CHECK((get_u16(descriptor + 2U) & 0x0004U) != 0U);
    CHECK((get_u16(descriptor + 2U) & 0x0010U) != 0U);
    CHECK(get_u64(descriptor + 32U) == acl_address);
    CHECK(get_u64(descriptor + 24U) == acl_address);

    memset(call, 0, sizeof(call));
    call[0] = 0x1234U;
    call[1] = 0x0FU;
    call[2] = sd_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_OB_SET_SECURITY_OBJECT_BY_POINTER,
        call, 3U, &result) == 0);
    CHECK(result == 0U);
    call[1] = 0x20U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_OB_SET_SECURITY_OBJECT_BY_POINTER,
        call, 3U, &result) == 0);
    CHECK(result == 0xC000000DU);
    call[0] = 0x1234U;
    call[1] = 0U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_MM_PAGE_ENTIRE_DRIVER,
        call, 1U, &result) == 0);
    CHECK(result == 0U);

    memset(call, 0, sizeof(call));
    call[0] = small_acl_address;
    call[1] = 8U;
    call[2] = 2U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_ACL, call, 3U, &result) == 0);
    CHECK(result == 0U);
    call[0] = small_acl_address;
    call[1] = 2U;
    call[2] = 0x1201BFU;
    call[3] = sid_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_ACCESS_ALLOWED_ACE,
        call, 4U, &result) == 0);
    CHECK(result == 0xC0000023U);
    uint8_t small_acl[TEST_ACL_HEADER];
    CHECK(driver_compat_x64_guest_copy_from(
        guest, small_acl_address, small_acl, sizeof(small_acl)) == 0);
    CHECK(get_u16(small_acl + 4U) == 0U);

    call[0] = acl_address;
    call[1] = 2U;
    call[2] = 0x1201BFU;
    call[3] = bad_sid_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_ACCESS_ALLOWED_ACE,
        call, 4U, &result) == 0);
    CHECK(result == 0xC0000078U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, acl_address, acl, sizeof(acl)) == 0);
    CHECK(get_u16(acl + 4U) == 2U);

    CHECK(driver_compat_x64_guest_copy_from(
        guest, sd_address, descriptor, sizeof(descriptor)) == 0);
    put_u16(descriptor + 2U, (uint16_t)(get_u16(descriptor + 2U) | 0x8000U));
    CHECK(driver_compat_x64_guest_copy_to(
        guest, bad_sd_address, descriptor, sizeof(descriptor)) == 0);
    memset(call, 0, sizeof(call));
    call[0] = bad_sd_address;
    call[1] = 1U;
    call[2] = acl_address;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_DACL_SECURITY_DESCRIPTOR,
        call, 4U, &result) == 0);
    CHECK(result == 0xC000007AU);

    memset(call, 0, sizeof(call));
    call[0] = bad_sd_address;
    call[1] = 2U;
    CHECK(invoke_args(&binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_SECURITY_DESCRIPTOR,
        call, 2U, &result) == 0);
    CHECK(result == 0xC0000058U);

    puts("PASS Null.sys security shims: SID/ACL/SD construction, bounded guest memory, and unsupported paths");
    free(guest);
    return 0;
}
