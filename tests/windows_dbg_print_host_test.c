/* HOST model tests for DbgPrintEx bounded ring model. Not OS runtime evidence. */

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

#define ST_SUCCESS 0U
#define ST_INVALID_PARAMETER 0xC000000DU
#define ST_BUFFER_OVERFLOW 0x80000005U

static uint32_t g_entry_rip;
static uint64_t g_alloc;

static void gwrite(driver_compat_x64_instance_t *g, uint64_t addr, const void *src, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_to(g, addr, src, n) == 0);
}

static uint64_t put_fmt(driver_compat_x64_instance_t *g, const char *s) {
    uint32_t n = (uint32_t)strlen(s) + 1U;
    uint64_t a = g_alloc;
    g_alloc += (n + 15U) & ~15U;
    gwrite(g, a, s, n);
    return a;
}

static uint64_t put_str_arg(driver_compat_x64_instance_t *g, const char *s, uint32_t len) {
    uint64_t a = g_alloc;
    g_alloc += (len + 16U + 15U) & ~15U;
    gwrite(g, a, s, len);
    uint8_t z = 0;
    gwrite(g, a + len, &z, 1);
    return a;
}

static int invoke_dbg(driver_compat_windows_shim_binding_t *binding,
                      driver_compat_x64_instance_t *g, uint32_t sid,
                      uint32_t comp, uint32_t level, uint64_t fmt_addr,
                      const uint64_t *varargs, uint32_t vararg_count,
                      uint32_t stack_top, uint64_t *ret_out) {
    uint64_t saved_gpr[6];
    int regs[6] = {DRIVER_COMPAT_X64_RCX, DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_R8,
                   DRIVER_COMPAT_X64_R9, DRIVER_COMPAT_X64_RSP, DRIVER_COMPAT_X64_RAX};
    for (int i = 0; i < 6; ++i) saved_gpr[i] = g->gpr[regs[i]];
    uint64_t saved_rip = g->rip;
    uint8_t saved_state = g->state, saved_fault = g->fault;
    uint32_t saved_pending = g->pending_hostcall_id, saved_next = g->pending_hostcall_next_rip;
    uint32_t saved_count = g->hostcall_count, saved_id0 = g->hostcall_ids[0];
    uint64_t saved_profile = g->hostcall_profile_id;

    uint64_t stack_area[12];
    for (int i = 0; i < 12; ++i) stack_area[i] = 0xDEAD0000ULL + (uint64_t)i;
    for (uint32_t i = 1; i < vararg_count && i < 12U; ++i)
        stack_area[i - 1U] = varargs[i];
    CHECK(driver_compat_x64_guest_copy_to(g, stack_top, stack_area,
                                          sizeof(stack_area)) == 0);

    g->gpr[DRIVER_COMPAT_X64_RCX] = comp;
    g->gpr[DRIVER_COMPAT_X64_RDX] = level;
    g->gpr[DRIVER_COMPAT_X64_R8] = fmt_addr;
    g->gpr[DRIVER_COMPAT_X64_R9] = vararg_count ? varargs[0] : 0U;
    g->gpr[DRIVER_COMPAT_X64_RSP] = stack_top - 0x28U;
    /* With RSP = stack_top - 0x28, windows_argument index 4 reads [RSP + 0x28] = stack_top[0] = varargs[1]. */
    g->rip = g_entry_rip;
    g->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    g->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    g->hostcall_profile_id = binding->profile_id;
    g->hostcall_count = 1U;
    g->hostcall_ids[0] = sid;
    g->pending_hostcall_id = sid;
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

static uint32_t ring_logical_text(driver_compat_x64_instance_t *g, driver_compat_windows_driver_context_t *ctx,
                                  uint32_t idx, char *out, uint32_t cap) {
    (void)g;
    uint32_t slots = DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS;
    uint32_t oldest = (ctx->dbg_trace_head + slots - ctx->dbg_trace_count) % slots;
    uint32_t pos = (oldest + idx) % slots;
    const char *t = ctx->dbg_trace[pos].text;
    uint32_t n = ctx->dbg_trace[pos].length_chars;
    if (n >= cap) return 0xFFFFFFFFU;
    memcpy(out, t, n); out[n] = 0;
    return n;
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
    CHECK(dctx.abi_version == 30U);

    bad = dctx; bad.abi_version = 29U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    bad = dctx; bad.dbg_trace_head = 4U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    bad = dctx; bad.dbg_trace_count = 1U; /* slot 0 still inactive */
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    bad = dctx; bad.dbg_trace_reserved = 1U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    bad = dctx; bad.dbg_trace_head = 1U; bad.dbg_trace_count = 1U;
    bad.dbg_trace[0].active = 1U; bad.dbg_trace[0].length_chars = 1U;
    bad.dbg_trace[0].text[0] = 0x01; /* non-printable in ring */
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&b_bad, &bad) != 0);
    puts("PASS HOST context ABI 30 and DbgPrint ring invariants validated");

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

    uint64_t stack_mem = 0, arena = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 2048U, &stack_mem) == 0);
    uint32_t stack_top = (uint32_t)(stack_mem + 64U);
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 262144U, &arena) == 0);
    g_alloc = arena;

    uint32_t sid = DRIVER_COMPAT_WINDOWS_SHIM_DBG_PRINT_EX, resolved = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "DbgPrintEx", 0, 0, &resolved) == 0 && resolved == sid);

    /* Positive 1: mixed conversions and newline sanitization */
    uint64_t s_world = put_str_arg(inst, "World", 5U);
    uint64_t va1[5] = {0xABCDU, 42U, (uint64_t)(uint32_t)-7, 0x123456789ULL, s_world};
    uint64_t ret = 0;
    CHECK(invoke_dbg(&binding, inst, sid, 0x45U, 2U,
                     put_fmt(inst, "hello 0x%x %u %d %p %% %s\n"), va1, 5U,
                     stack_top, &ret) == 0 && (uint32_t)ret == ST_SUCCESS);
    char rtext[96];
    CHECK(ring_logical_text(inst, &dctx, 0U, rtext, sizeof(rtext)) ==
          strlen("hello 0xabcd 42 -7 0x0000000123456789 % World ") &&
          strcmp(rtext, "hello 0xabcd 42 -7 0x0000000123456789 % World ") == 0);
    CHECK(dctx.dbg_trace_count == 1U && dctx.dbg_trace_accepted_total == 1U &&
          dctx.dbg_trace[0].component_id == 0x45U && dctx.dbg_trace[0].level == 2U);

    /* Positive 2: width/zero-pad and 64-bit ll formats + varargs on guest stack */
    uint64_t va2[3] = {0x2AU, 5U, (uint64_t)(long long)-123456789012LL};
    CHECK(invoke_dbg(&binding, inst, sid, 0, 4, put_fmt(inst, "%04x|%5u|%lld"),
                     va2, 3U, stack_top, &ret) == 0 && (uint32_t)ret == ST_SUCCESS);
    CHECK(ring_logical_text(inst, &dctx, 1U, rtext, sizeof(rtext)) > 0 &&
          strcmp(rtext, "002a|    5|-123456789012") == 0);

    /* Positive 3: %s non-printable sanitization */
    char raw_str[8] = {'A', 0x01, 'B', 0};
    uint64_t va3[1] = {put_str_arg(inst, raw_str, 3U)};
    CHECK(invoke_dbg(&binding, inst, sid, 0, 0, put_fmt(inst, "<%s>"),
                     va3, 1U, stack_top, &ret) == 0 && (uint32_t)ret == ST_SUCCESS);
    CHECK(ring_logical_text(inst, &dctx, 2U, rtext, sizeof(rtext)) > 0 &&
          strcmp(rtext, "<A.B>") == 0);

    /* Positive 4: at elevated IRQL (DbgPrintEx has no PASSIVE-only restriction) */
    dctx.current_irql = 2U; dctx.irql_depth = 1U; dctx.irql_stack[0] = 2U;
    uint64_t va_irql[1] = {3U};
    CHECK(invoke_dbg(&binding, inst, sid, 0, 0, put_fmt(inst, "at irql %u"), va_irql,
                     1U, stack_top, &ret) == 0 && (uint32_t)ret == ST_SUCCESS);
    CHECK(ring_logical_text(inst, &dctx, 3U, rtext, sizeof(rtext)) > 0 &&
          strcmp(rtext, "at irql 3") == 0);
    CHECK(dctx.current_irql == 2U && dctx.dbg_trace_count == 4U);
    dctx.current_irql = 0U; dctx.irql_depth = 0U; dctx.irql_stack[0] = 0U;
    puts("PASS HOST DbgPrintEx format/width/64-bit/%s sanitize and elevated-IRQL ring writes");

    /* Negative cases: every failure must leave entire dctx byte-identical. */
    char long_fmt[300];
    memset(long_fmt, 'A', sizeof(long_fmt)); long_fmt[299] = 0; /* 299 A's no NUL until end */
    char many_pct[] = "%u%u%u%u%u%u%u%u%u";
    char bad_char_fmt[4] = {'a', 0x01, 'b', 0};
    char non_ascii_fmt[4] = {'a', (char)0xE9, 'b', 0};
    uint64_t s_ok = put_str_arg(inst, "ok", 2U);

    struct neg_case { uint64_t fmt; uint64_t va[9]; uint32_t nva; uint32_t exp_st; } negs[12];
    memset(negs, 0, sizeof(negs));
    negs[0].fmt = 0; negs[0].exp_st = ST_INVALID_PARAMETER;
    negs[1].fmt = put_fmt(inst, long_fmt); negs[1].exp_st = ST_INVALID_PARAMETER;
    negs[2].fmt = 0xFFFFFFF0ULL; negs[2].exp_st = ST_INVALID_PARAMETER;
    negs[3].fmt = put_fmt(inst, "%wZ %s"); negs[3].exp_st = ST_INVALID_PARAMETER; negs[3].nva = 1; negs[3].va[0] = s_ok;
    negs[4].fmt = put_fmt(inst, "%f"); negs[4].exp_st = ST_INVALID_PARAMETER;
    negs[5].fmt = put_fmt(inst, "%*d"); negs[5].exp_st = ST_INVALID_PARAMETER; negs[5].nva = 2; negs[5].va[0] = 3; negs[5].va[1] = 7;
    negs[6].fmt = put_fmt(inst, "%99u"); negs[6].exp_st = ST_INVALID_PARAMETER; negs[6].nva = 1; negs[6].va[0] = 1;
    negs[7].fmt = put_fmt(inst, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    negs[7].exp_st = ST_BUFFER_OVERFLOW;
    negs[8].fmt = put_fmt(inst, "%s"); negs[8].exp_st = ST_INVALID_PARAMETER; negs[8].nva = 1; negs[8].va[0] = 0;
    negs[9].fmt = put_fmt(inst, "%s"); negs[9].exp_st = ST_INVALID_PARAMETER; negs[9].nva = 1; negs[9].va[0] = 0xFFFFFFF0ULL;
    negs[10].fmt = put_fmt(inst, many_pct); negs[10].exp_st = ST_INVALID_PARAMETER; negs[10].nva = 9;
    negs[11].fmt = put_fmt(inst, bad_char_fmt); negs[11].exp_st = ST_INVALID_PARAMETER;

    for (uint32_t i = 0; i < 12U; ++i) {
        driver_compat_windows_driver_context_t before = dctx;
        CHECK(invoke_dbg(&binding, inst, sid, 1U, 1U, negs[i].fmt, negs[i].va,
                         negs[i].nva, stack_top, &ret) == 0);
        CHECK((uint32_t)ret == negs[i].exp_st);
        CHECK(memcmp(&before, &dctx, sizeof(dctx)) == 0);
    }
    uint64_t unterm_str_addr = g_alloc;
    uint8_t no_nul[300]; memset(no_nul, 'x', sizeof(no_nul));
    gwrite(inst, unterm_str_addr, no_nul, 300U); g_alloc += 320U;
    uint64_t va_unterm[1] = {unterm_str_addr};
    driver_compat_windows_driver_context_t snap = dctx;
    /* Readable 300-byte non-NUL run overflows 79-char output before 255-char scan cap. */
    CHECK(invoke_dbg(&binding, inst, sid, 0, 0, put_fmt(inst, "%s"), va_unterm, 1U,
                     stack_top, &ret) == 0 && (uint32_t)ret == ST_BUFFER_OVERFLOW);
    CHECK(memcmp(&snap, &dctx, sizeof(dctx)) == 0);
    uint64_t va_tailpct[1] = {1U};
    CHECK(invoke_dbg(&binding, inst, sid, 0, 0, put_fmt(inst, "abc%"), va_tailpct, 1U,
                     stack_top, &ret) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_dbg(&binding, inst, sid, 0, 0, put_fmt(inst, non_ascii_fmt), NULL, 0U,
                     stack_top, &ret) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    uint64_t ls_va[1] = {s_ok};
    CHECK(invoke_dbg(&binding, inst, sid, 0, 0, put_fmt(inst, "%ls"), ls_va, 1U,
                     stack_top, &ret) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(dctx.dbg_trace_count == 4U && dctx.dbg_trace_accepted_total == 4U);
    puts("PASS HOST DbgPrintEx 16 invalid/overlong inputs return error NTSTATUS with zero context mutation");

    /* Ring wrap-around: next 5 accepted writes wrap head through slot 0.. */
    for (uint32_t k = 0; k < 5U; ++k) {
        uint64_t va_k[1] = {k + 10U};
        CHECK(invoke_dbg(&binding, inst, sid, 0, 0, put_fmt(inst, "m%u"), va_k, 1U,
                         stack_top, &ret) == 0 && (uint32_t)ret == ST_SUCCESS);
    }
    CHECK(dctx.dbg_trace_count == 4U && dctx.dbg_trace_accepted_total == 9U);
    const char *expected_last4[4] = {"m11", "m12", "m13", "m14"};
    for (uint32_t idx = 0; idx < 4U; ++idx) {
        CHECK(ring_logical_text(inst, &dctx, idx, rtext, sizeof(rtext)) ==
              strlen(expected_last4[idx]));
        CHECK(strcmp(rtext, expected_last4[idx]) == 0);
    }

    /* Destroy clears ring state completely. */
    CHECK(driver_compat_windows_module_stop(&module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++i) {
        CHECK(driver_compat_windows_module_step(&module) !=
              DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);
    CHECK(dctx.dbg_trace_head == 0U && dctx.dbg_trace_count == 0U &&
          dctx.dbg_trace_accepted_total == 0U && dctx.dbg_trace_reserved == 0U);
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS; ++i) {
        driver_compat_windows_dbg_trace_entry_t z = {0};
        CHECK(memcmp(&dctx.dbg_trace[i], &z, sizeof(z)) == 0);
    }
    puts("PASS HOST DbgPrint ring wrap order and module_destroy ring cleanup");
    free(gstore); free(bounds); free(inst); free(image);
    return 0;
}
