/* HOST model tests for IoQueueWorkItemEx / ExQueueWorkItem (ABI 32 unchanged).
 * Not OS runtime evidence. Never runs a .sys on the Windows host kernel. */

#include <stddef.h>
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

static void w64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (i * 8)); }
static uint64_t r64(const uint8_t *b) {
    uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= (uint64_t)b[i] << (i * 8); return v;
}

static int call_shim(driver_compat_windows_shim_handler_t fn,
                     driver_compat_windows_driver_context_t *dctx,
                     driver_compat_x64_instance_t *g,
                     uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                     uint64_t *ret_out) {
    uint64_t saved_rcx = g->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t saved_rdx = g->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t saved_r8 = g->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t saved_r9 = g->gpr[DRIVER_COMPAT_X64_R9];
    uint8_t saved_state = g->state, saved_fault = g->fault;

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    g->gpr[DRIVER_COMPAT_X64_R8] = a3;
    g->gpr[DRIVER_COMPAT_X64_R9] = a4;
    g->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    g->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    uint64_t ret = 0;
    driver_compat_windows_shim_call_context_t cc = {
        .magic = DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC,
        .driver_context = dctx,
        .operation_context = NULL,
    };
    int hrc = fn(g, &ret, &cc);

    g->gpr[DRIVER_COMPAT_X64_RCX] = saved_rcx;
    g->gpr[DRIVER_COMPAT_X64_RDX] = saved_rdx;
    g->gpr[DRIVER_COMPAT_X64_R8] = saved_r8;
    g->gpr[DRIVER_COMPAT_X64_R9] = saved_r9;
    g->state = saved_state;
    g->fault = saved_fault;
    *ret_out = ret;
    return hrc;
}

static int heap_has(driver_compat_x64_instance_t *g, uint64_t addr) {
    for (uint32_t i = 0; i < g->heap_allocation_count; ++i)
        if (g->heap_allocations[i].guest_offset == (uint32_t)addr) return 1;
    return 0;
}

static uint64_t alloc_pool(driver_compat_x64_instance_t *g, uint64_t size) {
    uint8_t saved_state = g->state;
    uint64_t p = 0;
    g->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    CHECK(driver_compat_x64_guest_heap_alloc_tagged(g, size, 0x51575350U, &p) == 0);
    g->state = saved_state;
    CHECK(p != 0U);
    return p;
}

static void free_pool(driver_compat_x64_instance_t *g, uint64_t p) {
    uint8_t saved_state = g->state;
    g->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    CHECK(driver_compat_x64_guest_heap_free(g, p) == 0);
    g->state = saved_state;
}

static uint64_t read_guest_u64(driver_compat_x64_instance_t *g, uint64_t addr) {
    uint8_t b[8];
    CHECK(driver_compat_x64_guest_copy_from(g, addr, b, 8) == 0);
    return r64(b);
}

static void write_guest_u64(driver_compat_x64_instance_t *g, uint64_t addr, uint64_t v) {
    uint8_t b[8]; w64(b, v);
    CHECK(driver_compat_x64_guest_copy_to(g, addr, b, 8) == 0);
}

static void init_wqi(driver_compat_x64_instance_t *g, uint64_t wqi,
                     uint64_t routine, uint64_t param) {
    uint8_t b[32] = {0};
    w64(b + 16U, routine);
    w64(b + 24U, param);
    CHECK(driver_compat_x64_guest_copy_to(g, wqi, b, 32) == 0);
}

static int find_slot(const driver_compat_windows_driver_context_t *dctx, uint64_t handle) {
    for (uint32_t i = 0; i < dctx->work_item_count; ++i)
        if (dctx->work_items[i].handle == handle) return (int)i;
    return -1;
}

static int step_guest_until_done(driver_compat_windows_module_t *module) {
    for (uint32_t i = 0; i < 500000U; ++i) {
        driver_compat_windows_module_step_result_t st =
            driver_compat_windows_module_step(module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) return st;
    }
    return -999;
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
    driver_compat_windows_module_t *module =
        (driver_compat_windows_module_t *)calloc(1, sizeof(*module));
    driver_compat_windows_driver_context_t *dctx =
        (driver_compat_windows_driver_context_t *)calloc(1, sizeof(*dctx));
    driver_compat_windows_driver_context_t *backup =
        (driver_compat_windows_driver_context_t *)calloc(1, sizeof(*backup));
    CHECK(gstore && bounds && inst && module && dctx && backup);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(&binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    dctx->abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx->device_cap_handle = UINT32_MAX; dctx->mmio_cap_handle = UINT32_MAX;
    dctx->bar_index = UINT32_MAX; dctx->dma_broker_cap_handle = UINT32_MAX;
    dctx->dma_address_bits = 32U;
    CHECK(dctx->abi_version == 32U && DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION == 32U);
    CHECK(sizeof(driver_compat_windows_work_item_entry_t) == 56U &&
          offsetof(driver_compat_windows_work_item_entry_t, kind) == 52U);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, dctx) == 0);
    CHECK(driver_compat_windows_module_load(module, &binding, inst, gstore, cap,
              bounds, bcap, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'E', 'x', 'W', 'I', 'H', 's'};
    CHECK(driver_compat_windows_module_start(module, svc, 10U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    dctx->driver_object = module->entry_context.driver_object;
    for (uint32_t i = 0; i < 1000000U; ++i) {
        driver_compat_windows_module_step_result_t st = driver_compat_windows_module_step(module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module->state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);

    uint32_t s_qex = 0, s_exq = 0, s_alloc = 0, s_free = 0, s_init = 0, s_uninit = 0, s_q = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoQueueWorkItemEx", 0, 0, &s_qex) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "ExQueueWorkItem", 0, 0, &s_exq) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoAllocateWorkItem", 0, 0, &s_alloc) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoFreeWorkItem", 0, 0, &s_free) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoInitializeWorkItem", 0, 0, &s_init) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoUninitializeWorkItem", 0, 0, &s_uninit) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoQueueWorkItem", 0, 0, &s_q) == 0);
    CHECK(s_qex == 0x57494E7AU && s_exq == 0x57494E7BU);

    driver_compat_windows_shim_handler_t h_qex = NULL, h_exq = NULL, h_alloc = NULL, h_free = NULL;
    driver_compat_windows_shim_handler_t h_init = NULL, h_uninit = NULL, h_q = NULL;
    for (uint32_t i = 0; i < binding.profile->export_count; ++i) {
        uint32_t id = binding.profile->exports[i].shim_id;
        if (id == s_qex) h_qex = binding.profile->exports[i].handler;
        if (id == s_exq) h_exq = binding.profile->exports[i].handler;
        if (id == s_alloc) h_alloc = binding.profile->exports[i].handler;
        if (id == s_free) h_free = binding.profile->exports[i].handler;
        if (id == s_init) h_init = binding.profile->exports[i].handler;
        if (id == s_uninit) h_uninit = binding.profile->exports[i].handler;
        if (id == s_q) h_q = binding.profile->exports[i].handler;
    }
    CHECK(h_qex && h_exq && h_alloc && h_free && h_init && h_uninit && h_q);

    uint64_t dev_obj = 0; uint32_t dc = 0, dt = 0, ch = 0, fl = 0;
    CHECK(driver_compat_windows_shim_device_info(&binding, inst,
              module->entry_context.driver_object, 0U, &dev_obj, &dc, &dt, &ch, &fl) == 0);

    CHECK(dctx->work_item_count == 2U);
    CHECK(dctx->work_items[0].kind == 0x100U && dctx->work_items[0].queued == 1U);
    CHECK(dctx->work_items[1].kind == 1U && dctx->work_items[1].queued == 0U);
    uint64_t pool_h = dctx->work_items[0].handle;
    uint64_t ext_h = dctx->work_items[1].handle;
    uint64_t cb_io_ex_off = dctx->work_items[0].callback;
    uint64_t ext_base = read_guest_u64(inst, dev_obj + 0x40U);
    uint64_t cb_ex_wqi_off = read_guest_u64(inst, ext_base + 208U);
    uint64_t cb_sf_wqi_off = read_guest_u64(inst, ext_base + 216U);
    CHECK(cb_io_ex_off && cb_ex_wqi_off && cb_sf_wqi_off &&
          cb_io_ex_off == dctx->work_items[0].callback);

    dctx->abi_version = 31U;
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == -1);
    dctx->abi_version = 32U;

    /* 1. Real 3-arg IoQueueWorkItemEx callback (RCX=IoObject, RDX=Context, R8=handle) + later IoFree. */
    {
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.kind == 0x100U);
        CHECK(driver_compat_windows_module_invoke_work_item(module, item.callback,
                  item.device_object, item.context_arg, item.handle, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
        CHECK(inst->gpr[DRIVER_COMPAT_X64_RCX] == dev_obj &&
              inst->gpr[DRIVER_COMPAT_X64_RDX] == 0x0B0B0B0B0B0B0B0BULL &&
              inst->gpr[DRIVER_COMPAT_X64_R8] == pool_h && dctx->current_irql == 0U);
        CHECK(step_guest_until_done(module) == DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, pool_h) == 0);
        CHECK(dctx->work_items[0].kind == 0x100U && dctx->work_items[0].running == 0U);
        uint64_t ret = 0;
        CHECK(call_shim(h_free, dctx, inst, pool_h, 0, 0, 0, &ret) == 0 && !heap_has(inst, pool_h));
        CHECK(dctx->work_item_count == 1U);

        /* Embedded item queued via Ex: kind 0x101, after complete uninit works via origin 1. */
        CHECK(call_shim(h_qex, dctx, inst, ext_h, cb_io_ex_off, 1U, 0x2222U, &ret) == 0);
        CHECK(dctx->work_items[0].kind == 0x101U); /* slot 0 now ext_h after removal */
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.kind == 0x101U);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, ext_h) == 0);
        CHECK(dctx->work_items[0].kind == 0x101U && dctx->work_items[0].queued == 0U);
        CHECK(call_shim(h_uninit, dctx, inst, ext_h, 0, 0, 0, &ret) == 0);
        CHECK(dctx->work_item_count == 0U);
        puts("PASS HOST IoQueueWorkItemEx 3-arg registers (RCX/rdx/R8) and origin-preserved free/uninit");
    }

    /* 2. Real 1-arg ExQueueWorkItem callback (RCX=Parameter), Critical(0) and Delayed(1), auto-remove kind 2. */
    for (uint32_t qt = 0; qt <= 1U; ++qt) {
        uint64_t wqi = alloc_pool(inst, 64U);
        uint64_t tok = 0x5566778899AABBCCULL + qt;
        init_wqi(inst, wqi, cb_ex_wqi_off, tok);
        uint64_t ret = 0;
        CHECK(call_shim(h_exq, dctx, inst, wqi, qt, 0, 0, &ret) == 0);
        CHECK(dctx->work_item_count == 1U && dctx->work_items[0].kind == 2U &&
              dctx->work_items[0].device_object == 0U &&
              dctx->work_items[0].context_arg == tok);
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1);
        CHECK(driver_compat_windows_module_invoke_work_item(module, item.callback,
                  item.context_arg, 0U, 0U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
        CHECK(inst->gpr[DRIVER_COMPAT_X64_RCX] == tok && dctx->current_irql == 0U);
        CHECK(step_guest_until_done(module) == DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, wqi) == 0);
        CHECK(dctx->work_item_count == 0U && heap_has(inst, wqi)); /* host entry removed, caller pool kept */
        free_pool(inst, wqi);
        CHECK(!heap_has(inst, wqi));
    }
    /* NULL Parameter (0) allowed. */
    {
        uint64_t wqi = alloc_pool(inst, 64U);
        init_wqi(inst, wqi, cb_ex_wqi_off, 0U);
        uint64_t ret = 0;
        CHECK(call_shim(h_exq, dctx, inst, wqi, 1U, 0, 0, &ret) == 0);
        CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == 1);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &(driver_compat_windows_work_item_entry_t){0}) == 1);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, wqi) == 0);
        free_pool(inst, wqi);
        puts("PASS HOST ExQueueWorkItem 1-arg RCX=Parameter (incl. 64-bit & NULL), QueueType 0/1 and auto-remove");
    }

    /* 3. Real guest self-free pool WQI callback (calls ExFreePool inside callback). */
    {
        uint64_t wqi = alloc_pool(inst, 64U);
        init_wqi(inst, wqi, cb_sf_wqi_off, wqi);
        uint64_t ret = 0;
        CHECK(call_shim(h_exq, dctx, inst, wqi, 1U, 0, 0, &ret) == 0);
        uint32_t cnt_before = dctx->work_item_count;
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1);
        CHECK(driver_compat_windows_module_invoke_work_item(module, item.callback,
                  item.context_arg, 0U, 0U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
        CHECK(step_guest_until_done(module) == DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE);
        CHECK(!heap_has(inst, wqi)); /* guest callback freed pool storage via ExFreePool */
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, wqi) == 0);
        CHECK(dctx->work_item_count == cnt_before - 1U);
        puts("PASS HOST real guest Ex WQI callback self-frees pool storage + runner auto-removes table entry");
    }

    /* 4. QueueType, bad callbacks and all cross-family mixing rejected. */
    {
        uint64_t pw = 0; { uint64_t ret = 0; CHECK(call_shim(h_alloc, dctx, inst, dev_obj, 0, 0, 0, &ret) == 0); pw = ret; }
        uint64_t raw = alloc_pool(inst, 256U);
        uint64_t ew = raw + 32U; /* embedded storage interior offset 32 */
        uint64_t ret = 0;
        CHECK(call_shim(h_init, dctx, inst, dev_obj, ew, 0, 0, &ret) == 0);
        uint32_t cnt0 = dctx->work_item_count;
        uint64_t bad_qt_io[] = {0U, 2U, 3U, 32U};
        for (uint32_t i = 0; i < 4U; ++i)
            CHECK(call_shim(h_qex, dctx, inst, pw, cb_io_ex_off, bad_qt_io[i], 0, &ret) != 0);
        uint64_t bad_qt_ex[] = {2U, 3U, 7U, 32U};
        for (uint32_t i = 0; i < 4U; ++i) {
            init_wqi(inst, raw + 128U, cb_ex_wqi_off, 1U);
            CHECK(call_shim(h_exq, dctx, inst, raw + 128U, bad_qt_ex[i], 0, 0, &ret) != 0);
        }
        CHECK(dctx->work_item_count == cnt0);

        uint64_t bad_r[] = {0U, 1U, 0x100000000ULL, (uint64_t)inst->hostcall_thunk_start};
        for (uint32_t i = 0; i < 4U; ++i) {
            CHECK(call_shim(h_qex, dctx, inst, pw, bad_r[i], 1U, 0, &ret) != 0);
            init_wqi(inst, raw + 128U, bad_r[i], 1U);
            CHECK(call_shim(h_exq, dctx, inst, raw + 128U, 1U, 0, 0, &ret) != 0);
        }
        CHECK(dctx->work_item_count == cnt0);

        /* Cross-family: IoQueue / IoQueueEx on kind 2 WQI. */
        init_wqi(inst, raw + 128U, cb_ex_wqi_off, 0U);
        CHECK(call_shim(h_exq, dctx, inst, raw + 128U, 1U, 0, 0, &ret) == 0);
        CHECK(call_shim(h_q, dctx, inst, raw + 128U, cb_io_ex_off, 1U, 0, &ret) != 0);
        CHECK(call_shim(h_qex, dctx, inst, raw + 128U, cb_io_ex_off, 1U, 0, &ret) != 0);
        /* Cross-family: ExQueue on kind 0 / kind 1 with valid fields planted. */
        write_guest_u64(inst, pw + 16U, cb_ex_wqi_off);
        write_guest_u64(inst, pw + 24U, 0x1234U);
        write_guest_u64(inst, ew + 16U, cb_ex_wqi_off);
        write_guest_u64(inst, ew + 24U, 0x5678U);
        CHECK(call_shim(h_exq, dctx, inst, pw, 1U, 0, 0, &ret) != 0);
        CHECK(call_shim(h_exq, dctx, inst, ew, 1U, 0, 0, &ret) != 0);
        /* IoUninitialize on kind 2 WQI and IoFree on kind 2 WQI rejected. */
        CHECK(call_shim(h_free, dctx, inst, raw + 128U, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_uninit, dctx, inst, raw + 128U, 0, 0, 0, &ret) != 0);

        /* Clean up active entries. */
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, raw + 128U) == 0); /* auto-removes kind 2 */
        CHECK(call_shim(h_free, dctx, inst, pw, 0, 0, 0, &ret) == 0);
        CHECK(call_shim(h_uninit, dctx, inst, ew, 0, 0, 0, &ret) == 0);
        CHECK(dctx->work_item_count == 0U);
        free_pool(inst, raw);
        puts("PASS HOST Ex QueueType rules (Io only 1; Ex 0/1 only), callback fields and all cross-family guards");
    }

    /* 5. Adjacent 32-byte WQI array spacing and kind-specific span non-overlap. */
    {
        uint64_t arr = alloc_pool(inst, 256U);
        uint64_t ret = 0;
        for (uint32_t i = 0; i < 4U; ++i) {
            init_wqi(inst, arr + i * 32U, cb_ex_wqi_off, (uint64_t)i);
            CHECK(call_shim(h_exq, dctx, inst, arr + i * 32U, (i & 1U), 0, 0, &ret) == 0);
        }
        CHECK(dctx->work_item_count == 4U);
        CHECK(call_shim(h_exq, dctx, inst, arr + 32U, 1U, 0, 0, &ret) != 0); /* duplicate array element */
        for (uint32_t i = 0; i < 4U; ++i) {
            driver_compat_windows_work_item_entry_t item = {0};
            CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1);
            CHECK(driver_compat_windows_shim_work_item_complete(dctx, item.handle) == 0);
            CHECK(dctx->work_item_count == 3U - i);
        }
        /* kind 1 64-byte span vs adjacent kind 2 32-byte span. */
        uint64_t e64 = arr + 0U;
        CHECK(call_shim(h_init, dctx, inst, dev_obj, e64, 0, 0, &ret) == 0);
        init_wqi(inst, arr + 32U, cb_ex_wqi_off, 1U);
        CHECK(call_shim(h_exq, dctx, inst, arr + 32U, 1U, 0, 0, &ret) != 0); /* overlaps e64 64B span */
        init_wqi(inst, arr + 64U, cb_ex_wqi_off, 2U);
        CHECK(call_shim(h_exq, dctx, inst, arr + 64U, 1U, 0, 0, &ret) == 0); /* disjoint */
        /* Non-pool stack address and misaligned and tail-overflow rejected. */
        CHECK(call_shim(h_exq, dctx, inst, (uint64_t)inst->guest_memory_size - 64U, 1U, 0, 0, &ret) != 0);
        CHECK(call_shim(h_exq, dctx, inst, arr + 100U, 1U, 0, 0, &ret) != 0); /* unaligned */
        CHECK(call_shim(h_exq, dctx, inst, arr + 256U - 16U, 1U, 0, 0, &ret) != 0); /* past alloc end */
        CHECK(call_shim(h_uninit, dctx, inst, e64, 0, 0, 0, &ret) == 0);
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.handle == arr + 64U);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, arr + 64U) == 0);
        CHECK(dctx->work_item_count == 0U);
        free_pool(inst, arr);
        puts("PASS HOST kind-2 32B array spacing vs kind-1 64B span overlap and storage bounds");
    }

    /* 6. Self-requeue Ex WQI updates Parameter from struct; complete keeps requeued then removes. */
    {
        uint64_t wqi = alloc_pool(inst, 64U);
        init_wqi(inst, wqi, cb_ex_wqi_off, 0x1111U);
        uint64_t ret = 0;
        CHECK(call_shim(h_exq, dctx, inst, wqi, 1U, 0, 0, &ret) == 0);
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.context_arg == 0x1111U);
        write_guest_u64(inst, wqi + 24U, 0x2222U); /* driver updates Parameter field */
        CHECK(call_shim(h_exq, dctx, inst, wqi, 1U, 0, 0, &ret) == 0); /* self-requeue */
        CHECK(dctx->work_items[0].queued == 1U && dctx->work_items[0].running == 1U);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 0);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, wqi) == 0);
        CHECK(find_slot(dctx, wqi) >= 0 && dctx->work_items[0].running == 0U && dctx->work_items[0].context_arg == 0x2222U);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.context_arg == 0x2222U);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, wqi) == 0);
        CHECK(dctx->work_item_count == 0U); /* not requeued on second run -> removed */
        free_pool(inst, wqi);

        /* Plain IoQueue after Ex queue resets kind flavor; invalid kind encodings rejected. */
        uint64_t pw = 0;
        CHECK(call_shim(h_alloc, dctx, inst, dev_obj, 0, 0, 0, &pw) == 0);
        CHECK(call_shim(h_qex, dctx, inst, pw, cb_io_ex_off, 1U, 0, &ret) == 0);
        CHECK(dctx->work_items[0].kind == 0x100U);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, pw) == 0);
        CHECK(call_shim(h_q, dctx, inst, pw, cb_io_ex_off, 1U, 0, &ret) == 0);
        CHECK(dctx->work_items[0].kind == 0U); /* Ex flavor flag cleared by plain IoQueue */
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.kind == 0U);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, pw) == 0);

        memcpy(backup, dctx, sizeof(*dctx));
        uint32_t bad_kinds[] = {0x102U, 0x200U, 3U};
        for (uint32_t i = 0; i < 3U; ++i) {
            dctx->work_items[0].kind = bad_kinds[i];
            CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == -1);
            memcpy(dctx, backup, sizeof(*dctx));
        }
        CHECK(call_shim(h_free, dctx, inst, pw, 0, 0, 0, &ret) == 0);
        CHECK(dctx->work_item_count == 0U);
        puts("PASS HOST Ex WQI self-requeue struct re-read/auto-remove and flavor reset/kind whitelist");
    }

    free(gstore); free(bounds); free(inst); free(module);
    free(dctx); free(backup); free(image);
    puts("ALL HOST ext work item model checks passed (context ABI 32 unchanged, not OS runtime evidence)");
    return 0;
}
