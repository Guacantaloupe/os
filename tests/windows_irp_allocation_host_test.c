#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_shims.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

#define DRIVER_OBJECT_SIZE 0x150U
#define DEVICE_OBJECT_SIZE 0x150U

static uint16_t get_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8U);
}

static uint64_t get_u64(const uint8_t *p) {
    uint64_t value = 0U;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)p[i] << (i * 8U);
    return value;
}

static int invoke(driver_compat_windows_shim_binding_t *binding,
                  driver_compat_x64_instance_t *guest, uint32_t shim_id,
                  uint64_t arg1, uint64_t arg2, uint64_t *result) {
    guest->gpr[DRIVER_COMPAT_X64_RCX] = arg1;
    guest->gpr[DRIVER_COMPAT_X64_RDX] = arg2;
    guest->rip = 0U;
    guest->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    guest->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    guest->hostcall_profile_id = binding->profile_id;
    guest->hostcall_count = 1U;
    guest->hostcall_ids[0] = shim_id;
    guest->pending_hostcall_id = shim_id;
    guest->pending_hostcall_next_rip = 1U;
    if (driver_compat_windows_shim_dispatch_hostcall(binding, guest) != 0)
        return -1;
    *result = guest->gpr[DRIVER_COMPAT_X64_RAX];
    return 0;
}

static int read_guest(driver_compat_x64_instance_t *guest, uint64_t address,
                      void *buffer, uint32_t length) {
    return driver_compat_x64_guest_copy_from(
        guest, address, buffer, length);
}

int main(void) {
    uint8_t code[8];
    memset(code, 0x90, sizeof(code));
    code[0] = 0xC3U;
    driver_compat_x64_instance_t *guest = calloc(1U, sizeof(*guest));
    CHECK(guest != NULL);
    CHECK(driver_compat_x64_init(guest, code, sizeof(code), NULL, 0U) == 0);
    guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x80U;

    uint64_t driver_object = 0U, bus_object = 0U, pdo = 0U, fdo = 0U;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DRIVER_OBJECT_SIZE, &driver_object) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DRIVER_OBJECT_SIZE, &bus_object) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DEVICE_OBJECT_SIZE, &pdo) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DEVICE_OBJECT_SIZE, &fdo) == 0);

    driver_compat_windows_driver_context_t context = {0};
    context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    context.driver_object = driver_object;
    context.bus_driver_object = bus_object;
    context.physical_device_object = pdo;
    context.lower_device_object = pdo;
    context.attached_device_object = fdo;
    context.pnp_started = 1U;
    context.device_cap_handle = 0U;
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

    uint32_t allocate_id = 0U, free_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "IoAllocateIrp", 0U, 0,
        &allocate_id) == 0);
    CHECK(allocate_id == DRIVER_COMPAT_WINDOWS_SHIM_IO_ALLOCATE_IRP);
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "IoFreeIrp", 0U, 0, &free_id) == 0);
    CHECK(free_id == DRIVER_COMPAT_WINDOWS_SHIM_IO_FREE_IRP);

    driver_compat_windows_shim_binding_t generic;
    CHECK(driver_compat_windows_shim_binding_init(
        &generic, DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1) == 0);
    CHECK(driver_compat_windows_shim_resolve(
        &generic, "ntoskrnl.exe", "IoAllocateIrp", 0U, 0,
        &allocate_id) != 0);

    uint64_t irp = 0U;
    CHECK(invoke(&binding, guest, allocate_id, 2U, 0U, &irp) == 0);
    CHECK(irp != 0U);
    uint8_t packet[0x160];
    CHECK(read_guest(guest, irp, packet, sizeof(packet)) == 0);
    CHECK(get_u16(packet) == 6U);
    CHECK(get_u16(packet + 2U) == sizeof(packet));
    CHECK(get_u64(packet + 0x20U) == irp + 0x20U);
    CHECK(get_u64(packet + 0x28U) == irp + 0x20U);
    CHECK(packet[0x42U] == 2U);
    CHECK(packet[0x43U] == 3U);
    CHECK(packet[0x47U] == 1U);
    CHECK(get_u64(packet + 0xB8U) == irp + sizeof(packet));
    for (uint32_t i = 0xD0U; i < sizeof(packet); ++i)
        CHECK(packet[i] == 0U);

    uint64_t rejected = UINT64_MAX;
    CHECK(invoke(&binding, guest, allocate_id, 1U, 0U, &rejected) == 0);
    CHECK(rejected == 0U);
    CHECK(invoke(&binding, guest, allocate_id, 3U, 0U, &rejected) == 0);
    CHECK(rejected == 0U);
    CHECK(invoke(&binding, guest, allocate_id, 2U, 1U, &rejected) == 0);
    CHECK(rejected == 0U);

    CHECK(invoke(&binding, guest, free_id, irp, 0U, &rejected) == 0);
    CHECK(rejected == 0U);
    CHECK(invoke(&binding, guest, free_id, irp, 0U, &rejected) != 0);
    CHECK(invoke(&binding, guest, free_id, fdo, 0U, &rejected) != 0);

    uint64_t live[DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX];
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX; ++i) {
        CHECK(invoke(&binding, guest, allocate_id, 2U, 0U, &live[i]) == 0);
        CHECK(live[i] != 0U);
    }
    CHECK(invoke(&binding, guest, allocate_id, 2U, 0U, &rejected) == 0);
    CHECK(rejected == 0U);
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX; ++i)
        CHECK(invoke(&binding, guest, free_id, live[i], 0U, &rejected) == 0);

    puts("PASS tracked IoAllocateIrp layout, exact free ownership, and profile bounds");
    free(guest);
    return 0;
}
