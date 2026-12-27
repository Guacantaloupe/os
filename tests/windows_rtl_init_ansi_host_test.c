/* HOST model tests for RtlInitAnsiString slice.
 * Not OS runtime evidence. Never runs a .sys on the Windows host kernel. */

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

static void w16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static uint16_t r16(const uint8_t *b) { return (uint16_t)(b[0] | ((uint16_t)b[1] << 8)); }
static void w64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (8 * i)); }

static int invoke_hc(driver_compat_windows_shim_binding_t *binding,
                     driver_compat_x64_instance_t *g, uint32_t sid,
                     uint64_t a1, uint64_t a2, uint64_t a3, uint64_t *ret_out) {
    uint64_t saved_rcx = g->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t saved_rdx = g->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t saved_r8 = g->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t saved_rax = g->gpr[DRIVER_COMPAT_X64_RAX];
    uint64_t saved_rip = g->rip;
    uint8_t saved_state = g->state, saved_fault = g->fault;
    uint32_t saved_pending = g->pending_hostcall_id, saved_next = g->pending_hostcall_next_rip;
    uint32_t saved_count = g->hostcall_count, saved_id0 = g->hostcall_ids[0];
    uint64_t saved_profile = g->hostcall_profile_id;

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    g->gpr[DRIVER_COMPAT_X64_R8] = a3;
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
    uint8_t end_state = g->state, end_fault = g->fault;

    g->gpr[DRIVER_COMPAT_X64_RCX] = saved_rcx;
    g->gpr[DRIVER_COMPAT_X64_RDX] = saved_rdx;
    g->gpr[DRIVER_COMPAT_X64_R8] = saved_r8;
    g->gpr[DRIVER_COMPAT_X64_RAX] = saved_rax;
    g->rip = saved_rip;
    g->state = saved_state;
    g->fault = saved_fault;
    g->pending_hostcall_id = saved_pending;
    g->pending_hostcall_next_rip = saved_next;
    g->hostcall_count = saved_count;
    g->hostcall_ids[0] = saved_id0;
    g->hostcall_profile_id = saved_profile;

    if (rc == 0 && end_state != DRIVER_COMPAT_X64_FAULTED) return 1;
    CHECK(end_state == DRIVER_COMPAT_X64_FAULTED &&
          end_fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED);
    return 0;
}

static uint64_t alloc_buf(driver_compat_x64_instance_t *g, uint64_t size) {
    uint64_t a = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(g, size, &a) == 0);
    return a;
}

static void put_bytes(driver_compat_x64_instance_t *g, uint64_t addr,
                      const void *src, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_to(g, addr, src, n) == 0);
}

static void get_bytes(driver_compat_x64_instance_t *g, uint64_t addr,
                      void *dst, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_from(g, addr, dst, n) == 0);
}

static void check_as(const char *label, driver_compat_x64_instance_t *g,
                     uint64_t as_addr, uint16_t len, uint16_t max_len,
                     uint64_t buf) {
    uint8_t raw[16];
    get_bytes(g, as_addr, raw, 16);
    if (r16(raw) != len || r16(raw + 2) != max_len ||
        (memcmp(raw + 8, &(uint64_t){buf}, 8) != 0)) {
        fprintf(stderr, "ANSI_STRING mismatch %s: len=%u max=%u\n", label,
                (unsigned)r16(raw), (unsigned)r16(raw + 2));
        exit(1);
    }
    for (int i = 4; i < 8; ++i) CHECK(raw[i] == 0);
}

static void expect_fail_unchanged(const char *label,
                                  driver_compat_windows_shim_binding_t *b,
                                  driver_compat_x64_instance_t *g,
                                  uint32_t sid, uint64_t dst, uint64_t src) {
    uint8_t before[16], after[16];
    int can_read = dst && driver_compat_x64_guest_range_accessible(
        g, dst, 16U, DRIVER_COMPAT_X64_MEMORY_READ);
    if (can_read) get_bytes(g, dst, before, 16);
    uint64_t ret = 0;
    CHECK(invoke_hc(b, g, sid, dst, src, 0, &ret) == 0);
    if (can_read) {
        get_bytes(g, dst, after, 16);
        CHECK(memcmp(before, after, 16) == 0);
    }
    printf("PASS HOST negative %s (HOSTCALL_REJECTED, destination unchanged)\n", label);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <fixture.sys>\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    CHECK(f != NULL);
    fseek(f, 0, SEEK_END); long flen = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *image = (uint8_t *)malloc((size_t)flen);
    CHECK(image && fread(image, 1, (size_t)flen, f) == (size_t)flen);
    fclose(f);

    uint32_t cap = 32U * 1024U * 1024U, bcap = 8U * 1024U * 1024U;
    uint8_t *gstore = (uint8_t *)calloc(1, cap), *bounds = (uint8_t *)calloc(1, bcap);
    driver_compat_x64_instance_t *inst =
        (driver_compat_x64_instance_t *)calloc(1, sizeof(*inst));
    driver_compat_windows_module_t module;
    memset(&module, 0, sizeof(module));
    CHECK(gstore && bounds && inst);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(&binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    driver_compat_windows_driver_context_t *dctx =
        (driver_compat_windows_driver_context_t *)calloc(1, sizeof(*dctx));
    CHECK(dctx != NULL);
    dctx->abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx->device_cap_handle = UINT32_MAX;
    dctx->mmio_cap_handle = UINT32_MAX;
    dctx->bar_index = UINT32_MAX;
    dctx->dma_broker_cap_handle = UINT32_MAX;
    dctx->dma_address_bits = 32U;
    CHECK(dctx->abi_version == 32U);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, dctx) == 0);
    CHECK(driver_compat_windows_module_load(&module, &binding, inst, gstore, cap,
              bounds, bcap, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'A', 'n', 's', 'i', 'H'};
    CHECK(driver_compat_windows_module_start(&module, svc, 9U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U; ++i) {
        driver_compat_windows_module_step_result_t st = driver_compat_windows_module_step(&module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    dctx->driver_object = module.entry_context.driver_object;
    g_entry_rip = (uint32_t)module.entry_result.major_function[DRIVER_COMPAT_WINDOWS_MAJOR_CREATE];
    CHECK(g_entry_rip && driver_compat_x64_is_verified_entry(inst, g_entry_rip));

    uint32_t sid = 0, sid_a2 = 0, sid_mgsra = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "RtlInitAnsiString", 0, 0, &sid) == 0);
    CHECK(sid == DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_ANSI_STRING && sid == 0x57494E72U);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "ExAllocatePool2", 0, 0, &sid_a2) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "MmGetSystemRoutineAddress", 0, 0, &sid_mgsra) == 0);
    CHECK(DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION == 32U);

    uint64_t ret = 0;
    uint64_t dest = alloc_buf(inst, 256U);
    uint64_t srcbuf = alloc_buf(inst, 256U);

    /* Positive 1: mixed/high-byte ANSI content, exact byte length (not codepage), source unmodified. */
    uint8_t high_bytes[] = {'A', 0x80U, 0xFFU, 'Z', 0U};
    uint8_t snapshot[sizeof(high_bytes)];
    memcpy(snapshot, high_bytes, sizeof(high_bytes));
    put_bytes(inst, srcbuf, high_bytes, sizeof(high_bytes));
    uint8_t dirty[16]; memset(dirty, 0xCC, sizeof(dirty));
    put_bytes(inst, dest, dirty, 16);
    CHECK(invoke_hc(&binding, inst, sid, dest, srcbuf, 0, &ret) == 1 && ret == 0U);
    check_as("high-bytes", inst, dest, 4U, 5U, srcbuf);
    uint8_t after_src[sizeof(high_bytes)];
    get_bytes(inst, srcbuf, after_src, sizeof(after_src));
    CHECK(memcmp(after_src, snapshot, sizeof(snapshot)) == 0);

    /* Positive 2: empty non-NULL string -> Length=0, MaximumLength=1, Buffer=source. */
    put_bytes(inst, srcbuf, "\0", 1);
    CHECK(invoke_hc(&binding, inst, sid, dest, srcbuf, 0, &ret) == 1);
    check_as("empty-string", inst, dest, 0U, 1U, srcbuf);

    /* Positive 3: NULL SourceString -> {0,0,NULL} even from dirty destination. */
    put_bytes(inst, dest, dirty, 16);
    CHECK(invoke_hc(&binding, inst, sid, dest, 0, 0, &ret) == 1);
    check_as("null-source", inst, dest, 0U, 0U, 0U);

    /* Positive 4: destination overlaps source tail -> computed from pre-write source. */
    put_bytes(inst, srcbuf, "0123456789\0", 11);
    CHECK(invoke_hc(&binding, inst, sid, srcbuf + 2U, srcbuf, 0, &ret) == 1);
    check_as("overlap-dest-tail", inst, srcbuf + 2U, 10U, 11U, srcbuf);

    /* IRQL 1 (APC) and IRQL 2 (DISPATCH) allowed by WDK max DISPATCH_LEVEL. */
    for (uint32_t irql = 1U; irql <= 2U; ++irql) {
        dctx->current_irql = irql; dctx->irql_depth = 1U; dctx->irql_stack[0] = irql;
        put_bytes(inst, srcbuf, "abcdef\0", 7);
        CHECK(invoke_hc(&binding, inst, sid, dest, srcbuf, 0, &ret) == 1);
        check_as("irql-1-or-2", inst, dest, 6U, 7U, srcbuf);
    }
    dctx->current_irql = 0U; dctx->irql_depth = 0U; dctx->irql_stack[0] = 0U;
    puts("PASS HOST RtlInitAnsiString positive bytes/empty/NULL/overlap/DISPATCH-IRQL cases");

    /* Read-only destination inside PE headers (address 8, non-NULL, READ-only). */
    expect_fail_unchanged("read-only DestinationString (PE header page)",
                          &binding, inst, sid, 8U, srcbuf);
    /* NULL destination */
    expect_fail_unchanged("NULL DestinationString", &binding, inst, sid, 0U, srcbuf);
    /* Unmapped destination and unmapped source */
    expect_fail_unchanged("unmapped DestinationString", &binding, inst, sid,
                          (uint64_t)inst->guest_memory_size + 0x100000ULL, srcbuf);
    expect_fail_unchanged("unmapped SourceString", &binding, inst, sid, dest, 0x100000000ULL);
    expect_fail_unchanged("wrapping SourceString near UINT64_MAX", &binding, inst, sid,
                          dest, UINT64_MAX - 16U);

    /* Shrink a large writable region tail by 128 KiB to create a 64 KiB readable
     * window immediately followed by a 64 KiB unmapped hole (restored below). */
    uint32_t saved_regions = inst->memory_region_count;
    driver_compat_x64_memory_region_t saved_reg_backup[DRIVER_COMPAT_X64_MEMORY_REGION_MAX];
    memcpy(saved_reg_backup, inst->memory_regions, sizeof(saved_reg_backup));
    int rk = -1;
    uint64_t big_src = 0;
    for (uint32_t i = 0; i < saved_regions; ++i) {
        if (!(inst->memory_regions[i].permissions & DRIVER_COMPAT_X64_MEMORY_WRITE)) continue;
        uint64_t rs = inst->memory_regions[i].size;
        if (rs < 0x40000U) continue;
        uint64_t cand = (uint64_t)inst->memory_regions[i].guest_offset + rs - 0x20000ULL - 0x10000ULL;
        if (cand < dest + 256U && cand + 0x10000ULL > dest) continue;
        if (cand < srcbuf + 256U && cand + 0x10000ULL > srcbuf) continue;
        rk = (int)i; big_src = cand; break;
    }
    CHECK(rk >= 0);
    inst->memory_regions[rk].size -= 0x20000U;
    CHECK(driver_compat_x64_guest_range_accessible(inst, big_src, 0x10000U,
              DRIVER_COMPAT_X64_MEMORY_READ) == 1);
    CHECK(driver_compat_x64_guest_range_accessible(inst, big_src + 0x10000ULL, 1U,
              DRIVER_COMPAT_X64_MEMORY_READ) == 0);

    uint8_t *fill = (uint8_t *)malloc(0x10000U);
    CHECK(fill != NULL);
    /* Positive 5: NUL at byte index 65534 -> Length=0xFFFE, MaximumLength=0xFFFF. */
    memset(fill, 'Q', 0x10000U);
    fill[65534] = 0U;
    put_bytes(inst, big_src, fill, 0x10000U);
    CHECK(invoke_hc(&binding, inst, sid, dest, big_src, 0, &ret) == 1);
    check_as("boundary-0xFFFE", inst, dest, 0xFFFEU, 0xFFFFU, big_src);

    /* Positive 6: 2-byte string right at end of readable region before a hole. */
    uint8_t tail_pair[2] = {'Z', 0U};
    put_bytes(inst, big_src + 65534U, tail_pair, 2U);
    CHECK(invoke_hc(&binding, inst, sid, dest, big_src + 65534U, 0, &ret) == 1);
    check_as("tail-nul-before-hole", inst, dest, 1U, 2U, big_src + 65534U);

    /* Negative: NUL at byte index 65535 (Length would be 65535, MaxLength 65536 overflows USHORT). */
    memset(fill, 'Q', 0x10000U);
    fill[65535] = 0U;
    put_bytes(inst, big_src, fill, 0x10000U);
    expect_fail_unchanged("Length=65535 would overflow MaximumLength USHORT",
                          &binding, inst, sid, dest, big_src);

    /* Negative: partial readable tail without NUL before an unmapped hole. */
    memset(fill, 'Z', 0x10000U);
    put_bytes(inst, big_src, fill, 0x10000U);
    expect_fail_unchanged("unterminated SourceString hits unmapped hole after readable prefix",
                          &binding, inst, sid, dest, big_src + 65400U);

    memcpy(inst->memory_regions, saved_reg_backup, sizeof(saved_reg_backup));

    /* IRQL above DISPATCH_LEVEL (>2) rejected with destination untouched, then recovers at IRQL 0. */
    dctx->current_irql = 3U; dctx->irql_depth = 1U; dctx->irql_stack[0] = 3U;
    expect_fail_unchanged("IRQL 3 exceeds WDK DISPATCH_LEVEL max", &binding, inst, sid, dest, srcbuf);
    dctx->current_irql = 0U; dctx->irql_depth = 0U; dctx->irql_stack[0] = 0U;
    put_bytes(inst, srcbuf, "ok\0", 3U);
    CHECK(invoke_hc(&binding, inst, sid, dest, srcbuf, 0, &ret) == 1);
    check_as("post-irql-recovery", inst, dest, 2U, 3U, srcbuf);

    /* MmGetSystemRoutineAddress whitelist is unchanged (does not resolve RtlInitAnsiString). */
    uint8_t wide[64] = {0};
    const char *wname = "RtlInitAnsiString";
    uint32_t wlen = 0; while (wname[wlen]) ++wlen;
    for (uint32_t i = 0; i < wlen; ++i) { wide[i * 2] = (uint8_t)wname[i]; wide[i * 2 + 1] = 0U; }
    uint8_t us[16] = {0};
    w16(us, (uint16_t)(wlen * 2U)); w16(us + 2U, (uint16_t)(wlen * 2U + 2U));
    w64(us + 8U, srcbuf);
    put_bytes(inst, srcbuf, wide, (uint32_t)(wlen * 2U));
    put_bytes(inst, dest + 64U, us, 16U);
    CHECK(invoke_hc(&binding, inst, sid_mgsra, dest + 64U, 0, 0, &ret) == 1 && ret == 0U);
    puts("PASS HOST MmGetSystemRoutineAddress whitelist unchanged for RtlInitAnsiString");

    free(fill); free(gstore); free(bounds); free(inst); free(dctx); free(image);
    return 0;
}
