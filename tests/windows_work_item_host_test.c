/* HOST model tests for controlled work item slice (context ABI 32).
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

static driver_compat_windows_shim_handler_t find_handler(
    driver_compat_windows_shim_binding_t *b, uint32_t sid) {
    for (uint32_t i = 0; i < b->profile->export_count; ++i)
        if (b->profile->exports[i].shim_id == sid)
            return b->profile->exports[i].handler;
    return NULL;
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
    uint64_t saved_rax = g->gpr[DRIVER_COMPAT_X64_RAX];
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
    g->gpr[DRIVER_COMPAT_X64_RAX] = saved_rax;
    g->state = saved_state;
    g->fault = saved_fault;
    *ret_out = ret;
    return hrc;
}

static int dispatch_expect_fault(driver_compat_windows_shim_binding_t *b,
                                 driver_compat_x64_instance_t *g, uint32_t sid,
                                 uint64_t a1, uint64_t a2, uint64_t a3) {
    uint32_t saved_count = g->hostcall_count, saved_id0 = g->hostcall_ids[0];
    uint32_t saved_pending = g->pending_hostcall_id;
    uint32_t saved_next = g->pending_hostcall_next_rip;
    uint64_t saved_rip = g->rip, saved_prof = g->hostcall_profile_id;
    uint8_t saved_state = g->state, saved_fault = g->fault;
    uint64_t saved_rcx = g->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t saved_rdx = g->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t saved_r8 = g->gpr[DRIVER_COMPAT_X64_R8];

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    g->gpr[DRIVER_COMPAT_X64_R8] = a3;
    g->rip = g_entry_rip;
    g->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    g->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    g->hostcall_profile_id = b->profile_id;
    g->hostcall_count = 1U;
    g->hostcall_ids[0] = sid;
    g->pending_hostcall_id = sid;
    g->pending_hostcall_next_rip = (uint32_t)g->code_size;
    int rc = driver_compat_windows_shim_dispatch_hostcall(b, g);
    int is_reject = (g->state == DRIVER_COMPAT_X64_FAULTED &&
                     g->fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED) ? 1 : 0;
    (void)rc;

    g->gpr[DRIVER_COMPAT_X64_RCX] = saved_rcx;
    g->gpr[DRIVER_COMPAT_X64_RDX] = saved_rdx;
    g->gpr[DRIVER_COMPAT_X64_R8] = saved_r8;
    g->rip = saved_rip; g->state = saved_state; g->fault = saved_fault;
    g->hostcall_count = saved_count; g->hostcall_ids[0] = saved_id0;
    g->pending_hostcall_id = saved_pending;
    g->pending_hostcall_next_rip = saved_next;
    g->hostcall_profile_id = saved_prof;
    return is_reject;
}

static int heap_has(driver_compat_x64_instance_t *g, uint64_t addr) {
    for (uint32_t i = 0; i < g->heap_allocation_count; ++i)
        if (g->heap_allocations[i].guest_offset == (uint32_t)addr) return 1;
    return 0;
}

static uint64_t do_alloc(driver_compat_windows_shim_handler_t h_alloc,
                         driver_compat_windows_driver_context_t *dctx,
                         driver_compat_x64_instance_t *g, uint64_t dev) {
    uint64_t ret = 0;
    CHECK(call_shim(h_alloc, dctx, g, dev, 0, 0, 0, &ret) == 0 && ret != 0U);
    return ret;
}

static void do_free(driver_compat_windows_shim_handler_t h_free,
                    driver_compat_windows_driver_context_t *dctx,
                    driver_compat_x64_instance_t *g, uint64_t h) {
    uint64_t ret = 0;
    CHECK(call_shim(h_free, dctx, g, h, 0, 0, 0, &ret) == 0);
}

static void do_queue(driver_compat_windows_shim_handler_t h_queue,
                     driver_compat_windows_driver_context_t *dctx,
                     driver_compat_x64_instance_t *g, uint64_t w, uint64_t cb,
                     uint64_t qt, uint64_t ctx) {
    uint64_t ret = 0;
    CHECK(call_shim(h_queue, dctx, g, w, cb, qt, ctx, &ret) == 0);
}

static int step_guest_until_done(driver_compat_windows_module_t *module) {
    for (uint32_t i = 0; i < 500000U; ++i) {
        driver_compat_windows_module_step_result_t st =
            driver_compat_windows_module_step(module);
        if (st == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            st == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            fprintf(stderr, "step fail: st=%d guest_state=%u fault=%u rip=%u irql=%u spin=%u irql_depth=%u rflags=%llx rax=%llx\n",
                    (int)st, (unsigned)module->instance->state, (unsigned)module->instance->fault,
                    (unsigned)module->instance->rip, (unsigned)module->binding.driver_context->current_irql,
                    (unsigned)module->binding.driver_context->spinlock_depth,
                    (unsigned)module->binding.driver_context->irql_depth,
                    (unsigned long long)module->instance->rflags,
                    (unsigned long long)module->instance->gpr[DRIVER_COMPAT_X64_RAX]);
            exit(1);
        }
        if (st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED)
            return st;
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
    CHECK(dctx->abi_version == 32U);
    CHECK(DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION == 32U);
    CHECK(DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION == 32U);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, dctx) == 0);
    CHECK(driver_compat_windows_module_load(module, &binding, inst, gstore, cap,
              bounds, bcap, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'W', 'I', 'H', 'o', 's', 't'};
    CHECK(driver_compat_windows_module_start(module, svc, 10U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    dctx->driver_object = module->entry_context.driver_object;
    for (uint32_t i = 0; i < 1000000U; ++i) {
        driver_compat_windows_module_step_result_t st = driver_compat_windows_module_step(module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module->state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    dctx->driver_object = module->entry_context.driver_object;

    uint32_t sid_alloc = 0, sid_free = 0, sid_queue = 0;
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoAllocateWorkItem", 0, 0, &sid_alloc) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoFreeWorkItem", 0, 0, &sid_free) == 0);
    CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", "IoQueueWorkItem", 0, 0, &sid_queue) == 0);
    CHECK(sid_alloc == 0x57494E74U && sid_free == 0x57494E75U && sid_queue == 0x57494E76U);

    driver_compat_windows_shim_handler_t h_alloc = find_handler(&binding, sid_alloc);
    driver_compat_windows_shim_handler_t h_free = find_handler(&binding, sid_free);
    driver_compat_windows_shim_handler_t h_queue = find_handler(&binding, sid_queue);
    CHECK(h_alloc && h_free && h_queue);

    uint64_t dev_obj = 0; uint32_t dc = 0, dt = 0, ch = 0, fl = 0;
    CHECK(driver_compat_windows_shim_device_info(&binding, inst,
              module->entry_context.driver_object, 0U, &dev_obj, &dc, &dt, &ch, &fl) == 0);
    CHECK(dev_obj != 0U);
    g_entry_rip = (uint32_t)module->entry_result.major_function[DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL];
    CHECK(g_entry_rip != 0U);

    /* ABI 32 accepted, old ABI 31 and future 33 rejected. */
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) != -1);
    dctx->abi_version = 31U;
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == -1);
    dctx->abi_version = 33U;
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == -1);
    dctx->abi_version = 32U;
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) != -1);
    {
        driver_compat_windows_shim_binding_t b2, b3;
        driver_compat_windows_driver_context_t *d2 = calloc(1, sizeof(*d2));
        CHECK(d2 != NULL);
        d2->abi_version = 31U; d2->device_cap_handle = UINT32_MAX;
        d2->mmio_cap_handle = UINT32_MAX; d2->bar_index = UINT32_MAX;
        d2->dma_broker_cap_handle = UINT32_MAX; d2->dma_address_bits = 32U;
        CHECK(driver_compat_windows_shim_binding_init(&b2,
                  DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
        CHECK(driver_compat_windows_shim_binding_set_driver_context(&b2, d2) != 0);
        d2->abi_version = 32U;
        CHECK(driver_compat_windows_shim_binding_set_driver_context(&b2, d2) == 0);
        CHECK(driver_compat_windows_shim_binding_init(&b3,
                  DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
        d2->abi_version = 33U;
        CHECK(driver_compat_windows_shim_binding_set_driver_context(&b3, d2) != 0);
        free(d2);
    }
    puts("PASS HOST work item context ABI 32 accepted, ABI 31/33 rejected");

    /* Boot item queued by DriverEntry; verify free-while-queued rejected. */
    CHECK(dctx->work_item_count == 1U);
    uint64_t boot_h = dctx->work_items[0].handle;
    uint64_t boot_cb = dctx->work_items[0].callback;
    CHECK(dctx->work_items[0].queued == 1U && boot_cb != 0U &&
          dctx->work_items[0].context_arg == 0x1234ABCDULL &&
          dctx->work_items[0].device_object == dev_obj && heap_has(inst, boot_h));
    {
        uint64_t ret = 0;
        CHECK(call_shim(h_free, dctx, inst, boot_h, 0, 0, 0, &ret) != 0);
        CHECK(dctx->work_item_count == 1U && dctx->work_items[0].queued == 1U && heap_has(inst, boot_h));
    }

    /* Real guest callback via module invoke/step: RCX=DeviceObject RDX=Context IRQL=0. */
    {
        driver_compat_windows_work_item_entry_t item = {0}, dummy = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1);
        CHECK(item.handle == boot_h && item.callback == boot_cb &&
              item.context_arg == 0x1234ABCDULL && item.device_object == dev_obj);
        CHECK(dctx->work_items[0].queued == 0U && dctx->work_items[0].running == 1U &&
              dctx->active_work_item_handle == boot_h);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &dummy) == 0);
        CHECK(driver_compat_windows_module_invoke_work_item(module, boot_cb, dev_obj,
                  0x1234ABCDULL, 0U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
        CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_WORK_ITEM_RUNNING &&
              inst->state == DRIVER_COMPAT_X64_RUNNING && dctx->current_irql == 0U);
        CHECK(inst->gpr[DRIVER_COMPAT_X64_RCX] == dev_obj &&
              inst->gpr[DRIVER_COMPAT_X64_RDX] == 0x1234ABCDULL);
        CHECK(step_guest_until_done(module) == DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE);
        CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE &&
              inst->state == DRIVER_COMPAT_X64_HALTED && dctx->current_irql == 0U);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, boot_h + 16U) == -1);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, boot_h) == 0);
        CHECK(dctx->work_items[0].running == 0U && dctx->active_work_item_handle == 0U);
        do_free(h_free, dctx, inst, boot_h);
        CHECK(dctx->work_item_count == 0U && !heap_has(inst, boot_h));
        puts("PASS HOST real guest work item callback: RCX/RDX/IRQL exact, drain->free clean");

        uint64_t ret = 0;
        CHECK(call_shim(h_queue, dctx, inst, boot_h, boot_cb, 1U, 0, &ret) != 0);
        CHECK(call_shim(h_free, dctx, inst, boot_h, 0, 0, 0, &ret) != 0);
        CHECK(dispatch_expect_fault(&binding, inst, sid_queue, boot_h, boot_cb, 1U) == 1);
        puts("PASS HOST queue-after-free/double-free rejected and hostcall maps to HOSTCALL_REJECTED");
    }

    /* Ownership, IRQL, QueueType, callback, duplicate queue, free-while-queued. */
    {
        uint64_t ret = 0;
        CHECK(call_shim(h_alloc, dctx, inst, module->entry_context.driver_object, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_alloc, dctx, inst, 0x100000000ULL, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_alloc, dctx, inst, 0U, 0, 0, 0, &ret) != 0);
        CHECK(dctx->work_item_count == 0U);

        uint64_t w_idle = do_alloc(h_alloc, dctx, inst, dev_obj);
        dctx->current_irql = 3U; dctx->irql_depth = 1U; dctx->irql_stack[0] = 3U;
        CHECK(call_shim(h_alloc, dctx, inst, dev_obj, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_queue, dctx, inst, w_idle, boot_cb, 1U, 0, &ret) != 0);
        CHECK(call_shim(h_free, dctx, inst, w_idle, 0, 0, 0, &ret) != 0);
        CHECK(dctx->work_items[0].queued == 0U && heap_has(inst, w_idle));
        dctx->current_irql = 2U; dctx->irql_stack[0] = 2U;
        do_free(h_free, dctx, inst, w_idle);
        uint64_t w_disp = do_alloc(h_alloc, dctx, inst, dev_obj);
        do_queue(h_queue, dctx, inst, w_disp, boot_cb, 1U, 0x77U);
        dctx->current_irql = 0U; dctx->irql_depth = 0U; dctx->irql_stack[0] = 0U;

        uint64_t w_qt = do_alloc(h_alloc, dctx, inst, dev_obj);
        uint64_t bad_qt[] = {0U, 2U, 3U, 7U, 32U, 0xFFFFFFFFU};
        for (uint32_t i = 0; i < sizeof(bad_qt) / sizeof(bad_qt[0]); ++i)
            CHECK(call_shim(h_queue, dctx, inst, w_qt, boot_cb, bad_qt[i], 0, &ret) != 0);
        CHECK(inst->hostcall_count > 0U && inst->hostcall_thunk_start != 0U);
        uint64_t bad_cb[] = {0U, 1U, 0x100000000ULL, (uint64_t)inst->hostcall_thunk_start};
        for (uint32_t i = 0; i < sizeof(bad_cb) / sizeof(bad_cb[0]); ++i)
            CHECK(call_shim(h_queue, dctx, inst, w_qt, bad_cb[i], 1U, 0, &ret) != 0);
        CHECK(dctx->work_item_count == 2U && dctx->work_items[1].queued == 0U);
        CHECK(call_shim(h_queue, dctx, inst, w_disp, boot_cb, 1U, 0x99U, &ret) != 0);
        CHECK(call_shim(h_free, dctx, inst, w_disp, 0, 0, 0, &ret) != 0);
        CHECK(dctx->work_items[0].context_arg == 0x77U);
        puts("PASS HOST work item ownership/IRQL/QueueType/callback/dup-queue/free-queued guards");

        /* Drain & free w_disp and free idle w_qt cleanly to isolate w_a. */
        driver_compat_windows_work_item_entry_t tmp = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &tmp) == 1 && tmp.handle == w_disp);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, w_disp) == 0);
        do_free(h_free, dctx, inst, w_disp);
        do_free(h_free, dctx, inst, w_qt);
        CHECK(dctx->work_item_count == 0U);

        /* Self-requeue during running (non-reentrant + updated Context on next run). */
        uint64_t w_a = do_alloc(h_alloc, dctx, inst, dev_obj);
        do_queue(h_queue, dctx, inst, w_a, boot_cb, 1U, 0xAAAAU);
        driver_compat_windows_work_item_entry_t item = {0};
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.context_arg == 0xAAAAU);
        do_queue(h_queue, dctx, inst, w_a, boot_cb, 1U, 0xBBBBU);
        CHECK(dctx->work_items[0].queued == 1U && dctx->work_items[0].running == 1U);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &tmp) == 0);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, w_a) == 0);
        CHECK(dctx->work_items[0].queued == 1U && dctx->work_items[0].running == 0U);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 &&
              item.handle == w_a && item.context_arg == 0xBBBBU);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, w_a) == 0);
        do_free(h_free, dctx, inst, w_a);
        CHECK(dctx->work_item_count == 0U);
        puts("PASS HOST work item self-requeue non-reentrant/updated-Context semantics");

        /* Self-free during running via freed_pending, then post-free guards. */
        uint64_t ws = do_alloc(h_alloc, dctx, inst, dev_obj);
        do_queue(h_queue, dctx, inst, ws, boot_cb, 1U, 0x55U);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == 1 && item.handle == ws);
        uint64_t pool_cnt_before = inst->heap_allocation_count;
        do_free(h_free, dctx, inst, ws);
        CHECK(inst->heap_allocation_count == pool_cnt_before - 1U && !heap_has(inst, ws));
        CHECK(dctx->work_items[0].running == 1U && dctx->work_items[0].freed_pending == 1U &&
              dctx->active_work_item_handle == ws && dctx->work_item_count == 1U);
        CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == 1);
        CHECK(call_shim(h_queue, dctx, inst, ws, boot_cb, 1U, 0, &ret) != 0);
        CHECK(call_shim(h_free, dctx, inst, ws, 0, 0, 0, &ret) != 0);
        CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &tmp) == 0);
        CHECK(driver_compat_windows_shim_work_item_complete(dctx, ws) == 0);
        CHECK(dctx->work_item_count == 0U && dctx->active_work_item_handle == 0U &&
              driver_compat_windows_shim_work_item_has_pending(dctx) == 0);
        puts("PASS HOST work item self-free during callback + post-self-free queue/free rejected");
    }

    /* Quiescing flag, 32-slot capacity NULL return, non-table/host pointers. */
    {
        uint64_t ret = 0;
        uint64_t wqz = do_alloc(h_alloc, dctx, inst, dev_obj);
        dctx->work_item_quiescing = 1U;
        CHECK(call_shim(h_queue, dctx, inst, wqz, boot_cb, 1U, 0, &ret) != 0);
        do_free(h_free, dctx, inst, wqz); /* free still allowed while quiescing */
        dctx->work_item_quiescing = 0U;

        uint64_t arr[DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX];
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX; ++i)
            arr[i] = do_alloc(h_alloc, dctx, inst, dev_obj);
        CHECK(dctx->work_item_count == DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX);
        CHECK(call_shim(h_alloc, dctx, inst, dev_obj, 0, 0, 0, &ret) == 0 && ret == 0U); /* NULL, not fault */
        CHECK(dctx->work_item_count == DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX);
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX; ++i)
            do_free(h_free, dctx, inst, arr[i]);
        CHECK(dctx->work_item_count == 0U);

        CHECK(call_shim(h_free, dctx, inst, (uint64_t)(uintptr_t)&binding, 0, 0, 0, &ret) != 0);
        CHECK(call_shim(h_queue, dctx, inst, (uint64_t)(uintptr_t)&binding, boot_cb, 1U, 0, &ret) != 0);

        uint8_t saved_state = inst->state;
        uint64_t other = 0;
        inst->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
        int arc = driver_compat_x64_guest_heap_alloc_tagged(inst, 64U, 0x12345678U, &other);
        inst->state = saved_state;
        CHECK(arc == 0 && other != 0U);
        CHECK(call_shim(h_free, dctx, inst, other, 0, 0, 0, &ret) != 0);
        CHECK(heap_has(inst, other));
        inst->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
        CHECK(driver_compat_x64_guest_heap_free(inst, other) == 0);
        inst->state = saved_state;
        puts("PASS HOST work item quiescing/capacity NULL/host-pointer/non-workitem pool guards");
    }

    /* Table invariant corruption rejected by windows_driver_context_valid. */
    {
        uint64_t wa = do_alloc(h_alloc, dctx, inst, dev_obj);
        uint64_t wb = do_alloc(h_alloc, dctx, inst, dev_obj);
        memcpy(backup, dctx, sizeof(*dctx));
        driver_compat_windows_work_item_entry_t item;

#define CORRUPT_ASSERT_INVALID(stmt) do { stmt; \
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) == -1); \
    CHECK(driver_compat_windows_shim_work_item_take_next(dctx, &item) == -1); \
    memcpy(dctx, backup, sizeof(*dctx)); \
    CHECK(driver_compat_windows_shim_work_item_has_pending(dctx) != -1); \
} while (0)

        CORRUPT_ASSERT_INVALID(dctx->work_item_count = 33U);
        CORRUPT_ASSERT_INVALID(dctx->work_item_reserved = 1U);
        CORRUPT_ASSERT_INVALID(dctx->work_item_quiescing = 2U);
        CORRUPT_ASSERT_INVALID(dctx->work_items[2].handle = 0x1000U);
        CORRUPT_ASSERT_INVALID((dctx->work_items[0].queued = 1U, dctx->work_items[0].queue_order = 0U,
                                dctx->work_items[0].callback = boot_cb));
        CORRUPT_ASSERT_INVALID((dctx->work_items[0].queued = 0U, dctx->work_items[0].callback = boot_cb));
        CORRUPT_ASSERT_INVALID(dctx->work_items[1].handle = dctx->work_items[0].handle);
        CORRUPT_ASSERT_INVALID((dctx->work_items[0].running = 1U, dctx->work_items[1].running = 1U));
        CORRUPT_ASSERT_INVALID(dctx->active_work_item_handle = wa);
        CORRUPT_ASSERT_INVALID((dctx->work_items[0].running = 1U, dctx->work_items[0].freed_pending = 1U,
                                dctx->active_work_item_handle = wb));
        CORRUPT_ASSERT_INVALID((dctx->work_items[0].queued = 1U, dctx->work_items[0].callback = boot_cb,
                                dctx->work_items[0].queue_order = 999U, dctx->work_item_queue_order = 5U));
#undef CORRUPT_ASSERT_INVALID
        do_free(h_free, dctx, inst, wa);
        do_free(h_free, dctx, inst, wb);
        CHECK(dctx->work_item_count == 0U);
        puts("PASS HOST work item 11 table-invariant corruption cases rejected and restored");
    }

    free(gstore); free(bounds); free(inst); free(module);
    free(dctx); free(backup); free(image);
    puts("ALL HOST work item model checks passed (context ABI 32, not OS runtime evidence)");
    return 0;
}
