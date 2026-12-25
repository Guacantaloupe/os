/*
 * HOST model test (not OS runtime evidence) for the WDM namespace/symlink slice.
 * Checks profile registration, in-guest DriverEntry self-checks, link-to-index
 * resolution behind an unnamed chain head, parameter/IRQL/capacity boundaries,
 * old context ABI version rejection, and module_destroy link-leak refusal.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"
#include "../kernel/src/arch/x86_64/pe.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

#define NS_STATUS_INVALID_PARAM 0xC000000DU
#define NS_STATUS_NAME_INVALID  0xC0000033U
#define NS_STATUS_NOT_FOUND     0xC0000034U
#define NS_STATUS_COLLISION     0xC0000035U
#define NS_STATUS_NO_RESOURCE   0xC000009AU
#define ARR_UNITS(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static uint32_t g_entry_rip = 0U;

static int invoke_shim2(driver_compat_windows_shim_binding_t *binding,
                        driver_compat_x64_instance_t *guest, uint32_t shim_id,
                        uint64_t a1, uint64_t a2, uint64_t *ret) {
    __typeof__(guest->gpr[DRIVER_COMPAT_X64_RCX]) saved_rcx = guest->gpr[DRIVER_COMPAT_X64_RCX];
    __typeof__(guest->gpr[DRIVER_COMPAT_X64_RDX]) saved_rdx = guest->gpr[DRIVER_COMPAT_X64_RDX];
    __typeof__(guest->rip) saved_rip = guest->rip;
    __typeof__(guest->state) saved_state = guest->state;
    __typeof__(guest->fault) saved_fault = guest->fault;
    __typeof__(guest->pending_hostcall_id) saved_pending = guest->pending_hostcall_id;
    __typeof__(guest->pending_hostcall_next_rip) saved_next = guest->pending_hostcall_next_rip;
    __typeof__(guest->hostcall_count) saved_count = guest->hostcall_count;
    __typeof__(guest->hostcall_ids[0]) saved_id0 = guest->hostcall_ids[0];
    __typeof__(guest->hostcall_profile_id) saved_profile = guest->hostcall_profile_id;
    __typeof__(guest->gpr[DRIVER_COMPAT_X64_RAX]) saved_rax = guest->gpr[DRIVER_COMPAT_X64_RAX];
    __typeof__(guest->rflags) saved_rflags = guest->rflags;

    guest->gpr[DRIVER_COMPAT_X64_RCX] = a1;
    guest->gpr[DRIVER_COMPAT_X64_RDX] = a2;
    guest->rip = g_entry_rip;
    guest->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
    guest->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    guest->hostcall_profile_id = binding->profile_id;
    guest->hostcall_count = 1U;
    guest->hostcall_ids[0] = shim_id;
    guest->pending_hostcall_id = shim_id;
    guest->pending_hostcall_next_rip = (uint32_t)guest->code_size;
    int rc = driver_compat_windows_shim_dispatch_hostcall(binding, guest);
    *ret = guest->gpr[DRIVER_COMPAT_X64_RAX];

    guest->gpr[DRIVER_COMPAT_X64_RCX] = saved_rcx;
    guest->gpr[DRIVER_COMPAT_X64_RDX] = saved_rdx;
    guest->rip = saved_rip;
    guest->state = saved_state;
    guest->fault = saved_fault;
    guest->pending_hostcall_id = saved_pending;
    guest->pending_hostcall_next_rip = saved_next;
    guest->hostcall_count = saved_count;
    guest->hostcall_ids[0] = saved_id0;
    guest->hostcall_profile_id = saved_profile;
    guest->gpr[DRIVER_COMPAT_X64_RAX] = saved_rax;
    guest->rflags = saved_rflags;
    return rc;
}

static int write_us(driver_compat_x64_instance_t *instance,
                    uint64_t desc_addr, uint64_t buf_addr,
                    const uint16_t *chars, uint32_t units) {
    uint8_t desc[16] = {0};
    for (uint32_t i = 0; i < units; ++i) {
        uint8_t pair[2];
        put_u16(pair, chars[i]);
        if (driver_compat_x64_guest_copy_to(instance, buf_addr + i * 2U,
                                            pair, 2) != 0)
            return -1;
    }
    uint16_t len_bytes = (uint16_t)(units * 2U);
    put_u16(desc, len_bytes);
    put_u16(desc + 2, len_bytes);
    uint64_t b = buf_addr;
    for (int i = 0; i < 8; ++i) desc[8 + i] = (uint8_t)(b >> (8 * i));
    return driver_compat_x64_guest_copy_to(instance, desc_addr, desc, 16);
}

static int run_one(driver_compat_windows_module_t *module, uint64_t dev, uint32_t major) {
    uint64_t fo = 0, irp = 0;
    if (driver_compat_x64_guest_heap_alloc_quiescent(module->instance, 0xD8U, &fo) != 0 ||
        driver_compat_x64_guest_heap_alloc_quiescent(module->instance, 0x118U, &irp) != 0)
        return -1;
    int rc = -1;
    if (driver_compat_windows_shim_prepare_file_object(
            module->instance, dev, fo) != 0 ||
        driver_compat_windows_shim_prepare_dispatch_irp(
            module->instance, dev, fo, major, 0, 0, 0, 0, irp) != 0 ||
        driver_compat_windows_module_dispatch(module, major, dev, irp,
            DRIVER_COMPAT_X64_FUEL_MAX) != 0)
        goto done;
    for (uint32_t steps = 0;
         module->state == DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING && steps < 1000000U;
         ++steps) {
        driver_compat_windows_module_step_result_t st =
            driver_compat_windows_module_step(module);
        if (st == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            st == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            goto done;
    }
    {
        driver_compat_windows_request_result_t r;
        memset(&r, 0, sizeof(r));
        if (module->state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE &&
            driver_compat_windows_module_take_request_result(module, &r) == 0 &&
            r.dispatch_status == 0 && r.io_status == 0)
            rc = 0;
    }
done:
    (void)driver_compat_x64_guest_heap_free_quiescent(module->instance, fo);
    (void)driver_compat_x64_guest_heap_free_quiescent(module->instance, irp);
    return rc;
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "build/windows-wdm-namespace-fixture/wdm_ns.sys";
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    CHECK(fseek(f, 0, SEEK_END) == 0);
    long len = ftell(f);
    CHECK(len > 0 && fseek(f, 0, SEEK_SET) == 0);
    uint8_t *image = malloc((size_t)len);
    CHECK(image && fread(image, 1U, (size_t)len, f) == (size_t)len);
    fclose(f);

    pe64_image_info_t info;
    CHECK(pe64_inspect_image(image, (uint64_t)len, &info) == 0);
    CHECK(info.subsystem == PE64_SUBSYSTEM_NATIVE);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    const char *five_imports[5] = {
        "IoCreateDevice", "IoDeleteDevice", "IoCreateSymbolicLink",
        "IoDeleteSymbolicLink", "IofCompleteRequest",
    };
    for (int i = 0; i < 5; ++i) {
        uint32_t sid = 0;
        CHECK(driver_compat_windows_shim_resolve(
                  &binding, "ntoskrnl.exe", five_imports[i], 0, 0, &sid) == 0);
        CHECK(sid != 0);
    }
    puts("PASS HOST MODEL 5 ntoskrnl imports resolved in profile");

    uint64_t thunks = (uint64_t)DRIVER_COMPAT_X64_HOSTCALL_MAX *
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    uint64_t cap = (uint64_t)info.image_size + thunks +
        DRIVER_COMPAT_X64_HEAP_SIZE + DRIVER_COMPAT_X64_STACK_SIZE + 47U;
    uint32_t bcap = (uint32_t)((info.image_size + thunks + 7U) / 8U);
    uint8_t *gstore = calloc(1U, (size_t)cap);
    uint8_t *bounds = calloc(1U, bcap);
    driver_compat_x64_instance_t *inst = calloc(1U, sizeof(*inst));
    driver_compat_windows_module_t module = DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    driver_compat_windows_driver_context_t dctx;
    memset(&dctx, 0, sizeof(dctx));
    dctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    dctx.device_cap_handle = UINT32_MAX;
    dctx.mmio_cap_handle = UINT32_MAX;
    dctx.bar_index = UINT32_MAX;
    dctx.dma_broker_cap_handle = UINT32_MAX;
    dctx.dma_address_bits = 32U;
    CHECK(dctx.abi_version == 31U);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &binding, &dctx) == 0);

    CHECK(driver_compat_windows_module_load(
              &module, &binding, inst, gstore, (uint32_t)cap,
              bounds, bcap, image, (uint64_t)len) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              inst, image, (uint64_t)len, 0x0000123456789ABCULL) == 0);
    static const uint16_t svc[] = {
        'K', 'i', 'm', 'i', 'W', 'd', 'm', 'N', 's',
    };
    CHECK(driver_compat_windows_module_start(
              &module, svc, 9U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U; ++i) {
        driver_compat_windows_module_step_result_t st =
            driver_compat_windows_module_step(&module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE &&
          module.entry_status == 0 && dctx.current_irql == 0U);

    uint64_t dev0 = 0, dev1 = 0;
    uint32_t total = 0, t1 = 0, c1 = 0, f1 = 0;
    CHECK(driver_compat_windows_shim_device_info(
              &binding, inst, module.entry_context.driver_object, 0U,
              &dev0, &total, &t1, &c1, &f1) == 0 && total == 2U);
    uint32_t tot1 = 0, ty1 = 0, c2 = 0, f2 = 0;
    CHECK(driver_compat_windows_shim_device_info(
              &binding, inst, module.entry_context.driver_object, 1U,
              &dev1, &tot1, &ty1, &c2, &f2) == 0 && dev1 && dev1 != dev0 && tot1 == 2U);

    static const uint16_t fold_name[] = {
        0x5C, 'D', 'o', 's', 'D', 'e', 'v', 'i', 'c', 'e', 's', 0x5C,
        'K', 'I', 'M', 'I', 'W', 'D', 'M', 'N', 'S',
    };
    uint32_t st_out = 0, idx_out = 0xFFU;
    CHECK(driver_compat_windows_shim_resolve_named_device(
              &binding, inst, module.entry_context.driver_object,
              fold_name, ARR_UNITS(fold_name), &st_out, &idx_out) == 0);
    CHECK(st_out == 0U && idx_out == 1U); /* named device behind unnamed head */
    CHECK(run_one(&module, dev1, DRIVER_COMPAT_WINDOWS_MAJOR_CREATE) == 0);
    puts("PASS HOST MODEL OPEN_NAMED resolution maps link to device index 1 (not head index 0)");

    static const uint16_t mixed_dev_name[] = {
        0x5C, 'd', 'E', 'V', 'i', 'C', 'e', 0x5C,
        'k', 'I', 'm', 'I', 'w', 'D', 'm', 'N', 's',
    };
    CHECK(driver_compat_windows_shim_resolve_named_device(
              &binding, inst, module.entry_context.driver_object,
              mixed_dev_name, ARR_UNITS(mixed_dev_name), &st_out, &idx_out) == 0);
    CHECK(st_out == 0U && idx_out == 1U);
    static const uint16_t missing_dev_name[] = {
        0x5C, 'D', 'e', 'v', 'i', 'c', 'e', 0x5C, 'M', 'i', 's', 's', 'i', 'n', 'g',
    };
    idx_out = 0xFFU;
    CHECK(driver_compat_windows_shim_resolve_named_device(
              &binding, inst, module.entry_context.driver_object,
              missing_dev_name, ARR_UNITS(missing_dev_name), &st_out, &idx_out) == 0);
    CHECK(st_out == 0xC0000034U && idx_out == 0U);
    static const uint16_t trailing_dev_slash[] = {
        0x5C, 'D', 'e', 'v', 'i', 'c', 'e', 0x5C, 'X', 0x5C,
    };
    CHECK(driver_compat_windows_shim_resolve_named_device(
              &binding, inst, module.entry_context.driver_object,
              trailing_dev_slash, ARR_UNITS(trailing_dev_slash), &st_out, &idx_out) == 0);
    CHECK(st_out == 0xC0000033U && idx_out == 0U);
    CHECK(driver_compat_windows_shim_resolve_named_device(
              &binding, inst, module.entry_context.driver_object + 0x150ULL,
              mixed_dev_name, ARR_UNITS(mixed_dev_name), &st_out, &idx_out) == 0);
    CHECK(st_out == 0xC0000034U);
    puts("PASS HOST MODEL OPEN_NAMED direct \\Device\\ lookup (mixed case, scope, negatives)");

    g_entry_rip = (uint32_t)module.entry_result.major_function[
        DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL];
    CHECK(g_entry_rip && driver_compat_x64_is_verified_entry(inst, g_entry_rip));
    uint64_t bug_ret = 0x11111111ULL;
    CHECK(invoke_shim2(&binding, inst,
                       DRIVER_COMPAT_WINDOWS_SHIM_KE_BUG_CHECK_EX,
                       0xdead0001ULL, 0U, &bug_ret) != 0);
    puts("PASS HOST MODEL KeBugCheckEx fail-closed (never returns to guest)");
    /* Scratch guest memory for UNICODE_STRING descriptors and buffers. */
    uint64_t scratch = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 16384U, &scratch) == 0);
    uint64_t next_buf = scratch + 4096U;
    const uint64_t create_sid = DRIVER_COMPAT_WINDOWS_SHIM_IO_CREATE_SYMBOLIC_LINK;
    const uint64_t delete_sid = DRIVER_COMPAT_WINDOWS_SHIM_IO_DELETE_SYMBOLIC_LINK;

    /* Collision via hostcall. */
    static const uint16_t dup_case[] = {
        0x5C, 'D', 'O', 'S', 'D', 'E', 'V', 'I', 'C', 'E', 'S', 0x5C,
        'k', 'i', 'm', 'i', 'w', 'd', 'm', 'n', 's',
    };
    uint64_t d1 = scratch, d2 = scratch + 0x40U;
    CHECK(write_us(inst, d1, next_buf, dup_case, ARR_UNITS(dup_case)) == 0);
    uint64_t buf2 = next_buf + 512U;
    static const uint16_t dev_target[] = {
        0x5C, 'D', 'e', 'v', 'i', 'c', 'e', 0x5C,
        'K', 'i', 'm', 'i', 'W', 'd', 'm', 'N', 's',
    };
    CHECK(write_us(inst, d2, buf2, dev_target, ARR_UNITS(dev_target)) == 0);
    uint64_t ret = 0;
    CHECK(invoke_shim2(&binding, inst, (uint32_t)create_sid, d1, d2, &ret) == 0);
    CHECK((uint32_t)ret == NS_STATUS_COLLISION);

    /* Target name mismatch (unnamed/unknown device name). */
    static const uint16_t link_probe[] = {
        0x5C, 'D', 'o', 's', 'D', 'e', 'v', 'i', 'c', 'e', 's', 0x5C,
        'U', 'n', 'n', 'a', 'm', 'e', 'd', 'P', 'r', 'o', 'b', 'e',
    };
    static const uint16_t target_unknown[] = {
        0x5C, 'D', 'e', 'v', 'i', 'c', 'e', 0x5C,
        'N', 'o', 'S', 'u', 'c', 'h', 'D', 'e', 'v', 'X', 'Y', 'Z',
    };
    uint64_t d3 = scratch + 0x80U, d4 = scratch + 0xC0U;
    CHECK(write_us(inst, d3, next_buf + 1024U, link_probe, ARR_UNITS(link_probe)) == 0);
    CHECK(write_us(inst, d4, next_buf + 1536U, target_unknown, ARR_UNITS(target_unknown)) == 0);
    CHECK(invoke_shim2(&binding, inst, (uint32_t)create_sid, d3, d4, &ret) == 0);
    CHECK((uint32_t)ret == NS_STATUS_NAME_INVALID);
    CHECK(invoke_shim2(&binding, inst, (uint32_t)delete_sid, d3, 0, &ret) == 0);
    CHECK((uint32_t)ret == NS_STATUS_NOT_FOUND);

    /* Odd Length descriptor -> parameter invalid. */
    uint8_t odd_desc[16] = {0};
    put_u16(odd_desc, 7U);
    put_u16(odd_desc + 2, 64U);
    for (int i = 0; i < 8; ++i) odd_desc[8 + i] = (uint8_t)((next_buf) >> (8 * i));
    uint64_t d_odd = scratch + 0x100U;
    CHECK(driver_compat_x64_guest_copy_to(inst, d_odd, odd_desc, 16) == 0);
    CHECK(invoke_shim2(&binding, inst, (uint32_t)create_sid, d_odd, d2, &ret) == 0);
    CHECK((uint32_t)ret == NS_STATUS_INVALID_PARAM);

    /* IRQL negative: current_irql=2 rejects create and delete with INVALID_PARAMETER. */
    dctx.current_irql = 2U;
    dctx.irql_depth = 1U;
    dctx.irql_stack[0] = 2U;
    CHECK(invoke_shim2(&binding, inst, (uint32_t)create_sid, d3, d2, &ret) == 0);
    CHECK((uint32_t)ret == NS_STATUS_INVALID_PARAM);
    static const uint16_t main_link[] = {
        0x5C, 'D', 'o', 's', 'D', 'e', 'v', 'i', 'c', 'e', 's', 0x5C,
        'K', 'i', 'm', 'i', 'W', 'd', 'm', 'N', 's',
    };
    uint64_t d_main = scratch + 0x140U;
    CHECK(write_us(inst, d_main, next_buf + 2048U, main_link, ARR_UNITS(main_link)) == 0);
    CHECK(invoke_shim2(&binding, inst, (uint32_t)delete_sid, d_main, 0, &ret) == 0);
    CHECK((uint32_t)ret == NS_STATUS_INVALID_PARAM);
    dctx.current_irql = 0U;
    dctx.irql_depth = 0U;
    dctx.irql_stack[0] = 0U;
    CHECK(driver_compat_windows_shim_resolve_named_device(
              &binding, inst, module.entry_context.driver_object,
              fold_name, ARR_UNITS(fold_name), &st_out, &idx_out) == 0 && st_out == 0U);

    /* Capacity full: fill slots 1..15 with valid synthetic active links. */
    for (uint32_t i = 1; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i) {
        driver_compat_windows_symbolic_link_entry_t *s = &dctx.namespace_links[i];
        memset(s, 0, sizeof(*s));
        s->link_name_units = 13U;
        s->target_name_units = 5U;
        s->target_device_object = dev1;
        for (uint32_t k = 0; k < 12U; ++k) s->link_name[k] = fold_name[k];
        s->link_name[12] = (uint16_t)('A' + i);
        s->target_device_name[0] = (uint16_t)'A';
        s->active = 1U;
    }
    static const uint16_t overflow_name[] = {
        0x5C, 'D', 'o', 's', 'D', 'e', 'v', 'i', 'c', 'e', 's', 0x5C,
        'O', 'v', 'e', 'r', 'f', 'l', 'o', 'w',
    };
    uint64_t d_ov = scratch + 0x180U;
    CHECK(write_us(inst, d_ov, next_buf + 2500U, overflow_name, ARR_UNITS(overflow_name)) == 0);
    CHECK(invoke_shim2(&binding, inst, (uint32_t)create_sid, d_ov, d2, &ret) == 0);
    CHECK((uint32_t)ret == NS_STATUS_NO_RESOURCE);
    for (uint32_t i = 1; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i)
        memset(&dctx.namespace_links[i], 0, sizeof(dctx.namespace_links[i]));
    puts("PASS HOST MODEL collision/target-mismatch/param/IRQL/table-full negatives");

    /* Old context ABI version rejected by set_driver_context. */
    driver_compat_windows_shim_binding_t b_old;
    driver_compat_windows_driver_context_t old_ctx;
    memset(&old_ctx, 0, sizeof(old_ctx));
    old_ctx.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION - 1U;
    CHECK(driver_compat_windows_shim_binding_init(
              &b_old,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &b_old, &old_ctx) != 0);
    puts("PASS HOST MODEL old context ABI version rejected");

    CHECK(driver_compat_x64_guest_heap_free_quiescent(inst, scratch) == 0);

    /* Refused dispatch (NULL or unverified MajorFunction entry) must not leave
     * io_context.magic populated, otherwise later IRPs and module_stop wedge. */
    {
        uint64_t rfo = 0, rirp = 0, rbuf = 0;
        CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 0xD8U, &rfo) == 0);
        CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 0x118U, &rirp) == 0);
        CHECK(driver_compat_x64_guest_heap_alloc_quiescent(inst, 64U, &rbuf) == 0);
        uint32_t major_dc = DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL;
        uint64_t saved_cb = module.entry_result.major_function[major_dc];
        CHECK(saved_cb != 0);
        CHECK(driver_compat_windows_shim_prepare_file_object(inst, dev1, rfo) == 0);
        CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
                  inst, dev1, rfo, major_dc, 0x222800U, 16U, 16U, rbuf, rirp) == 0);
        module.entry_result.major_function[major_dc] = 0U;
        CHECK(driver_compat_windows_module_dispatch(
                  &module, major_dc, dev1, rirp, DRIVER_COMPAT_X64_FUEL_MAX) == -1);
        CHECK(module.io_context.magic == 0U &&
              module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE &&
              module.binding.operation_context == 0);
        module.entry_result.major_function[major_dc] = rirp; /* unverified entry */
        CHECK(driver_compat_windows_module_dispatch(
                  &module, major_dc, dev1, rirp, DRIVER_COMPAT_X64_FUEL_MAX) == -1);
        CHECK(module.io_context.magic == 0U &&
              module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
        module.entry_result.major_function[major_dc] = saved_cb;
        CHECK(driver_compat_x64_guest_heap_free_quiescent(inst, rbuf) == 0);
        CHECK(driver_compat_x64_guest_heap_free_quiescent(inst, rirp) == 0);
        CHECK(driver_compat_x64_guest_heap_free_quiescent(inst, rfo) == 0);
    }
    puts("PASS HOST MODEL refused NULL/unverified dispatch leaves io_context clean");

    /* Clean unload via module_stop: DriverUnload removes link and both devices. */
    int close_rc = run_one(&module, dev1, DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE);
    if (close_rc != 0) fprintf(stderr, "close_rc=%d\n", close_rc);
    CHECK(close_rc == 0);
    CHECK(driver_compat_windows_module_stop(
              &module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t i = 0; i < 1000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++i) {
        driver_compat_windows_module_step_result_t st =
            driver_compat_windows_module_step(&module);
        CHECK(st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              st != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED &&
          inst->fault == DRIVER_COMPAT_X64_FAULT_NONE);
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i)
        CHECK(dctx.namespace_links[i].active == 0U);

    /* module_destroy leak gate: inject active link and verify refusal then clear. */
    dctx.namespace_links[3].active = 1U;
    dctx.namespace_links[3].link_name_units = 13U;
    dctx.namespace_links[3].target_name_units = 5U;
    dctx.namespace_links[3].target_device_object = dev1;
    dctx.namespace_links[3].link_name[0] = 0x5C;
    CHECK(driver_compat_windows_module_destroy(&module) != 0);
    CHECK(module.instance == inst && module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    memset(&dctx.namespace_links[3], 0, sizeof(dctx.namespace_links[3]));
    /* Leave a dummy device-name entry to verify clear_driver_context zeroes it too. */
    dctx.namespace_devices[0].active = 1U;
    dctx.namespace_devices[0].device_object = dev1;
    dctx.namespace_devices[0].driver_object = module.entry_context.driver_object;
    dctx.namespace_devices[0].name_units = 8U;
    CHECK(driver_compat_windows_module_destroy(&module) == 0);
    CHECK(dctx.namespace_devices[0].active == 0U &&
          dctx.namespace_links[3].active == 0U);
    puts("PASS HOST MODEL module_destroy link-leak refusal and clear on destroy");
    puts("PASS HOST MODEL WDM namespace/symbolic-link slice (not OS runtime evidence)");

    free(gstore); free(bounds); free(inst); free(image);
    return 0;
}
