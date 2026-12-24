#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_shims.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

#define DEVICE_OBJECT_SIZE 0x150U
#define DRIVER_OBJECT_SIZE 0x150U
#define IO_TYPE_DEVICE 3U
#define IO_TYPE_DRIVER 4U

static void put_u16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8U);
}

static void put_u32(uint8_t *p, uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static void put_u64(uint8_t *p, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

static int invoke_id(driver_compat_windows_shim_binding_t *binding,
                     driver_compat_x64_instance_t *guest, uint32_t shim_id,
                     uint64_t arg1, uint64_t arg2, uint64_t *result) {
    guest->gpr[DRIVER_COMPAT_X64_RDX] = arg2;
    guest->gpr[DRIVER_COMPAT_X64_RCX] = arg1;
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

static int invoke_get_attached(
    driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest, uint64_t input, uint64_t *result) {
    return invoke_id(binding, guest,
        DRIVER_COMPAT_WINDOWS_SHIM_IO_GET_ATTACHED_DEVICE_REFERENCE,
        input, 0U, result);
}

int main(void) {
    uint8_t code[8];
    memset(code, 0x90, sizeof(code));
    code[0] = 0xC3U;
    driver_compat_x64_instance_t *guest = calloc(1U, sizeof(*guest));
    CHECK(guest != NULL);
    CHECK(driver_compat_x64_init(guest, code, sizeof(code), NULL, 0U) == 0);
    guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x80U;
    enum { TEST_IRP_SIZE = 0xD0U, TEST_IO_STACK_SIZE = 0x48U };
    uint64_t power_irp = 0U;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, TEST_IRP_SIZE + 2U * TEST_IO_STACK_SIZE, &power_irp) == 0);

    uint64_t driver_object = 0U, bus_object = 0U;
    uint64_t pdo = 0U, fdo = 0U;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DRIVER_OBJECT_SIZE, &driver_object) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DRIVER_OBJECT_SIZE, &bus_object) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DEVICE_OBJECT_SIZE, &pdo) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(
        guest, DEVICE_OBJECT_SIZE, &fdo) == 0);

    uint8_t driver_bytes[DRIVER_OBJECT_SIZE] = {0};
    uint8_t bus_bytes[DRIVER_OBJECT_SIZE] = {0};
    uint8_t pdo_bytes[DEVICE_OBJECT_SIZE] = {0};
    uint8_t fdo_bytes[DEVICE_OBJECT_SIZE] = {0};
    put_u16(driver_bytes, IO_TYPE_DRIVER);
    put_u16(driver_bytes + 2U, DRIVER_OBJECT_SIZE);
    put_u64(driver_bytes + 8U, fdo);
    put_u16(bus_bytes, IO_TYPE_DRIVER);
    put_u16(bus_bytes + 2U, DRIVER_OBJECT_SIZE);
    put_u64(bus_bytes + 8U, pdo);
    put_u16(pdo_bytes, IO_TYPE_DEVICE);
    put_u16(pdo_bytes + 2U, DEVICE_OBJECT_SIZE);
    put_u64(pdo_bytes + 8U, bus_object);
    put_u32(pdo_bytes + 0x48U, 0x22U);
    pdo_bytes[0x4CU] = 1U;
    put_u16(fdo_bytes, IO_TYPE_DEVICE);
    put_u16(fdo_bytes + 2U, DEVICE_OBJECT_SIZE);
    put_u32(fdo_bytes + 4U, 0U);
    put_u64(fdo_bytes + 8U, driver_object);
    put_u32(fdo_bytes + 0x48U, 0x22U);
    fdo_bytes[0x4CU] = 2U;
    CHECK(driver_compat_x64_guest_copy_to(
        guest, driver_object, driver_bytes, sizeof(driver_bytes)) == 0);
    CHECK(driver_compat_x64_guest_copy_to(
        guest, bus_object, bus_bytes, sizeof(bus_bytes)) == 0);
    CHECK(driver_compat_x64_guest_copy_to(
        guest, pdo, pdo_bytes, sizeof(pdo_bytes)) == 0);
    CHECK(driver_compat_x64_guest_copy_to(
        guest, fdo, fdo_bytes, sizeof(fdo_bytes)) == 0);

    driver_compat_windows_driver_context_t context = {0};
    context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    context.driver_object = driver_object;
    context.bus_driver_object = bus_object;
    context.physical_device_object = pdo;
    context.pnp_started = 0U;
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

    uint32_t initializing_flags =
        DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING | 0x20U;
    CHECK(driver_compat_x64_guest_copy_to(
              guest, fdo + 0x30U, &initializing_flags,
              sizeof(initializing_flags)) == 0);
    CHECK(driver_compat_windows_shim_finalize_driver_entry_devices(
              &binding, guest, driver_object) == 0);
    uint32_t finalized_flags = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
              guest, fdo + 0x30U, &finalized_flags,
              sizeof(finalized_flags)) == 0);
    CHECK(finalized_flags == 0x20U);
    finalized_flags = 0U;
    CHECK(driver_compat_x64_guest_copy_to(
              guest, fdo + 0x30U, &finalized_flags,
              sizeof(finalized_flags)) == 0);

    uint32_t shim_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "IoGetAttachedDeviceReference",
        0U, 0, &shim_id) == 0);
    CHECK(shim_id ==
          DRIVER_COMPAT_WINDOWS_SHIM_IO_GET_ATTACHED_DEVICE_REFERENCE);
    driver_compat_windows_shim_binding_t generic;
    CHECK(driver_compat_windows_shim_binding_init(
        &generic, DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1) == 0);
    CHECK(driver_compat_windows_shim_resolve(
        &generic, "ntoskrnl.exe", "IoGetAttachedDeviceReference",
        0U, 0, &shim_id) != 0);
    uint32_t dereference_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "ObfDereferenceObject",
        0U, 0, &dereference_id) == 0);
    CHECK(dereference_id ==
          DRIVER_COMPAT_WINDOWS_SHIM_OBF_DEREFERENCE_OBJECT);
    CHECK(driver_compat_windows_shim_resolve(
        &generic, "ntoskrnl.exe", "ObfDereferenceObject",
        0U, 0, &shim_id) != 0);
    uint32_t po_start_id = 0U, po_call_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "PoStartNextPowerIrp", 0U, 0,
        &po_start_id) == 0);
    CHECK(po_start_id ==
          DRIVER_COMPAT_WINDOWS_SHIM_PO_START_NEXT_POWER_IRP);
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "PoCallDriver", 0U, 0,
        &po_call_id) == 0);
    CHECK(po_call_id == DRIVER_COMPAT_WINDOWS_SHIM_PO_CALL_DRIVER);
    CHECK(driver_compat_windows_shim_resolve(
        &generic, "ntoskrnl.exe", "PoCallDriver", 0U, 0, &shim_id) != 0);

    uint32_t attach_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "IoAttachDeviceToDeviceStack",
        0U, 0, &attach_id) == 0);
    CHECK(attach_id == DRIVER_COMPAT_WINDOWS_SHIM_IO_ATTACH_DEVICE_TO_DEVICE_STACK);

    uint64_t result = 0U;
    CHECK(invoke_id(&binding, guest, attach_id, fdo, pdo, &result) == 0);
    CHECK(result == pdo);
    uint64_t attached_link = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        guest, pdo + 0x18U, &attached_link, sizeof(attached_link)) == 0);
    CHECK(attached_link == fdo);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, pdo + 0x20U, &attached_link, sizeof(attached_link)) == 0);
    CHECK(attached_link == 0U);
    context.lower_device_object = pdo;
    context.attached_device_object = fdo;
    context.pnp_started = 1U;
    CHECK(invoke_get_attached(&binding, guest, pdo, &result) == 0);
    CHECK(result == fdo);
    uint8_t ref_bytes[4];
    CHECK(context.attached_device_reference_count == 1U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, fdo + 4U, ref_bytes, sizeof(ref_bytes)) == 0);
    CHECK(get_u32(ref_bytes) == 0U);
    CHECK(invoke_get_attached(&binding, guest, fdo, &result) == 0);
    CHECK(result == fdo);
    CHECK(context.attached_device_reference_count == 2U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, fdo + 4U, ref_bytes, sizeof(ref_bytes)) == 0);
    CHECK(get_u32(ref_bytes) == 0U);

    /* Match only the references this runner handed out. DEVICE_OBJECT's
     * open-handle ReferenceCount remains untouched. */
    CHECK(invoke_id(&binding, guest, dereference_id, fdo, 0U, &result) == 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, fdo + 4U, ref_bytes, sizeof(ref_bytes)) == 0);
    CHECK(get_u32(ref_bytes) == 0U);
    CHECK(context.attached_device_reference_count == 1U);
    CHECK(invoke_id(&binding, guest, dereference_id, fdo, 0U, &result) == 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, fdo + 4U, ref_bytes, sizeof(ref_bytes)) == 0);
    CHECK(get_u32(ref_bytes) == 0U);
    CHECK(context.attached_device_reference_count == 0U);
    CHECK(invoke_id(&binding, guest, dereference_id, fdo, 0U, &result) != 0);
    CHECK(invoke_id(&binding, guest, dereference_id, bus_object, 0U,
                    &result) != 0);
    CHECK(context.attached_device_reference_count == 0U);

    /* Unknown objects, malformed links and overflow must not grant a
     * reference or return an object outside the tracked stack. */
    CHECK(invoke_get_attached(&binding, guest, bus_object, &result) != 0);
    uint64_t self_link = pdo;
    CHECK(driver_compat_x64_guest_copy_to(
        guest, pdo + 0x18U, &self_link, sizeof(self_link)) == 0);
    CHECK(invoke_get_attached(&binding, guest, pdo, &result) != 0);
    CHECK(driver_compat_x64_guest_copy_to(
        guest, pdo + 0x18U, &fdo, sizeof(fdo)) == 0);
    context.attached_device_reference_count = INT32_MAX - 1U;
    CHECK(invoke_get_attached(&binding, guest, pdo, &result) != 0);
    context.attached_device_reference_count = 0U;

    /* Both object-reference calls are legal through DISPATCH_LEVEL and must
     * fail without changing the trusted ledger above it. */
    CHECK(invoke_get_attached(&binding, guest, pdo, &result) == 0);
    CHECK(result == fdo && context.attached_device_reference_count == 1U);
    context.current_irql = DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL;
    context.irql_depth = 1U;
    context.irql_stack[0] = DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL;
    CHECK(invoke_get_attached(&binding, guest, pdo, &result) == 0);
    CHECK(result == fdo && context.attached_device_reference_count == 2U);
    CHECK(invoke_id(&binding, guest, dereference_id, fdo, 0U, &result) == 0);
    CHECK(context.attached_device_reference_count == 1U);
    context.current_irql = DRIVER_COMPAT_WINDOWS_HIGH_LEVEL;
    context.irql_stack[0] = DRIVER_COMPAT_WINDOWS_HIGH_LEVEL;
    CHECK(invoke_get_attached(&binding, guest, pdo, &result) != 0);
    CHECK(context.attached_device_reference_count == 1U);
    CHECK(invoke_id(&binding, guest, dereference_id, fdo, 0U, &result) != 0);
    CHECK(context.attached_device_reference_count == 1U);
    context.current_irql = 0U;
    context.irql_depth = 0U;
    context.irql_stack[0] = 0U;
    CHECK(invoke_id(&binding, guest, dereference_id, fdo, 0U, &result) == 0);
    CHECK(context.attached_device_reference_count == 0U);

    /* The synthetic lower PDO only accepts a no-transition D0 query. */
    uint8_t power_packet[TEST_IRP_SIZE + 2U * TEST_IO_STACK_SIZE] = {0};
    put_u16(power_packet, 6U); /* IRP_TYPE */
    put_u16(power_packet + 2U, TEST_IRP_SIZE);
    power_packet[0x40U] = 0U; /* KernelMode */
    power_packet[0x42U] = 2U;
    power_packet[0x43U] = 2U;
    uint64_t power_fdo_stack = power_irp + TEST_IRP_SIZE + TEST_IO_STACK_SIZE;
    put_u64(power_packet + 0xB8U, power_fdo_stack);
    for (uint32_t i = 0U; i < 2U; ++i) {
        uint8_t *stack = power_packet + TEST_IRP_SIZE +
                         i * TEST_IO_STACK_SIZE;
        stack[0x00U] = DRIVER_COMPAT_WINDOWS_MAJOR_POWER;
        stack[0x01U] = DRIVER_COMPAT_WINDOWS_POWER_MINOR_QUERY;
        put_u32(stack + 0x0CU, 1U); /* DevicePowerState */
        put_u32(stack + 0x10U, 1U); /* PowerDeviceD0 */
        put_u64(stack + 0x28U, i == 0U ? pdo : fdo);
    }
    CHECK(driver_compat_x64_guest_copy_to(
        guest, power_irp, power_packet, sizeof(power_packet)) == 0);
    driver_compat_windows_io_context_t power_io = {0};
    CHECK(driver_compat_windows_shim_validate_power_dispatch_request(
        &binding, guest, driver_object, fdo, pdo, power_irp, &power_io) == 0);
    CHECK(power_io.major_function == DRIVER_COMPAT_WINDOWS_MAJOR_POWER);
    CHECK(power_io.minor_function ==
          DRIVER_COMPAT_WINDOWS_POWER_MINOR_QUERY);
    power_io.active = 1U;
    binding.operation_context = &power_io;

    uint8_t irp_before[TEST_IRP_SIZE];
    uint8_t irp_after[TEST_IRP_SIZE];
    CHECK(driver_compat_x64_guest_copy_from(
        guest, power_irp, irp_before, sizeof(irp_before)) == 0);
    CHECK(invoke_id(&binding, guest, po_start_id, power_irp, 0U,
                    &result) == 0);
    CHECK(result == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, power_irp, irp_after, sizeof(irp_after)) == 0);
    CHECK(memcmp(irp_before, irp_after, sizeof(irp_before)) == 0);

    /* Match WMIACPI's verified stack advance before calling PoCallDriver. */
    power_packet[0x43U] = 3U;
    put_u64(power_packet + 0xB8U,
            power_fdo_stack + TEST_IO_STACK_SIZE);
    CHECK(driver_compat_x64_guest_copy_to(
        guest, power_irp, power_packet, TEST_IRP_SIZE) == 0);
    CHECK(invoke_id(&binding, guest, po_call_id, pdo, power_irp,
                    &result) == 0);
    CHECK(result == 0U && power_io.completed == 1U &&
          power_io.lower_call_count == 1U && power_io.io_status == 0);
    uint8_t status_bytes[16];
    uint64_t returned_stack = 0U;
    uint8_t returned_location = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        guest, power_irp + 0x30U, status_bytes, sizeof(status_bytes)) == 0);
    CHECK(get_u32(status_bytes) == 0U && get_u32(status_bytes + 8U) == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, power_irp + 0xB8U, &returned_stack,
        sizeof(returned_stack)) == 0);
    CHECK(returned_stack == power_fdo_stack);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, power_irp + 0x43U, &returned_location,
        sizeof(returned_location)) == 0);
    CHECK(returned_location == 2U);
    CHECK(invoke_id(&binding, guest, po_call_id, pdo, power_irp,
                    &result) != 0);
    binding.operation_context = NULL;

    power_packet[0x43U] = 2U;
    put_u64(power_packet + 0xB8U, power_fdo_stack);
    power_packet[TEST_IRP_SIZE + 0x10U] = 2U; /* D1 is not modeled. */
    power_packet[TEST_IRP_SIZE + TEST_IO_STACK_SIZE + 0x10U] = 2U;
    CHECK(driver_compat_x64_guest_copy_to(
        guest, power_irp, power_packet, sizeof(power_packet)) == 0);
    CHECK(driver_compat_windows_shim_validate_power_dispatch_request(
        &binding, guest, driver_object, fdo, pdo, power_irp, &power_io) != 0);
    power_packet[TEST_IRP_SIZE + 0x10U] = 1U;
    power_packet[TEST_IRP_SIZE + TEST_IO_STACK_SIZE + 0x10U] = 1U;
    power_packet[TEST_IRP_SIZE + 0x01U] = 2U; /* SET_POWER is not modeled. */
    power_packet[TEST_IRP_SIZE + TEST_IO_STACK_SIZE + 0x01U] = 2U;
    CHECK(driver_compat_x64_guest_copy_to(
        guest, power_irp, power_packet, sizeof(power_packet)) == 0);
    CHECK(driver_compat_windows_shim_validate_power_dispatch_request(
        &binding, guest, driver_object, fdo, pdo, power_irp, &power_io) != 0);

    uint32_t detach_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "IoDetachDevice", 0U, 0,
        &detach_id) == 0);
    CHECK(invoke_id(&binding, guest, detach_id, pdo, 0U, &result) == 0);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, pdo + 0x18U, &attached_link, sizeof(attached_link)) == 0);
    CHECK(attached_link == 0U);
    CHECK(driver_compat_x64_guest_copy_from(
        guest, pdo + 0x20U, &attached_link, sizeof(attached_link)) == 0);
    CHECK(attached_link == 0U);

    /* A guest-forged/staged DEVICE_OBJECT is not an IoCreateDevice
     * allocation. IoDeleteDevice must reject it without first unlinking it
     * from DRIVER_OBJECT.DeviceObject. */
    uint32_t delete_id = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &binding, "ntoskrnl.exe", "IoDeleteDevice", 0U, 0,
        &delete_id) == 0);
    context.pnp_started = 0U;
    context.driver_object = 0U;
    context.bus_driver_object = 0U;
    context.physical_device_object = 0U;
    context.lower_device_object = 0U;
    context.attached_device_object = 0U;
    context.attached_device_reference_count = 0U;
    uint64_t device_chain_before = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        guest, driver_object + 8U, &device_chain_before,
        sizeof(device_chain_before)) == 0);
    CHECK(device_chain_before == fdo);
    CHECK(invoke_id(&binding, guest, delete_id, fdo, 0U, &result) != 0);
    uint64_t device_chain_after = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        guest, driver_object + 8U, &device_chain_after,
        sizeof(device_chain_after)) == 0);
    CHECK(device_chain_after == device_chain_before);

    puts("PASS bounded PDO/FDO references, paired dereference, and refusal paths");
    free(guest);
    return 0;
}
