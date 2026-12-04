#include "gdt.h"

#include <stdint.h>

#include "../../smp.h"
#include "../../string.h"

#define GDT_CODE 0x08
#define GDT_DATA 0x10
#define GDT_UDATA 0x18
#define GDT_UCODE 0x20
#define GDT_TSS 0x28

static void set_port_permission(tss_t *tss, uint32_t port, int allow) {
    uint8_t mask = (uint8_t)(1u << (port & 7));
    uint8_t *byte = &tss->io_bitmap[port >> 3];
    if (allow) *byte &= (uint8_t)~mask;
    else *byte |= mask;
}

void tss_set_rsp0(uint64_t top) {
    percpu_self()->tss.rsp0 = top;
}

void gdt_build(uint64_t *gdt, tss_t *tss, uint64_t df_ist_top,
               uint64_t nmi_ist_top, uint64_t page_fault_ist_top) {
    memset(tss, 0, sizeof(*tss));
    tss->ist[DOUBLE_FAULT_IST - 1] = df_ist_top;
    tss->ist[NMI_IST - 1] = nmi_ist_top;
    tss->ist[PAGE_FAULT_IST - 1] = page_fault_ist_top;
    memset(tss->io_bitmap, 0xFF, sizeof(tss->io_bitmap));
    tss->iopb = (uint16_t)__builtin_offsetof(tss_t, io_bitmap);

    gdt[0] = 0;
    gdt[1] = 0x00AF9A000000FFFF; /* kernel code: L=1, DPL=0, RX */
    gdt[2] = 0x00CF92000000FFFF; /* kernel data: DPL=0, RW */
    gdt[3] = 0x00AFF2000000FFFF; /* user data: DPL=3, RW */
    gdt[4] = 0x00AFFA000000FFFF; /* user code: L=1, DPL=3, RX */
    uint64_t base = (uint64_t)tss;
    uint64_t limit = sizeof(*tss) - 1;
    gdt[5] = limit | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
             (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;
}

void gdt_load_cpu(uint64_t *gdt, tss_t *tss) {
    (void)tss;
    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) gdtr = { 7 * 8 - 1, (uint64_t)gdt };

    __asm__ volatile("lgdt %0" : : "m"(gdtr));
    __asm__ volatile(
        "pushq %0\n"
        "leaq 1f(%%rip), %%rax\n"
        "pushq %%rax\n"
        "lretq\n"
        "1:\n"
        "movw %w1, %%ds\n"
        "movw %w1, %%es\n"
        "movw %w1, %%ss\n"
        :
        : "r"((uint64_t)GDT_CODE), "r"((uint16_t)GDT_DATA)
        : "rax");
    __asm__ volatile("ltr %0" : : "r"((uint16_t)GDT_TSS));
}

void tss_clear_io_range(tss_t *tss, uint16_t *active_base,
                        uint16_t *active_count) {
    if (!tss || !active_base || !active_count) return;
    uint32_t old_end = (uint32_t)*active_base + *active_count;
    for (uint32_t p = *active_base; p < old_end; ++p)
        set_port_permission(tss, p, 0);

    *active_base = 0;
    *active_count = 0;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

void tss_set_io_range(uint16_t first_port, uint16_t port_count) {
    percpu_t *pc = percpu_self();
    if ((uint32_t)first_port + port_count > 65536u ||
        port_count > THREAD_IO_PORT_LIMIT) {
        first_port = 0;
        port_count = 0;
    }
    tss_clear_io_range(&pc->tss, &pc->io_port_base, &pc->io_port_count);

    uint32_t end = (uint32_t)first_port + port_count;
    for (uint32_t p = first_port; p < end; ++p)
        set_port_permission(&pc->tss, p, 1);

    pc->io_port_base = port_count ? first_port : 0;
    pc->io_port_count = port_count;
}
