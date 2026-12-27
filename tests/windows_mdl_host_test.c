/* HOST model tests for MDL group (IoAllocateMdl/IoFreeMdl/MmBuildMdlForNonPagedPool
 * and fail-closed MmMapLockedPagesSpecifyCache/MmUnmapLockedPages).
 * Context ABI stays 32 and sizeof(driver_context) unchanged.
 * Never loads or runs a .sys on the Windows host kernel; guest code only runs
 * inside the repository DBT interpreter in this test process. */

#include <stddef.h>
#include <stdint.h>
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

#define MDL_IOCTL_CODE     0x00225000U
#define MDL_IOCTL_BAD_CODE 0x00225008U
#define MDL_MAGIC          0x4D444C58U
#define MDL_POOL_TAG       0x544C4449U

typedef void *(*alloc_mdl_fn_t)(void);

static void w16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; ++i) b[i] = (uint8_t)(v >> (i * 8)); }
static void w64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (i * 8)); }
static uint16_t r16(const uint8_t *b) { return (uint16_t)(b[0] | ((uint16_t)b[1] << 8)); }
static uint32_t r32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static uint64_t r64(const uint8_t *b) {
    uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= (uint64_t)b[i] << (i * 8); return v;
}

static uint64_t g_scratch_stack;

static int call_shim5(driver_compat_windows_shim_handler_t fn,
                      driver_compat_windows_driver_context_t *dctx,
                      driver_compat_x64_instance_t *g,
                      uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                      uint64_t s5, uint64_t s6, uint64_t *ret_out) {
    uint64_t sr_cx = g->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t sr_dx = g->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t sr_8 = g->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t sr_9 = g->gpr[DRIVER_COMPAT_X64_R9];
    uint64_t sr_sp = g->gpr[DRIVER_COMPAT_X64_RSP];
    uint8_t saved_state = g->state, saved_fault = g->fault;

    uint8_t sb[8];
    w64(sb, s5); CHECK(driver_compat_x64_guest_copy_to(g, g_scratch_stack + 0x28U, sb, 8) == 0);
    w64(sb, s6); CHECK(driver_compat_x64_guest_copy_to(g, g_scratch_stack + 0x30U, sb, 8) == 0);

    g->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    g->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    g->gpr[DRIVER_COMPAT_X64_R8] = a3;
    g->gpr[DRIVER_COMPAT_X64_R9] = a4;
    g->gpr[DRIVER_COMPAT_X64_RSP] = g_scratch_stack;
    g->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    g->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    uint64_t ret = 0xDEADBEEFULL;
    driver_compat_windows_shim_call_context_t cc = {
        .magic = DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC,
        .driver_context = dctx,
        .operation_context = NULL,
    };
    int hrc = fn(g, &ret, &cc);

    g->gpr[DRIVER_COMPAT_X64_RCX] = sr_cx;
    g->gpr[DRIVER_COMPAT_X64_RDX] = sr_dx;
    g->gpr[DRIVER_COMPAT_X64_R8] = sr_8;
    g->gpr[DRIVER_COMPAT_X64_R9] = sr_9;
    g->gpr[DRIVER_COMPAT_X64_RSP] = sr_sp;
    g->state = saved_state;
    g->fault = saved_fault;
    *ret_out = ret;
    return hrc;
}

static int heap_has(const driver_compat_x64_instance_t *g, uint64_t addr) {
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

static uint64_t rg64(driver_compat_x64_instance_t *g, uint64_t addr) {
    uint8_t b[8]; CHECK(driver_compat_x64_guest_copy_from(g, addr, b, 8) == 0); return r64(b);
}

static uint8_t *read_fixture_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    CHECK(fseek(f, 0, SEEK_END) == 0);
    long flen = ftell(f);
    CHECK(flen > 0 && fseek(f, 0, SEEK_SET) == 0);
    uint8_t *img = (uint8_t *)malloc((size_t)flen);
    CHECK(img && fread(img, 1, (size_t)flen, f) == (size_t)flen);
    fclose(f);
    *len_out = (size_t)flen;
    return img;
}

static void set_irql(driver_compat_windows_driver_context_t *dctx, uint8_t level) {
    if (!level) {
        dctx->irql_depth = 0U;
        dctx->irql_stack[0] = 0U;
        dctx->current_irql = 0U;
        return;
    }
    dctx->irql_depth = 1U;
    dctx->irql_stack[0] = level;
    dctx->current_irql = level;
}

static void init_dctx(driver_compat_windows_driver_context_t *dctx) {
    memset(dctx, 0, sizeof(*dctx));
    dctx->abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx->device_cap_handle = UINT32_MAX;
    dctx->mmio_cap_handle = UINT32_MAX;
    dctx->bar_index = UINT32_MAX;
    dctx->dma_broker_cap_handle = UINT32_MAX;
    dctx->dma_address_bits = 32U;
}

static int run_mdl_ioctl(driver_compat_windows_module_t *module,
                         uint64_t device_object, uint64_t file_object,
                         uint32_t code, uint32_t op, uint64_t in_ctx,
                         uint8_t *out96, driver_compat_windows_request_result_t *req_out) {
    uint64_t irp_address = 0, sb = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module->instance, 0x118U, &irp_address) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module->instance, 128U, &sb) == 0);
    uint8_t ibuf[16] = {0}, zero_out[96] = {0};
    w32(ibuf + 0U, op);
    w64(ibuf + 8U, in_ctx);
    if (driver_compat_x64_guest_copy_to(module->instance, sb, zero_out, 96U) != 0 ||
        driver_compat_x64_guest_copy_to(module->instance, sb, ibuf, 16U) != 0 ||
        driver_compat_windows_shim_prepare_dispatch_irp(
            module->instance, device_object, file_object,
            DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL, code, 16U, 96U, sb,
            irp_address) != 0 ||
        driver_compat_windows_module_dispatch(
            module, DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL, device_object,
            irp_address, DRIVER_COMPAT_X64_FUEL_MAX) != 0) {
        (void)driver_compat_x64_guest_heap_free_quiescent(module->instance, irp_address);
        (void)driver_compat_x64_guest_heap_free_quiescent(module->instance, sb);
        return -1;
    }
    for (uint32_t steps = 0;
         module->state == DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING; ++steps) {
        driver_compat_windows_module_step_result_t step =
            driver_compat_windows_module_step(module);
        if ((step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED &&
             step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_REQUEST_COMPLETE) ||
            steps >= 1000000U) {
            return -1;
        }
    }
    if (module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        driver_compat_windows_module_take_request_result(module, req_out) != 0) {
        return -1;
    }
    if (req_out->io_status == 0 && out96)
        CHECK(driver_compat_x64_guest_copy_from(module->instance, sb, out96, 96U) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module->instance, irp_address) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module->instance, sb) == 0);
    return 0;
}

static void run_negative_fixture_guest(const char *sys_path, uint32_t neg_idx) {
    size_t flen = 0;
    uint8_t *image = read_fixture_file(sys_path, &flen);
    uint32_t cap = 32U * 1024U * 1024U, bcap = 8U * 1024U * 1024U;
    uint8_t *gstore = (uint8_t *)calloc(1, cap), *bounds = (uint8_t *)calloc(1, bcap);
    driver_compat_x64_instance_t *inst =
        (driver_compat_x64_instance_t *)calloc(1, sizeof(*inst));
    driver_compat_windows_module_t *module =
        (driver_compat_windows_module_t *)calloc(1, sizeof(*module));
    driver_compat_windows_driver_context_t *dctx =
        (driver_compat_windows_driver_context_t *)calloc(1, sizeof(*dctx));
    CHECK(gstore && bounds && inst && module && dctx);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(&binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    init_dctx(dctx);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, dctx) == 0);
    CHECK(driver_compat_windows_module_load(module, &binding, inst, gstore, cap,
              bounds, bcap, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    uint16_t svc[32];
    for (int i = 0; i < 16; ++i) svc[i] = (uint16_t)('A' + (i & 15));
    CHECK(driver_compat_windows_module_start(module, svc, 16U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    dctx->driver_object = module->entry_context.driver_object;
    for (uint32_t i = 0; i < 2000000U &&
         module->state == DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING; ++i) {
        driver_compat_windows_module_step_result_t st = driver_compat_windows_module_step(module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED || module->state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING || i < 1999999U);
    }
    CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_FAILED);
    CHECK(module->instance->fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED);
    CHECK(DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED == 7);
    CHECK(module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    printf("PASS HOST MDL neg%u real guest DriverEntry hostcall fault = 7\n", neg_idx);

    free(image); free(gstore); free(bounds); free(inst); free(module); free(dctx);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <pos_fixture.sys> [neg1..neg7 dir]\n", argv[0]);
        return 2;
    }
    const char *fixture_dir = argc > 2 ? argv[2] : "build/windows-mdl-fixture";

    CHECK(DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION == 32U);
    CHECK(DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION == 32U);
    CHECK(sizeof(driver_compat_windows_driver_context_t) == 32648U);
    CHECK(sizeof(driver_compat_windows_work_item_entry_t) == 56U);

    size_t flen = 0;
    uint8_t *image = read_fixture_file(argv[1], &flen);
    uint32_t cap = 32U * 1024U * 1024U, bcap = 8U * 1024U * 1024U;
    uint8_t *gstore = (uint8_t *)calloc(1, cap), *bounds = (uint8_t *)calloc(1, bcap);
    driver_compat_x64_instance_t *inst =
        (driver_compat_x64_instance_t *)calloc(1, sizeof(*inst));
    driver_compat_windows_module_t *module =
        (driver_compat_windows_module_t *)calloc(1, sizeof(*module));
    driver_compat_windows_driver_context_t *dctx =
        (driver_compat_windows_driver_context_t *)calloc(1, sizeof(*dctx));
    CHECK(gstore && bounds && inst && module && dctx);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(&binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    init_dctx(dctx);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(&binding, dctx) == 0);
    CHECK(driver_compat_windows_module_load(module, &binding, inst, gstore, cap,
              bounds, bcap, image, (uint64_t)flen) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)flen, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {'K', 'i', 'm', 'i', 'M', 'd', 'l', 'H', 's', 't'};
    CHECK(driver_compat_windows_module_start(module, svc, 10U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    dctx->driver_object = module->entry_context.driver_object;
    for (uint32_t i = 0; i < 1000000U &&
         module->state == DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING; ++i) {
        driver_compat_windows_module_step(module);
    }
    CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    CHECK(module->entry_status == 0 && dctx->current_irql == 0U);

    CHECK(binding.profile->export_count == 111U);
    driver_compat_windows_shim_handler_t h_alloc = NULL, h_free = NULL, h_build = NULL;
    driver_compat_windows_shim_handler_t h_map = NULL, h_unmap = NULL, h_exfree = NULL, h_exfreetag = NULL;
    const char *names[5] = {"IoAllocateMdl", "IoFreeMdl", "MmBuildMdlForNonPagedPool",
                            "MmMapLockedPagesSpecifyCache", "MmUnmapLockedPages"};
    const uint32_t want_ids[5] = {0x57494E7CU, 0x57494E7DU, 0x57494E7EU, 0x57494E7FU, 0x57494E80U};
    for (int k = 0; k < 5; ++k) {
        uint32_t id = 0;
        CHECK(driver_compat_windows_shim_resolve(&binding, "ntoskrnl.exe", names[k], 0, 0, &id) == 0);
        CHECK(id == want_ids[k]);
    }
    for (uint32_t i = 0; i < binding.profile->export_count; ++i) {
        uint32_t id = binding.profile->exports[i].shim_id;
        driver_compat_windows_shim_handler_t h = binding.profile->exports[i].handler;
        if (id == want_ids[0]) h_alloc = h;
        if (id == want_ids[1]) h_free = h;
        if (id == want_ids[2]) h_build = h;
        if (id == want_ids[3]) h_map = h;
        if (id == want_ids[4]) h_unmap = h;
        if (id == DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL) h_exfree = h;
        if (id == DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL_WITH_TAG) h_exfreetag = h;
    }
    CHECK(h_alloc && h_free && h_build && h_map && h_unmap && h_exfree && h_exfreetag);
    g_scratch_stack = alloc_pool(inst, 512U);

    uint64_t dev_obj = 0; uint32_t dc = 0, dt = 0, ch = 0, fl = 0;
    CHECK(driver_compat_windows_shim_device_info(&binding, inst,
              module->entry_context.driver_object, 0U, &dev_obj, &dc, &dt, &ch, &fl) == 0);
    uint64_t file_object = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 0xD8U, &file_object) == 0);
    CHECK(driver_compat_windows_shim_prepare_file_object(inst, dev_obj, file_object) == 0);

    /* A. Real guest DriverEntry + real guest IOCTL paths. */
    uint8_t out[96];
    driver_compat_windows_request_result_t req;
    CHECK(run_mdl_ioctl(module, dev_obj, file_object, MDL_IOCTL_CODE, 1U, 0U, out, &req) == 0);
    CHECK(req.io_status == 0 && r32(out + 88U) == MDL_MAGIC);
    uint64_t g_buf = r64(out + 24U);
    uint64_t va_full = g_buf + 0x30U;
    uint32_t exp_off = (uint32_t)(va_full & 0xFFFULL);
    uint32_t exp_size = 48U + ((exp_off + 0x1F00U + 4095U) >> 12U) * 8U;
    CHECK(r32(out + 0U) == 1U && r32(out + 4U) == 0U && r32(out + 8U) == exp_size &&
          r32(out + 12U) == 4U);
    CHECK(r64(out + 16U) == r64(out + 32U) && r64(out + 32U) == va_full);
    CHECK(r32(out + 40U) == 0x1F00U && r32(out + 44U) == exp_off);
    puts("PASS HOST MDL real guest DriverEntry nonpaged build + inline MmGetSystemAddressForMdlSafe shared VA");

    for (uint32_t k = 1; k <= 4U; ++k) {
        uint64_t tok = (uint64_t)k * 3U;
        CHECK(run_mdl_ioctl(module, dev_obj, file_object, MDL_IOCTL_CODE, 2U,
                            (k << 8) | tok, out, &req) == 0);
        CHECK(req.io_status == 0 && r32(out + 0U) == k && r32(out + 32U) != 0 &&
              r32(out + 36U) == 0x99U);
        uint64_t freed_mdl = r64(out + 16U);
        CHECK(!heap_has(inst, freed_mdl) && heap_has(inst, g_buf));
    }
    puts("PASS HOST MDL real guest alloc->build->map inline->alias write->IoFreeMdl cycles keep buffer alive");

    CHECK(run_mdl_ioctl(module, dev_obj, file_object, MDL_IOCTL_CODE, 3U, 0U, out, &req) == 0);
    CHECK(req.io_status == 0 && r32(out + 0U) == 1U);
    CHECK(run_mdl_ioctl(module, dev_obj, file_object, MDL_IOCTL_BAD_CODE, 0U, 0U, out, &req) == 0);
    CHECK(req.io_status == (int32_t)0xC0000010U);
    puts("PASS HOST MDL real guest 6-arg MmMapLockedPagesSpecifyCache(KernelMode,no-bugcheck) returns NULL cleanly");

    /* B. Direct IoAllocateMdl header, parameter & IRP chain tests. */
    uint64_t ret = 0;
    uint64_t buf = alloc_pool(inst, 0x4000U);
    uint8_t pattern[64];
    for (int i = 0; i < 64; ++i) pattern[i] = (uint8_t)(0x50 + (i & 15));
    CHECK(driver_compat_x64_guest_copy_to(inst, buf + 0x100U, pattern, 64) == 0);

    CHECK(call_shim5(h_alloc, dctx, inst, buf + 0x30U, 0x1F00U, 0U, 0U, 0U, 0U, &ret) == 0 && ret != 0);
    uint64_t m_a = ret;
    uint8_t hdr[48];
    CHECK(driver_compat_x64_guest_copy_from(inst, m_a, hdr, 48) == 0);
    uint64_t ma_full = buf + 0x30U;
    uint32_t ma_off = (uint32_t)(ma_full & 0xFFFULL);
    uint32_t ma_size = 48U + ((ma_off + 0x1F00U + 4095U) >> 12U) * 8U;
    CHECK(r64(hdr) == 0U && r16(hdr + 8) == ma_size && r16(hdr + 10) == 0U &&
          r64(hdr + 16) == 0U && r64(hdr + 24) == 0U &&
          r64(hdr + 32) == (ma_full & ~0xFFFULL) &&
          r32(hdr + 40) == 0x1F00U && r32(hdr + 44) == ma_off);
    /* Buffer bytes untouched by allocate/build. */
    uint8_t back[64];
    CHECK(driver_compat_x64_guest_copy_from(inst, buf + 0x100U, back, 64) == 0);
    CHECK(memcmp(back, pattern, 64) == 0);

    uint32_t hcount = inst->heap_allocation_count;
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 0U, 0U, 0U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 0x100001U, 0U, 0U, 0U, 0U, &ret) == 0 && ret == 0U);
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 64U, 0U, 1U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 64U, 2U, 0U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 64U, 1U, 0U, 0U, 0U, &ret) != 0);
    set_irql(dctx, 3U);
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 64U, 0U, 0U, 0U, 0U, &ret) != 0);
    set_irql(dctx, 0U);
    CHECK(inst->heap_allocation_count == hcount);

    /* IRP chain via real IoAllocateMdl 5th stack arg. */
    uint64_t irp_a = alloc_pool(inst, 0xD0U), irp_empty = alloc_pool(inst, 0xD0U);
    uint8_t irph[0xD0] = {0}; w16(irph, 6U); w16(irph + 2, 0xD0U);
    CHECK(driver_compat_x64_guest_copy_to(inst, irp_a, irph, 0xD0U) == 0);
    CHECK(driver_compat_x64_guest_copy_to(inst, irp_empty, irph, 0xD0U) == 0);

    uint64_t a1, a2, a3;
    CHECK(call_shim5(h_alloc, dctx, inst, buf + 0x1000U, 0x400U, 0U, 0U, irp_a, 0U, &a1) == 0);
    CHECK(rg64(inst, irp_a + 8U) == a1 && rg64(inst, a1) == 0U);
    CHECK(call_shim5(h_alloc, dctx, inst, buf + 0x2000U, 0x400U, 1U, 0U, irp_a, 0U, &a2) == 0);
    CHECK(call_shim5(h_alloc, dctx, inst, buf + 0x2100U, 0x400U, 1U, 0U, irp_a, 0U, &a3) == 0);
    CHECK(rg64(inst, irp_a + 8U) == a1 && rg64(inst, a1) == a2 &&
          rg64(inst, a2) == a3 && rg64(inst, a3) == 0U);

    /* SecondaryBuffer=TRUE on Irp with NULL chain head fails without allocation. */
    hcount = inst->heap_allocation_count;
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 64U, 1U, 0U, irp_empty, 0U, &ret) != 0);
    CHECK(inst->heap_allocation_count == hcount);
    /* Bogus IRP pointer (not Type=6) fails. */
    CHECK(call_shim5(h_alloc, dctx, inst, buf, 64U, 0U, 0U, buf, 0U, &ret) != 0);

    /* Unlink middle then head then tail via IoFreeMdl. */
    CHECK(call_shim5(h_free, dctx, inst, a2, 0, 0, 0, 0, 0, &ret) == 0 && !heap_has(inst, a2));
    CHECK(rg64(inst, irp_a + 8U) == a1 && rg64(inst, a1) == a3 && heap_has(inst, a3));
    CHECK(call_shim5(h_free, dctx, inst, a1, 0, 0, 0, 0, 0, &ret) == 0 && !heap_has(inst, a1));
    CHECK(rg64(inst, irp_a + 8U) == a3);
    CHECK(call_shim5(h_free, dctx, inst, a3, 0, 0, 0, 0, 0, &ret) == 0 && !heap_has(inst, a3));
    CHECK(rg64(inst, irp_a + 8U) == 0U);

    /* Double free, non-MDL free, interior free, ExFreePool cross-free all fail. */
    CHECK(call_shim5(h_free, dctx, inst, a3, 0, 0, 0, 0, 0, &ret) != 0);
    CHECK(call_shim5(h_free, dctx, inst, buf, 0, 0, 0, 0, 0, &ret) != 0 && heap_has(inst, buf));
    CHECK(call_shim5(h_free, dctx, inst, m_a + 16U, 0, 0, 0, 0, 0, &ret) != 0 && heap_has(inst, m_a));
    CHECK(call_shim5(h_exfree, dctx, inst, m_a, 0, 0, 0, 0, 0, &ret) != 0 && heap_has(inst, m_a));
    CHECK(call_shim5(h_exfreetag, dctx, inst, m_a, MDL_POOL_TAG, 0, 0, 0, 0, &ret) != 0 && heap_has(inst, m_a));
    free_pool(inst, irp_a); free_pool(inst, irp_empty);
    puts("PASS HOST MDL IoAllocateMdl header, parameter rules, IRP chain link/unlink and cross-free guards");

    /* C. MmBuildMdlForNonPagedPool field semantics & storage checks. */
    CHECK(call_shim5(h_build, dctx, inst, m_a, 0, 0, 0, 0, 0, &ret) == 0);
    CHECK(driver_compat_x64_guest_copy_from(inst, m_a, hdr, 48) == 0);
    CHECK(r16(hdr + 10) == 0x4U && r64(hdr + 16) == 0U &&
          r64(hdr + 24) == buf + 0x30U && r64(hdr + 32) == ((buf + 0x30U) & ~0xFFFULL) &&
          r32(hdr + 40) == 0x1F00U && r32(hdr + 44) == ma_off);
    /* Inline MmGetSystemAddressForMdlSafe condition -> returns MappedSystemVa directly. */
    void *sys_va = (void *)(uintptr_t)((r16(hdr + 10) & (0x1U | 0x4U)) ? r64(hdr + 24) : 0U);
    CHECK(sys_va == (void *)(uintptr_t)(buf + 0x30U));
    /* Double build rejected; storage checks. */
    CHECK(call_shim5(h_build, dctx, inst, m_a, 0, 0, 0, 0, 0, &ret) != 0);
    CHECK(call_shim5(h_build, dctx, inst, 0x1234U, 0, 0, 0, 0, 0, &ret) != 0);

    uint64_t m_static = 0, m_freed = 0;
    CHECK(call_shim5(h_alloc, dctx, inst, 0x2000U, 0x100U, 0, 0, 0, 0, &m_static) == 0 && m_static);
    CHECK(call_shim5(h_build, dctx, inst, m_static, 0, 0, 0, 0, 0, &ret) != 0);
    CHECK(call_shim5(h_free, dctx, inst, m_static, 0, 0, 0, 0, 0, &ret) == 0);

    uint64_t tmpb = alloc_pool(inst, 0x200U);
    free_pool(inst, tmpb);
    CHECK(call_shim5(h_alloc, dctx, inst, tmpb, 0x100U, 0, 0, 0, 0, &m_freed) == 0 && m_freed);
    CHECK(call_shim5(h_build, dctx, inst, m_freed, 0, 0, 0, 0, 0, &ret) != 0);
    CHECK(call_shim5(h_free, dctx, inst, m_freed, 0, 0, 0, 0, 0, &ret) == 0);

    uint64_t m_drobj = 0;
    CHECK(call_shim5(h_alloc, dctx, inst, dctx->driver_object, 0x40U, 0, 0, 0, 0, &m_drobj) == 0);
    CHECK(call_shim5(h_build, dctx, inst, m_drobj, 0, 0, 0, 0, 0, &ret) != 0);
    CHECK(call_shim5(h_free, dctx, inst, m_drobj, 0, 0, 0, 0, 0, &ret) == 0);

    /* Tampered ByteCount fails closed and restored cleanly. */
    uint8_t bb[4]; w32(bb, 0x9999U); CHECK(driver_compat_x64_guest_copy_to(inst, m_a + 40U, bb, 4) == 0);
    CHECK(call_shim5(h_free, dctx, inst, m_a, 0, 0, 0, 0, 0, &ret) != 0);
    w32(bb, 0x1F00U); CHECK(driver_compat_x64_guest_copy_to(inst, m_a + 40U, bb, 4) == 0);
    puts("PASS HOST MDL MmBuildMdlForNonPagedPool header/flags/MappedSystemVa and non-pool rejection");

    /* D. MmMapLockedPagesSpecifyCache fail-closed & 6-arg stack slot precision. */
    uint64_t m_flags_before = rg64(inst, m_a + 24U); /* MappedSystemVa */
    /* BugCheckOnFailure=0 (arg5 @RSP+0x28), Priority=Normal|NoWrite (arg6 @RSP+0x30) -> NULL. */
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 1U, 0U, 0U, 16U | 0x80000000U, &ret) == 0 && ret == 0U);
    /* Priority slot garbage GuardPtes but BugCheckOnFailure=0 -> -1 (proves arg6 read at +0x30). */
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 1U, 0U, 0U, 0x20000000U, &ret) != 0);
    /* BugCheckOnFailure=1 at arg6 slot while arg5=0 -> still NULL (proves arg5 at +0x28). */
    /* Use clean distinct values without mixing into arg5/arg6 confusion: */
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 1U, 0U, 0U, 0x40000010ULL, &ret) == 0 && ret == 0U);
    /* BugCheckOnFailure=1 at arg5 -> -1 (no fake success / no host bugcheck). */
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 1U, 0U, 1U, 0U, &ret) != 0);
    /* UserMode at IRQL 0 and IRQL 1 -> -1 (SEH contract not emulated, never returns NULL). */
    CHECK(call_shim5(h_map, dctx, inst, m_a, 1U, 1U, 0U, 0U, 0U, &ret) != 0);
    set_irql(dctx, 1U);
    CHECK(call_shim5(h_map, dctx, inst, m_a, 1U, 1U, 0U, 0U, 0U, &ret) != 0);
    dctx->current_irql = 2U; /* UserMode exceeds APC_LEVEL(1); KernelMode at DISPATCH(2) allowed to reach NULL rule. */
    CHECK(call_shim5(h_map, dctx, inst, m_a, 1U, 1U, 0U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 1U, 0U, 0U, 0U, &ret) == 0 && ret == 0U);
    dctx->current_irql = 3U; /* KernelMode exceeds DISPATCH_LEVEL(2). */
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 1U, 0U, 0U, 0U, &ret) != 0);
    set_irql(dctx, 0U);
    CHECK(call_shim5(h_map, dctx, inst, m_a, 2U, 1U, 0U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 6U, 0U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_map, dctx, inst, m_a, 0U, 0xFFFFFFFFU, 0U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_map, dctx, inst, 0x12345U, 0U, 1U, 0U, 0U, 0U, &ret) != 0);
    CHECK(call_shim5(h_map, dctx, inst, buf, 0U, 1U, 0U, 0U, 0U, &ret) != 0);
    CHECK(rg64(inst, m_a + 24U) == m_flags_before);
    CHECK(driver_compat_x64_guest_copy_from(inst, m_a, hdr, 48) == 0 && r16(hdr + 10) == 0x4U);
    puts("PASS HOST MDL MmMapLockedPagesSpecifyCache fail-closed and stack arg5/arg6 precision");

    /* E. MmUnmapLockedPages always fails closed without touching buffer/MDL. */
    CHECK(call_shim5(h_unmap, dctx, inst, m_flags_before, m_a, 0, 0, 0, 0, &ret) != 0);
    CHECK(call_shim5(h_unmap, dctx, inst, 0x1234U, m_a, 0, 0, 0, 0, &ret) != 0);
    CHECK(call_shim5(h_unmap, dctx, inst, m_flags_before, buf, 0, 0, 0, 0, &ret) != 0);
    CHECK(rg64(inst, m_a + 24U) == m_flags_before && heap_has(inst, buf));

    /* Nonpaged-built MDL can be freed directly with IoFreeMdl (no unmap needed). */
    CHECK(call_shim5(h_free, dctx, inst, m_a, 0, 0, 0, 0, 0, &ret) == 0 && !heap_has(inst, m_a));
    CHECK(heap_has(inst, buf));
    free_pool(inst, buf);
    CHECK(!heap_has(inst, buf));
    puts("PASS HOST MDL MmUnmapLockedPages fail-closed and IoFreeMdl(buffer-ownership preserved)");

    /* F. Free our direct Host scratch objects and run real DriverUnload cleanly. */
    free_pool(inst, g_scratch_stack); g_scratch_stack = 0;
    CHECK(driver_compat_x64_guest_heap_free_quiescent(inst, file_object) == 0);

    /* Measure remaining allocations from fixture (g_m1 + g_buf + device object etc.)
     * by confirming heap block count drops after DriverUnload. */
    uint32_t mdl_tag_blocks_before = 0, mdl_tag_blocks_after = 0;
    for (uint32_t i = 0; i < inst->heap_allocation_count; ++i)
        if (inst->heap_allocations[i].allocation_tag == MDL_POOL_TAG) ++mdl_tag_blocks_before;
    CHECK(mdl_tag_blocks_before == 1U && heap_has(inst, g_buf));
    CHECK(driver_compat_windows_module_stop(module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t steps = 0; steps < 1000000U &&
         module->state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++steps) {
        driver_compat_windows_module_step(module);
    }
    CHECK(module->state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(inst->fault == DRIVER_COMPAT_X64_FAULT_NONE);
    for (uint32_t i = 0; i < inst->heap_allocation_count; ++i)
        if (inst->heap_allocations[i].allocation_tag == MDL_POOL_TAG) ++mdl_tag_blocks_after;
    CHECK(mdl_tag_blocks_after == 0U && !heap_has(inst, g_buf));
    puts("PASS HOST MDL real guest DriverUnload frees g_m1 MDL and pool buffer cleanly");

    /* G. Seven negative fixtures run in DBT guest and fault with hostcall fault = 7. */
    char pathbuf[512];
    for (uint32_t n = 1; n <= 7U; ++n) {
        snprintf(pathbuf, sizeof(pathbuf), "%s/wdm_mdl_neg%u.sys", fixture_dir, n);
        run_negative_fixture_guest(pathbuf, n);
    }

    free(image); free(gstore); free(bounds); free(inst); free(module); free(dctx);
    puts("ALL HOST MDL model checks passed (context ABI 32 / context size unchanged; NOT OS QEMU evidence)");
    return 0;
}
