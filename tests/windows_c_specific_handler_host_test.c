/* Independent HOST model check for __C_specific_handler registration and
 * fail-closed semantics. Not OS runtime evidence. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"
#include "driver_compat_windows_shims.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #cond); \
        return 1; \
    } \
} while (0)

int main(void) {
    driver_compat_windows_shim_binding_t binding;
    driver_compat_windows_driver_context_t dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx.device_cap_handle = UINT32_MAX;
    dctx.mmio_cap_handle = UINT32_MAX;
    dctx.bar_index = UINT32_MAX;
    dctx.dma_broker_cap_handle = UINT32_MAX;
    dctx.dma_address_bits = 32U;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &binding, &dctx) == 0);

    uint32_t shim_id = 0;
    CHECK(driver_compat_windows_shim_resolve(
              &binding, "ntoskrnl.exe", "__C_specific_handler", 0, 0,
              &shim_id) == 0);
    CHECK(shim_id == DRIVER_COMPAT_WINDOWS_SHIM_C_SPECIFIC_HANDLER);
    CHECK(driver_compat_windows_shim_resolve(
              &binding, "ntoskrnl.exe", "__C_Specific_Handler", 0, 0,
              &shim_id) != 0); /* exact case-sensitive name lookup */

    driver_compat_x64_instance_t *guest =
        (driver_compat_x64_instance_t *)calloc(1, sizeof(*guest));
    CHECK(guest != NULL);
    uint8_t code[2] = {0x90U, 0xC3U}; /* nop; ret */
    CHECK(driver_compat_x64_init(guest, code, sizeof(code), NULL, 0) == 0);
    guest->hostcall_profile_id = binding.profile_id;
    guest->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    guest->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    guest->rip = 0U;
    guest->pending_hostcall_next_rip = (uint32_t)guest->code_size;
    guest->hostcall_count = 1U;
    guest->hostcall_ids[0] = DRIVER_COMPAT_WINDOWS_SHIM_C_SPECIFIC_HANDLER;
    guest->pending_hostcall_id = DRIVER_COMPAT_WINDOWS_SHIM_C_SPECIFIC_HANDLER;
    guest->gpr[DRIVER_COMPAT_X64_RCX] = 0x1000U;
    guest->gpr[DRIVER_COMPAT_X64_RDX] = 0x2000U;
    guest->gpr[DRIVER_COMPAT_X64_R8] = 0x3000U;
    guest->gpr[DRIVER_COMPAT_X64_R9] = 0x4000U;
    guest->gpr[DRIVER_COMPAT_X64_RAX] = 0xDEADBEEFCAFEF00DULL;

    int rc = driver_compat_windows_shim_dispatch_hostcall(&binding, guest);
    CHECK(rc != 0);
    CHECK(guest->state == DRIVER_COMPAT_X64_FAULTED);
    CHECK(guest->fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED);
    CHECK(guest->gpr[DRIVER_COMPAT_X64_RAX] == 0xDEADBEEFCAFEF00DULL);
    free(guest);
    puts("PASS HOST __C_specific_handler import resolved and fails closed (guest faulted, no fake disposition)");
    return 0;
}
