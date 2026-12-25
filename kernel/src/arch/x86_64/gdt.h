#ifndef KERNEL_GDT_H
#define KERNEL_GDT_H

#include <stdint.h>

#define TSS_IO_BITMAP_BYTES 8193

/* Selector layout follows the Linux/Wine x86-64 convention so 32-bit
 * compatibility code uses the same CS/SS selectors as Wine expects:
 *   0x08 kernel code (64-bit), 0x10 kernel data,
 *   0x23 user code (32-bit, D=1,L=0), 0x2b user data (D/B=1),
 *   0x33 user code (64-bit), 0x38 TSS (16-byte descriptor).
 * GDT entry 0x18 is reserved/unused to keep those selectors fixed. */
#define GDT_ENTRY_COUNT 15
#define GDT_KERNEL_CODE_SELECTOR 0x08
#define GDT_KERNEL_DATA_SELECTOR 0x10
#define GDT_USER32_CODE_SELECTOR 0x23
#define GDT_USER_DATA_SELECTOR 0x2b
#define GDT_USER64_CODE_SELECTOR 0x33
#define GDT_TSS_SELECTOR 0x38
/* GDT entries 9-10 hold the kernel-installed 16-byte LDT system descriptor.
 * Selector 0x48 is privileged kernel state only; user code addresses an LDT
 * entry with TI=1 selectors such as (entry << 3) | 7. */
#define GDT_LDT_FIRST_ENTRY 9
#define GDT_LDT_SELECTOR 0x48
/* Linux x86-64's three per-thread TLS slots (selectors 0x63, 0x6b, 0x73).
 * They are the GDT entries modified by i386 set_thread_area, which Wine's
 * new WoW64 uses for the 32-bit FS (WOW TEB) base. */
#define GDT_TLS_FIRST_ENTRY 12
#define GDT_TLS_ENTRY_COUNT 3
#define GDT_TLS_SELECTOR(entry) (((entry) << 3) | 3)

#define DOUBLE_FAULT_IST 1 /* hardware IST index (1-based) */
#define NMI_IST 2 /* hardware IST index (1-based) */
#define PAGE_FAULT_IST 3 /* hardware IST index (1-based) */

typedef struct {
    uint32_t reserved0;
    uint64_t rsp0, rsp1, rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb;
    uint8_t io_bitmap[TSS_IO_BITMAP_BYTES];
} __attribute__((packed)) tss_t;

/* Build a GDT (null, kcode, kdata, reserved, ucode32, udata, ucode64, tss)
 * and TSS with dedicated per-CPU double-fault and NMI IST stack tops. */
void gdt_build(uint64_t *gdt, tss_t *tss, uint64_t df_ist_top,
               uint64_t nmi_ist_top, uint64_t page_fault_ist_top);

/* Load the GDT on the current CPU, reload segment registers, load TSS. */
void gdt_load_cpu(uint64_t *gdt, tss_t *tss);

/* Build a standard 8-byte user/system segment descriptor. `flags` is the
 * four-bit descriptor flags nibble (G, D/B, L, AVL). */
uint64_t gdt_encode_descriptor(uint32_t base, uint32_t limit, uint8_t access,
                               uint8_t flags);

/* Install an LDT base in this CPU's GDT and load LDTR, or clear LDTR when
 * base is zero. The LDT uses the full Linux 8192-entry limit. The caller
 * must exclude concurrent context switches on this CPU. */
void gdt_set_ldt(uint64_t base);

/* Stack the current CPU switches to on ring3 -> ring0 interrupts. */
void tss_set_rsp0(uint64_t top);
void tss_set_io_range(uint16_t first_port, uint16_t port_count);
/* Revoke the active I/O-port window in a CPU's TSS while the scheduler lock
 * excludes a concurrent context switch on that CPU. */
void tss_clear_io_range(tss_t *tss, uint16_t *active_base,
                        uint16_t *active_count);

#endif
