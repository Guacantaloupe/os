/* HOST model tests for read-only ZwOpenKey/ZwQueryValueKey/ZwClose slice.
 * Not OS runtime evidence (OS evidence comes from test-windows-registry-qemu.ps1). */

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
#define ST_BUFFER_TOO_SMALL 0xC0000023U
#define ST_ACCESS_DENIED 0xC0000022U
#define ST_OBJECT_NAME_INVALID 0xC0000033U
#define ST_OBJECT_NAME_NOT_FOUND 0xC0000034U
#define ST_INSUFFICIENT_RESOURCES 0xC000009AU
#define ST_NOT_SUPPORTED 0xC00000BBU

#define KEY_READ_MASK 0x00020019U
#define OBJ_CASE_INSENS 0x00000040U

static uint32_t g_entry_rip;
static uint64_t g_alloc;

static void p16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static void p64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t r32(const uint8_t *b) { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= ((uint32_t)b[i]) << (8 * i); return v; }
static uint16_t r16(const uint8_t *b) { return (uint16_t)(b[0] | ((uint16_t)b[1] << 8)); }

static void gwrite(driver_compat_x64_instance_t *g, uint64_t addr, const void *src, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_to(g, addr, src, n) == 0);
}
static void gread(driver_compat_x64_instance_t *g, uint64_t addr, void *dst, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_from(g, addr, dst, n) == 0);
}

static uint64_t chunk(uint32_t bytes) {
    uint64_t p = g_alloc;
    g_alloc += (bytes + 15U) & ~15U;
    return p;
}

static uint64_t read_u64_mem(driver_compat_x64_instance_t *g, uint64_t addr) {
    uint8_t b[8];
    gread(g, addr, b, 8);
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= ((uint64_t)b[i]) << (8 * i);
    return v;
}

static uint64_t make_us(driver_compat_x64_instance_t *g,
                        const uint16_t *chars, uint32_t units,
                        int override_len, uint16_t length_override) {
    uint64_t us = chunk(32);
    uint64_t buf = chunk((units ? units : 1U) * 2U + 8U);
    uint8_t desc[16];
    memset(desc, 0, sizeof(desc));
    uint16_t bytes = (uint16_t)(override_len ? length_override : units * 2U);
    p16(desc, bytes);
    p16(desc + 2, (uint16_t)(bytes + 2U));
    p64(desc + 8, buf);
    for (uint32_t i = 0; i < units; ++i) {
        uint8_t pair[2];
        p16(pair, chars[i]);
        gwrite(g, buf + i * 2U, pair, 2);
    }
    gwrite(g, us, desc, 16);
    return us;
}

static uint64_t make_oa_full(driver_compat_x64_instance_t *g, uint64_t root_dir,
                             uint64_t obj_us, uint32_t attrs, uint32_t length_field,
                             uint64_t sd) {
    uint8_t oa[48];
    memset(oa, 0, sizeof(oa));
    p32(oa, length_field);
    p64(oa + 8, root_dir);
    p64(oa + 16, obj_us);
    p32(oa + 24, attrs);
    p64(oa + 32, sd);
    uint64_t oa_addr = chunk(64);
    gwrite(g, oa_addr, oa, sizeof(oa));
    return oa_addr;
}

static int invoke_shim(driver_compat_windows_shim_binding_t *binding,
                       driver_compat_x64_instance_t *g, uint32_t shim_id,
                       uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                       uint64_t a5, uint64_t a6, uint64_t *ret_out,
                       uint64_t stack_base_for_args) {
    uint64_t saved_gpr[6];
    int regs[6] = {DRIVER_COMPAT_X64_RCX, DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_R8,
                   DRIVER_COMPAT_X64_R9, DRIVER_COMPAT_X64_RSP, DRIVER_COMPAT_X64_RAX};
    for (int i = 0; i < 6; ++i) saved_gpr[i] = g->gpr[regs[i]];
    uint64_t saved_rip = g->rip;
    uint8_t saved_state = g->state;
    uint8_t saved_fault = g->fault;
    uint32_t saved_pending = g->pending_hostcall_id;
    uint32_t saved_next = g->pending_hostcall_next_rip;
    uint32_t saved_count = g->hostcall_count;
    uint32_t saved_id0 = g->hostcall_ids[0];
    uint64_t saved_profile = g->hostcall_profile_id;

    uint64_t stack_args[2] = {a5, a6};
    CHECK(driver_compat_x64_guest_copy_to(g, stack_base_for_args + 0x28U,
                                          stack_args, sizeof(stack_args)) == 0);

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    g->gpr[DRIVER_COMPAT_X64_R8] = a3;
    g->gpr[DRIVER_COMPAT_X64_R9] = a4;
    g->gpr[DRIVER_COMPAT_X64_RSP] = stack_base_for_args;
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

static uint64_t open_status(driver_compat_windows_shim_binding_t *b,
                            driver_compat_x64_instance_t *g, uint32_t sid,
                            uint64_t stack_top, uint64_t root_dir,
                            const uint16_t *chars, uint32_t units,
                            int override_len, uint16_t length_override,
                            uint32_t desired_access, uint32_t attrs,
                            uint32_t oa_len, uint64_t sd,
                            uint64_t *handle_value_out, uint64_t *status_out) {
    uint64_t h_out = chunk(32);
    uint8_t zero8[8] = {0};
    gwrite(g, h_out, zero8, 8);
    uint64_t us = make_us(g, chars, units, override_len, length_override);
    uint64_t oa = make_oa_full(g, root_dir, us, attrs, oa_len, sd);
    uint64_t ret = 0;
    CHECK(invoke_shim(b, g, sid, h_out, desired_access, oa, 0, 0, 0,
                      &ret, stack_top) == 0);
    *handle_value_out = read_u64_mem(g, h_out);
    *status_out = (uint32_t)ret;
    return h_out;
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

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);

    driver_compat_windows_driver_context_t dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx.device_cap_handle = UINT32_MAX;
    dctx.mmio_cap_handle = UINT32_MAX;
    dctx.bar_index = UINT32_MAX;
    dctx.dma_broker_cap_handle = UINT32_MAX;
    dctx.dma_address_bits = 32U;
    CHECK(dctx.abi_version == 29U);

    driver_compat_windows_shim_binding_t b_bad;
    driver_compat_windows_driver_context_t bad_ctx;
    CHECK(driver_compat_windows_shim_binding_init(
              &b_bad,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    memset(&bad_ctx, 0, sizeof(bad_ctx));
    bad_ctx = dctx;
    bad_ctx.abi_version = 28U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &b_bad, &bad_ctx) != 0);
    bad_ctx = dctx;
    bad_ctx.registry_key_handles[2].active = 1U;
    bad_ctx.registry_key_handles[2].handle = 999U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &b_bad, &bad_ctx) != 0);
    bad_ctx = dctx;
    bad_ctx.registry_key_handles[0].active = 1U;
    bad_ctx.registry_key_handles[0].handle = 4U;
    bad_ctx.registry_key_handles[0].reserved32 = 1U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &b_bad, &bad_ctx) != 0);
    puts("PASS HOST context ABI 28 enforced and key-handle table invariants validated");

    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &binding, &dctx) == 0);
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
    g_entry_rip = (uint32_t)module.entry_result.major_function[
        DRIVER_COMPAT_WINDOWS_MAJOR_CREATE];
    CHECK(g_entry_rip && driver_compat_x64_is_verified_entry(inst, g_entry_rip));

    uint64_t stack_mem = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 1024U, &stack_mem) == 0);
    uint64_t stack_top = stack_mem + 512U;
    uint64_t arena = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 262144U, &arena) == 0);
    g_alloc = arena;

    uint32_t sid_open = 0, sid_qv = 0, sid_close = 0;
    CHECK(driver_compat_windows_shim_resolve(
              &binding, "ntoskrnl.exe", "ZwOpenKey", 0, 0, &sid_open) == 0 &&
          sid_open == DRIVER_COMPAT_WINDOWS_SHIM_ZW_OPEN_KEY);
    CHECK(driver_compat_windows_shim_resolve(
              &binding, "ntoskrnl.exe", "ZwQueryValueKey", 0, 0, &sid_qv) == 0 &&
          sid_qv == DRIVER_COMPAT_WINDOWS_SHIM_ZW_QUERY_VALUE_KEY);
    CHECK(driver_compat_windows_shim_resolve(
              &binding, "ntoskrnl.exe", "ZwClose", 0, 0, &sid_close) == 0 &&
          sid_close == DRIVER_COMPAT_WINDOWS_SHIM_ZW_CLOSE);

    static const uint16_t path_root[] = {
        0x5C,'r','E','g','I','s','T','r','Y',0x5C,'m','A','c','h','i','N','e',0x5C,
        's','O','f','t','w','A','r','E',0x5C,
        'k','I','m','I','w','D','m','S','a','n','d','b','O','x',
    };
    static const uint16_t path_canon[] = {
        0x5C,'R','e','g','i','s','t','r','y',0x5C,'M','a','c','h','i','n','e',0x5C,
        'S','o','f','t','w','a','r','e',0x5C,'K','i','m','i','W','d','m','S','a','n','d','b','o','x',
    };
    static const uint16_t path_empty[] = {
        0x5C,'R','e','g','i','s','t','r','y',0x5C,'M','a','c','h','i','n','e',0x5C,
        'S','o','f','t','w','a','r','e',0x5C,'K','i','m','i','W','d','m','S','a','n','d',
        'b','o','x',0x5C,'E','m','p','t','y','K','e','y',
    };
    static const uint16_t name_dword[] = {'D','w','o','r','d','V','a','l','u','e'};
    static const uint16_t name_str[] = {'s','t','r','i','n','g','v','a','l','u','e'};
    static const uint16_t name_qword[] = {'Q','w','o','r','d','V','a','l','u','e'};
    static const uint16_t name_missing[] = {'N','o','S','u','c','h','V','a','l','u','e'};
    static const uint16_t path_missing[] = {
        0x5C,'R','e','g','i','s','t','r','y',0x5C,'M','a','c','h','i','n','e',0x5C,
        'S','o','f','t','w','a','r','e',0x5C,'N','o','P','e','r','y',0x5C,'K','e','y',
    };
    static const uint16_t path_slash_end[] = {
        0x5C,'R','e','g','i','s','t','r','y',0x5C,'M','a','c','h','i','n','e',0x5C,0x5C,
    };
    static const uint16_t path_bad_root[] = {0x5C,'D','o','s','D','e','v','i','c','e','s',0x5C,'X'};

    uint64_t hval = 0, st = 0, ret = 0;
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_SUCCESS && hval != 0U);
    uint64_t h_main = hval;

    uint64_t val_buf = chunk(128);
    uint64_t res_len = chunk(16);
    uint8_t rbuf[128];

    make_us(inst, name_dword, sizeof(name_dword) / 2, 0, 0); /* warm chunk layout */
    uint64_t us_dw = make_us(inst, name_dword, sizeof(name_dword) / 2, 0, 0);
    uint8_t pre[64];
    memset(pre, 0xEE, sizeof(pre));
    gwrite(inst, val_buf, pre, 64);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_dw, 2U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    gread(inst, val_buf, rbuf, 64);
    CHECK(r32(rbuf) == 0U && r32(rbuf + 4) == 4U && r32(rbuf + 8) == 4U &&
          r32(rbuf + 12) == 0x12345678U);
    for (int i = 16; i < 64; ++i) CHECK(rbuf[i] == 0xEE);
    uint8_t b4[4]; gread(inst, res_len, b4, 4);
    CHECK(r32(b4) == 16U);

    uint64_t us_str = make_us(inst, name_str, sizeof(name_str) / 2, 0, 0);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_str, 2U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    gread(inst, val_buf, rbuf, 44);
    gread(inst, res_len, b4, 4);
    CHECK(r32(b4) == 40U && r32(rbuf + 4) == 1U && r32(rbuf + 8) == 28U);
    CHECK(r16(rbuf + 12) == 'R' && r16(rbuf + 12 + 24) == 'e' &&
          r16(rbuf + 12 + 26) == 0U);

    uint64_t us_qw = make_us(inst, name_qword, sizeof(name_qword) / 2, 0, 0);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_qw, 2U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    gread(inst, val_buf, rbuf, 24);
    CHECK(r32(rbuf + 4) == 11U && r32(rbuf + 8) == 8U);
    CHECK(memcmp(rbuf + 12, "\x88\x77\x66\x55\x44\x33\x22\x11", 8) == 0);
    puts("PASS HOST registry open and KeyValuePartialInformation DWORD/SZ/QWORD values");

    /* Open negatives */
    struct { const uint16_t *p; uint32_t n; uint32_t exp; int olen; uint16_t lov; } cases[] = {
        {path_missing, sizeof(path_missing) / sizeof(path_missing[0]), ST_OBJECT_NAME_NOT_FOUND, 0, 0},
        {path_slash_end, sizeof(path_slash_end) / sizeof(path_slash_end[0]), ST_OBJECT_NAME_INVALID, 0, 0},
        {path_bad_root, sizeof(path_bad_root) / sizeof(path_bad_root[0]), ST_OBJECT_NAME_INVALID, 0, 0},
        {path_root, sizeof(path_root) / sizeof(path_root[0]), ST_INVALID_PARAMETER, 1, 23},
    };
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint64_t hv = 1, s = 0;
        open_status(&binding, inst, sid_open, stack_top, 0, cases[i].p, cases[i].n,
                    cases[i].olen, cases[i].lov, KEY_READ_MASK, OBJ_CASE_INSENS,
                    48U, 0, &hv, &s);
        CHECK(s == cases[i].exp && hv == 0U);
    }
    /* Double backslash path */
    static const uint16_t dbl_slash[] = {
        0x5C,'R','e','g','i','s','t','r','y',0x5C,0x5C,'M','a','c','h','i','n','e',
    };
    open_status(&binding, inst, sid_open, stack_top, 0, dbl_slash,
                sizeof(dbl_slash) / sizeof(dbl_slash[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_OBJECT_NAME_INVALID && hval == 0);
    /* Overlong 150-unit path and non-ASCII unit */
    uint16_t long_path[150];
    for (int i = 0; i < 150; ++i) long_path[i] = (i < 11) ? path_canon[i] : 'a';
    open_status(&binding, inst, sid_open, stack_top, 0, long_path, 150, 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_OBJECT_NAME_INVALID);
    uint16_t non_ascii[20];
    memcpy(non_ascii, path_canon, 20 * 2); non_ascii[19] = 0x0100U;
    open_status(&binding, inst, sid_open, stack_top, 0, non_ascii, 20, 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_OBJECT_NAME_INVALID);
    /* OA fields / DesiredAccess / RootDirectory */
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 40U, 0, &hval, &st);
    CHECK(st == ST_INVALID_PARAMETER);
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, 0x80U, 48U, 0, &hval, &st);
    CHECK(st == ST_INVALID_PARAMETER);
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0x7777U, &hval, &st);
    CHECK(st == ST_INVALID_PARAMETER);
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                0x20000U, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_ACCESS_DENIED);
    open_status(&binding, inst, sid_open, stack_top, 0x12345678ULL, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_INVALID_HANDLE);
    open_status(&binding, inst, sid_open, stack_top, h_main, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_NOT_SUPPORTED);
    /* Invalid handle_out pointer (NULL) returns NTSTATUS without hostcall failure */
    {
        uint64_t us_k = make_us(inst, path_root, sizeof(path_root) / sizeof(path_root[0]), 0, 0);
        uint64_t oa_k = make_oa_full(inst, 0, us_k, OBJ_CASE_INSENS, 48U, 0);
        CHECK(invoke_shim(&binding, inst, sid_open, 0, KEY_READ_MASK, oa_k, 0, 0, 0,
                          &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    }
    /* Non-PASSIVE IRQL rejected cleanly */
    dctx.current_irql = 2U;
    dctx.irql_depth = 1U;
    dctx.irql_stack[0] = 2U;
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_INVALID_PARAMETER);
    dctx.current_irql = 0U;
    dctx.irql_depth = 0U;
    dctx.irql_stack[0] = 0U;
    puts("PASS HOST ZwOpenKey path/length/attribute/RootDirectory/access/IRQL negatives");

    /* Query negatives */
    uint64_t res_pre = chunk(32);
    open_status(&binding, inst, sid_open, stack_top, 0, path_empty,
                sizeof(path_empty) / sizeof(path_empty[0]), 0, 0,
                0x1U, 0, 48U, 0, &hval, &st);
    CHECK(st == ST_SUCCESS && hval != 0U);
    uint64_t h_empty = hval;

    uint64_t us_miss = make_us(inst, name_missing, sizeof(name_missing) / 2, 0, 0);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_empty, us_miss, 2U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_OBJECT_NAME_NOT_FOUND);
    uint64_t us_empty = make_us(inst, NULL, 0, 0, 0);
    { uint8_t z[16] = {0}; gwrite(inst, us_empty, z, 16); }
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_empty, 2U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_OBJECT_NAME_NOT_FOUND);
    CHECK(invoke_shim(&binding, inst, sid_qv, 0xDEADULL, us_dw, 2U, val_buf, 64U, res_pre,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_dw, 1U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_dw, 99U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);

    /* Small buffer atomic non-write + ResultLength required size */
    uint8_t small_check[32];
    for (uint32_t len_case = 0; len_case <= 15U; len_case += 7U) {
        memset(pre, 0xA5, sizeof(pre));
        gwrite(inst, val_buf, pre, 64);
        CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_dw, 2U, val_buf, len_case,
                          res_pre, &ret, stack_top) == 0 &&
              (uint32_t)ret == ST_BUFFER_TOO_SMALL);
        gread(inst, val_buf, small_check, 32);
        for (int j = 0; j < 32; ++j) CHECK(small_check[j] == 0xA5U);
        gread(inst, res_pre, b4, 4);
        CHECK(r32(b4) == 16U);
    }
    /* Unwritable info_buf and overlapping ResultLength */
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_dw, 2U, 0U, 64U, res_pre,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_dw, 2U, res_pre, 64U, res_pre,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    /* Odd ValueName length */
    uint64_t us_odd = make_us(inst, name_dword, sizeof(name_dword) / 2, 1, 19);
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_odd, 2U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_PARAMETER);
    CHECK(invoke_shim(&binding, inst, sid_close, h_empty, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    puts("PASS HOST ZwQueryValueKey handle/class/value/buffer/overlap/IRQL negatives");

    /* ZwClose semantics and 8-slot handle limit */
    uint64_t bad_handles[3] = {0ULL, 0x12345678ULL, 0xFFFFFFFFFFFFFFFFULL};
    for (int i = 0; i < 3; ++i) {
        CHECK(invoke_shim(&binding, inst, sid_close, bad_handles[i], 0, 0, 0, 0, 0,
                          &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    }
    /* h_main must still work after bogus closes */
    CHECK(invoke_shim(&binding, inst, sid_qv, h_main, us_dw, 2U, val_buf, 64U, res_len,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);

    uint64_t extra_h[7];
    for (int i = 0; i < 7; ++i) {
        uint64_t hv = 0, s = 0;
        open_status(&binding, inst, sid_open, stack_top, 0, path_canon,
                    sizeof(path_canon) / sizeof(path_canon[0]), 0, 0,
                    KEY_READ_MASK, 0, 48U, 0, &hv, &s);
        CHECK(s == ST_SUCCESS && hv != 0U);
        for (int j = 0; j < i; ++j) CHECK(extra_h[j] != hv);
        CHECK(h_main != hv);
        extra_h[i] = hv;
    }
    open_status(&binding, inst, sid_open, stack_top, 0, path_canon,
                sizeof(path_canon) / sizeof(path_canon[0]), 0, 0,
                KEY_READ_MASK, 0, 48U, 0, &hval, &st);
    CHECK(st == ST_INSUFFICIENT_RESOURCES && hval == 0U);

    /* Close middle slot then reopen reuses slot */
    CHECK(invoke_shim(&binding, inst, sid_close, extra_h[2], 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    CHECK(invoke_shim(&binding, inst, sid_close, extra_h[2], 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_INVALID_HANDLE);
    uint64_t h_reuse = 0, s_reuse = 0;
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &h_reuse, &s_reuse);
    CHECK(s_reuse == ST_SUCCESS && h_reuse != 0U);
    CHECK(invoke_shim(&binding, inst, sid_close, h_reuse, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    for (int i = 0; i < 7; ++i) {
        if (i == 2) continue;
        CHECK(invoke_shim(&binding, inst, sid_close, extra_h[i], 0, 0, 0, 0, 0,
                          &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    }
    puts("PASS HOST ZwClose non-key/double-close and 8-handle limit/slot-reuse");

    /* Leave one key handle active across unload/destroy to verify context clear. */
    CHECK(invoke_shim(&binding, inst, sid_close, h_main, 0, 0, 0, 0, 0,
                      &ret, stack_top) == 0 && (uint32_t)ret == ST_SUCCESS);
    open_status(&binding, inst, sid_open, stack_top, 0, path_root,
                sizeof(path_root) / sizeof(path_root[0]), 0, 0,
                KEY_READ_MASK, OBJ_CASE_INSENS, 48U, 0, &hval, &st);
    CHECK(st == ST_SUCCESS && hval != 0U);

    CHECK(driver_compat_windows_module_stop(&module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++i) {
        CHECK(driver_compat_windows_module_step(&module) !=
              DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);
    driver_compat_windows_registry_key_handle_t zero_handles[
        DRIVER_COMPAT_WINDOWS_KEY_HANDLE_MAX];
    memset(zero_handles, 0, sizeof(zero_handles));
    CHECK(memcmp(dctx.registry_key_handles, zero_handles,
                 sizeof(zero_handles)) == 0);
    puts("PASS HOST module_destroy clears open key-handle context entries");

    free(gstore); free(bounds); free(inst); free(image);
    return 0;
}
