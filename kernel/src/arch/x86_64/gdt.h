#ifndef KERNEL_GDT_H
#define KERNEL_GDT_H

#include <stdint.h>

#define TSS_IO_BITMAP_BYTES 8193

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

/* Build a GDT (null, kcode, kdata, udata, ucode, tss) and TSS with dedicated
 * per-CPU double-fault and NMI IST stack tops. */
void gdt_build(uint64_t *gdt, tss_t *tss, uint64_t df_ist_top,
               uint64_t nmi_ist_top, uint64_t page_fault_ist_top);

/* Load the GDT on the current CPU, reload segment registers, load TSS. */
void gdt_load_cpu(uint64_t *gdt, tss_t *tss);

/* Stack the current CPU switches to on ring3 -> ring0 interrupts. */
void tss_set_rsp0(uint64_t top);
void tss_set_io_range(uint16_t first_port, uint16_t port_count);
/* Revoke the active I/O-port window in a CPU's TSS while the scheduler lock
 * excludes a concurrent context switch on that CPU. */
void tss_clear_io_range(tss_t *tss, uint16_t *active_base,
                        uint16_t *active_count);

#endif
