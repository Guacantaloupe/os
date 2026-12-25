/* HOST model tests for the bounded minimal ETW registration model.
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

#define ST_SUCCESS 0x00000000U
#define ST_INVALID_HANDLE 0xC0000008U
#define ST_INVALID_PARAMETER 0xC000000DU
#define ST_INSUFFICIENT_RESOURCES 0xC000009AU
#define ST_NOT_SUPPORTED 0xC00000BBU
#define HANDLE_BASE 0x45540000ULL

static uint32_t g_entry_rip;
static uint64_t g_alloc;

static void p64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (8 * i)); }

static void gwrite(driver_compat_x64_instance_t *g, uint64_t addr, const void *src, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_to(g, addr, src, n) == 0);
}
static uint64_t read_u64_mem(driver_compat_x64_instance_t *g, uint64_t addr) {
    uint8_t b[8]; uint64_t v = 0;
    CHECK(driver_compat_x64_guest_copy_from(g, addr, b, 8) == 0);
    for (int i = 0; i < 8; ++i) v |= ((uint64_t)b[i]) << (8 * i);
    return v;
}

static uint64_t chunk(uint32_t bytes) {
    uint64_t p = g_alloc;
    g_alloc += (bytes + 15U) & ~15U;
    return p;
}


static int invoke_shim(driver_compat_windows_shim_binding_t *binding,
                       driver_compat_x64_instance_t *g, uint32_t shim_id,
                       uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                       uint64_t a5, uint64_t a6, uint64_t *ret_out,
                       uint64_t stack_top) {
    uint64_t saved_gpr[6];
    int regs[6] = {DRIVER_COMPAT_X64_RCX, DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_R8,
                   DRIVER_COMPAT_X64_R9, DRIVER_COMPAT_X64_RSP, DRIVER_COMPAT_X64_RAX};
    for (int i = 0; i < 6; ++i) saved_gpr[i] = g->gpr[regs[i]];
    uint64_t saved_rip = g->rip;
    uint8_t saved_state = g->state, saved_fault = g->fault;
    uint32_t saved_pending = g->pending_hostcall_id, saved_next = g->pending_hostcall_next_rip;
    uint32_t saved_count = g->hostcall_count, saved_id0 = g->hostcall_ids[0];
    uint64_t saved_profile = g->hostcall_profile_id;

    uint64_t stack_args[2] = {a5, a6};
    CHECK(driver_compat_x64_guest_copy_to(g, stack_top + 0x28U,
                                          stack_args, sizeof(stack_args)) == 0);

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    g->gpr[DRIVER_COMPAT_X64_R8] = a3;
    g->gpr[DRIVER_COMPAT_X64_R9] = a4;
    g->gpr[DRIVER_COMPAT_X64_RSP] = stack_top;
    g->rip = g_entry_rip;
    g->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    g->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    g->hostcall_profile_id = binding->profile_id;
    g->hostcall_count = 1U;
    g->hostcall_ids[0] = shim_id;
    g->pending_hostcall_id = shim_id;
    g->pending_hostcall_next_rip = (uint32_t)g->code_size;
    int rc = driver_compat_windows_shim_dispatch_hostcall(binding, g);
    *ret_out = g->gpr[DRIVER_COMPAT_X64_RAX];

    for (int i = 0; i < 6; ++i) g->gpr[regs[i]] = saved_gpr[i];
    g->rip = saved_rip;
    g->state = saved_state;
    g->fault = saved_fault;
    g->pending_hostcall_id = saved_pending;
    g->pending_hostcall_next_rip = saved_next;
    g->hostcall_count = saved_count;
    g->hostcall_ids[0] = saved_id0;
    g->hostcall_profile_id = saved_profile;
    return rc;
}

static uint64_t reg_open(driver_compat_windows_shim_binding_t *b,
                         driver_compat_x64_instance_t *g, uint32_t sid,
                         uint64_t stack_top, uint64_t guid_addr,
                         uint64_t cb, uint64_t cb_ctx, uint64_t *status_out) {
    uint64_t out = chunk(16);
    uint8_t b8[8];
    p64(b8, 0xFFFFFFFFFFFFFFFFULL);
    gwrite(g, out, b8, 8);
    uint64_t ret = 0;
    CHECK(invoke_shim(b, g, sid, guid_addr, cb, cb_ctx, out, 0, 0,
                      &ret, stack_top) == 0);
    *status_out = (uint32_t)ret;
    return read_u64_mem(g, out);
}

static uint64_t write_guid_bytes(driver_compat_x64_instance_t *g, int nonzero) {
    uint8_t b[16];
    for (int i = 0; i < 16; ++i) b[i] = nonzero ? (uint8_t)(0x31U + i) : 0U;
    uint64_t a = chunk(32);
    gwrite(g, a, b, 16);
    return a;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <fixture.sys>\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    CHECK(f != NULL);
    fseek(f, 0, SEEK_END);
    long flen = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *image = (uint8_t *)malloc((size_t)flen);
    CHECK(image && fread(image, 1, (size_t)flen, f) == (size_t)flen);
    fclose(f);

    uint32_t cap = 16U * 1024U * 1024U;
    uint8_t *gstore = (uint8_t *)calloc(1, cap);
    uint8_t *bounds = (uint8_t *)calloc(1, 8U * 1024U * 1024U);
    driver_compat_x64_instance_t *inst =
        (driver_compat_x64_instance_t *)calloc(1, sizeof(*inst));
    driver_compat_windows_module_t module;
    memset(&module, 0, sizeof(module));
    CHECK(gstore && bounds && inst);

    driver_compat_windows_shim_binding_t binding, b_bad;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    CHECK(driver_compat_windows_shim_binding_init(
              &b_bad,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);

    driver_compat_windows_driver_context_t dctx, bad_ctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx.device_cap_handle = UINT32_MAX;
    dctx.mmio_cap_handle = UINT32_MAX;
    dctx.bar_index = UINT32_MAX;
    dctx.dma_broker_cap_handle = UINT32_MAX;
    dctx.dma_address_bits = 32U;
    CHECK(dctx.abi_version == 32U);

    bad_ctx = dctx; bad_ctx.abi_version = 28U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad_ctx) != 0);
    bad_ctx = dctx;
    bad_ctx.etw_registrations[1].active = 1U;
    bad_ctx.etw_registrations[1].reg_handle = HANDLE_BASE + 0U; /* wrong slot token */
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad_ctx) != 0);
    bad_ctx = dctx;
    bad_ctx.etw_registrations[0].provider_guid[0] = 1U; /* inactive non-zero guid */
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad_ctx) != 0);
    puts("PASS HOST context ABI 29 and ETW registration table invariants");

    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, &dctx) == 0);
    CHECK(driver_compat_windows_module_load(
              &module, &binding, inst, gstore, cap,
              bounds, 8U * 1024U * 1024U, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'W', 'd', 'm', 'N', 's'};
    CHECK(driver_compat_windows_module_start(
              &module, svc, 9U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U; ++i) {
        driver_compat_windows_module_step_result_t st =
            driver_compat_windows_module_step(&module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    uint64_t verified_cb = module.entry_result.major_function[DRIVER_COMPAT_WINDOWS_MAJOR_CREATE];
    g_entry_rip = (uint32_t)verified_cb;
    CHECK(g_entry_rip && driver_compat_x64_is_verified_entry(inst, g_entry_rip));

    uint64_t stack_mem = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 1024U, &stack_mem) == 0);
    uint64_t stack_top = stack_mem + 512U;
    uint64_t arena = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 131072U, &arena) == 0);
    g_alloc = arena;

    uint32_t sid_reg = 0, sid_unreg = 0, sid_write = 0, sid_seti = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "EtwRegister", 0, 0, &sid_reg) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "EtwUnregister", 0, 0, &sid_unreg) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "EtwWriteTransfer", 0, 0, &sid_write) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "EtwSetInformation", 0, 0, &sid_seti) == 0);
    CHECK(sid_reg == DRIVER_COMPAT_WINDOWS_SHIM_ETW_REGISTER &&
          sid_unreg == DRIVER_COMPAT_WINDOWS_SHIM_ETW_UNREGISTER &&
          sid_write == DRIVER_COMPAT_WINDOWS_SHIM_ETW_WRITE_TRANSFER &&
          sid_seti == DRIVER_COMPAT_WINDOWS_SHIM_ETW_SET_INFORMATION);

    uint64_t ret = 0, st = 0;
    uint64_t guid1 = write_guid_bytes(inst, 1);

    /* Positive EtwRegister with NULL callback and with verified callback. */
    uint64_t h0 = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0, 0xABCDEFULL, &st);
    CHECK(st == ST_SUCCESS && h0 == HANDLE_BASE + 0U);
    uint64_t h1 = reg_open(&binding, inst, sid_reg, stack_top, guid1, verified_cb, 0x112233ULL, &st);
    CHECK(st == ST_SUCCESS && h1 == HANDLE_BASE + 1U && h1 != h0);
    CHECK(dctx.etw_registrations[1].enable_callback == verified_cb &&
          dctx.etw_registrations[1].callback_context == 0x112233ULL);
    /* EnableCallback is stored, never invoked by registration. */

    /* EtwRegister negatives: all leave *RegHandle == 0 and return INVALID_PARAMETER */
    uint64_t hv_bad = 0;
    hv_bad = reg_open(&binding, inst, sid_reg, stack_top, 0, 0, 0, &st);
    CHECK(hv_bad == 0 && st == ST_INVALID_PARAMETER);
    uint64_t zguid = write_guid_bytes(inst, 0);
    hv_bad = reg_open(&binding, inst, sid_reg, stack_top, zguid, 0, 0, &st);
    CHECK(hv_bad == 0 && st == ST_INVALID_PARAMETER);
    hv_bad = reg_open(&binding, inst, sid_reg, stack_top, 0xFFFFFFF0ULL, 0, 0, &st);
    CHECK(hv_bad == 0 && st == ST_INVALID_PARAMETER);
    hv_bad = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0x12345ULL, 0, &st);
    CHECK(hv_bad == 0 && st == ST_INVALID_PARAMETER);
    hv_bad = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0x100000000ULL, 0, &st);
    CHECK(hv_bad == 0 && st == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_reg, guid1, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);

    dctx.current_irql = 2U; dctx.irql_depth = 1U; dctx.irql_stack[0] = 2U;
    hv_bad = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0, 0, &st);
    CHECK(hv_bad == 0 && st == ST_INVALID_PARAMETER);
    dctx.current_irql = 0U; dctx.irql_depth = 0U; dctx.irql_stack[0] = 0U;
    puts("PASS HOST EtwRegister positive token handles and arg/IRQL negatives");

    /* Capacity: 2 slots already active (h0, h1), fill remaining 2, then 5th fails. */
    uint64_t h2 = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0, 0, &st);
    CHECK(st == ST_SUCCESS && h2 == HANDLE_BASE + 2U);
    uint64_t h3 = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0, 0, &st);
    CHECK(st == ST_SUCCESS && h3 == HANDLE_BASE + 3U);
    hv_bad = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0, 0, &st);
    CHECK(hv_bad == 0 && st == ST_INSUFFICIENT_RESOURCES);
    puts("PASS HOST ETW fixed 4-slot capacity exhaustion returns STATUS_INSUFFICIENT_RESOURCES");

    /* EtwSetInformation: valid handle classes 0..3 -> NOT_SUPPORTED (never fake success). */
    uint8_t info_bytes[32];
    memset(info_bytes, 0x5A, sizeof(info_bytes));
    uint64_t info_ptr = chunk(64);
    gwrite(inst, info_ptr, info_bytes, sizeof(info_bytes));
    for (uint32_t cls = 0; cls < 4U; ++cls) {
        CHECK(invoke_shim(&binding, inst, sid_seti, h0, cls, info_ptr, cls == 3U ? 1U : 16U,
                          0, 0, &ret, stack_top) == 0 && (uint32_t)ret == ST_NOT_SUPPORTED);
    }
    CHECK(invoke_shim(&binding, inst, sid_seti, 0x9999ULL, 2U, info_ptr, 16U, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    CHECK(invoke_shim(&binding, inst, sid_seti, h0, 4U, info_ptr, 16U, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_seti, h0, 2U, 0U, 16U, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_seti, h0, 2U, info_ptr, 0U, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_seti, h0, 2U, info_ptr, 70000U, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    puts("PASS HOST EtwSetInformation never fakes success (0..3 NOT_SUPPORTED, bad class/buffer INVALID_PARAMETER)");

    /* EtwWriteTransfer: 6 args (args 5/6 on stack), descriptor 16 bytes. */
    uint8_t desc[16] = {1, 0, 0, 0, 4, 0, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint64_t desc_addr = chunk(32);
    gwrite(inst, desc_addr, desc, 16);
    uint8_t udata[32] = {0};
    uint64_t udata_addr = chunk(32);
    gwrite(inst, udata_addr, udata, 32);

    /* Valid write returns NOT_SUPPORTED (no event delivery), even at IRQL 2 (HIGH_LEVEL max). */
    CHECK(invoke_shim(&binding, inst, sid_write, h0, desc_addr, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_NOT_SUPPORTED);
    CHECK(invoke_shim(&binding, inst, sid_write, h0, desc_addr, 0, 0, 1U, udata_addr,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_NOT_SUPPORTED);
    dctx.current_irql = 2U; dctx.irql_depth = 1U; dctx.irql_stack[0] = 2U;
    CHECK(invoke_shim(&binding, inst, sid_write, h0, desc_addr, 0, 0, 1U, udata_addr,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_NOT_SUPPORTED);
    /* Other ETW APIs reject non-PASSIVE IRQL while EtwWriteTransfer does not. */
    CHECK(invoke_shim(&binding, inst, sid_unreg, h2, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_seti, h0, 2U, info_ptr, 16U, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    dctx.current_irql = 0U; dctx.irql_depth = 0U; dctx.irql_stack[0] = 0U;

    CHECK(invoke_shim(&binding, inst, sid_write, 0x1234ULL, desc_addr, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    CHECK(invoke_shim(&binding, inst, sid_write, h0, 0U, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_write, h0, desc_addr, 0xFFFFFFF0ULL, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_write, h0, desc_addr, 0, 0, 65U, udata_addr,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_write, h0, desc_addr, 0, 0, 1U, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    puts("PASS HOST EtwWriteTransfer never fakes delivery, 6-arg stack checks and HIGH_LEVEL IRQL rule");

    /* EtwUnregister lifecycle and stale-handle rejection */
    CHECK(invoke_shim(&binding, inst, sid_unreg, 0x5555ULL, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    CHECK(invoke_shim(&binding, inst, sid_unreg, h1, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    CHECK(dctx.etw_registrations[1].active == 0U);
    CHECK(invoke_shim(&binding, inst, sid_unreg, h1, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    CHECK(invoke_shim(&binding, inst, sid_write, h1, desc_addr, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    /* Slot reuse after unregister */
    uint64_t h_new = reg_open(&binding, inst, sid_reg, stack_top, guid1, 0, 0, &st);
    CHECK(st == ST_SUCCESS && h_new == HANDLE_BASE + 1U);
    CHECK(invoke_shim(&binding, inst, sid_unreg, h_new, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    CHECK(invoke_shim(&binding, inst, sid_unreg, h2, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    /* Leave h0 (slot 0) and h3 (slot 3) active to verify module_destroy cleanup. */

    CHECK(driver_compat_windows_module_stop(&module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++i) {
        CHECK(driver_compat_windows_module_step(&module) !=
              DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);
    driver_compat_windows_etw_registration_t zero_etw[DRIVER_COMPAT_WINDOWS_ETW_REG_MAX];
    memset(zero_etw, 0, sizeof(zero_etw));
    CHECK(memcmp(dctx.etw_registrations, zero_etw, sizeof(zero_etw)) == 0);
    puts("PASS HOST EtwUnregister stale-handle and module_destroy ETW context cleanup");

    free(gstore); free(bounds); free(inst); free(image);
    return 0;
}
