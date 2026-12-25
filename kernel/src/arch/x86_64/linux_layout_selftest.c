#include "linux_layout_selftest.h"

#include "apic.h"
#include "../../kprintf.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../sched/sched.h"
#include "../../string.h"

#define LAYOUT_CODE_VA 0x0000000000400000ULL
#define LAYOUT_DATA_VA 0x0000000000500000ULL
#define LAYOUT_STACK_TOP 0x0000000000600000ULL
#define LAYOUT_BASE 0x0000001000000000ULL
#define LAYOUT_RESERVE_BYTES 0x67ef0000ULL
#define LAYOUT_FREE_BASE 0x0000002000000000ULL

extern const uint8_t linux_mmap_payload_blob[];
extern const uint8_t linux_mmap_payload_blob_end[];

static void layout_wait_quiesced(uint64_t group_id) {
    uint64_t deadline = apic_ticks() + 300U;
    int quiesced = 0;
    while (apic_ticks() < deadline) {
        sched_lock();
        quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (quiesced) return;
        sched_yield();
    }
    if (!quiesced) {
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
        kpanic("linux layout selftest thread did not quiesce");
    }
}

void linux_layout_selftest(void) {
    uint64_t pml4 = vmm_create_addrspace();
    uint64_t code = pmm_alloc_user_frames(1);
    uint64_t data = pmm_alloc_user_frames(1);
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!pml4 || !code || !data || !stack)
        kpanic("linux layout selftest allocation failed");
    memset((void *)pmm_phys_to_virt(code), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(data), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(stack), 0, PAGE_SIZE);
    size_t payload_size =
        (size_t)(linux_mmap_payload_blob_end - linux_mmap_payload_blob);
    if (!payload_size || payload_size > PAGE_SIZE)
        kpanic("linux layout selftest payload size invalid");
    memcpy((void *)pmm_phys_to_virt(code), linux_mmap_payload_blob,
           payload_size);
    if (vmm_map_user_owned_code(pml4, LAYOUT_CODE_VA, code) != 0 ||
        vmm_map_user_owned(pml4, LAYOUT_DATA_VA, data, 1) != 0 ||
        vmm_map_user_owned(pml4, LAYOUT_STACK_TOP - PAGE_SIZE, stack,
                           1) != 0)
        kpanic("linux layout selftest mapping failed");

    thread_t *task = thread_create_user(
        "linux-layout-selftest", LAYOUT_CODE_VA, LAYOUT_STACK_TOP, pml4,
        0, 0);
    if (!task || thread_set_linux_x86_64_abi(task) != 0 ||
        thread_start(task) != 0) {
        if (task) {
            sched_lock();
            (void)sched_kill_user_group_locked(task->group_id);
            sched_unlock();
        }
        kpanic("linux layout selftest thread could not start");
    }
    layout_wait_quiesced(task->group_id);

    const volatile uint64_t *result =
        (const volatile uint64_t *)pmm_phys_to_virt(data);
    if (result[0] != LAYOUT_BASE ||
        result[1] != (uint64_t)(int64_t)-17 ||
        result[2] != LAYOUT_BASE ||
        result[3] != 0x1122334455667788ULL ||
        result[4] != 0U ||
        result[5] != 0xaabbccddeeff0011ULL ||
        result[6] != LAYOUT_FREE_BASE ||
        result[7] != (uint64_t)(int64_t)-17 ||
        result[8] != 0U ||
        result[9] != (uint64_t)(int64_t)-17) {
        kprintf("linux layout results: reserve=%lx norep1=%lx fixed=%lx magic=%lx mprot=%lx magic2=%lx norep2=%lx norep3=%lx munmap=%lx code_norep=%lx\n",
                (uint64_t)result[0], (uint64_t)result[1],
                (uint64_t)result[2], (uint64_t)result[3],
                (uint64_t)result[4], (uint64_t)result[5],
                (uint64_t)result[6], (uint64_t)result[7],
                (uint64_t)result[8], (uint64_t)result[9]);
        kpanic("linux layout selftest result mismatch");
    }
    kprintf("linux layout: lazy PROT_NONE/MAP_NORESERVE reservation PASS (base=%lx bytes=%lx)\n",
            (uint64_t)result[0], (uint64_t)LAYOUT_RESERVE_BYTES);
    kprintf("linux layout: MAP_FIXED_NOREPLACE EEXIST-on-collision/free-map PASS\n");
    kprintf("linux layout: MAP_FIXED commit/mprotect/munmap of lazy reservation PASS\n");
}
