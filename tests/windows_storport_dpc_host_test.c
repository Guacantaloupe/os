#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"
#include "driver_compat_windows_storport_layout.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

static uint64_t test_clock_ticks(void) { return 900U; }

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
    uint64_t fault_text, fault_data;
    const uint16_t text[] = {'f', 'a', 'i', 'l', 0};
    const uint8_t data[] = {1U, 2U, 3U};
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, sizeof(text), &fault_text) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, sizeof(data), &fault_data) == 0);
    CHECK(driver_compat_x64_guest_copy_to(guest, fault_text, text, sizeof(text)) == 0);
    CHECK(driver_compat_x64_guest_copy_to(guest, fault_data, data, sizeof(data)) == 0);
    uint64_t list, item1, item2, list_output;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 16U, &list) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 16U, &item1) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 16U, &item2) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 8U, &list_output) == 0);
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
    uint32_t pause_shim;
    CHECK(driver_compat_windows_shim_resolve(&binding, "storport.sys",
        "StorPortPause", 0U, 0, &pause_shim) == 0);
    context.storport_adapter_extension = adapter;
    context.storport_clock_ticks = 1U;
    context.read_clock_ticks = test_clock_ticks;
    CHECK(notify(&binding, guest, pause_shim, adapter, 2U, 0U, 0U, 0U, 0U) == 0);
    CHECK(context.storport_clock_ticks == 900U &&
          context.storport_pause_deadline_ticks == 1100U);
    CHECK(driver_compat_windows_storport_resume(&context, adapter) == 0);
    context.storport_adapter_extension = 0U;
    context.read_clock_ticks = NULL;
    CHECK(notify(&binding, guest, shim, 0x1001U, adapter, dpc, 16U, 0U, 0U) != 0);
    context.storport_find_adapter_active = 1U;
    context.storport_find_adapter_device_extension = adapter;
    context.storport_find_adapter_config_information = config;
    /* MarkDeviceFailedEx with no PnP flags records the adapter diagnostic. */
    uint64_t rsp = guest->gpr[DRIVER_COMPAT_X64_RSP];
    uint64_t stack_args[6];
    stack_args[0] = 10U; stack_args[1] = fault_text;
    stack_args[2] = sizeof(data); stack_args[3] = fault_data;
    stack_args[4] = 0U; stack_args[5] = 0U;
    CHECK(driver_compat_x64_guest_copy_to(guest, rsp + 0x28U,
                                          stack_args, sizeof(stack_args)) == 0);
    CHECK(notify(&binding, guest, shim, 0x100DU, adapter, 0U, 0U, 10U, fault_text) == 0);
    CHECK(context.storport_fault.count == 1U && context.storport_fault.fault_code == 10U &&
          context.storport_fault.description_length == 4U &&
          context.storport_fault.additional_length == sizeof(data) &&
          context.storport_fault.additional[2] == 3U);
    CHECK(notify(&binding, guest, shim, 0x100DU, adapter + 8U, 0U, 0U, 10U, fault_text) != 0);
    CHECK(notify(&binding, guest, shim, 0x100DU, adapter, 0U, 1U, 10U, fault_text) != 0);
    CHECK(context.storport_fault.count == 1U);
    uint64_t list_value = UINT64_MAX;
    CHECK(notify(&binding, guest, extended, 35U, adapter, list, 0U, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(notify(&binding, guest, extended, 38U, adapter, list, item1, list_output, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, list_output, &list_value, 8U) == 0 && list_value == 0U);
    CHECK(notify(&binding, guest, extended, 38U, adapter, list, item2, list_output, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, list_output, &list_value, 8U) == 0 && list_value == item1);
    uint64_t saved_header[2], checked_header[2], zero_link = 0U;
    CHECK(driver_compat_x64_guest_copy_from(guest, list, saved_header, sizeof(saved_header)) == 0);
    /* Re-pushing the tail and writing results into the tail must leave the list intact. */
    CHECK(notify(&binding, guest, extended, 38U, adapter, list, item1, list_output, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 37U, adapter, list, item1, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 39U, adapter, list, item1, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(driver_compat_x64_guest_copy_to(guest, item2, &zero_link, 8U) == 0);
    CHECK(notify(&binding, guest, extended, 37U, adapter, list, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(driver_compat_x64_guest_copy_to(guest, item2, &item1, 8U) == 0);
    CHECK(driver_compat_x64_guest_copy_to(guest, item1, &item2, 8U) == 0);
    CHECK(notify(&binding, guest, extended, 36U, adapter, list, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(driver_compat_x64_guest_copy_from(guest, list, checked_header, sizeof(checked_header)) == 0 &&
          memcmp(saved_header, checked_header, sizeof(saved_header)) == 0);
    CHECK(driver_compat_x64_guest_copy_to(guest, item1, &zero_link, 8U) == 0);
    CHECK(notify(&binding, guest, extended, 39U, adapter, list, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    uint16_t list_depth = 0U;
    CHECK(driver_compat_x64_guest_copy_from(guest, list_output, &list_depth, 2U) == 0 && list_depth == 2U);
    CHECK(notify(&binding, guest, extended, 37U, adapter, list, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, list_output, &list_value, 8U) == 0 && list_value == item2);
    CHECK(notify(&binding, guest, extended, 36U, adapter, list, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, list_output, &list_value, 8U) == 0 && list_value == item1);
    CHECK(notify(&binding, guest, extended, 37U, adapter, list, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, list_output, &list_value, 8U) == 0 && list_value == 0U);
    CHECK(notify(&binding, guest, extended, 38U, adapter, list, item1 + 1U, list_output, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 38U, adapter, list, item1, list, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    uint8_t features[3] = {1U, 0U, 1U}, enabled = 1U;
    CHECK(driver_compat_x64_guest_copy_to(guest, list_output, features, sizeof(features)) == 0);
    CHECK(notify(&binding, guest, extended, 103U, adapter, 3U, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.storport_feature_mask == 5U);
    CHECK(notify(&binding, guest, extended, 103U, adapter, 65U, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U && context.storport_feature_mask == 5U);
    CHECK(notify(&binding, guest, extended, 97U, adapter, 0U, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, list_output, &enabled, 1U) == 0 && enabled == 0U);
    CHECK(notify(&binding, guest, extended, 97U, adapter, 2U, list_output, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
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
    /* A DPC may be queued again while its callback is running. Its new
     * arguments must survive completion, and it cannot dispatch concurrently. */
    CHECK(notify(&binding, guest, shim, 0x1002U, adapter, dpc, 3U, 4U, succeeded) == 0);
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &queued, 4U) == 0 && queued == 1U);
    CHECK(notify(&binding, guest, shim, 0x1002U, adapter, dpc, 5U, 6U, succeeded) == 0);
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &queued, 4U) == 0 && queued == 0U);
    CHECK(driver_compat_windows_shim_dpc_take_next(&context, &entry) == 0);
    CHECK(driver_compat_windows_shim_dpc_complete(&context, dpc) == 0);
    CHECK(driver_compat_windows_shim_dpc_take_next(&context, &entry) == 1);
    CHECK(entry.system_argument1 == 3U && entry.system_argument2 == 4U);
    CHECK(driver_compat_windows_shim_dpc_complete(&context, dpc) == 0);
    CHECK(driver_compat_windows_shim_dpc_take_next(&context, &entry) == 0);
    context.storport_msi_count = 2U;
    for (uint32_t i = 0; i < 2U; ++i) {
        context.storport_msi[i] = (os_irq_msi_info_t){
            .size = sizeof(os_irq_msi_info_t), .version = OS_IRQ_MSI_INFO_VERSION,
            .message_id = i, .mode = OS_IRQ_MSI_MODE_MSIX,
            .message_address = 0xFEE00000ULL,
            .message_data = 64U + i, .interrupt_vector = 64U + i};
    }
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
        uint64_t message_callback = 16U;
        uint32_t sync_mode = DRIVER_COMPAT_WINDOWS_STORPORT_INTERRUPT_SYNC_PER_MESSAGE;
        CHECK(driver_compat_x64_guest_copy_to(guest,
            config + DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MESSAGE_INTERRUPT,
            &message_callback, sizeof(message_callback)) == 0);
        CHECK(driver_compat_x64_guest_copy_to(guest,
            config + DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_INTERRUPT_SYNC_MODE,
            &sync_mode, sizeof(sync_mode)) == 0);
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
        CHECK(module.storport_message_interrupt == (found ? 16U : 0U));
        if (found) {
            CHECK(context.storport_interrupt_sync_mode == sync_mode);
            module.storport_initialize_status = 1U;
            CHECK(driver_compat_windows_module_storport_interrupt(&module, 2U, 5U, 64U) != 0);
            CHECK(driver_compat_windows_module_storport_interrupt(&module, 1U, 5U, 64U) == 0);
            CHECK(guest->rip == 16U && guest->gpr[DRIVER_COMPAT_X64_RDX] == 1U);
            CHECK(context.storport_active_message == 2U);
            memcpy(saved, guest, sizeof(*saved));
            guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x100U;
            CHECK(notify(&module.binding, guest, extended, 11U, adapter, 1U, succeeded, 0U, 0U) == 0 &&
                  guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
            CHECK(notify(&module.binding, guest, extended, 11U, adapter, 0U, succeeded, 0U, 0U) == 0 &&
                  guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.spinlock_depth == 1U);
            uint32_t old_irql = UINT32_MAX;
            CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &old_irql, 4U) == 0 && old_irql == 5U);
            CHECK(notify(&module.binding, guest, extended, 12U, adapter, 0U, old_irql, 0U, 0U) == 0 &&
                  guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.spinlock_depth == 0U);
            memcpy(guest, saved, sizeof(*guest));
            driver_compat_windows_module_step_result_t interrupt_step;
            do { interrupt_step = driver_compat_windows_module_step(&module); }
            while (interrupt_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED);
            uint8_t handled;
            CHECK(interrupt_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INTERRUPT_COMPLETE &&
                  driver_compat_windows_module_take_storport_interrupt_result(&module, &handled) == 0 &&
                  handled == 1U && context.storport_active_message == 0U);
            CHECK(driver_compat_windows_module_storport_interrupt(&module, 0U, 5U, 64U) == 0);
            CHECK(guest->rip == 16U && guest->gpr[DRIVER_COMPAT_X64_RCX] == adapter &&
                  guest->gpr[DRIVER_COMPAT_X64_RDX] == 0U);
            do { interrupt_step = driver_compat_windows_module_step(&module); }
            while (interrupt_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED);
            CHECK(interrupt_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INTERRUPT_COMPLETE &&
                  driver_compat_windows_module_take_storport_interrupt_result(&module, &handled) == 0 &&
                  handled == 1U);
        }
    }
    guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x100U;
    uint8_t msi_wire[32];
    CHECK(notify(&binding, guest, extended, 13U, adapter, 1U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, config, msi_wire, sizeof(msi_wire)) == 0);
    uint32_t msi_id, msi_data, msi_vector, msi_irql, msi_mode;
    uint64_t msi_address;
    memcpy(&msi_id, msi_wire, 4U); memcpy(&msi_data, msi_wire + 4U, 4U);
    memcpy(&msi_address, msi_wire + 8U, 8U); memcpy(&msi_vector, msi_wire + 16U, 4U);
    memcpy(&msi_irql, msi_wire + 20U, 4U); memcpy(&msi_mode, msi_wire + 24U, 4U);
    CHECK(msi_id == 1U && msi_data == 65U && msi_address == 0xFEE00000ULL &&
          msi_vector == 65U && msi_irql == 5U && msi_mode == 1U);
    CHECK(driver_compat_windows_shim_enter_guest_irql(&context, 5U) == 0);
    CHECK(notify(&binding, guest, extended, 13U, adapter, 0U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_windows_shim_leave_guest_irql(&context, 5U) == 0);
    CHECK(notify(&binding, guest, extended, 13U, adapter, 2U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 11U, adapter, 2U, succeeded, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 11U, adapter, 0U, UINT64_MAX, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 11U, adapter, 0U, succeeded, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.current_irql == 5U);
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &msi_irql, 4U) == 0 && msi_irql == 0U);
    CHECK(notify(&binding, guest, extended, 11U, adapter, 0U, succeeded, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, extended, 11U, adapter, 1U, succeeded, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.spinlock_depth == 2U);
    CHECK(notify(&binding, guest, extended, 12U, adapter, 0U, 0U, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U && context.spinlock_depth == 2U);
    CHECK(notify(&binding, guest, extended, 12U, adapter, 1U, 0U, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U && context.spinlock_depth == 2U);
    CHECK(notify(&binding, guest, extended, 12U, adapter, 1U, 5U, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.current_irql == 5U);
    CHECK(notify(&binding, guest, extended, 12U, adapter, 0U, 0U, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U && context.current_irql == 0U);
    context.storport_interrupt_sync_mode = DRIVER_COMPAT_WINDOWS_STORPORT_INTERRUPT_SYNC_ALL;
    CHECK(notify(&binding, guest, extended, 11U, adapter, 0U, succeeded, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    context.storport_msi_count = 0U;
    memset(context.storport_msi, 0, sizeof(context.storport_msi));
    guest->gpr[DRIVER_COMPAT_X64_RSP] = guest->guest_memory_size - 0x100U;
    CHECK(driver_compat_windows_shim_enter_guest_irql(&context, 5U) == 0);
    context.storport_initialize_active = 1U;
    uint32_t passive_result = UINT32_MAX;
    CHECK(driver_compat_x64_guest_copy_to(guest, succeeded, &passive_result, 4U) == 0);
    CHECK(notify(&binding, guest, shim, 0x1000U, adapter, 16U, succeeded, 0U, 0U) == 0);
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &passive_result, 4U) == 0 &&
          passive_result == 1U && context.storport_passive_initialize_callback == 16U);
    CHECK(notify(&binding, guest, shim, 0x1000U, adapter, 16U, succeeded, 0U, 0U) == 0);
    CHECK(driver_compat_x64_guest_copy_from(guest, succeeded, &passive_result, 4U) == 0 &&
          passive_result == 0U);
    CHECK(notify(&binding, guest, shim, 0x1000U, adapter, 16U, UINT64_MAX, 0U, 0U) != 0);
    uint32_t init_perf[3] = {8U, 40U, 0x18FU};
    CHECK(driver_compat_x64_guest_copy_to(guest, config, init_perf, sizeof(init_perf)) == 0);
    uint32_t perf_trace = context.storport_query_trace_next;
    CHECK(notify(&binding, guest, extended, 14U, adapter, 0U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000001U);
    CHECK(context.storport_query_trace[perf_trace].function_code == 14U &&
          context.storport_query_trace[perf_trace].argument1 == 0U &&
          context.storport_query_trace[perf_trace].status == 0xC1000001U &&
          context.storport_query_trace[perf_trace].value == ((8ULL << 32U) | 0x18FU));
    context.storport_initialize_active = 0U;
    CHECK(driver_compat_windows_shim_leave_guest_irql(&context, 5U) == 0);
    context.storport_passive_initialize_active = 1U;
    CHECK(notify(&binding, guest, shim, 0x1003U, adapter, 2U, 0U, lock, 0U) == 0 &&
          context.current_irql == DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL);
    CHECK(notify(&binding, guest, shim, 0x1004U, adapter, lock, 0U, 0U, 0U) == 0 &&
          context.current_irql == 0U && context.spinlock_depth == 0U);
    context.storport_passive_initialize_active = 0U;
    context.storport_passive_initialize_enabled = 0U;
    context.storport_passive_initialize_callback = 0U;
    uint32_t perf[3] = {8U, 40U, 0xFU};
    CHECK(driver_compat_x64_guest_copy_to(guest, config, perf, sizeof(perf)) == 0);
    CHECK(notify(&binding, guest, extended, 14U, adapter, 1U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000001U);
    /* A queued DPC can run while HwPassiveInitialize is suspended. */
    context.dpc_count = 0U;
    memset(context.dpcs, 0, sizeof(context.dpcs));
    context.storport_passive_initialize_enabled = 1U;
    context.storport_passive_initialize_active = 1U;
    context.storport_passive_initialize_callback = 16U;
    CHECK(notify(&binding, guest, extended, 14U, adapter, 1U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    CHECK(driver_compat_x64_guest_copy_from(guest, config, perf, sizeof(perf)) == 0 &&
          perf[2] == 0U);
    CHECK(notify(&binding, guest, extended, 14U, adapter, 0U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0U);
    perf[2] = 0xFU;
    CHECK(driver_compat_x64_guest_copy_to(guest, config, perf, sizeof(perf)) == 0);
    CHECK(notify(&binding, guest, extended, 14U, adapter, 0U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000001U);
    perf[1] = 8U;
    CHECK(driver_compat_x64_guest_copy_to(guest, config, perf, sizeof(perf)) == 0);
    CHECK(notify(&binding, guest, extended, 14U, adapter, 1U, config, 0U, 0U) == 0 &&
          guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xC1000006U);
    CHECK(notify(&binding, guest, shim, 0x1001U, adapter, dpc, 16U, 0U, 0U) == 0);
    CHECK(notify(&binding, guest, shim, 0x1002U, adapter, dpc, 1U, 2U, succeeded) == 0);
    CHECK(driver_compat_windows_shim_dpc_take_next(&context, &entry) == 1);
    guest->state = DRIVER_COMPAT_X64_HALTED;
    CHECK(driver_compat_x64_restart_windows_abi(guest, 0U, 17U, 23U, 0U, 0U, 64U) == 0);
    guest->rflags |= 0x200U;
    guest->xmm[3][1] = 0x12345678U;
    memcpy(saved, guest, sizeof(*saved));
    driver_compat_windows_module_t passive = DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    driver_compat_x64_interrupt_frame_t frame = {0};
    passive.binding = binding;
    passive.instance = guest;
    passive.state = DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING;
    CHECK(driver_compat_windows_module_invoke_dpc_passive(&passive, &entry, 64U, &frame) == 0);
    CHECK(context.current_irql == DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL &&
          guest->gpr[DRIVER_COMPAT_X64_RCX] == dpc &&
          guest->gpr[DRIVER_COMPAT_X64_RDX] == adapter);
    driver_compat_windows_module_step_result_t step;
    do { step = driver_compat_windows_module_step(&passive); }
    while (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED);
    CHECK(step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_DPC_COMPLETE);
    CHECK(context.current_irql == 0U && context.irql_depth == 0U);
    CHECK(driver_compat_windows_shim_dpc_complete(&context, dpc) == 0);
    CHECK(driver_compat_x64_interrupt_resume(guest, &frame) == 0);
    CHECK(guest->state == saved->state && guest->rip == saved->rip &&
          guest->rflags == saved->rflags && guest->fuel_remaining == saved->fuel_remaining &&
          memcmp(guest->gpr, saved->gpr, sizeof(guest->gpr)) == 0 &&
          memcmp(guest->xmm, saved->xmm, sizeof(guest->xmm)) == 0);
    context.storport_passive_initialize_active = 0U;
    context.storport_passive_initialize_enabled = 0U;
    context.storport_passive_initialize_callback = 0U;
    context.storport_adapter_extension = 0U;
    context.storport.hw_find_adapter = 16U;
    guest->state = DRIVER_COMPAT_X64_HALTED;
    uint64_t invalid_callback = UINT64_MAX;
    CHECK(driver_compat_x64_guest_copy_to(guest,
        config + DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MESSAGE_INTERRUPT,
        &invalid_callback, sizeof(invalid_callback)) == 0);
    driver_compat_windows_module_t invalid = DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    invalid.binding = binding;
    invalid.instance = guest;
    invalid.state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
    CHECK(driver_compat_windows_module_storport_find_adapter(
        &invalid, adapter, 0U, config, again, 64U) == 0);
    do { step = driver_compat_windows_module_step(&invalid); }
    while (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED);
    CHECK(step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
          !context.storport_adapter_extension);
    free(saved);
    driver_compat_x64_destroy(guest);
    free(guest);
    puts("PASS Storport discovery DPC ownership, bounds and queue lifecycle");
    return 0;
}
