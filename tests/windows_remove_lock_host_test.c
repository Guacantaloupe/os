#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_shims.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

static void put_u64(uint8_t *p, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i) p[i] = (uint8_t)(value >> (i * 8U));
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

static int invoke(driver_compat_windows_shim_binding_t *binding,
                  driver_compat_x64_instance_t *guest, uint32_t shim_id,
                  const uint64_t args[5], uint64_t *result) {
    uint64_t rsp = guest->gpr[DRIVER_COMPAT_X64_RSP];
    uint8_t stack_arg[8];
    if (!binding || !guest || !args || !result || rsp > UINT64_MAX - 0x30U)
        return -1;
    guest->gpr[DRIVER_COMPAT_X64_RCX] = args[0];
    guest->gpr[DRIVER_COMPAT_X64_RDX] = args[1];
    guest->gpr[DRIVER_COMPAT_X64_R8] = args[2];
    guest->gpr[DRIVER_COMPAT_X64_R9] = args[3];
    put_u64(stack_arg, args[4]);
    if (driver_compat_x64_guest_copy_to(
            guest, rsp + 0x28U, stack_arg, sizeof(stack_arg)) != 0)
        return -1;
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

int main(void) {
    uint8_t code[8];
    memset(code, 0x90, sizeof(code));
    code[0] = 0xC3U;
    driver_compat_x64_instance_t *guest = calloc(1U, sizeof(*guest));
    CHECK(guest != NULL);
    CHECK(driver_compat_x64_init(guest, code, sizeof(code), NULL, 0U) == 0);
    guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x80U;
    uint64_t lock_address = 0U;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x20U, &lock_address) == 0);
    uint64_t mutex_address = 0U;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, 0x38U, &mutex_address) == 0);
    CHECK((mutex_address & 7U) == 0U);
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
        DRIVER_COMPAT_WINDOWS_SHIM_IO_INITIALIZE_REMOVE_LOCK_EX,
        DRIVER_COMPAT_WINDOWS_SHIM_IO_ACQUIRE_REMOVE_LOCK_EX,
        DRIVER_COMPAT_WINDOWS_SHIM_IO_RELEASE_REMOVE_LOCK_EX,
        DRIVER_COMPAT_WINDOWS_SHIM_IO_RELEASE_REMOVE_LOCK_AND_WAIT_EX,
        DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_MUTEX,
        DRIVER_COMPAT_WINDOWS_SHIM_KE_WAIT_FOR_SINGLE_OBJECT,
        DRIVER_COMPAT_WINDOWS_SHIM_KE_RELEASE_MUTEX,
    };
    const char *names[] = {
        "IoInitializeRemoveLockEx", "IoAcquireRemoveLockEx",
        "IoReleaseRemoveLockEx", "IoReleaseRemoveLockAndWaitEx",
        "KeInitializeMutex", "KeWaitForSingleObject", "KeReleaseMutex",
    };
    for (uint32_t i = 0; i < 7U; ++i) {
        uint32_t found = 0U;
        CHECK(driver_compat_windows_shim_resolve(
            &binding, "ntoskrnl.exe", names[i], 0U, 0, &found) == 0);
        CHECK(found == ids[i]);
    }
    driver_compat_windows_shim_binding_t generic;
    CHECK(driver_compat_windows_shim_binding_init(
        &generic, DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1) == 0);
    uint32_t denied_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &generic, "ntoskrnl.exe", "IoAcquireRemoveLockEx", 0U, 0,
        &denied_id) != 0);
    CHECK(driver_compat_windows_shim_resolve(
        &generic, "ntoskrnl.exe", "KeInitializeMutex", 0U, 0,
        &denied_id) != 0);
    CHECK(driver_compat_windows_shim_resolve(
        &generic, "ntoskrnl.exe", "KeReleaseMutex", 0U, 0,
        &denied_id) != 0);

    uint64_t result = UINT64_MAX;
    const uint64_t initialize_args[5] = {
        lock_address, 0x41696d57U, 0U, 0U, 0x20U,
    };
    CHECK(invoke(&binding, guest, ids[0], initialize_args, &result) == 0);
    CHECK(result == 0U);
    uint8_t bytes[0x20];
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(bytes[0] == 0U && bytes[1] == 0U && bytes[2] == 0U && bytes[3] == 0U);
    CHECK(get_u32(bytes + 4U) == 1U);
    CHECK(bytes[8] == 0U && bytes[10] == 6U && get_u32(bytes + 12U) == 0U);
    uint64_t event_list = lock_address + 16U;
    uint64_t flink = 0U, blink = 0U;
    memcpy(&flink, bytes + 16U, sizeof(flink));
    memcpy(&blink, bytes + 24U, sizeof(blink));
    CHECK(flink == event_list && blink == event_list);
    CHECK(driver_compat_x64_guest_range_accessible(
        guest, lock_address + 8U, 0x18U, DRIVER_COMPAT_X64_MEMORY_READ));
    CHECK(bytes[9] == 0U && bytes[11] == 0U);
    uint8_t event_copy[0x18];
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address + 8U, event_copy, sizeof(event_copy)) == 0);
    CHECK(event_copy[0] == 0U && event_copy[2] == 6U);

    const uint64_t acquire_args[5] = {
        lock_address, 1U, 0x1234U, 10U, 0x20U,
    };
    CHECK(invoke(&binding, guest, ids[1], acquire_args, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(get_u32(bytes + 4U) == 2U);
    const uint64_t release_args[5] = {lock_address, 1U, 0x20U, 0U, 0U};
    CHECK(invoke(&binding, guest, ids[2], release_args, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(get_u32(bytes + 4U) == 1U);
    uint8_t base_reference[0x20];
    memcpy(base_reference, bytes, sizeof(bytes));
    CHECK(invoke(&binding, guest, ids[2], release_args, &result) != 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(memcmp(base_reference, bytes, sizeof(bytes)) == 0);
    const uint64_t bad_size_args[5] = {
        lock_address, 1U, 0x1234U, 10U, 0x28U,
    };
    CHECK(invoke(&binding, guest, ids[1], bad_size_args, &result) != 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(memcmp(base_reference, bytes, sizeof(bytes)) == 0);

    /* A live second owner would require a scheduler wait queue; reject the
     * removal call without changing the lock or claiming it completed. */
    CHECK(invoke(&binding, guest, ids[1], acquire_args, &result) == 0);
    CHECK(invoke(&binding, guest, ids[1], acquire_args, &result) == 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    uint8_t before_wait[0x20];
    memcpy(before_wait, bytes, sizeof(bytes));
    const uint64_t wait_args[5] = {lock_address, 1U, 0x20U, 0U, 0U};
    CHECK(invoke(&binding, guest, ids[3], wait_args, &result) != 0);
    CHECK(guest->fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(memcmp(before_wait, bytes, sizeof(bytes)) == 0);

    /* Clear the synthetic extra references, then exercise the synchronous
     * remove case (the caller's one acquisition plus the base reference). */
    CHECK(invoke(&binding, guest, ids[2], release_args, &result) == 0);
    CHECK(invoke(&binding, guest, ids[2], release_args, &result) == 0);
    CHECK(invoke(&binding, guest, ids[1], acquire_args, &result) == 0);
    CHECK(invoke(&binding, guest, ids[3], wait_args, &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(bytes[0] == 1U && get_u32(bytes + 4U) == 0U &&
          get_u32(bytes + 12U) == 1U);
    CHECK(invoke(&binding, guest, ids[1], acquire_args, &result) == 0);
    CHECK(result == 0xC0000056U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, lock_address, bytes, sizeof(bytes)) == 0);
    CHECK(bytes[0] == 1U && get_u32(bytes + 4U) == 0U &&
          get_u32(bytes + 12U) == 1U);

    const uint64_t mutex_args[5] = {mutex_address, 0U, 0U, 0U, 0U};
    CHECK(invoke(&binding, guest, ids[4], mutex_args, &result) == 0);
    CHECK(result == 0U);
    uint8_t mutex[0x38];
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex, sizeof(mutex)) == 0);
    CHECK(mutex[0] == 2U && mutex[1] == 0U && mutex[2] == 14U &&
          mutex[3] == 0U && get_u32(mutex + 4U) == 1U);
    uint64_t header_flink = 0U, header_blink = 0U;
    uint64_t mutant_flink = 0U, mutant_blink = 0U;
    memcpy(&header_flink, mutex + 8U, sizeof(header_flink));
    memcpy(&header_blink, mutex + 16U, sizeof(header_blink));
    memcpy(&mutant_flink, mutex + 24U, sizeof(mutant_flink));
    memcpy(&mutant_blink, mutex + 32U, sizeof(mutant_blink));
    CHECK(header_flink == mutex_address + 8U &&
          header_blink == mutex_address + 8U);
    CHECK(mutant_flink == mutex_address + 0x18U &&
          mutant_blink == mutex_address + 0x18U);
    CHECK(get_u32(mutex + 0x28U) == 0U && mutex[0x30U] == 0U &&
          mutex[0x31U] == 1U);
    uint8_t mutex_before[0x38];
    memcpy(mutex_before, mutex, sizeof(mutex));
    const uint64_t invalid_level_args[5] = {
        mutex_address, 1U, 0U, 0U, 0U,
    };
    CHECK(invoke(&binding, guest, ids[4], invalid_level_args, &result) != 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex, sizeof(mutex)) == 0);
    CHECK(memcmp(mutex_before, mutex, sizeof(mutex)) == 0);
    const uint64_t misaligned_args[5] = {
        mutex_address + 1U, 0U, 0U, 0U, 0U,
    };
    CHECK(invoke(&binding, guest, ids[4], misaligned_args, &result) != 0);

    /* WMIACPI's supported serialized path waits on this mutex, then releases
     * it. Contended waits and Wait=TRUE release are outside this profile. */
    const uint64_t mutex_wait_args[5] = {
        mutex_address, 0U, 0U, 0U, 0U,
    };
    CHECK(invoke(&binding, guest, ids[5], mutex_wait_args, &result) == 0);
    CHECK(result == 0U && context.ke_mutex_recursion_depth == 1U &&
          context.ke_mutex_owner_token != 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex, sizeof(mutex)) == 0);
    CHECK(get_u32(mutex + 4U) == 0U &&
          get_u64(mutex + 0x28U) == context.ke_mutex_owner_token);
    CHECK(invoke(&binding, guest, ids[5], mutex_wait_args, &result) == 0);
    CHECK(result == 0U && context.ke_mutex_recursion_depth == 2U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex, sizeof(mutex)) == 0);
    CHECK(get_u32(mutex + 4U) == UINT32_MAX);

    const uint64_t mutex_release_args[5] = {
        mutex_address, 0U, 0U, 0U, 0U,
    };
    CHECK(invoke(&binding, guest, ids[6], mutex_release_args, &result) == 0);
    CHECK((int32_t)result == -1 && context.ke_mutex_recursion_depth == 1U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex, sizeof(mutex)) == 0);
    CHECK(get_u32(mutex + 4U) == 0U &&
          get_u64(mutex + 0x28U) == context.ke_mutex_owner_token);

    const uint64_t mutex_wait_true_args[5] = {
        mutex_address, 1U, 0U, 0U, 0U,
    };
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex_before, sizeof(mutex_before)) == 0);
    CHECK(invoke(&binding, guest, ids[6], mutex_wait_true_args, &result) != 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex, sizeof(mutex)) == 0);
    CHECK(memcmp(mutex_before, mutex, sizeof(mutex)) == 0);

    CHECK(invoke(&binding, guest, ids[6], mutex_release_args, &result) == 0);
    CHECK(result == 0U && context.ke_mutex_recursion_depth == 0U &&
          context.ke_mutex_owner_token == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, mutex_address, mutex, sizeof(mutex)) == 0);
    CHECK(get_u32(mutex + 4U) == 1U && get_u64(mutex + 0x28U) == 0U);
    CHECK(invoke(&binding, guest, ids[6], mutex_release_args, &result) != 0);
    const uint64_t unknown_mutex_args[5] = {
        mutex_address + 0x100U, 0U, 0U, 0U, 0U,
    };
    CHECK(invoke(&binding, guest, ids[6], unknown_mutex_args, &result) != 0);

    puts("PASS IO_REMOVE_LOCK and serialized KMUTEX acquire/release state rules");
    free(guest);
    return 0;
}
