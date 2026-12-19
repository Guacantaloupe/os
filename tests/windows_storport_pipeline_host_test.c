#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver_compat_windows_module.h"
#include "driver_compat_windows_srb.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

/* Synthetic callbacks isolate dispatch state and IRQL contracts. They do not
 * emulate a device or claim validation of an original Windows driver. */
static int test_pipeline(int extended, int build_accepts) {
    uint8_t code[64];
    memset(code, 0x90, sizeof(code));
    code[0] = 0xC3U;
    code[16] = 0xB8U; code[17] = (uint8_t)build_accepts;
    code[18] = code[19] = code[20] = 0U; code[21] = 0xC3U;
    code[32] = 0xB8U; code[33] = 1U;
    code[34] = code[35] = code[36] = 0U; code[37] = 0xC3U;
    if (!build_accepts) code[32] = 0xCCU; /* Must never be invoked. */
    driver_compat_x64_instance_t *guest = calloc(1, sizeof(*guest));
    CHECK(guest != NULL);
    CHECK(driver_compat_x64_init(guest, code, sizeof(code), NULL, 0U) == 0);
    uint64_t srb_address, extension_address, adapter;
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, OS_WINDOWS_SRB_EXT_PACKET_SIZE, &srb_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 64U, &extension_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_staged(guest, 64U, &adapter) == 0);
    const uint8_t cdb[16] = {0x35U}; /* SYNCHRONIZE CACHE has no data. */
    uint8_t packet[OS_WINDOWS_SRB_EXT_PACKET_SIZE];
    int size = os_windows_srb_build_scsi(packet, sizeof(packet), extended,
        cdb, 10U, 0U, 0U, 0U, extension_address);
    CHECK(size > 0);
    CHECK(driver_compat_x64_guest_copy_to(guest, srb_address, packet, (uint32_t)size) == 0);
    CHECK(driver_compat_x64_start(guest, 0U, 64U) == 0);
    CHECK(driver_compat_x64_step(guest) == DRIVER_COMPAT_X64_STEP_HALTED);

    driver_compat_windows_driver_context_t context = {0};
    context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    context.device_cap_handle = UINT32_MAX;
    context.mmio_cap_handle = UINT32_MAX;
    context.bar_index = UINT32_MAX;
    context.dma_broker_cap_handle = UINT32_MAX;
    context.dma_address_bits = 32U;
    driver_compat_windows_module_t module = DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    CHECK(driver_compat_windows_shim_binding_init(&module.binding,
        DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&module.binding, &context) == 0);
    uint32_t pause_shim = 0U, resume_shim = 0U;
    CHECK(driver_compat_windows_shim_resolve(
        &module.binding, "storport.sys", "StorPortPause", 0U, 0,
        &pause_shim) == 0);
    CHECK(pause_shim == DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_PAUSE);
    CHECK(driver_compat_windows_shim_resolve(
        &module.binding, "storport.sys", "StorPortResume", 0U, 0,
        &resume_shim) == 0);
    CHECK(resume_shim == DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_RESUME);
    context.storport.registered = 1U;
    context.storport.initialization_data_size = 0xD0U;
    context.storport.hw_initialize = 1U;
    context.storport.hw_find_adapter = 1U;
    context.storport.hw_build_io = build_accepts < 0 ? 0U : 16U;
    context.storport.hw_start_io = 32U;
    context.storport.adapter_interface_type = 5U;
    context.storport.srb_extension_size = 64U;
    context.storport.srb_type_flags = extended ? 2U : 1U;
    context.storport_adapter_extension = adapter;
    uint8_t paused = 0U;
    CHECK(driver_compat_windows_storport_pause(
        &context, adapter + 8U, 120U, 500U, 100U) != 0);
    CHECK(driver_compat_windows_storport_pause(
        &context, adapter, 120U, 500U, 100U) == 0);
    CHECK(context.storport_pause_active == 1U &&
          context.storport_pause_deadline_ticks == 12500U);
    CHECK(driver_compat_windows_storport_pause_state(
        &context, 12499U, &paused) == 0 && paused == 1U);
    CHECK(driver_compat_windows_storport_pause_state(
        &context, 12500U, &paused) == 0 && paused == 0U);
    CHECK(context.storport_pause_active == 0U &&
          context.storport_pause_deadline_ticks == 0U);
    CHECK(driver_compat_windows_storport_pause(
        &context, adapter, 120U, UINT64_MAX - 10U, 100U) != 0);
    CHECK(driver_compat_windows_storport_pause(
        &context, adapter, 0U, 500U, 100U) == 0);
    CHECK(context.storport_pause_active == 0U);
    CHECK(driver_compat_windows_storport_pause(
        &context, adapter, 10U, 500U, 100U) == 0);
    CHECK(driver_compat_windows_storport_resume(&context, adapter + 8U) != 0);
    CHECK(driver_compat_windows_storport_resume(&context, adapter) == 0);
    CHECK(driver_compat_windows_storport_pause_state(
        &context, 501U, &paused) == 0 && paused == 0U);
    module.instance = guest;
    guest->hostcall_profile_id = module.binding.profile_id;
    module.state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
    module.storport_initialize_status = 1U;
    CHECK(driver_compat_windows_module_storport_start_io(
        &module, srb_address, 0U, 0U, 0U, 64U) == 0);
    CHECK(module.state == (build_accepts < 0
        ? DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING
        : DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_BUILD_IO_RUNNING));
    CHECK(context.current_irql == DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL);
    driver_compat_windows_module_step_result_t step = driver_compat_windows_module_step(&module);
    if (build_accepts > 0) {
        CHECK(step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED);
        CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING);
        CHECK(guest->fuel_remaining < 64U);
        step = driver_compat_windows_module_step(&module);
    }
    CHECK(step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_START_IO_COMPLETE);
    CHECK(context.current_irql == 0U && context.irql_depth == 0U);
    uint8_t accepted = 0;
    CHECK(driver_compat_windows_module_take_storport_start_io_result(&module, &accepted) == 0);
    CHECK(accepted == 1U && context.storport_request_active == 1U);
    uint64_t completed = 0;
    CHECK(driver_compat_windows_module_take_storport_request_completion(&module, &completed) == 1);
    context.storport_request_completed = 1U; /* Simulate later trusted IRQ delivery. */
    CHECK(driver_compat_windows_module_take_storport_request_completion(&module, &completed) == 0);
    CHECK(completed == srb_address && !context.storport_request_active);
    CHECK(driver_compat_windows_module_abort(&module) == 0);
    free(guest);
    return 0;
}

int main(void) {
    for (int extended = 0; extended < 2; ++extended)
        for (int accepted = -1; accepted < 2; ++accepted)
            if (test_pipeline(extended, accepted)) return 1;
    puts("PASS StorPortPause/Resume deadline and adapter validation; legacy/extended BuildIo to StartIo and deferred completion at bounded guest IRQL");
    return 0;
}
