#include "x86_compat.h"
#include "x86_wow64_compat_selftest.h"

#include "apic.h"
#include "../../kprintf.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../sched/sched.h"
#include "../../string.h"

/* Low user addresses so compatibility-mode EIP/ESP are unambiguous. Each
 * phase uses its own address space; the data page holds test results. */
#define COMPAT_CODE_VA 0x0000000000400000ULL
#define COMPAT_DATA_VA 0x0000000000500000ULL
#define COMPAT_STACK_TOP 0x0000000000600000ULL

/* 32-bit user payload, assembled from the i386 source in this change's test
 * notes. It exercises: compat-mode entry, register/stack/flag preservation
 * across int 0x80(getpid), visible CS/SS/DS, set_thread_area (GDT TLS entry
 * 0x63 for FS), reading through fs: with the descriptor base, get_thread_area
 * readback, and exit through int 0x80. */
static const uint8_t compat32_payload[] = {
    0xc7, 0x05, 0x00, 0x00, 0x50, 0x00, 0x44, 0x33, 0x22, 0x11,
    0xbb, 0x0d, 0xf0, 0xad, 0x0b,
    0xb9, 0xef, 0xbe, 0x00, 0x00,
    0x51,
    0x5a,
    0x89, 0x15, 0x04, 0x00, 0x50, 0x00,
    0xf9,
    0xb8, 0x14, 0x00, 0x00, 0x00,
    0xcd, 0x80,
    0xa3, 0x08, 0x00, 0x50, 0x00,
    0x0f, 0x92, 0xc0,
    0x0f, 0xb6, 0xc0,
    0xa3, 0x18, 0x00, 0x50, 0x00,
    0x89, 0x1d, 0x0c, 0x00, 0x50, 0x00,
    0x89, 0x25, 0x10, 0x00, 0x50, 0x00,
    0xc7, 0x05, 0x14, 0x00, 0x50, 0x00, 0xef, 0xbe, 0xad, 0xde,
    0x66, 0x8c, 0xc8,
    0x0f, 0xb7, 0xc0,
    0xa3, 0x1c, 0x00, 0x50, 0x00,
    0x66, 0x8c, 0xd0,
    0x0f, 0xb7, 0xc0,
    0xa3, 0x20, 0x00, 0x50, 0x00,
    0x66, 0x8c, 0xd8,
    0x0f, 0xb7, 0xc0,
    0xa3, 0x24, 0x00, 0x50, 0x00,
    0xc7, 0x05, 0x40, 0x00, 0x50, 0x00, 0xff, 0xff, 0xff, 0xff,
    0xc7, 0x05, 0x44, 0x00, 0x50, 0x00, 0x00, 0x00, 0x50, 0x00,
    0xc7, 0x05, 0x48, 0x00, 0x50, 0x00, 0xff, 0xff, 0xff, 0xff,
    0xc7, 0x05, 0x4c, 0x00, 0x50, 0x00, 0x41, 0x00, 0x00, 0x00,
    0xb8, 0xf3, 0x00, 0x00, 0x00,
    0xbb, 0x40, 0x00, 0x50, 0x00,
    0xcd, 0x80,
    0xa3, 0x50, 0x00, 0x50, 0x00,
    0xa1, 0x40, 0x00, 0x50, 0x00,
    0xa3, 0x54, 0x00, 0x50, 0x00,
    0xc1, 0xe0, 0x03,
    0x83, 0xc8, 0x03,
    0xa3, 0x58, 0x00, 0x50, 0x00,
    0x8e, 0xe0,
    0x64, 0xa1, 0x00, 0x00, 0x00, 0x00,
    0xa3, 0x5c, 0x00, 0x50, 0x00,
    0xa1, 0x54, 0x00, 0x50, 0x00,
    0xa3, 0x60, 0x00, 0x50, 0x00,
    0xc7, 0x05, 0x64, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xc7, 0x05, 0x68, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xc7, 0x05, 0x6c, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xb8, 0xf4, 0x00, 0x00, 0x00,
    0xbb, 0x60, 0x00, 0x50, 0x00,
    0xcd, 0x80,
    0xa3, 0x70, 0x00, 0x50, 0x00,
    0xb8, 0x01, 0x00, 0x00, 0x00,
    0x31, 0xdb,
    0xcd, 0x80,
    0xeb, 0xfe,
};

/* 64-bit payload: arch_prctl(ARCH_SET_GS, 0x500000), read gs:[0], then
 * arch_prctl(ARCH_GET_GS, 0x500040), exit(0). Exercises the 64-bit SYSRET
 * path with the new user selectors plus the GS-base helpers Wine needs. */
static const uint8_t compat64_arch_prctl_payload[] = {
    0xb8, 0x9e, 0x00, 0x00, 0x00,
    0xbf, 0x01, 0x10, 0x00, 0x00,
    0xbe, 0x00, 0x00, 0x50, 0x00,
    0x0f, 0x05,
    0x48, 0x89, 0x04, 0x25, 0x30, 0x00, 0x50, 0x00,
    0x65, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x89, 0x04, 0x25, 0x38, 0x00, 0x50, 0x00,
    0xb8, 0x9e, 0x00, 0x00, 0x00,
    0xbf, 0x04, 0x10, 0x00, 0x00,
    0xbe, 0x40, 0x00, 0x50, 0x00,
    0x0f, 0x05,
    0x48, 0x89, 0x04, 0x25, 0x48, 0x00, 0x50, 0x00,
    0xb8, 0x9e, 0x00, 0x00, 0x00,
    0xbf, 0x02, 0x10, 0x00, 0x00,
    0xbe, 0x00, 0x00, 0x50, 0x00,
    0x0f, 0x05,
    0x48, 0x89, 0x04, 0x25, 0x50, 0x00, 0x50, 0x00,
    0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x89, 0x04, 0x25, 0x58, 0x00, 0x50, 0x00,
    0xb8, 0x9e, 0x00, 0x00, 0x00,
    0xbf, 0x03, 0x10, 0x00, 0x00,
    0xbe, 0x60, 0x00, 0x50, 0x00,
    0x0f, 0x05,
    0x48, 0x89, 0x04, 0x25, 0x68, 0x00, 0x50, 0x00,
    0xb8, 0x3c, 0x00, 0x00, 0x00,
    0x31, 0xff,
    0x0f, 0x05,
    0x0f, 0x0b,
};

static void selftest_wait_quiesced(uint64_t group_id, const char *what) {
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
        kpanic("x86 compat selftest: %s did not quiesce", what);
    }
}

static void compat32_selftest(void) {
    uint64_t pml4 = vmm_create_addrspace();
    uint64_t code = pmm_alloc_user_frames(1);
    uint64_t data = pmm_alloc_user_frames(1);
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!pml4 || !code || !data || !stack)
        kpanic("compat32 selftest allocation failed");
    memset((void *)pmm_phys_to_virt(code), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(data), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(stack), 0, PAGE_SIZE);
    memcpy((void *)pmm_phys_to_virt(code), compat32_payload,
           sizeof(compat32_payload));
    if (vmm_map_user_owned_code(pml4, COMPAT_CODE_VA, code) != 0 ||
        vmm_map_user_owned(pml4, COMPAT_DATA_VA, data, 1) != 0 ||
        vmm_map_user_owned(pml4, COMPAT_STACK_TOP - PAGE_SIZE, stack,
                           1) != 0)
        kpanic("compat32 selftest mapping failed");

    thread_t *probe = thread_create_user_compat32(
        "x86-compat32-smoke", COMPAT_CODE_VA, COMPAT_STACK_TOP, pml4, 0, 0);
    if (!probe || thread_start(probe) != 0) {
        if (probe) {
            sched_lock();
            (void)sched_kill_user_group_locked(probe->group_id);
            sched_unlock();
        }
        kpanic("compat32 selftest thread could not start");
    }
    selftest_wait_quiesced(probe->group_id, "32-bit compatibility thread");

    const volatile uint32_t *result =
        (const volatile uint32_t *)pmm_phys_to_virt(data);
    if (result[0] != 0x11223344U || result[1] != 0x0000beefU ||
        !result[2] || result[3] != 0x0badf00dU ||
        result[4] != (uint32_t)COMPAT_STACK_TOP ||
        result[5] != 0xdeadbeefU || result[6] != 1U ||
        result[7] != 0x23U || result[8] != 0x2bU || result[9] != 0x2bU ||
        result[16] != 12U || result[20] != 0U || result[21] != 12U ||
        result[22] != 0x63U || result[23] != 0x11223344U ||
        result[24] != 12U || result[25] != 0x00500000U ||
        result[26] != 0x000fffffU || result[27] != 0x41U ||
        result[28] != 0U) {
        kprintf("compat32 results: magic=%lx ecx=%lx pid=%lx ebx=%lx sp=%lx mark=%lx cf=%lx cs=%lx ss=%lx ds=%lx\n",
                (uint64_t)result[0], (uint64_t)result[1],
                (uint64_t)result[2], (uint64_t)result[3],
                (uint64_t)result[4], (uint64_t)result[5],
                (uint64_t)result[6], (uint64_t)result[7],
                (uint64_t)result[8], (uint64_t)result[9]);
        kprintf("compat32 tls: entry=%lx set_rc=%lx index=%lx sel=%lx fs0=%lx get_entry=%lx base=%lx limit=%lx flags=%lx get_rc=%lx\n",
                (uint64_t)result[16], (uint64_t)result[20],
                (uint64_t)result[21], (uint64_t)result[22],
                (uint64_t)result[23], (uint64_t)result[24],
                (uint64_t)result[25], (uint64_t)result[26],
                (uint64_t)result[27], (uint64_t)result[28]);
        kpanic("compat32 selftest result mismatch");
    }
    kprintf("compat32: 32-bit ring3 entry/int0x80/iret PASS (pid=%lu cs=%lx ss=%lx ds=%lx cf=%lx sp=%lx)\n",
            (uint64_t)result[2], (uint64_t)result[7],
            (uint64_t)result[8], (uint64_t)result[9],
            (uint64_t)result[6], (uint64_t)result[4]);
    kprintf("compat32: set_thread_area/get_thread_area FS TLS PASS (entry=%lu sel=%lx base=%lx fs:[0]=%lx)\n",
            (uint64_t)result[21], (uint64_t)result[22],
            (uint64_t)result[25], (uint64_t)result[23]);
}

static void compat64_arch_prctl_gs_selftest(void) {
    uint64_t pml4 = vmm_create_addrspace();
    uint64_t code = pmm_alloc_user_frames(1);
    uint64_t data = pmm_alloc_user_frames(1);
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!pml4 || !code || !data || !stack)
        kpanic("compat64 arch_prctl selftest allocation failed");
    memset((void *)pmm_phys_to_virt(code), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(data), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(stack), 0, PAGE_SIZE);
    memcpy((void *)pmm_phys_to_virt(code), compat64_arch_prctl_payload,
           sizeof(compat64_arch_prctl_payload));
    ((volatile uint64_t *)pmm_phys_to_virt(data))[0] = 0x11223344ULL;
    if (vmm_map_user_owned_code(pml4, COMPAT_CODE_VA, code) != 0 ||
        vmm_map_user_owned(pml4, COMPAT_DATA_VA, data, 1) != 0 ||
        vmm_map_user_owned(pml4, COMPAT_STACK_TOP - PAGE_SIZE, stack,
                           1) != 0)
        kpanic("compat64 arch_prctl selftest mapping failed");

    thread_t *task = thread_create_user(
        "x86-archprctl-gs-smoke", COMPAT_CODE_VA, COMPAT_STACK_TOP, pml4,
        0, 0);
    if (!task || thread_set_linux_x86_64_abi(task) != 0 ||
        thread_start(task) != 0) {
        if (task) {
            sched_lock();
            (void)sched_kill_user_group_locked(task->group_id);
            sched_unlock();
        }
        kpanic("compat64 arch_prctl selftest thread could not start");
    }
    selftest_wait_quiesced(task->group_id, "64-bit ARCH_SET_GS thread");

    const volatile uint64_t *result =
        (const volatile uint64_t *)pmm_phys_to_virt(data);
    if (result[6] != 0U || result[7] != 0x11223344ULL ||
        result[8] != COMPAT_DATA_VA || result[9] != 0U ||
        result[10] != 0U || result[11] != 0x11223344ULL ||
        result[12] != COMPAT_DATA_VA || result[13] != 0U) {
        kprintf("compat64 arch_prctl results: gs_set=%lx gs0=%lx gs_get=%lx gs_rc=%lx fs_set=%lx fs0=%lx fs_get=%lx fs_rc=%lx\n",
                (uint64_t)result[6], (uint64_t)result[7],
                (uint64_t)result[8], (uint64_t)result[9],
                (uint64_t)result[10], (uint64_t)result[11],
                (uint64_t)result[12], (uint64_t)result[13]);
        kpanic("compat64 arch_prctl selftest result mismatch");
    }
    kprintf("compat: arch_prctl ARCH_SET_GS/GET_GS + ARCH_SET_FS/GET_FS + 64-bit SYSRET PASS (base=%lx gs:[0]=%lx fs:[0]=%lx)\n",
            (uint64_t)result[8], (uint64_t)result[7],
            (uint64_t)result[11]);
}

void x86_compat_selftest(void) {
    compat32_selftest();
    compat64_arch_prctl_gs_selftest();
    x86_wow64_compat_selftest();
}
