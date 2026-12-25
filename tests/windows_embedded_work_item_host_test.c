/* HOST model tests for IoSizeof/IoInitialize/IoUninitialize trio (ABI 32).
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

static void fill_guest(driver_compat_x64_instance_t *g, uint64_t addr,
                       uint8_t v, uint32_t n) {
    uint8_t buf[512];
    CHECK(n <= sizeof(buf));
    memset(buf, v, n);
    CHECK(driver_compat_x64_guest_copy_to(g, addr, buf, n) == 0);
}

static int guest_is_fill(driver_compat_x64_instance_t *g, uint64_t addr,
                         uint8_t v, uint32_t n) {
    uint8_t buf[512];
    CHECK(n <= sizeof(buf));
    CHECK(driver_compat_x64_guest_copy_from(g, addr, buf, n) == 0);
    for (uint32_t i = 0; i < n; ++i) if (buf[i] != v) return 0;
    return 1;
}

static uint64_t alloc_pool_raw(driver_compat_x64_instance_t *g, uint64_t size) {
    uint8_t saved_state = g->state;
    uint64_t p = 0;
    g->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    CHECK(driver_compat_x64_guest_heap_alloc_tagged(g, size, 0x504F4F4CU, &p) == 0);
    g->state = saved_state;
    CHECK(p != 0U);
    return p;
}

static void free_pool_raw(driver_compat_x64_instance_t *g, uint64_t p) {
    uint8_t saved_state = g->state;
    g->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    CHECK(driver_compat_x64_guest_heap_free(g, p) == 0);
    g->state = saved_state;
}

static int find_slot(const driver_compat_windows_driver_context_t *dctx,
                     uint64_t handle) {
    for (uint32_t i = 0; i < dctx->work_item_count; ++i)
        if (dctx->work_items[i].handle == handle) return (int)i;
    return -1;
}

static void set_irql(driver_compat_windows_driver_context_t *dctx, uint32_t irql) {
    dctx->current_irql = irql;
    dctx->irql_depth = irql ? 1U : 0U;
    dctx->irql_stack[0] = irql;
}

static void do_init(driver_compat_windows_shim_handler_t h_init,
                    driver_compat_windows_driver_context_t *dctx,
                    driver_compat_x64_instance_t *g, uint64_t obj, uint64_t buf) {
    uint64_t ret = 0;
    CHECK(call_shim(h_init, dctx, g, obj, buf, 0, 0, &ret) == 0);
}

static void do_uninit(driver_compat_windows_shim_handler_t h_uninit,
                      driver_compat_windows_driver_context_t *dctx,
                      driver_compat_x64_instance_t *g, uint64_t buf) {
    uint64_t ret = 0;
    CHECK(call_shim(h_uninit, dctx, g, buf, 0, 0, 0, &ret) == 0);
}

static uint64_t do_alloc_wi(driver_compat_windows_shim_handler_t h_alloc,
                            driver_compat_windows_driver_context_t *dctx,
                            driver_compat_x64_instance_t *g, uint64_t dev) {
    uint64_t ret = 0;
    CHECK(call_shim(h_alloc, dctx, g, dev, 0, 0, 0, &ret) == 0 && ret != 0U);
    return ret;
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
    dctx->device_cap_handle = UINT32_MAX;
    dctx->mmio_cap_handle = UINT32_MAX;
    dctx->bar_index = UINT32_MAX;
    dctx->dma_broker_cap_handle = UINT32_MAX;
    dctx->dma_address_bits = 32U;
    CHECK(dctx->abi_version == 32U && DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION == 32U);
    CHECK(sizeof(driver_compat_windows_work_item_entry_t) == 56U);
    CHECK(offsetof(driver_compat_windows_work_item_entry_t, kind) == 52U);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, dctx) == 0);
    CHECK(driver_compat_windows_module_load(module, &binding, inst, gstore, cap,
              bounds, bcap, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'E', 'm', 'b', 'W', 'I', 'H'};
    CHECK(driver_compat_windows_module_start(module, svc, 10U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    dctx->driver_object = module->entry_context.driver_object;
    for (uint32_t i = 0; i < 1000000U; ++i) {
        driver_compat_windows_module_step_result_t st = driver_compat_windows_module_step(module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module->state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);

    uint32_t sid_sz = 0, sid_init = 0, sid_uninit = 0, sid_alloc = 0, sid_free = 0, sid_q = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoSizeofWorkItem", 0, 0, &sid_sz) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoInitializeWorkItem", 0, 0, &sid_init) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoUninitializeWorkItem", 0, 0, &sid_uninit) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoAllocateWorkItem", 0, 0, &sid_alloc) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoFreeWorkItem", 0, 0, &sid_free) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoQueueWorkItem", 0, 0, &sid_q) == 0);
    CHECK(sid_sz == 0x57494E77U && sid_init == 0x57494E78U && sid_uninit == 0x57494E79U);

    driver_compat_windows_shim_handler_t h_sz = NULL, h_init = NULL, h_uninit = NULL;
    driver_compat_windows_shim_handler_t h_alloc = NULL, h_free = NULL, h_q = NULL;
    for (uint32_t i = 0; i < binding.profile->export_count; ++i) {
        uint32_t id = binding.profile->exports[i].shim_id;
        if (id == sid_sz) h_sz = binding.profile->exports[i].handler;
        if (id == sid_init) h_init = binding.profile->exports[i].handler;
        if (id == sid_uninit) h_uninit = binding.profile->exports[i].handler;
        if (id == sid_alloc) h_alloc = binding.profile->exports[i].handler;
        if (id == sid_free) h_free = binding.profile->exports[i].handler;
        if (id == sid_q) h_q = binding.profile->exports[i].handler;
    }
    CHECK(h_sz && h_init && h_uninit && h_alloc && h_free && h_q);

    uint64_t dev_obj = 0; uint32_t dc = 0, dt = 0, ch = 0, fl = 0;
    CHECK(driver_compat_windows_shim_device_info(&binding, inst,
              module->entry_context.driver_object, 0U, &dev_obj, &dc, &dt, &ch, &fl) == 0);

    /* Fixture DriverEntry already checked sizeof==64, never-queued uninit legal,
     * storage bytes 0xA5 preserved, and embedded queue not inline. */
    CHECK(dctx->work_item_count == 3U);
    CHECK(dctx->work_items[0].kind == 1U && dctx->work_items[0].queued == 1U);
    CHECK(dctx->work_items[1].kind == 1U && dctx->work_items[1].queued == 0U);
    CHECK(dctx->work_items[2].kind == 0U && dctx->work_items[2].queued == 0U);
    uint64_t ext1_h = dctx->work_items[0].handle;
    uint64_t ext2_h = dctx->work_items[1].handle;
    uint64_t pool_h = dctx->work_items[2].handle;
    uint64_t emb_cb = dctx->work_items[0].callback;
    CHECK(emb_cb != 0U && !heap_has(inst, ext1_h) && heap_has(inst, pool_h));
    CHECK(ext2_h % 16U == 8U); /* interior 8-aligned, not 16-aligned storage */

    dctx->abi_version = 31U;
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == -1);
    dctx->abi_version = 32U;

    {
        uint64_t ret = 0;
        CHECK(call_shim(h_free, dctx, inst, ext2_h, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_free, dctx, inst, ext1_h, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_uninit, dctx, inst, pool_h, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_uninit, dctx, inst, ext1_h, 0, 0, 0, &ret) != 0);
        CHECK(dctx->work_item_count == 3U && heap_has(inst, pool_h) &&
              find_slot(dctx, ext2_h) >= 0);
    }
    puts("PASS HOST kind distinction cross-free/cross-uninit/uninit-while-queued rejected");

    /* Real guest callback on embedded item then legal idle uninitialize (no free). */
    {
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.handle == ext1_h);
        CHECK(driver_compat_windows_module_invoke_work_item(module, item.callback,
                  item.device_object, item.context_arg, 0U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
        CHECK(dctx->current_irql == 0U && inst->gpr[DRIVER_COMPAT_X64_RCX] == item.device_object &&
              inst->gpr[DRIVER_COMPAT_X64_RDX] == item.context_arg);
        CHECK(step_guest_until_done(module) == DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, ext1_h) == 0);
        CHECK(dctx->work_item_count == 3U);
        do_uninit(h_uninit, dctx, inst, ext1_h);
        CHECK(dctx->work_item_count == 2U && find_slot(dctx, ext1_h) < 0);
        /* Re-initialize same storage works, then uninit again. */
        do_init(h_init, dctx, inst, dev_obj, ext1_h);
        CHECK(dctx->work_item_count == 3U && find_slot(dctx, ext1_h) >= 0);
        do_uninit(h_uninit, dctx, inst, ext1_h);
        CHECK(dctx->work_item_count == 2U);
        puts("PASS HOST real guest embedded callback drain then idle uninit + reinit cycle");
    }

    /* IoSizeofWorkItem returns 64 at IRQL 0/2/15 without touching guest memory. */
    {
        uint64_t canary = alloc_pool_raw(inst, 256U);
        fill_guest(inst, canary, 0x5AU, 64U);
        uint32_t irqls[] = {0U, 2U, 15U};
        for (uint32_t i = 0; i < 3U; ++i) {
            set_irql(dctx, irqls[i]);
            CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) != -1);
            uint64_t ret = 0;
            CHECK(call_shim(h_sz, dctx, inst, canary, 0, 0, 0, &ret) == 0 && ret == 64U);
            CHECK(guest_is_fill(inst, canary, 0x5AU, 64U));
        }
        set_irql(dctx, 0U);
        free_pool_raw(inst, canary);

        /* IoInitialize/IoUninitialize are IRQL Any level too (test at IRQL 2 and 15). */
        uint64_t pbuf = alloc_pool_raw(inst, 1024U);
        fill_guest(inst, pbuf + 8U, 0x3CU, 64U);
        uint32_t ir2[] = {0U, 2U, 15U};
        for (uint32_t i = 0; i < 3U; ++i) {
            set_irql(dctx, ir2[i]);
            do_init(h_init, dctx, inst, dev_obj, pbuf + 8U);
            CHECK(dctx->work_item_count == 3U); /* initial 2 + this 1 */
            do_uninit(h_uninit, dctx, inst, pbuf + 8U);
            CHECK(dctx->work_item_count == 2U);
            CHECK(guest_is_fill(inst, pbuf + 8U, 0x3CU, 64U));
        }
        set_irql(dctx, 0U);
        free_pool_raw(inst, pbuf);
        puts("PASS HOST IoSizeofWorkItem/Initialize/Uninitialize IRQL Any level incl. 15 and zero storage IO");
    }

    /* Storage/IoObject validation negatives. */
    {
        uint64_t pbuf = alloc_pool_raw(inst, 1024U);
        uint64_t ret = 0;
        uint32_t cnt0 = dctx->work_item_count;
        uint64_t bad_st[] = {0U, pbuf + 1U, pbuf + 2U, pbuf + 4U, 0x100000000ULL,
                             pbuf + 1024U - 32U /* 64B span crosses alloc end */,
                             (uint64_t)inst->guest_memory_size - 64U /* stack not pool */,
                             dev_obj, dev_obj + 64U /* DEVICE_OBJECT header overlap */,
                             dctx->driver_object /* DRIVER_OBJECT header overlap */};
        for (uint32_t i = 0; i < sizeof(bad_st) / sizeof(bad_st[0]); ++i) {
            CHECK(call_shim(h_init, dctx, inst, dev_obj, bad_st[i], 0, 0, &ret) != 0);
            CHECK(dctx->work_item_count == cnt0);
        }
        /* DeviceExtension interior storage control positive: ext1_h is interior. */
        do_init(h_init, dctx, inst, dev_obj, ext1_h);
        CHECK(dctx->work_item_count == cnt0 + 1U);
        do_uninit(h_uninit, dctx, inst, ext1_h);
        CHECK(dctx->work_item_count == cnt0);

        /* IoObject must be an owned registered DEVICE_OBJECT. */
        uint64_t bad_obj[] = {dctx->driver_object, pbuf, 0x100000000ULL};
        for (uint32_t i = 0; i < 3U; ++i) {
            CHECK(call_shim(h_init, dctx, inst, bad_obj[i], pbuf + 8U, 0, 0, &ret) != 0);
            CHECK(dctx->work_item_count == cnt0);
        }

        /* Overlap with existing registered storage spans rejected; disjoint accepted. */
        uint64_t pa = pbuf + 128U;
        do_init(h_init, dctx, inst, dev_obj, pa);
        CHECK(dctx->work_item_count == cnt0 + 1U);
        CHECK(call_shim(h_init, dctx, inst, dev_obj, pa, 0, 0, &ret) != 0);        /* duplicate init */
        CHECK(call_shim(h_init, dctx, inst, dev_obj, pa + 8U, 0, 0, &ret) != 0);   /* shifted overlap */
        CHECK(call_shim(h_init, dctx, inst, dev_obj, pool_h, 0, 0, &ret) != 0);    /* overlap pool item */
        do_init(h_init, dctx, inst, dev_obj, pbuf + 320U); /* disjoint */
        do_uninit(h_uninit, dctx, inst, pbuf + 320U);
        puts("PASS HOST caller storage size/alignment/pool-span/header-overlap/IoObject negatives");

        /* Pairing, embedded queue support, storage never freed by uninit. */
        CHECK(call_shim(h_free, dctx, inst, pa, 0, 0, 0, &ret) != 0); /* cross-free on embedded */
        fill_guest(inst, pa, 0x77U, 64U);
        {
            uint64_t qret = 0;
            CHECK(call_shim(h_q, dctx, inst, pa, emb_cb, 1U, 0xABCDU, &qret) == 0);
        }
        CHECK(call_shim(h_uninit, dctx, inst, pa, 0, 0, 0, &ret) != 0); /* queued uninit */
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.handle == pa);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, pa) == 0);
        do_uninit(h_uninit, dctx, inst, pa);
        CHECK(find_slot(dctx, pa) < 0 && heap_has(inst, pbuf) &&
              guest_is_fill(inst, pa, 0x77U, 64U));
        CHECK(call_shim(h_uninit, dctx, inst, pa, 0, 0, 0, &ret) != 0); /* double uninit */
        CHECK(call_shim(h_q, dctx, inst, pa, emb_cb, 1U, 0, &ret) != 0); /* queue after uninit */

        uint64_t w = do_alloc_wi(h_alloc, dctx, inst, dev_obj);
        CHECK(call_shim(h_uninit, dctx, inst, w, 0, 0, 0, &ret) != 0); /* cross-uninit on pool item */
        CHECK(heap_has(inst, w));
        uint64_t frc_ret = 0;
        CHECK(call_shim(h_free, dctx, inst, w, 0, 0, 0, &frc_ret) == 0 && !heap_has(inst, w));
        puts("PASS HOST cross-free prevented on embedded, uninit never frees storage, use-after-uninit rejected");

        /* Self-uninitialize during callback (freed_pending path) and self-requeue. */
        uint32_t base_cnt = dctx->work_item_count;
        uint64_t ps = pbuf + 256U;
        do_init(h_init, dctx, inst, dev_obj, ps);
        fill_guest(inst, ps, 0x6BU, 64U);
        {
            uint64_t qret = 0;
            CHECK(call_shim(h_q, dctx, inst, ps, emb_cb, 1U, 0x1U, &qret) == 0);
        }
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.handle == ps);
        do_uninit(h_uninit, dctx, inst, ps); /* self-uninit while running */
        CHECK(dctx->work_items[find_slot(dctx, ps)].freed_pending == 1U &&
              guest_is_fill(inst, ps, 0x6BU, 64U) && heap_has(inst, pbuf));
        CHECK(call_shim(h_q, dctx, inst, ps, emb_cb, 1U, 0, &ret) != 0);
        CHECK(call_shim(h_uninit, dctx, inst, ps, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_free, dctx, inst, ps, 0, 0, 0, &ret) != 0);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, ps) == 0);
        CHECK(dctx->work_item_count == base_cnt && dctx->active_work_item_handle == 0U &&
              find_slot(dctx, ps) < 0);

        uint64_t pr = pbuf + 320U;
        do_init(h_init, dctx, inst, dev_obj, pr);
        uint64_t qret = 0;
        CHECK(call_shim(h_q, dctx, inst, pr, emb_cb, 1U, 0x11U, &qret) == 0);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.context_arg == 0x11U);
        CHECK(call_shim(h_q, dctx, inst, pr, emb_cb, 1U, 0x22U, &qret) == 0);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, pr) == 0);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 &&
              item.handle == pr && item.context_arg == 0x22U);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, pr) == 0);
        do_uninit(h_uninit, dctx, inst, pr);
        CHECK(dctx->work_item_count == base_cnt);
        puts("PASS HOST callback self-uninitialize lifecycle and embedded self-requeue");

        /* Quiescing blocks new init/queue but allows uninit; mixed-kind 32 capacity. */
        uint64_t pq = pbuf + 384U;
        do_init(h_init, dctx, inst, dev_obj, pq);
        dctx->work_item_quiescing = 1U;
        CHECK(call_shim(h_init, dctx, inst, dev_obj, pbuf + 448U, 0, 0, &ret) != 0);
        CHECK(call_shim(h_q, dctx, inst, pq, emb_cb, 1U, 0, &ret) != 0);
        do_uninit(h_uninit, dctx, inst, pq);
        dctx->work_item_quiescing = 0U;

        /* Clean remaining fixture entries to reach an empty table. */
        do_uninit(h_uninit, dctx, inst, ext2_h);
        CHECK(call_shim(h_free, dctx, inst, pool_h, 0, 0, 0, &ret) == 0);
        CHECK(dctx->work_item_count == 0U);

        uint64_t bigpool = alloc_pool_raw(inst, 2048U);
        uint64_t emb_h[16], pool_w[16];
        for (uint32_t i = 0; i < 16U; ++i) {
            emb_h[i] = bigpool + (uint64_t)i * 64U;
            do_init(h_init, dctx, inst, dev_obj, emb_h[i]);
            pool_w[i] = do_alloc_wi(h_alloc, dctx, inst, dev_obj);
        }
        CHECK(dctx->work_item_count == 32U);
        CHECK(call_shim(h_init, dctx, inst, dev_obj, bigpool + 16U * 64U, 0, 0, &ret) != 0); /* VOID table full fail-closed */
        CHECK(call_shim(h_alloc, dctx, inst, dev_obj, 0, 0, 0, &ret) == 0 && ret == 0U);      /* allocate NULL normal */
        for (uint32_t i = 0; i < 16U; ++i) {
            uint64_t fr = 0;
            CHECK(call_shim(h_free, dctx, inst, pool_w[i], 0, 0, 0, &fr) == 0 && !heap_has(inst, pool_w[i]));
            do_uninit(h_uninit, dctx, inst, emb_h[i]);
        }
        CHECK(dctx->work_item_count == 0U && heap_has(inst, bigpool));
        free_pool_raw(inst, bigpool);
        free_pool_raw(inst, pbuf);
        puts("PASS HOST quiescing rules and mixed-kind 32-item capacity with clean pairing");

        /* kind > 1 fails table invariant. */
        uint64_t pz = alloc_pool_raw(inst, 256U);
        do_init(h_init, dctx, inst, dev_obj, pz);
        memcpy(backup, dctx, sizeof(*dctx));
        int zslot = find_slot(dctx, pz);
        CHECK(zslot >= 0);
        dctx->work_items[zslot].kind = 2U;
        CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == -1);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == -1);
        memcpy(dctx, backup, sizeof(*dctx));
        do_uninit(h_uninit, dctx, inst, pz);
        free_pool_raw(inst, pz);
        CHECK(dctx->work_item_count == 0U);
        puts("PASS HOST kind field invariant and ABI 32 unchanged");

        free(gstore); free(bounds); free(inst); free(module);
        free(dctx); free(backup); free(image);
        puts("ALL HOST embedded work item trio checks passed (context ABI 32, not OS runtime evidence)");
        return 0;
    }
}
