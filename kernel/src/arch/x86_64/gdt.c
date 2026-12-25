#include "gdt.h"

#include <stdint.h>

#include "../../smp.h"
#include "../../string.h"

/* GDT classification bits used by the descriptor words below. */
#define GDT_ACCESS_CODE (0x9aULL << 40)
#define GDT_ACCESS_DATA (0x92ULL << 40)
#define GDT_ACCESS_USER_CODE (0xfaULL << 40)
#define GDT_ACCESS_USER_DATA (0xf2ULL << 40)
#define GDT_FLAGS_GRANULAR_64 (0x00afULL << 48)
#define GDT_FLAGS_GRANULAR_32 (0x00cfULL << 48)
/* Linux's maximum LDT is 8192 eight-byte descriptors. */
#define GDT_LDT_LIMIT_BYTES (8192ULL * 8ULL - 1ULL)

uint64_t gdt_encode_descriptor(uint32_t base, uint32_t limit, uint8_t access,
                               uint8_t flags) {
    return (uint64_t)(limit & 0xFFFFu) |
           ((uint64_t)(base & 0xFFFFFFu) << 16) |
           ((uint64_t)access << 40) |
           ((uint64_t)((limit >> 16) & 0xFu) << 48) |
           ((uint64_t)(flags & 0xFu) << 52) |
           ((uint64_t)((base >> 24) & 0xFFu) << 56);
}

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
    gdt[1] = GDT_FLAGS_GRANULAR_64 | GDT_ACCESS_CODE | 0xFFFF; /* 0x08 */
    gdt[2] = GDT_FLAGS_GRANULAR_32 | GDT_ACCESS_DATA | 0xFFFF; /* 0x10 */
    /* 0x18 stays null: Linux/Wine reserve it so 0x23/0x2b/0x33 line up. */
    gdt[3] = 0;
    gdt[4] = GDT_FLAGS_GRANULAR_32 | GDT_ACCESS_USER_CODE | 0xFFFF; /* 0x23 */
    /* D/B=1 is mandatory for a 32-bit compatibility-mode stack segment. */
    gdt[5] = GDT_FLAGS_GRANULAR_32 | GDT_ACCESS_USER_DATA | 0xFFFF; /* 0x2b */
    gdt[6] = GDT_FLAGS_GRANULAR_64 | GDT_ACCESS_USER_CODE | 0xFFFF; /* 0x33 */
    uint64_t base = (uint64_t)tss;
    uint64_t limit = sizeof(*tss) - 1;
    gdt[7] = limit | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
             (((base >> 24) & 0xFF) << 56);
    gdt[8] = base >> 32;
    /* 0x48..0x50 are the per-CPU 16-byte LDT system descriptor, loaded on
     * demand by gdt_set_ldt(); 0x58 stays reserved; 0x60..0x78 are the
     * per-thread set_thread_area slots installed on context switch. */
    for (int i = GDT_LDT_FIRST_ENTRY; i < GDT_ENTRY_COUNT; ++i) gdt[i] = 0;
}

void gdt_load_cpu(uint64_t *gdt, tss_t *tss) {
    (void)tss;
    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) gdtr = { GDT_ENTRY_COUNT * 8 - 1,
                                       (uint64_t)gdt };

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
        : "r"((uint64_t)GDT_KERNEL_CODE_SELECTOR),
          "r"((uint16_t)GDT_KERNEL_DATA_SELECTOR)
        : "rax");
    __asm__ volatile("ltr %0" : : "r"((uint16_t)GDT_TSS_SELECTOR));
    __asm__ volatile("lldt %0" : : "r"((uint16_t)0));
}

void gdt_set_ldt(uint64_t base) {
    if (!percpu_self()) return;
    uint64_t *gdt = percpu_self()->gdt;
    if (!base) {
        gdt[GDT_LDT_FIRST_ENTRY] = 0;
        gdt[GDT_LDT_FIRST_ENTRY + 1] = 0;
        __asm__ volatile("lldt %0" : : "r"((uint16_t)0) : "memory");
        return;
    }
    uint64_t limit = GDT_LDT_LIMIT_BYTES;
    uint64_t low = (limit & 0xFFFFULL) |
                   ((base & 0xFFFFFFULL) << 16) |
                   (0x82ULL << 40) | /* present, DPL0, system, LDT */
                   (((limit >> 16) & 0xFULL) << 48) |
                   (((base >> 24) & 0xFFULL) << 56);
    gdt[GDT_LDT_FIRST_ENTRY] = low;
    gdt[GDT_LDT_FIRST_ENTRY + 1] = base >> 32;
    __asm__ volatile("lldt %0" : : "r"((uint16_t)GDT_LDT_SELECTOR) : "memory");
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
