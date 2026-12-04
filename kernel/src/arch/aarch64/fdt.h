#ifndef KERNEL_AARCH64_FDT_H
#define KERNEL_AARCH64_FDT_H

#include <stdint.h>

#define FDT_MAX_BLOB_SIZE (16U * 1024U * 1024U)
#define FDT_MMIO_REGION_MAX_SIZE ((uint64_t)FDT_MAX_BLOB_SIZE)

typedef struct {
    const uint8_t *blob;
    uint32_t total_size;
    uint32_t struct_offset;
    uint32_t struct_size;
    uint32_t strings_offset;
    uint32_t strings_size;
    uint32_t reserve_offset;
    uint32_t reserve_size;
} fdt_view_t;

typedef enum {
    FDT_TOKEN_BEGIN_NODE = 1,
    FDT_TOKEN_END_NODE = 2,
    FDT_TOKEN_PROPERTY = 3,
    FDT_TOKEN_NOP = 4,
    FDT_TOKEN_END = 9,
} fdt_token_type_t;

typedef struct {
    fdt_token_type_t type;
    const char *name; /* node or property name; NULL for other tokens */
    const void *value; /* property data; NULL for non-property tokens */
    uint32_t value_size;
} fdt_token_t;

typedef struct {
    uint64_t distributor_base;
    uint64_t distributor_size;
    uint64_t cpu_interface_base;
    uint64_t cpu_interface_size;
    uint32_t interrupt_phandle;
    uint32_t interrupt_cells;
    uint32_t interrupt_address_cells;
    uint32_t root_interrupt_parent;
} fdt_gicv2_regs_t;

typedef struct {
    uint64_t base;
    uint64_t size;
} fdt_mmio_region_t;

#define FDT_SMMUV3_IRQ_EVENTQ (1U << 0)
#define FDT_SMMUV3_IRQ_GERROR (1U << 1)
#define FDT_SMMUV3_IRQ_PRIQ (1U << 2)
#define FDT_SMMUV3_IRQ_CMDQ_SYNC (1U << 3)
#define FDT_SMMUV3_IRQ_COMBINED (1U << 4)

typedef struct {
    uint32_t eventq_line;
    uint32_t gerror_line;
    uint32_t priq_line;
    uint32_t cmdq_sync_line;
    uint32_t combined_line;
    uint32_t present_mask;
    uint32_t edge_mask;
} fdt_smmuv3_irqs_t;

typedef struct {
    uint64_t base;
    uint64_t size;
    uint16_t segment;
    uint8_t start_bus;
    uint8_t end_bus;
    uint8_t dma_coherent; /* Host dma-coherent or root default; local override. */
} fdt_pci_ecam_t;

/* Validate the complete v17 DTB and expose bounded, allocation-free tokens. */
int fdt_open(const void *blob, fdt_view_t *view);
/* Check the root node's NUL-separated compatible list: 1 match, 0 absent,
 * -1 malformed input. */
int fdt_root_compatible_has(const fdt_view_t *view, const char *compatible);
/* Returns 1 for a token, 0 after FDT_END, and -1 for malformed input. */
int fdt_next_token(const fdt_view_t *view, uint32_t *cursor,
                   fdt_token_t *token);
/* Supports a GICv2 node directly under the root bus with 1- or 2-cell
 * root addresses/sizes. Returns -1 for missing, ambiguous, or unsafe regs. */
int fdt_find_gicv2_regs(const fdt_view_t *view, fdt_gicv2_regs_t *regs);
/* Discover one active root-bus MMIO window matching a compatible string. */
int fdt_find_root_mmio_compatible(const fdt_view_t *view,
                                 const char *compatible,
                                 fdt_mmio_region_t *region);
/* Find the zero-based matching root-bus device. Unlike the unique-device
 * helper, this supports buses with repeated compatible nodes (for example
 * QEMU virtio-mmio slots). The caller supplies the minimum accepted window. */
int fdt_find_root_mmio_compatible_at(const fdt_view_t *view,
                                     const char *compatible,
                                     uint32_t match_index,
                                     uint64_t min_size,
                                     fdt_mmio_region_t *region);
/* Find the unique active generic ECAM host bridge described on the root bus.
 * Resolve DMA coherence from the host property or root default, with a local
 * dma-noncoherent property overriding that default. */
int fdt_find_pci_host_ecam(const fdt_view_t *view, fdt_pci_ecam_t *ecam);
/* Return the unique enabled root SMMUv3 controller's phandle. This binds PCI
 * iommu-map entries to the exact controller selected by the kernel. */
int fdt_find_unique_smmuv3_phandle(const fdt_view_t *view,
                                   uint32_t *phandle_out);
/* Resolve one PCI requester ID through the unique host bridge's
 * iommu-map. Only non-overlapping maps to one-cell arm,smmu-v3 providers are
 * accepted; missing or unsupported mappings, and masks that alias another
 * BDF in the host bus range, fail closed. */
int fdt_pci_requester_smmu_stream_id(const fdt_view_t *view,
                                     uint16_t segment,
                                     uint16_t requester_id,
                                     uint32_t *smmu_phandle,
                                     uint32_t *stream_id);
/* Resolve one active root device's single level-high GICv2 SPI. */
int fdt_find_root_mmio_irq_compatible(const fdt_view_t *view,
                                      const char *compatible,
                                      const fdt_gicv2_regs_t *gic,
                                      fdt_mmio_region_t *region,
                                      uint32_t *irq_line);
/* Resolve one zero-based active root-bus match when a compatible is repeated. */
int fdt_find_root_mmio_irq_compatible_at(const fdt_view_t *view,
                                         const char *compatible,
                                         uint32_t match_index,
                                         const fdt_gicv2_regs_t *gic,
                                         fdt_mmio_region_t *region,
                                         uint32_t *irq_line);
/* Resolve named SMMUv3 wired SPI interrupts. Combined or known named routes
 * are accepted; unsupported parents, names, trigger modes, and duplicates
 * fail closed. This only discovers routes and never enables them. */
int fdt_find_smmuv3_irqs(const fdt_view_t *view,
                         const fdt_gicv2_regs_t *gic,
                         fdt_mmio_region_t *region,
                         fdt_smmuv3_irqs_t *irqs);
/* Resolve the same supported root-bus device by its unique DTB phandle. */
int fdt_find_root_mmio_irq_phandle(const fdt_view_t *view,
                                   uint32_t phandle,
                                   const fdt_gicv2_regs_t *gic,
                                   fdt_mmio_region_t *region,
                                   uint32_t *irq_line);
/* Resolve one PCI INTx map entry for a root-bus slot after PCI bridge
 * swizzling. Only a direct mapping to the selected GICv2 SPI domain is
 * accepted; missing, ambiguous, edge-triggered, or unsupported entries fail. */
int fdt_pci_intx_irq(const fdt_view_t *view,
                     const fdt_gicv2_regs_t *gic,
                     uint8_t bus, uint8_t device, uint8_t function,
                     uint8_t pin, uint32_t *irq_line);
/* True only for explicitly audited root peripherals that cannot bus-master. */
int fdt_root_device_is_dma_safe(const fdt_view_t *view, uint32_t phandle);
int fdt_root_compatible_device_is_dma_safe(const fdt_view_t *view,
                                           const char *compatible);

#endif
