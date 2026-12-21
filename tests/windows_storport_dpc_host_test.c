#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

static int notify(driver_compat_windows_shim_binding_t *binding,
                  driver_compat_x64_instance_t *guest, uint32_t shim,
                  uint64_t type, uint64_t adapter, uint64_t arg1,
                  uint64_t arg2, uint64_t arg3, uint64_t arg4) {
    uint64_t rsp = guest->gpr[DRIVER_COMPAT_X64_RSP];
    if (driver_compat_x64_guest_copy_to(guest, rsp + 0x28U, &arg3, 8U) ||
        driver_compat_x64_guest_copy_to(guest, rsp + 0x30U, &arg4, 8U))
        return -1;
    guest->gpr[DRIVER_COMPAT_X64_RCX] = type;
    guest->gpr[DRIVER_COMPAT_X64_RDX] = adapter;
    guest->gpr[DRIVER_COMPAT_X64_R8] = arg1;
    guest->gpr[DRIVER_COMPAT_X64_R9] = arg2;
    guest->rip = 0U;
    guest->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    guest->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    guest->hostcall_profile_id = binding->profile_id;
    guest->pending_hostcall_id = shim;
    guest->pending_hostcall_next_rip = 1U;
    guest->hostcall_count = 1U;
    guest->hostcall_ids[0] = shim;
    return driver_compat_windows_shim_dispatch_hostcall(binding, guest);
}

int main(void) {
    uint8_t code[64];
    memset(code, 0x90, sizeof(code));
    code[0] = code[32] = 0xC3U;
    code[16] = 0xB8U; code[17] = 1U;
    code[18] = code[19] = code[20] = 0U; code[21] = 0xC3U;
    driver_compat_x64_instance_t *guest = calloc(1U, sizeof(*guest));
    CHECK(guest && driver_compat_x64_init(guest, code, sizeof(code), NULL, 0U) == 0);
    guest->hostcall_thunk_start = sizeof(code);
    guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x100U;
    uint64_t adapter, config, dpc, succeeded, again, lock, other_lock, unregistered;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 64U, &adapter) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 0xD0U, &config) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 80U, &dpc) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 80U, &unregistered) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 8U, &succeeded) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 8U, &again) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 32U, &lock) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 32U, &other_lock) == 0);
    driver_compat_windows_driver_context_t context = {0};
    context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    context.device_cap_handle = context.mmio_cap_handle = UINT32_MAX;
    context.bar_index = context.dma_broker_cap_handle = UINT32_MAX;
    context.dma_address_bits = 32U;
    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(&binding,
        DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, &context) == 0);
    uint32_t shim;
    CHECK(driver_compat_windows_shim_resolve(&binding, "storport.sys",
        "StorPortNotification", 0U, 0, &shim) == 0);
    uint32_t extended;
    CHECK(driver_compat_windows_shim_resolve(&binding, "storport.sys",
        "StorPortExtendedFunction", 0U, 0, &extended) == 0);
    context.storport.registered = 1U;
    context.storport.initialization_data_size = 0xD0U;
    context.storport.hw_initialize = context.storport.hw_find_adapter = 1U;
    context.storport.hw_start_io = 16U;
    context.storport.adapter_interface_type = 5U;
    context.storport.srb_type_flags = 1U;
    CHECK(notify(&binding, guest, shim, 0x1001U, adapter, dpc, 16U, 0U, 0U) != 0);
    context.storport_find_adapter_active = 1U;
    context.storport_find_adapter_device_extension = adapter;
    context.storport_find_adapter_config_information = config;
    CHECK(driver_compat_x64_is_verified_entry(guest, 16U));
    CHECK(driver_compat_windows_shim_dpc_has_pending(&context) == 0);
    CHECK(notify(&binding, guest, shim, 0x1001U, adapter + 8U, dpc, 16U, 0U, 0U) != 0);
    CHECK(notify(&binding, guest, shim, 0x1001U, adapter, dpc + 1U, 16U, 0U, 0U) != 0);
    CHECK(notify(&binding, guest, shim, 0x1001U, adapter, dpc, 64U, 0U, 0U) != 0);
    CHECK(context.dpc_count == 0U);
    CHECK(notify(&binding, guest, shim, 0x1001U, adapter, dpc, 16U, 0U, 0U) == 0);
    CHECK(context.dpc_count == 1U && context.dpcs[0].deferred_context == adapter);
    CHECK(notify(&binding, guest, extended, 81U, adapter, 0U, 0U, 0U, 0U) == 0);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(notify(&binding, guest, extended, 81U, adapter,
                 (uint64_t)UINT32_MAX + 1U, 0U, 0U, 0U) == 0);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 109U, adapter, 0U, 0U, 0U, 0U) == 0);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 93U, adapter, 1U, dpc, lock, 0U) == 0);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.spinlock_depth == 1U &&
          context.current_irql == DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL);
    CHECK(notify(&binding, guest, extended, 109U, adapter, succeeded,
                 0U, 0U, 0U) == 0 && guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    uint8_t irql = 0U;
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &irql, 1U) == 0 &&
          irql == DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL);
    CHECK(notify(&binding, guest, extended, 81U, adapter, 10001U, 0U, 0U, 0U) == 0);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000002U);
    CHECK(notify(&binding, guest, extended, 93U, adapter, 1U, dpc, other_lock, 0U) == 0);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] != 0U && context.spinlock_depth == 1U);
    CHECK(notify(&binding, guest, shim, 0x1004U, adapter + 8U, lock, 0U, 0U, 0U) != 0);
    CHECK(context.spinlock_depth == 1U);
    CHECK(notify(&binding, guest, shim, 0x1004U, adapter, lock, 0U, 0U, 0U) == 0);
    CHECK(context.spinlock_depth == 0U && context.current_irql == 0U);
    CHECK(notify(&binding, guest, shim, 0x1003U, adapter, 1U, dpc, lock, 0U) == 0);
    CHECK(notify(&binding, guest, shim, 0x1004U, adapter, lock, 0U, 0U, 0U) == 0);
    CHECK(notify(&binding, guest, extended, 93U, adapter, 1U, unregistered, lock, 0U) == 0);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.dpc_count == 1U);
    CHECK(notify(&binding, guest, shim, 0x1004U, adapter, lock, 0U, 0U, 0U) == 0);
    CHECK(notify(&binding, guest, shim, 0x1002U, adapter, dpc, 1U, 2U, succeeded) != 0);
    context.storport_find_adapter_active = 0U;
    context.storport_find_adapter_device_extension = 0U;
    context.storport_find_adapter_config_information = 0U;
    context.storport_adapter_extension = adapter;
    CHECK(notify(&binding, guest, shim, 0x1002U, adapter + 8U, dpc, 1U, 2U, succeeded) != 0);
    CHECK(notify(&binding, guest, shim, 0x1002U, adapter, dpc, 1U, 2U, succeeded) == 0);
    uint32_t queued = 0U;
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &queued, 4U) == 0 && queued == 1U);
    CHECK(notify(&binding, guest, shim, 0x1002U, adapter, dpc, 1U, 2U, succeeded) == 0);
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &queued, 4U) == 0 && queued == 0U);
    driver_compat_windows_dpc_entry_t entry;
    CHECK(driver_compat_windows_shim_dpc_take_next(&context, &entry) == 1);
    CHECK(entry.system_argument1 == 1U && entry.system_argument2 == 2U);
    CHECK(driver_compat_windows_shim_dpc_complete(&context, dpc) == 0);
    CHECK(driver_compat_windows_shim_dpc_take_next(&context, &entry) == 0);
    driver_compat_x64_instance_t *saved = malloc(sizeof(*saved));
    CHECK(saved != NULL);
    for (uint32_t found = 0U; found <= 1U; ++found) {
        driver_compat_windows_module_t module = DRIVER_COMPAT_WINDOWS_MODULE_INIT;
        context.storport_adapter_extension = 0U;
        context.storport.hw_find_adapter = found ? 16U : 32U;
        context.dpc_count = 0U;
        memset(context.dpcs, 0, sizeof(context.dpcs));
        guest->state = DRIVER_COMPAT_X64_HALTED;
        guest->rflags |= 0x200U;
        module.binding = binding;
        module.instance = guest;
        module.state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
        CHECK(driver_compat_windows_module_storport_find_adapter(
            &module, adapter, 0U, config, again, 64U) == 0);
        /* Exercise the notification while preserving the callback's CPU state. */
        memcpy(saved, guest, sizeof(*saved));
        CHECK(notify(&module.binding, guest, shim, 0x1001U,
                     adapter, dpc, 16U, 0U, 0U) == 0);
        memcpy(guest, saved, sizeof(*guest));
        CHECK(driver_compat_windows_module_step(&module) ==
              DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_FIND_ADAPTER_COMPLETE);
        uint32_t status;
        CHECK(driver_compat_windows_module_take_storport_find_adapter_result(
            &module, &status) == 0 && status == found);
        CHECK(context.dpc_count == found);
        CHECK(context.storport_adapter_extension == (found ? adapter : 0U));
    }
    free(saved);
    driver_compat_x64_destroy(guest);
    free(guest);
    puts("PASS Storport discovery DPC ownership, bounds and queue lifecycle");
    return 0;
}
