/* HOST model tests for MmGetSystemRoutineAddress minimal model.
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
static uint64_t g_alloc;

static void p16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void p64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t r32(const uint8_t *b) { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= ((uint32_t)b[i]) << (8 * i); return v; }

static uint64_t chunk(uint32_t n) {
    uint64_t a = g_alloc;
    g_alloc += (n + 15U) & ~15U;
    return a;
}

static void gwrite(driver_compat_x64_instance_t *g, uint64_t addr, const void *src, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_to(g, addr, src, n) == 0);
}

static uint64_t make_us(driver_compat_x64_instance_t *g, const uint16_t *units,
                        uint32_t count, uint16_t len_bytes, uint16_t max_bytes) {
    uint64_t us = chunk(32);
    uint64_t buf = count ? chunk(count * 2U + 8U) : chunk(16);
    uint8_t desc[16];
    memset(desc, 0, sizeof(desc));
    p16(desc, len_bytes);
    p16(desc + 2, max_bytes);
    p64(desc + 8, buf);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t pair[2];
        p16(pair, units[i]);
        gwrite(g, buf + i * 2U, pair, 2);
    }
    gwrite(g, us, desc, 16);
    return us;
}

static uint64_t make_us_ptr_buf(driver_compat_x64_instance_t *g, uint64_t buf_ptr,
                                uint16_t len_bytes, uint16_t max_bytes) {
    uint64_t us = chunk(32);
    uint8_t desc[16];
    memset(desc, 0, sizeof(desc));
    p16(desc, len_bytes); p16(desc + 2, max_bytes); p64(desc + 8, buf_ptr);
    gwrite(g, us, desc, 16);
    return us;
}

static int invoke_shim_untouched_ids(driver_compat_windows_shim_binding_t *binding,
                                    driver_compat_x64_instance_t *g, uint32_t shim_id,
                                    uint64_t a1, uint64_t *ret_out) {
    uint64_t saved_rcx = g->gpr[DRIVER_COMPAT_X64_RCX], saved_rax = g->gpr[DRIVER_COMPAT_X64_RAX];
    uint64_t saved_rip = g->rip;
    uint8_t saved_state = g->state, saved_fault = g->fault;
    uint32_t saved_pending = g->pending_hostcall_id, saved_next = g->pending_hostcall_next_rip;
    uint64_t saved_profile = g->hostcall_profile_id;

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->rip = g_entry_rip;
    g->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    g->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    g->hostcall_profile_id = binding->profile_id;
    g->pending_hostcall_id = shim_id;
    g->pending_hostcall_next_rip = (uint32_t)g->code_size;
    int rc = driver_compat_windows_shim_dispatch_hostcall(binding, g);
    *ret_out = g->gpr[DRIVER_COMPAT_X64_RAX];

    g->gpr[DRIVER_COMPAT_X64_RCX] = saved_rcx;
    g->gpr[DRIVER_COMPAT_X64_RAX] = saved_rax;
    g->rip = saved_rip;
    g->state = saved_state;
    g->fault = saved_fault;
    g->pending_hostcall_id = saved_pending;
    g->pending_hostcall_next_rip = saved_next;
    g->hostcall_profile_id = saved_profile;
    return rc;
}

static uint32_t count_in_ids(const driver_compat_x64_instance_t *g, uint32_t sid) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < g->hostcall_count; ++i) if (g->hostcall_ids[i] == sid) ++n;
    return n;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <wdm_mgsra.sys>\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    CHECK(f != NULL);
    fseek(f, 0, SEEK_END); long flen = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *image = (uint8_t *)malloc((size_t)flen);
    CHECK(image && fread(image, 1, (size_t)flen, f) == (size_t)flen);
    fclose(f);

    uint32_t cap = 16U * 1024U * 1024U;
    uint32_t bcap = 8U * 1024U * 1024U;
    uint8_t *gstore = (uint8_t *)calloc(1, cap);
    uint8_t *bounds = (uint8_t *)calloc(1, bcap);
    driver_compat_x64_instance_t *inst =
        (driver_compat_x64_instance_t *)calloc(1, sizeof(*inst));
    driver_compat_windows_module_t module;
    memset(&module, 0, sizeof(module));
    CHECK(gstore && bounds && inst);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    driver_compat_windows_driver_context_t dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    CHECK(dctx.abi_version == 29U); /* context ABI unchanged at 29 */
    dctx.device_cap_handle = UINT32_MAX;
    dctx.mmio_cap_handle = UINT32_MAX;
    dctx.bar_index = UINT32_MAX;
    dctx.dma_broker_cap_handle = UINT32_MAX;
    dctx.dma_address_bits = 32U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, &dctx) == 0);
    CHECK(driver_compat_windows_module_load(
              &module, &binding, inst, gstore, cap, bounds, bcap,
              image, (uint64_t)flen) == 0);

    uint32_t sid_mgsra = DRIVER_COMPAT_WINDOWS_SHIM_MM_GET_SYSTEM_ROUTINE_ADDRESS;
    uint32_t sid_ver = DRIVER_COMPAT_WINDOWS_SHIM_RTL_GET_VERSION;
    uint32_t sid_irql = DRIVER_COMPAT_WINDOWS_SHIM_KE_GET_CURRENT_IRQL;
    CHECK(count_in_ids(inst, sid_mgsra) == 1U);
    CHECK(count_in_ids(inst, sid_ver) == 1U);
    CHECK(count_in_ids(inst, sid_irql) == 1U);
    CHECK(inst->hostcall_count == 3U); /* only 1 static import + 2 preallocated */
    puts("PASS HOST preallocated allowlist thunks present exactly once alongside single static import");

    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'M', 'g', 's', 'r', 'a'};
    CHECK(driver_compat_windows_module_start(
              &module, svc, 9U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 2000000U; ++i) {
        driver_compat_windows_module_step_result_t st =
            driver_compat_windows_module_step(&module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE && module.entry_status == 0);
    puts("PASS HOST fixture DriverEntry executed and called resolved RtlGetVersion/KeGetCurrentIrql thunks");

    uint64_t stack_mem = 0, arena = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 1024U, &stack_mem) == 0);
    (void)stack_mem;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 131072U, &arena) == 0);
    g_alloc = arena;
    g_entry_rip = (uint32_t)module.entry_result.major_function[DRIVER_COMPAT_WINDOWS_MAJOR_CREATE];
    if (!g_entry_rip || !driver_compat_x64_is_verified_entry(inst, g_entry_rip))
        g_entry_rip = (uint32_t)module.entry_result.unload;
    CHECK(g_entry_rip && driver_compat_x64_is_verified_entry(inst, g_entry_rip));

    static const uint16_t n_ver[] = {'R','t','l','G','e','t','V','e','r','s','i','o','n'};
    static const uint16_t n_irql[] = {'K','e','G','e','t','C','u','r','r','e','n','t','I','r','q','l'};

    /* Direct lookup and verify machine-code bytes at returned thunk address. */
    for (int which = 0; which < 2; ++which) {
        uint64_t us = which == 0 ? make_us(inst, n_ver, 13U, 26U, 28U)
                                 : make_us(inst, n_irql, 16U, 32U, 34U);
        uint64_t ptr = 0;
        CHECK(invoke_shim_untouched_ids(&binding, inst, sid_mgsra, us, &ptr) == 0);
        CHECK(ptr != 0U);
        uint64_t off = ptr - inst->hostcall_thunk_start;
        CHECK(ptr >= inst->hostcall_thunk_start && off % 7U == 0U &&
              (off / 7U) < inst->hostcall_count);
        uint32_t idx = (uint32_t)(off / 7U);
        CHECK(inst->hostcall_ids[idx] == (which == 0 ? sid_ver : sid_irql));
        uint8_t tb[7] = {0};
        CHECK(driver_compat_x64_guest_copy_from(inst, ptr, tb, 7) == 0);
        CHECK(tb[0] == 0x0FU && tb[1] == 0x0BU &&
              r32(tb + 2) == (which == 0 ? sid_ver : sid_irql) && tb[6] == 0xC3U);
    }
    puts("PASS HOST resolved pointers point to exact verified 0F0B<shim_id>C3 guest thunks");

    /* IRQL negative returns NULL via clean hostcall (not trap). */
    dctx.current_irql = 2U; dctx.irql_depth = 1U; dctx.irql_stack[0] = 2U;
    uint64_t us_v = make_us(inst, n_ver, 13U, 26U, 28U), ptr = 1U;
    CHECK(invoke_shim_untouched_ids(&binding, inst, sid_mgsra, us_v, &ptr) == 0 && ptr == 0U);
    dctx.current_irql = 0U; dctx.irql_depth = 0U; dctx.irql_stack[0] = 0U;
    /* Embedded NUL inside name returns NULL. */
    uint16_t nul_units[13];
    memcpy(nul_units, n_ver, sizeof(n_ver));
    nul_units[3] = 0U;
    uint64_t us_embed = make_us(inst, nul_units, 13U, 26U, 28U);
    CHECK(invoke_shim_untouched_ids(&binding, inst, sid_mgsra, us_embed, &ptr) == 0 && ptr == 0U);
    /* Unreadable US struct pointer itself. */
    CHECK(invoke_shim_untouched_ids(&binding, inst, sid_mgsra, 0xFFFFFFF0ULL, &ptr) == 0 && ptr == 0U);
    /* Buffer pointer odd alignment negative. */
    uint64_t odd_buf_us = make_us_ptr_buf(inst, 0x2001ULL, 26U, 28U);
    CHECK(invoke_shim_untouched_ids(&binding, inst, sid_mgsra, odd_buf_us, &ptr) == 0 && ptr == 0U);
    puts("PASS HOST MmGetSystemRoutineAddress IRQL/embedded-NUL/odd-align/US-pointer negatives");

    /* Clean unload of primary module before separate pe_load_ex tests. */
    CHECK(driver_compat_windows_module_stop(&module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 2000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++i) {
        CHECK(driver_compat_windows_module_step(&module) !=
              DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);

    /* pe_load_ex fail-closed inputs and dedup checks on isolated instances. */
    for (int mode = 0; mode < 4; ++mode) {
        uint8_t *gs2 = (uint8_t *)calloc(1, cap), *bd2 = (uint8_t *)calloc(1, bcap);
        driver_compat_x64_instance_t *in2 =
            (driver_compat_x64_instance_t *)calloc(1, sizeof(*in2));
        driver_compat_windows_shim_binding_t b2;
        CHECK(driver_compat_windows_shim_binding_init(
                  &b2, DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
        uint32_t bad_zero[1] = {0U}, bad_inv[1] = {DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID};
        uint32_t dup_ok[2] = {sid_ver, sid_ver};
        uint32_t erva = 0;
        int rc;
        if (mode == 0) {
            rc = driver_compat_windows_pe_load_ex(in2, gs2, cap, bd2, bcap, image, (uint64_t)flen,
                    b2.profile_id, driver_compat_windows_shim_resolve, &b2, &erva, NULL, 1U);
            CHECK(rc != 0);
        } else if (mode == 1) {
            rc = driver_compat_windows_pe_load_ex(in2, gs2, cap, bd2, bcap, image, (uint64_t)flen,
                    b2.profile_id, driver_compat_windows_shim_resolve, &b2, &erva, bad_zero, 1U);
            CHECK(rc != 0);
        } else if (mode == 2) {
            rc = driver_compat_windows_pe_load_ex(in2, gs2, cap, bd2, bcap, image, (uint64_t)flen,
                    b2.profile_id, driver_compat_windows_shim_resolve, &b2, &erva, bad_inv, 1U);
            CHECK(rc != 0);
        } else {
            rc = driver_compat_windows_pe_load_ex(in2, gs2, cap, bd2, bcap, image, (uint64_t)flen,
                    b2.profile_id, driver_compat_windows_shim_resolve, &b2, &erva, dup_ok, 2U);
            CHECK(rc == 0);
            CHECK(in2->hostcall_count == 2U && count_in_ids(in2, sid_ver) == 1U &&
                  count_in_ids(in2, sid_mgsra) == 1U);
        }
        driver_compat_x64_destroy(in2);
        free(gs2); free(bd2); free(in2);
    }
    puts("PASS HOST pe_load_ex fail-closed bad inputs and shim_id dedup");

    free(gstore); free(bounds); free(inst); free(image);
    return 0;
}
