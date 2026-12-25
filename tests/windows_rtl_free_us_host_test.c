/* HOST model tests for RtlFreeUnicodeString pool-ownership slice.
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

static void w16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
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

    /* Encode end state into rc return for caller inspection:
     * return 1 = clean hostcall completed (rc==0); 0 = guest hostcall rejected fault. */
    if (rc == 0 && end_state != DRIVER_COMPAT_X64_FAULTED) return 1;
    CHECK(end_state == DRIVER_COMPAT_X64_FAULTED &&
          end_fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED);
    return 0;
}

static uint64_t pool_alloc(driver_compat_windows_shim_binding_t *b,
                           driver_compat_x64_instance_t *g, uint32_t sid,
                           uint64_t a1, uint64_t bytes, uint64_t tag) {
    uint64_t p = 0;
    CHECK(invoke_hc(b, g, sid, a1, bytes, tag, &p) == 1);
    CHECK(p != 0U);
    return p;
}

static uint64_t make_us_at(driver_compat_x64_instance_t *g, uint64_t us_addr,
                           uint64_t buf, uint16_t len, uint16_t max_len) {
    uint8_t u[16];
    memset(u, 0, sizeof(u));
    w16(u, len); w16(u + 2, max_len); w64(u + 8, buf);
    CHECK(driver_compat_x64_guest_copy_to(g, us_addr, u, 16) == 0);
    return us_addr;
}

static uint64_t alloc_us_addr(driver_compat_x64_instance_t *g) {
    uint64_t a = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(g, 64U, &a) == 0);
    return a;
}

static int us_is_zero(driver_compat_x64_instance_t *g, uint64_t us_addr) {
    uint8_t b[16];
    CHECK(driver_compat_x64_guest_copy_from(g, us_addr, b, 16) == 0);
    for (int i = 0; i < 16; ++i) if (b[i]) return 0;
    return 1;
}

static int heap_has(driver_compat_x64_instance_t *g, uint64_t addr) {
    for (uint32_t i = 0; i < g->heap_allocation_count; ++i)
        if (g->heap_allocations[i].guest_offset == (uint32_t)addr) return 1;
    return 0;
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

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(&binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    driver_compat_windows_driver_context_t dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx.device_cap_handle = UINT32_MAX;
    dctx.mmio_cap_handle = UINT32_MAX;
    dctx.bar_index = UINT32_MAX;
    dctx.dma_broker_cap_handle = UINT32_MAX;
    dctx.dma_address_bits = 32U;
    CHECK(dctx.abi_version == 31U); /* context ABI unchanged at 31 */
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
    dctx.driver_object = module.entry_context.driver_object;
    g_entry_rip = (uint32_t)module.entry_result.major_function[DRIVER_COMPAT_WINDOWS_MAJOR_CREATE];
    CHECK(g_entry_rip && driver_compat_x64_is_verified_entry(inst, g_entry_rip));

    uint32_t sid_free = 0, sid_a2 = 0, sid_awt = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "RtlFreeUnicodeString", 0, 0, &sid_free) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "ExAllocatePool2", 0, 0, &sid_a2) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "ExAllocatePoolWithTag", 0, 0, &sid_awt) == 0);
    CHECK(sid_free == DRIVER_COMPAT_WINDOWS_SHIM_RTL_FREE_UNICODE_STRING);

    /* Positive 1: ExAllocatePool2 block freed, US cleared, live entry removed. */
    uint64_t p1 = pool_alloc(&binding, inst, sid_a2, 0x40U, 64U, 0x74000000U);
    uint64_t us1 = alloc_us_addr(inst);
    make_us_at(inst, us1, p1, 32U, 64U);
    uint32_t before_count = inst->heap_allocation_count;
    uint64_t ret = 0;
    CHECK(invoke_hc(&binding, inst, sid_free, us1, 0, 0, &ret) == 1 && ret == 0U);
    CHECK(us_is_zero(inst, us1));
    CHECK(inst->heap_allocation_count == before_count - 1U && !heap_has(inst, p1));

    /* Positive 2: tagged pool allocation, garbage Length>MaxLength>size (never read). */
    uint64_t p2 = pool_alloc(&binding, inst, sid_awt, 0U /* NonPagedPool */, 96U, 0x55554444U);
    uint64_t us2 = alloc_us_addr(inst);
    make_us_at(inst, us2, p2, 0xFFFFU, 0xFFF0U);
    CHECK(invoke_hc(&binding, inst, sid_free, us2, 0, 0, &ret) == 1);
    CHECK(us_is_zero(inst, us2) && !heap_has(inst, p2));

    /* Positive 3: Buffer=NULL safe and idempotent on same struct. */
    uint64_t us_null = alloc_us_addr(inst);
    make_us_at(inst, us_null, 0U, 10U, 20U);
    CHECK(invoke_hc(&binding, inst, sid_free, us_null, 0, 0, &ret) == 1);
    CHECK(us_is_zero(inst, us_null));
    CHECK(invoke_hc(&binding, inst, sid_free, us_null, 0, 0, &ret) == 1 && us_is_zero(inst, us_null));
    puts("PASS HOST RtlFreeUnicodeString positive pool2/tagged/garbage-Length/NULL-idempotent cases");

    /* Negatives: every failure leaves pool allocation table and US struct untouched. */
    /* A. Stack and static non-heap Buffer pointers (US struct itself valid writable). */
    uint64_t us_wild = alloc_us_addr(inst);
    uint64_t non_heap_ptrs[3] = {0x2000U /* static image section RVA, not in heap_allocations */,
                                 0xFFFFFFF0ULL, 0x123456ULL};
    for (int i = 0; i < 3; ++i) {
        make_us_at(inst, us_wild, non_heap_ptrs[i], 8U, 16U);
        uint32_t hc_before = inst->heap_allocation_count;
        CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 0);
        CHECK(inst->heap_allocation_count == hc_before && !us_is_zero(inst, us_wild));
    }
    /* Also Buffer pointing into guest stack region (below/above heap or non-base) -> rejected */
    uint64_t stack_ptr_val = (uint64_t)(inst->guest_memory_size - 16U);
    make_us_at(inst, us_wild, stack_ptr_val, 8U, 16U);
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 0);
    CHECK(!us_is_zero(inst, us_wild));

    /* B. Interior pointer (live allocation base + 16) rejected, block stays live. */
    uint64_t pi = pool_alloc(&binding, inst, sid_a2, 0x40U, 64U, 0x74010101U);
    uint32_t hc_pi = inst->heap_allocation_count;
    make_us_at(inst, us_wild, pi + 16U, 8U, 16U);
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 0);
    CHECK(inst->heap_allocation_count == hc_pi && heap_has(inst, pi) && !us_is_zero(inst, us_wild));

    /* C. Double-free via stale pointer copy: second US with same Buffer fails without touching pool/neighbor. */
    uint64_t neighbor = pool_alloc(&binding, inst, sid_a2, 0x40U, 32U, 0x74020202U);
    uint8_t fill = 0xA7;
    for (int k = 0; k < 16; ++k)
        CHECK(driver_compat_x64_guest_copy_to(inst, neighbor + (uint64_t)k, &fill, 1) == 0);
    uint64_t us_b = alloc_us_addr(inst);
    make_us_at(inst, us_b, pi, 16U, 64U); /* pi is still live from B */
    CHECK(invoke_hc(&binding, inst, sid_free, us_b, 0, 0, &ret) == 1 && us_is_zero(inst, us_b));
    uint32_t hc_after1 = inst->heap_allocation_count;
    make_us_at(inst, us_wild, pi, 16U, 64U); /* stale pointer copy */
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 0);
    CHECK(inst->heap_allocation_count == hc_after1 && !us_is_zero(inst, us_wild) &&
          heap_has(inst, neighbor));
    uint8_t chk[16] = {0};
    CHECK(driver_compat_x64_guest_copy_from(inst, neighbor, chk, 16) == 0);
    for (int k = 0; k < 16; ++k) CHECK(chk[k] == 0xA7);
    puts("PASS HOST wild/interior/stale-double-free rejected without pool or neighbor corruption");

    /* D. DeviceObject pointer guard refuses freeing live device object. */
    uint64_t dev_obj = 0;
    uint32_t dc = 0, dt = 0, ch = 0, fl = 0;
    CHECK(driver_compat_windows_shim_device_info(&binding, inst,
              module.entry_context.driver_object, 0U, &dev_obj, &dc, &dt, &ch, &fl) == 0);
    make_us_at(inst, us_wild, dev_obj, 8U, 16U);
    uint32_t hc_before_dev = inst->heap_allocation_count;
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 0);
    CHECK(inst->heap_allocation_count == hc_before_dev && !us_is_zero(inst, us_wild));
    uint64_t dev_check = 0; uint32_t dc2 = 0;
    CHECK(driver_compat_windows_shim_device_info(&binding, inst,
              module.entry_context.driver_object, 0U, &dev_check, &dc2, &dt, &ch, &fl) == 0 &&
          dev_check == dev_obj && dc2 == dc);

    /* E. Non-PASSIVE IRQL rejected before free; US and pool entry unchanged. */
    uint64_t pi2 = pool_alloc(&binding, inst, sid_a2, 0x40U, 48U, 0x74030303U);
    make_us_at(inst, us_wild, pi2, 16U, 48U);
    dctx.current_irql = 2U; dctx.irql_depth = 1U; dctx.irql_stack[0] = 2U;
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 0);
    CHECK(heap_has(inst, pi2) && !us_is_zero(inst, us_wild));
    dctx.current_irql = 0U; dctx.irql_depth = 0U; dctx.irql_stack[0] = 0U;
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 1 && us_is_zero(inst, us_wild) && !heap_has(inst, pi2));

    /* F. Misaligned US struct rejected BEFORE freeing Buffer. */
    uint64_t pi3 = pool_alloc(&binding, inst, sid_a2, 0x40U, 32U, 0x74040404U);
    make_us_at(inst, us_wild, pi3, 8U, 16U);
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild + 1U, 0, 0, &ret) == 0);
    CHECK(heap_has(inst, pi3) && !us_is_zero(inst, us_wild));
    /* G. US struct overlapping Buffer block rejected without freeing block. */
    uint8_t ovl[16] = {0}; w16(ovl, 8); w16(ovl + 2, 16); w64(ovl + 8, pi3);
    CHECK(driver_compat_x64_guest_copy_to(inst, pi3 + 16U, ovl, 16) == 0);
    CHECK(invoke_hc(&binding, inst, sid_free, pi3 + 16U, 0, 0, &ret) == 0);
    CHECK(heap_has(inst, pi3));
    CHECK(invoke_hc(&binding, inst, sid_free, us_wild, 0, 0, &ret) == 1); /* clean up pi3 via valid US */
    CHECK(!heap_has(inst, pi3));

    puts("PASS HOST device-guard/IRQL/misaligned/overlapping-US fail-closed with pool preserved");
    free(gstore); free(bounds); free(inst); free(image);
    return 0;
}
