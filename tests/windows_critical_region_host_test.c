/* HOST model tests for KeEnter/KeLeaveCriticalRegion bounded bookkeeping.
 * Not OS runtime evidence. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"
#include "driver_compat_windows_shims.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static uint32_t g_entry_rip;

/* expect_ok=1: expect rc==0 and clean resume; expect_ok=0: expect rc!=0 and
 * HOSTCALL_REJECTED guest fault (then restore instance cleanly for next test). */
static int call_crit(driver_compat_windows_shim_binding_t *binding,
                     driver_compat_x64_instance_t *g, uint32_t sid,
                     int expect_ok) {
    uint64_t saved_rcx = g->gpr[DRIVER_COMPAT_X64_RCX], saved_rax = g->gpr[DRIVER_COMPAT_X64_RAX];
    uint64_t saved_rip = g->rip;
    uint8_t saved_state = g->state, saved_fault = g->fault;
    uint32_t saved_pending = g->pending_hostcall_id, saved_next = g->pending_hostcall_next_rip;
    uint32_t saved_count = g->hostcall_count, saved_id0 = g->hostcall_ids[0];
    uint64_t saved_profile = g->hostcall_profile_id;

    g->rip = g_entry_rip;
    g->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    g->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    g->hostcall_profile_id = binding->profile_id;
    g->hostcall_count = 1U;
    g->hostcall_ids[0] = sid;
    g->pending_hostcall_id = sid;
    g->pending_hostcall_next_rip = (uint32_t)g->code_size;
    int rc = driver_compat_windows_shim_dispatch_hostcall(binding, g);
    uint8_t end_state = g->state, end_fault = g->fault;

    g->gpr[DRIVER_COMPAT_X64_RCX] = saved_rcx;
    g->gpr[DRIVER_COMPAT_X64_RAX] = saved_rax;
    g->rip = saved_rip;
    g->state = saved_state;
    g->fault = saved_fault;
    g->pending_hostcall_id = saved_pending;
    g->pending_hostcall_next_rip = saved_next;
    g->hostcall_count = saved_count;
    g->hostcall_ids[0] = saved_id0;
    g->hostcall_profile_id = saved_profile;

    if (expect_ok) return (rc == 0 && end_state != DRIVER_COMPAT_X64_FAULTED) ? 1 : 0;
    return (rc != 0 && end_state == DRIVER_COMPAT_X64_FAULTED &&
            end_fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED) ? 1 : 0;
}

static void set_irql(driver_compat_windows_driver_context_t *ctx, uint8_t irql) {
    ctx->current_irql = irql;
    ctx->irql_depth = irql ? 1U : 0U;
    ctx->irql_stack[0] = irql;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <fixture.sys>\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    CHECK(f != NULL);
    fseek(f, 0, SEEK_END); long flen = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *image = (uint8_t *)malloc((size_t)flen);
    CHECK(image && fread(image, 1, (size_t)flen, f) == (size_t)flen);
    fclose(f);

    uint32_t cap = 16U * 1024U * 1024U, bcap = 8U * 1024U * 1024U;
    uint8_t *gstore = (uint8_t *)calloc(1, cap), *bounds = (uint8_t *)calloc(1, bcap);
    driver_compat_x64_instance_t *inst =
        (driver_compat_x64_instance_t *)calloc(1, sizeof(*inst));
    driver_compat_windows_module_t module;
    memset(&module, 0, sizeof(module));
    CHECK(gstore && bounds && inst);

    driver_compat_windows_shim_binding_t binding, b_bad;
    CHECK(driver_compat_windows_shim_binding_init(&binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    CHECK(driver_compat_windows_shim_binding_init(&b_bad,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);

    driver_compat_windows_driver_context_t dctx, bad;
    memset(&dctx, 0, sizeof(dctx));
    dctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx.device_cap_handle = UINT32_MAX;
    dctx.mmio_cap_handle = UINT32_MAX;
    dctx.bar_index = UINT32_MAX;
    dctx.dma_broker_cap_handle = UINT32_MAX;
    dctx.dma_address_bits = 32U;
    CHECK(dctx.abi_version == 31U);

    bad = dctx; bad.abi_version = 30U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    bad = dctx; bad.critical_region_depth = DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH + 1U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    bad = dctx; bad.critical_region_reserved = 1U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    puts("PASS HOST context ABI 31 and critical-region counter invariants");

    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, &dctx) == 0);
    CHECK(driver_compat_windows_module_load(&module, &binding, inst, gstore, cap,
              bounds, bcap, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'W', 'd', 'm', 'N', 's'};
    CHECK(driver_compat_windows_module_start(&module, svc, 9U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U; ++i) {
        driver_compat_windows_module_step_result_t st = driver_compat_windows_module_step(&module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    g_entry_rip = (uint32_t)module.entry_result.major_function[DRIVER_COMPAT_WINDOWS_MAJOR_CREATE];
    CHECK(g_entry_rip && driver_compat_x64_is_verified_entry(inst, g_entry_rip));

    uint32_t sid_in = DRIVER_COMPAT_WINDOWS_SHIM_KE_ENTER_CRITICAL_REGION;
    uint32_t sid_out = DRIVER_COMPAT_WINDOWS_SHIM_KE_LEAVE_CRITICAL_REGION;
    uint32_t r_in = 0, r_out = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "KeEnterCriticalRegion", 0, 0, &r_in) == 0 && r_in == sid_in);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "KeLeaveCriticalRegion", 0, 0, &r_out) == 0 && r_out == sid_out);

    /* 3-deep nesting at PASSIVE keeps IRQL 0 and balances cleanly. */
    CHECK(call_crit(&binding, inst, sid_in, 1) && dctx.critical_region_depth == 1U);
    CHECK(call_crit(&binding, inst, sid_in, 1) && dctx.critical_region_depth == 2U);
    CHECK(call_crit(&binding, inst, sid_in, 1) && dctx.critical_region_depth == 3U && dctx.current_irql == 0U);
    CHECK(call_crit(&binding, inst, sid_out, 1) && dctx.critical_region_depth == 2U);
    CHECK(call_crit(&binding, inst, sid_out, 1) && dctx.critical_region_depth == 1U);
    CHECK(call_crit(&binding, inst, sid_out, 1) && dctx.critical_region_depth == 0U && dctx.current_irql == 0U);

    /* IRQL = APC_LEVEL (1) is allowed and IRQL is NOT changed by Enter/Leave. */
    set_irql(&dctx, 1U);
    CHECK(call_crit(&binding, inst, sid_in, 1) && dctx.critical_region_depth == 1U && dctx.current_irql == 1U);
    CHECK(call_crit(&binding, inst, sid_out, 1) && dctx.critical_region_depth == 0U && dctx.current_irql == 1U);
    set_irql(&dctx, 0U);
    puts("PASS HOST critical-region nesting, pairing and IRQL-unchanged semantics at PASSIVE/APC_LEVEL");

    /* Unbalanced Leave at depth 0 fails closed without wrapping counter. */
    CHECK(dctx.critical_region_depth == 0U);
    CHECK(call_crit(&binding, inst, sid_out, 0) && dctx.critical_region_depth == 0U);

    /* Enter at DISPATCH_LEVEL (2) violates APC_LEVEL max -> fail closed. */
    set_irql(&dctx, 2U);
    CHECK(call_crit(&binding, inst, sid_in, 0) && dctx.critical_region_depth == 0U);
    /* Leave at DISPATCH_LEVEL also rejected without decrementing active depth. */
    set_irql(&dctx, 0U);
    CHECK(call_crit(&binding, inst, sid_in, 1) && dctx.critical_region_depth == 1U);
    set_irql(&dctx, 2U);
    CHECK(call_crit(&binding, inst, sid_out, 0) && dctx.critical_region_depth == 1U);
    set_irql(&dctx, 0U);
    CHECK(call_crit(&binding, inst, sid_out, 1) && dctx.critical_region_depth == 0U);
    puts("PASS HOST unbalanced Leave and DISPATCH_LEVEL Enter/Leave rejected fail-closed");

    /* Depth limit 64: 64 succeed, 65th fails closed, then unwind all. */
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH; ++i)
        CHECK(call_crit(&binding, inst, sid_in, 1));
    CHECK(dctx.critical_region_depth == DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH);
    CHECK(call_crit(&binding, inst, sid_in, 0));
    CHECK(dctx.critical_region_depth == DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH);
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH; ++i)
        CHECK(call_crit(&binding, inst, sid_out, 1));
    CHECK(dctx.critical_region_depth == 0U);
    puts("PASS HOST critical-region 64-depth bound enforced without counter corruption");

    /* Leftover depth is cleared on module_destroy context clear. */
    CHECK(call_crit(&binding, inst, sid_in, 1) && call_crit(&binding, inst, sid_in, 1));
    CHECK(dctx.critical_region_depth == 2U);
    CHECK(driver_compat_windows_module_stop(&module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++i) {
        CHECK(driver_compat_windows_module_step(&module) !=
              DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);
    CHECK(dctx.critical_region_depth == 0U && dctx.critical_region_reserved == 0U);
    puts("PASS HOST module_destroy clears leftover critical-region depth");

    free(gstore); free(bounds); free(inst); free(image);
    return 0;
}
