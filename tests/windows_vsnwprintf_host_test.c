/* HOST model tests for bounded _vsnwprintf slice (approved D1-D7 + %p).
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

static void w64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (8 * i)); }

static int invoke_hc4(driver_compat_windows_shim_binding_t *binding,
                      driver_compat_x64_instance_t *g, uint32_t sid,
                      uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                      uint64_t *ret_out) {
    uint64_t saved_rcx = g->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t saved_rdx = g->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t saved_r8 = g->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t saved_r9 = g->gpr[DRIVER_COMPAT_X64_R9];
    uint64_t saved_rax = g->gpr[DRIVER_COMPAT_X64_RAX];
    uint64_t saved_rip = g->rip;
    uint8_t saved_state = g->state, saved_fault = g->fault;
    uint32_t saved_pending = g->pending_hostcall_id, saved_next = g->pending_hostcall_next_rip;
    uint32_t saved_count = g->hostcall_count, saved_id0 = g->hostcall_ids[0];
    uint64_t saved_profile = g->hostcall_profile_id;

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    g->gpr[DRIVER_COMPAT_X64_R8] = a3;
    g->gpr[DRIVER_COMPAT_X64_R9] = a4;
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
    g->gpr[DRIVER_COMPAT_X64_R9] = saved_r9;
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

static uint32_t g_sid;
static driver_compat_windows_shim_handler_t g_handler;

static int run_fmt(driver_compat_windows_shim_binding_t *b,
                   driver_compat_x64_instance_t *g,
                   uint64_t dst, uint64_t count, uint64_t fmt, uint64_t argl) {
    (void)b;
    uint64_t ret = 0;
    uint64_t saved[4] = {g->gpr[DRIVER_COMPAT_X64_RCX], g->gpr[DRIVER_COMPAT_X64_RDX],
                         g->gpr[DRIVER_COMPAT_X64_R8], g->gpr[DRIVER_COMPAT_X64_R9]};
    g->gpr[DRIVER_COMPAT_X64_RCX] = dst;
    g->gpr[DRIVER_COMPAT_X64_RDX] = count;
    g->gpr[DRIVER_COMPAT_X64_R8] = fmt;
    g->gpr[DRIVER_COMPAT_X64_R9] = argl;
    driver_compat_windows_shim_call_context_t cc = {
        .magic = DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC,
        .driver_context = NULL,
        .operation_context = NULL,
    };
    int hrc = g_handler(g, &ret, &cc);
    g->gpr[DRIVER_COMPAT_X64_RCX] = saved[0];
    g->gpr[DRIVER_COMPAT_X64_RDX] = saved[1];
    g->gpr[DRIVER_COMPAT_X64_R8] = saved[2];
    g->gpr[DRIVER_COMPAT_X64_R9] = saved[3];
    CHECK(hrc == 0);
    CHECK(ret == (uint64_t)(int64_t)(int32_t)ret);
    return (int32_t)ret;
}

static uint64_t alloc_buf(driver_compat_x64_instance_t *g, uint64_t size) {
    uint64_t a = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(g, size, &a) == 0);
    return a;
}

static void put_bytes(driver_compat_x64_instance_t *g, uint64_t addr,
                      const void *src, uint32_t n) {
    if (driver_compat_x64_guest_copy_to(g, addr, src, n) != 0) {
        fprintf(stderr, "put_bytes failed addr=0x%llx n=%u guest_mem_size=0x%x\n",
                (unsigned long long)addr, n, (unsigned)g->guest_memory_size);
        exit(1);
    }
}

static void get_bytes(driver_compat_x64_instance_t *g, uint64_t addr,
                      void *dst, uint32_t n) {
    CHECK(driver_compat_x64_guest_copy_from(g, addr, dst, n) == 0);
}

static uint32_t put_u16z(driver_compat_x64_instance_t *g, uint64_t addr,
                         const uint16_t *u16, uint32_t n) {
    uint8_t bytes[4096];
    CHECK(n * 2U <= sizeof(bytes));
    for (uint32_t i = 0; i < n; ++i) {
        bytes[i * 2U] = (uint8_t)(u16[i] & 0xFFU);
        bytes[i * 2U + 1U] = (uint8_t)(u16[i] >> 8);
    }
    put_bytes(g, addr, bytes, n * 2U);
    return n * 2U;
}

static void put_ascii_z(driver_compat_x64_instance_t *g, uint64_t addr,
                        const char *s) {
    uint16_t u[2048];
    uint32_t n = 0;
    while (s[n]) { u[n] = (uint16_t)(unsigned char)s[n]; ++n; }
    u[n] = 0U;
    put_u16z(g, addr, u, n + 1U);
}

static void read_u16_arr(driver_compat_x64_instance_t *g, uint64_t addr,
                         uint16_t *out, uint32_t n) {
    uint8_t bytes[4096];
    CHECK(n * 2U <= sizeof(bytes));
    get_bytes(g, addr, bytes, n * 2U);
    for (uint32_t i = 0; i < n; ++i)
        out[i] = (uint16_t)(bytes[i * 2U] | ((uint16_t)bytes[i * 2U + 1U] << 8));
}

static void put_slots(driver_compat_x64_instance_t *g, uint64_t slots_addr,
                      const uint64_t *vals, uint32_t count) {
    uint8_t b[8];
    for (uint32_t i = 0; i < count; ++i) {
        w64(b, vals[i]);
        put_bytes(g, slots_addr + (uint64_t)i * 8U, b, 8U);
    }
}

static void fill_sentinel(driver_compat_x64_instance_t *g, uint64_t dst, uint32_t units) {
    uint16_t s[2048];
    CHECK(units <= 2048U);
    for (uint32_t i = 0; i < units; ++i) s[i] = (uint16_t)(0xBE00U + (i & 0xFFU));
    put_u16z(g, dst, s, units);
}

static void check_sentinel(driver_compat_x64_instance_t *g, uint64_t dst,
                           uint32_t units, const char *label) {
    uint16_t got[2048];
    read_u16_arr(g, dst, got, units);
    for (uint32_t i = 0; i < units; ++i) {
        if (got[i] != (uint16_t)(0xBE00U + (i & 0xFFU))) {
            fprintf(stderr, "target modified in %s at unit %u: got 0x%x\n", label, i, got[i]);
            exit(1);
        }
    }
}

static void expect_fit_ascii(driver_compat_windows_shim_binding_t *b,
                             driver_compat_x64_instance_t *g,
                             uint64_t dst, uint64_t fmt, uint64_t argl,
                             const char *expected) {
    fill_sentinel(g, dst, 256U);
    int ret = run_fmt(b, g, dst, 256U, fmt, argl);
    uint32_t elen = (uint32_t)strlen(expected);
    if (ret != (int)elen) {
        fprintf(stderr, "fit ret=%d expected=%u (%s)\n", ret, elen, expected);
        exit(1);
    }
    uint16_t got[256];
    read_u16_arr(g, dst, got, 256U);
    for (uint32_t i = 0; i < elen; ++i) CHECK(got[i] == (uint16_t)(unsigned char)expected[i]);
    CHECK(got[elen] == 0U);
    for (uint32_t i = elen + 1U; i < 256U; ++i) CHECK(got[i] == (uint16_t)(0xBE00U + (i & 0xFFU)));
}

static void expect_neg_unchanged(driver_compat_windows_shim_binding_t *b,
                                 driver_compat_x64_instance_t *g,
                                 uint64_t dst, uint64_t count, uint64_t fmt,
                                 uint64_t argl, const char *label) {
    if (!dst || dst > 0x10000000ULL) fprintf(stderr, "bad dst label=%s dst=0x%llx\n", label, (unsigned long long)dst);
    fill_sentinel(g, dst, 128U);
    int ret = run_fmt(b, g, dst, count, fmt, argl);
    if (ret != -1) {
        fprintf(stderr, "negative %s returned %d, expected -1\n", label, ret);
        exit(1);
    }
    check_sentinel(g, dst, 128U, label);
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
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'V', 's', 'n', 'w', 'H'};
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

    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "_vsnwprintf", 0, 0, &g_sid) == 0);
    CHECK(g_sid == DRIVER_COMPAT_WINDOWS_SHIM_VSNWPRINTF && g_sid == 0x57494E73U);
    for (uint32_t i = 0; i < binding.profile->export_count; ++i) {
        if (binding.profile->exports[i].shim_id == g_sid)
            g_handler = binding.profile->exports[i].handler;
    }
    CHECK(g_handler != NULL);

    uint64_t dst = alloc_buf(inst, 16384U);
    uint64_t fmt = alloc_buf(inst, 16384U);
    uint64_t str = alloc_buf(inst, 16384U);
    uint64_t argl = str + 8192U; /* aligned 8-byte slot array */

    /* 1. Pure literal + %% with NULL argList: no va_list touch. */
    put_ascii_z(inst, fmt, "plain 100%% ok");
    expect_fit_ascii(&binding, inst, dst, fmt, 0U, "plain 100% ok");
    /* One full hostcall dispatch round-trip verifies RAX writeback and clean resume. */
    {
        uint64_t ret = 0;
        put_ascii_z(inst, fmt, "ok");
        CHECK(invoke_hc4(&binding, inst, g_sid, dst, 8U, fmt, 0U, &ret) == 1 && (int32_t)ret == 2);
        uint16_t sm[3]; read_u16_arr(inst, dst, sm, 3U);
        CHECK(sm[0] == 'o' && sm[1] == 'k' && sm[2] == 0U);
    }

    /* 2. Wide strings %s/%ls, BMP non-ASCII, %c low 16 bits. */
    {
        put_ascii_z(inst, fmt, "%s|%ls|%c");
        uint16_t ws1[] = {'A', 0x4E2DU, 0x6587U, 0U};
        uint16_t ws2[] = {0x6D4BU, '!', 0U};
        uint16_t exp[] = {'A', 0x4E2DU, 0x6587U, '|', 0x6D4BU, '!', '|', 0x4E2DU, 0U};
        put_u16z(inst, str, ws1, 4U);
        put_u16z(inst, str + 64U, ws2, 3U);
        uint64_t slots[] = {str, str + 64U, 0xDEADBEEF00004E2DULL};
        put_slots(inst, argl, slots, 3U);
        fill_sentinel(inst, dst, 256U);
        CHECK(run_fmt(&binding, inst, dst, 256U, fmt, argl) == 8);
        uint16_t got[16];
        read_u16_arr(inst, dst, got, 9U);
        CHECK(memcmp(got, exp, sizeof(exp)) == 0);
    }
    puts("PASS HOST _vsnwprintf literal/%%/va_list-null/wide-string/%c positives");

    /* 3. Integer 32-bit masking (LLP64 bare + l) and 64-bit ll / I64. */
    {
        put_ascii_z(inst, fmt, "%d %i %u %x %X %ld %lu");
        uint64_t slots[] = {0xDEADBEEF0000002AULL, 0xDEADBEEF80000000ULL,
                            0x12345678FFFFFFFFULL, 0xFFFFFFFFULL, 0xFFULL,
                            0xFFFFFFFF80000000ULL, 0x12345678FFFFFFFFULL};
        put_slots(inst, argl, slots, 7U);
        expect_fit_ascii(&binding, inst, dst, fmt, argl,
                         "42 -2147483648 4294967295 ffffffff FF -2147483648 4294967295");

        put_ascii_z(inst, fmt, "%llx %I64d %I64u %I64X");
        uint64_t s64[] = {0x1122334455667788ULL, 0x8000000000000000ULL,
                          0xFFFFFFFFFFFFFFFFULL, 0xABCDEF0123456789ULL};
        put_slots(inst, argl, s64, 4U);
        expect_fit_ascii(&binding, inst, dst, fmt, argl,
                         "1122334455667788 -9223372036854775808 18446744073709551615 ABCDEF0123456789");
    }
    puts("PASS HOST _vsnwprintf LLP64 32-bit mask and ll/I64 64-bit integers");

    /* 4. %p exact 16-digit uppercase zero-padded hex without 0x. */
    {
        put_ascii_z(inst, fmt, "%p %p %p");
        uint64_t sp[] = {0U, 0xABCDEFULL, 0xFFFFFFFFFFFFFFFFULL};
        put_slots(inst, argl, sp, 3U);
        expect_fit_ascii(&binding, inst, dst, fmt, argl,
                         "0000000000000000 0000000000ABCDEF FFFFFFFFFFFFFFFF");
    }

    /* 5. Flags - / 0 and width <= 64 on ints and strings. */
    {
        put_ascii_z(inst, fmt, "%05d|%-5d|%8d|%8s|%-6s|%64d");
        put_ascii_z(inst, str, "abc"); /* narrow helper writes u16 too */
        uint64_t sw[] = {0x1122U, 'a', 'b', 'c', 0U};
        (void)sw;
        uint16_t wabc[] = {'a', 'b', 'c', 0U};
        put_u16z(inst, str, wabc, 4U);
        uint64_t sv[] = {(uint64_t)(int64_t)-12, 12U, 123U, str, str, 1U};
        put_slots(inst, argl, sv, 6U);
        fill_sentinel(inst, dst, 256U);
        /* compute expected with host snprintf for independent oracle */
        char exp[256];
        snprintf(exp, sizeof(exp), "%05d|%-5d|%8d|%8s|%-6s|%64d", -12, 12, 123, "abc", "abc", 1);
        int elen = (int)strlen(exp);
        CHECK(run_fmt(&binding, inst, dst, 256U, fmt, argl) == elen);
        uint16_t got[128];
        read_u16_arr(inst, dst, got, (uint32_t)elen + 1U);
        for (int i = 0; i < elen; ++i) CHECK(got[i] == (uint16_t)(unsigned char)exp[i]);
        CHECK(got[elen] == 0U);
    }

    /* 6. Truncation: Count=L vs L+1 vs L+5, mid-%s and mid-pad truncation. */
    {
        put_ascii_z(inst, fmt, "abcdefghij");
        fill_sentinel(inst, dst, 256U);
        CHECK(run_fmt(&binding, inst, dst, 11U, fmt, 0U) == 10);
        uint16_t b11[12]; read_u16_arr(inst, dst, b11, 12U);
        for (int i = 0; i < 10; ++i) CHECK(b11[i] == (uint16_t)"abcdefghij"[i]);
        CHECK(b11[10] == 0U && b11[11] == 0xBE00U + 11U);

        fill_sentinel(inst, dst, 256U);
        CHECK(run_fmt(&binding, inst, dst, 10U, fmt, 0U) == -1);
        uint16_t b10[12]; read_u16_arr(inst, dst, b10, 12U);
        for (int i = 0; i < 10; ++i) CHECK(b10[i] == (uint16_t)"abcdefghij"[i]);
        CHECK(b10[10] == (uint16_t)(0xBE00U + 10U)); /* no NUL written on Count=L truncation */

        put_ascii_z(inst, fmt, "%s");
        uint16_t longstr[260];
        for (int i = 0; i < 255; ++i) longstr[i] = (uint16_t)('A' + (i % 26));
        longstr[255] = 0U;
        put_u16z(inst, str, longstr, 256U);
        uint64_t ss[] = {str};
        put_slots(inst, argl, ss, 1U);
        fill_sentinel(inst, dst, 256U);
        CHECK(run_fmt(&binding, inst, dst, 5U, fmt, argl) == -1);
        uint16_t b5[7]; read_u16_arr(inst, dst, b5, 7U);
        for (int i = 0; i < 5; ++i) CHECK(b5[i] == 'A' + i);
        CHECK(b5[5] == (uint16_t)(0xBE00U + 5U));

        put_ascii_z(inst, fmt, "%20d");
        uint64_t one[] = {1U}; put_slots(inst, argl, one, 1U);
        fill_sentinel(inst, dst, 256U);
        CHECK(run_fmt(&binding, inst, dst, 7U, fmt, argl) == -1);
        uint16_t b7[8]; read_u16_arr(inst, dst, b7, 8U);
        for (int i = 0; i < 7; ++i) CHECK(b7[i] == ' '); /* first 7 of 19 spaces */
        CHECK(b7[7] == (uint16_t)(0xBE00U + 7U));
    }
    puts("PASS HOST _vsnwprintf %p, flags/width and Count truncation/NUL boundaries");

    /* 7. String arg length boundary: 255 content + NUL at unit 255 OK; NUL at 256 rejected. */
    {
        put_ascii_z(inst, fmt, "%s");
        uint16_t s255[257];
        for (int i = 0; i < 255; ++i) s255[i] = (uint16_t)('x');
        s255[255] = 0U; s255[256] = 0U;
        put_u16z(inst, str, s255, 257U);
        uint64_t ss[] = {str}; put_slots(inst, argl, ss, 1U);
        fill_sentinel(inst, dst, 512U);
        CHECK(run_fmt(&binding, inst, dst, 300U, fmt, argl) == 255);
        s255[255] = 'y'; s255[256] = 0U;
        put_u16z(inst, str, s255, 257U);
        expect_neg_unchanged(&binding, inst, dst, 300U, fmt, argl, "string arg NUL at index 256 (256 content units)");
    }

    /* 8. Arg slot budget: 16 slots OK, 17th slot fails atomically. */
    {
        uint16_t f16[64];
        for (int i = 0; i < 16; ++i) { f16[i * 3] = '%'; f16[i * 3 + 1] = 'd'; f16[i * 3 + 2] = ' '; }
        f16[48] = 0U;
        put_u16z(inst, fmt, f16, 49U);
        uint64_t s16[16]; for (int i = 0; i < 16; ++i) s16[i] = (uint64_t)(i + 1);
        put_slots(inst, argl, s16, 16U);
        char exp16[128] = {0};
        uint32_t q = 0;
        for (int i = 1; i <= 16; ++i) q += (uint32_t)sprintf(exp16 + q, "%d ", i);
        expect_fit_ascii(&binding, inst, dst, fmt, argl, exp16);
        uint16_t f17[64];
        for (int i = 0; i < 17; ++i) { f17[i * 3] = '%'; f17[i * 3 + 1] = 'd'; f17[i * 3 + 2] = (i < 16) ? ' ' : 0; }
        put_u16z(inst, fmt, f17, 50U);
        expect_neg_unchanged(&binding, inst, dst, 128U, fmt, argl, "17th argument slot exceeds 16-slot budget");
    }

    /* 9. Format scan budget on long flag syntax (no output growth before failure). */
    {
        uint16_t ff[1100];
        ff[0] = '%';
        for (int i = 1; i < 1023; ++i) ff[i] = '0';
        ff[1023] = 'd'; ff[1024] = 0U; /* 1024 non-NUL units, NUL at index 1024 */
        put_u16z(inst, fmt, ff, 1025U);
        uint64_t one[] = {7U}; put_slots(inst, argl, one, 1U);
        expect_fit_ascii(&binding, inst, dst, fmt, argl, "7");
        ff[1023] = '0'; ff[1024] = 'd'; ff[1025] = 0U; /* 'd' at 1024 -> 1025th unit fails budget */
        put_u16z(inst, fmt, ff, 1026U);
        expect_neg_unchanged(&binding, inst, dst, 64U, fmt, argl, "format exceeds 1024 non-NUL unit budget");
        (void)ff;
    }

    /* 10. Count boundaries: 0, negative size_t bit patterns, >1024, NULL String/Format. */
    put_ascii_z(inst, fmt, "abc");
    expect_neg_unchanged(&binding, inst, dst, 0U, fmt, 0U, "Count==0");
    CHECK(run_fmt(&binding, inst, 0U, 0U, fmt, 0U) == -1);
    expect_neg_unchanged(&binding, inst, dst, 0U, 0x100000000ULL, 0U, "Count==0 does not read unreadable Format");
    expect_neg_unchanged(&binding, inst, dst, 1025U, fmt, 0U, "Count=1025 above MAX_CCH");
    expect_neg_unchanged(&binding, inst, dst, UINT64_MAX, fmt, 0U, "Count=(size_t)-1");
    expect_neg_unchanged(&binding, inst, dst, (uint64_t)-100LL, fmt, 0U, "Count=(size_t)-100");
    CHECK(run_fmt(&binding, inst, 0U, 32U, fmt, 0U) == -1);
    expect_neg_unchanged(&binding, inst, dst, 32U, 0U, 0U, "Format=NULL");
    expect_neg_unchanged(&binding, inst, dst, 32U, 0x100000000ULL, 0U, "Format unreadable");
    CHECK(run_fmt(&binding, inst, dst, 1024U, fmt, 0U) == 3);
    puts("PASS HOST _vsnwprintf string-length/arg-slot/format-unit/Count bounds");

    /* 11. Unreadable string args, NULL string args, argList errors. */
    {
        put_ascii_z(inst, fmt, "%s");
        uint64_t zslot[] = {0U}; put_slots(inst, argl, zslot, 1U);
        expect_neg_unchanged(&binding, inst, dst, 32U, fmt, argl, "NULL %s string arg");
        zslot[0] = 0x100000000ULL; put_slots(inst, argl, zslot, 1U);
        expect_neg_unchanged(&binding, inst, dst, 32U, fmt, argl, "unreadable %s string arg");
        put_ascii_z(inst, fmt, "%d");
        expect_neg_unchanged(&binding, inst, dst, 32U, fmt, 0U, "argList=NULL with %d");
        expect_neg_unchanged(&binding, inst, dst, 32U, fmt, 0x100000000ULL, "argList unmapped");
        put_ascii_z(inst, fmt, "%%"); /* %% consumes no slot even with bad argList */
        CHECK(run_fmt(&binding, inst, dst, 32U, fmt, 0x100000000ULL) == 1);
    }

    /* 12. Unsupported/bad formats loop -> -1 and target unchanged. */
    {
        static const char *bad[] = {
            "%q", "%f", "%e", "%g", "%n", "%Z", "%wZ", "%S", "%C", "%lc", "%lp",
            "%lls", "%*d", "%.*s", "%5.*s", "%+d", "% d", "%#x", "%hd", "%I32d",
            "%I6d", "%zd", "%5%", "%", "abc%", "%l", "abc%l", "%ll", "abc%ll",
            "%65d", "%999999999999999999999999d", "%03.2d", "%w", "%llc"
        };
        uint64_t dummy[] = {1, 2, 3, 4}; put_slots(inst, argl, dummy, 4U);
        for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
            put_ascii_z(inst, fmt, bad[i]);
            expect_neg_unchanged(&binding, inst, dst, 64U, fmt, argl, bad[i]);
        }
        puts("PASS HOST _vsnwprintf 34 unsupported/unknown/malformed format cases all return -1 atomically");
    }

    /* 13. Create a readable+writable tail adjacent to a 64 KiB unmapped hole by shrinking a region. */
    {
        uint32_t saved_regions = inst->memory_region_count;
        driver_compat_x64_memory_region_t saved_reg_backup[DRIVER_COMPAT_X64_MEMORY_REGION_MAX];
        memcpy(saved_reg_backup, inst->memory_regions, sizeof(saved_reg_backup));
        int rk = -1; uint64_t edge = 0;
        for (uint32_t i = 0; i < saved_regions; ++i) {
            if (!(inst->memory_regions[i].permissions & DRIVER_COMPAT_X64_MEMORY_WRITE)) continue;
            uint64_t rs = inst->memory_regions[i].size;
            if (rs < 0x40000U) continue;
            uint64_t cand = (uint64_t)inst->memory_regions[i].guest_offset + rs - 0x10000ULL - 0x1000ULL;
            if (cand < dst + 16384U && cand + 0x1000ULL > dst) continue;
            if (cand < fmt + 16384U && cand + 0x1000ULL > fmt) continue;
            if (cand < str + 16384U && cand + 0x1000ULL > str) continue;
            rk = (int)i; edge = cand; break;
        }
        CHECK(rk >= 0);
        inst->memory_regions[rk].size -= 0x10000U;
        CHECK(driver_compat_x64_guest_range_accessible(inst, edge, 0x1000U, DRIVER_COMPAT_X64_MEMORY_WRITE) == 1);
        CHECK(driver_compat_x64_guest_range_accessible(inst, edge + 0x1000U, 1U, DRIVER_COMPAT_X64_MEMORY_READ) == 0);
        /* readable block is [edge, edge+0x1000), hole starts at edge+0x1000 */
        uint64_t hole = edge + 0x1000U;

        /* Short result fitting before hole succeeds even when Count*2 extends past hole. */
        put_ascii_z(inst, fmt, "hi");
        CHECK(run_fmt(&binding, inst, hole - 6U, 10U, fmt, 0U) == 2);
        uint16_t tiny[3]; read_u16_arr(inst, hole - 6U, tiny, 3U);
        CHECK(tiny[0] == 'h' && tiny[1] == 'i' && tiny[2] == 0U);

        /* Result needs 12 bytes (5 chars + NUL) starting at hole-6 -> straddles hole -> -1 and prefix unchanged. */
        put_ascii_z(inst, fmt, "hello");
        uint8_t pre[6]; memcpy(pre, "XXXXXX", 6U); put_bytes(inst, hole - 6U, "XXXXXX", 6U);
        CHECK(run_fmt(&binding, inst, hole - 6U, 10U, fmt, 0U) == -1);
        uint8_t post[6]; get_bytes(inst, hole - 6U, post, 6U);
        CHECK(memcmp(pre, post, 6U) == 0);
        CHECK(run_fmt(&binding, inst, hole - 6U, 8U, fmt, 0U) == -1);
        get_bytes(inst, hole - 6U, post, 6U);
        CHECK(memcmp(pre, post, 6U) == 0);

        /* Unterminated source right before hole fails atomically. */
        uint16_t tailu[4] = {'a', 'b', 'c', 0U};
        tailu[2] = 'c'; tailu[3] = 'c';
        put_u16z(inst, hole - 6U, tailu, 3U); /* 'a','b','c' no NUL in last 6 bytes */
        put_ascii_z(inst, fmt, "%s");
        uint64_t ts[] = {hole - 6U}; put_slots(inst, argl, ts, 1U);
        expect_neg_unchanged(&binding, inst, dst, 32U, fmt, argl, "%s without NUL before unmapped hole");

        /* Format missing NUL before hole fails atomically. */
        uint16_t nonul[4] = {'a', 'b', 'c', 'd'};
        put_u16z(inst, hole - 8U, nonul, 4U);
        expect_neg_unchanged(&binding, inst, dst, 32U, hole - 8U, 0U, "Format without NUL before hole");

        /* Partial conversion "%l" at end of readable region then hole. */
        uint16_t pct_l[2] = {'%', 'l'};
        put_u16z(inst, hole - 4U, pct_l, 2U);
        expect_neg_unchanged(&binding, inst, dst, 32U, hole - 4U, 0U, "incomplete %l at hole boundary");

        /* argList last 8-byte slot readable, next slot in hole: first arg read, second fails -> atomic. */
        uint64_t slot42 = 42U; uint8_t b8[8]; w64(b8, slot42);
        put_bytes(inst, hole - 8U, b8, 8U);
        put_ascii_z(inst, fmt, "%d %d");
        expect_neg_unchanged(&binding, inst, dst, 32U, fmt, hole - 8U, "argList second slot in unmapped hole");

        memcpy(inst->memory_regions, saved_reg_backup, sizeof(saved_reg_backup));
    }
    puts("PASS HOST _vsnwprintf hole-boundary argList/Format/%s and partial target writability atomicity");

    /* MmGetSystemRoutineAddress whitelist remains unchanged for _vsnwprintf. */
    {
        uint32_t sid_mgsra = 0; uint64_t ret = 0;
        CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "MmGetSystemRoutineAddress", 0, 0, &sid_mgsra) == 0);
        uint8_t wide[32] = {0}; const char *nm = "_vsnwprintf"; uint32_t nl = 0;
        while (nm[nl]) ++nl;
        for (uint32_t i = 0; i < nl; ++i) { wide[i * 2] = (uint8_t)nm[i]; wide[i * 2 + 1] = 0U; }
        uint8_t us[16] = {0};
        us[0] = (uint8_t)(nl * 2U); us[2] = (uint8_t)(nl * 2U + 2U);
        w64(us + 8U, str);
        put_bytes(inst, str, wide, nl * 2U);
        put_bytes(inst, dst + 512U, us, 16U);
        CHECK(invoke_hc4(&binding, inst, sid_mgsra, dst + 512U, 0U, 0U, 0U, &ret) == 1 && ret == 0U);
    }

    free(gstore); free(bounds); free(inst); free(dctx); free(image);
    puts("ALL HOST _vsnwprintf model checks passed (not OS runtime evidence)");
    return 0;
}
