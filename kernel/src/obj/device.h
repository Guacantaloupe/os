#ifndef KERNEL_DEVICE_H
#define KERNEL_DEVICE_H

#include <stdint.h>

#include "../../include/abi/syscall.h"
#include "../../include/abi/intel_i915_guc.h"

struct thread;
struct cap;

/* Trusted driver-manager entry point for one PCI endpoint. CAP_DMA is accepted
 * only when the architecture can attach a private, default-deny IOMMU domain. */
int device_install_pci_cap(struct thread *t, uint8_t bus, uint8_t dev,
                           uint8_t fn, uint8_t rights);
/* AArch64 manager variant that binds a validated DTB-routed PCI INTx SPI. */
int device_install_pci_cap_with_irq(struct thread *t, uint8_t bus,
                                    uint8_t dev, uint8_t fn,
                                    uint32_t irq_line, uint8_t rights);
int device_install_pci_match_cap(struct thread *t, uint16_t vendor_id,
                                 uint16_t device_id, uint32_t class_code,
                                 uint8_t rights);
int device_install_pci_match_subsystem_cap(
    struct thread *t, uint16_t vendor_id, uint16_t device_id,
    uint16_t subsystem_vendor_id, uint16_t subsystem_device_id,
    uint8_t rights);
/* Confirm that this thread group has the narrow input-source authority for an
 * assigned EHCI controller and that the PCI function still matches identity. */
int device_input_cap_authorized(struct thread *t, int device_handle);
/* Copy identity from a caller-owned read-capable PCI Device capability. */
int device_get_info(struct thread *t, int device_handle,
                    kernel_device_info_t *info);
/* Read PCI configuration only through a live, caller-owned Device cap. This
 * never grants config-space writes or unrestricted PCI enumeration. */
int device_pci_config_read(struct thread *t, int device_handle,
                           uint16_t offset, uint8_t width,
                           uint32_t *value_out);
/* Update only memory decoding and INTx-disable bits through a live, owned PCI
 * Device capability. Bus Master remains controlled by device_set_bus_master. */
int device_pci_command_update(struct thread *t, int device_handle,
                              uint16_t set, uint16_t clear);
int device_pci_mwi_update(struct thread *t, int device_handle, int enable);
int device_pci_pcix_mmrbc_update(struct thread *t, int device_handle,
                                 uint32_t requested_bytes);
/* Kernel register broker for the opt-in Intel 8086:A7A8 GT probe. It accepts
 * only the two FORCEWAKE bits at BAR0+0xA278; no user-writable BAR mapping is
 * required. `mask` must be one allowed bit and `value` a subset of it. */
int device_i915_forcewake_update(struct thread *t, int device_handle,
                                 uint32_t mask, uint32_t value);
/* Hash and parse the pinned ADLP GuC staging object and read only its GGTT
 * geometry. This returns a plan with explicit blockers; it never writes PCI,
 * MMIO, GGTT, DMA, or GuC state. */
int device_i915_guc_plan(struct thread *t, int device_handle,
                         int staged_memobj_handle,
                         kernel_intel_i915_guc_plan_t *plan);
/* Read decoded ADLP/Gen12 GuC/WOPCM fields under a temporary kernel-owned GT
 * forcewake request. Requires a live sealed read-only staging lease and never
 * writes GuC state, GGTT PTEs, or PCI command bits. */
int device_i915_guc_hw_state(
    struct thread *t, int device_handle, int staged_memobj_handle,
    kernel_intel_i915_guc_hw_state_v1_t *state_out);
/* Read live ADLP GGTT PTEs through a supervisor read-only GSM mapping and
 * reserve an exact zero range in the per-device ledger. Never writes PTEs. */
int device_i915_guc_ggtt_scan_reserve(
    struct thread *t, int device_handle, int staged_memobj_handle,
    kernel_intel_i915_guc_ggtt_scan_v1_t *scan_out);
/* Reversibly install or remove the exact 84 reserved ADLP GuC GGTT PTEs.
 * Requires the live zero-range reservation, the exact sealed full-object
 * device-read-only DMA lease, and the caller's owned Device capability.
 * Install records each attempted entry; remove zeroes only entries that this
 * reservation recorded writing and that still match the same lease/cookie PTE
 * plan, never a foreign qword. Writes only the reserved PTE entries plus the
 * upstream Gen12 GuC TLB invalidation register; Bus Master, GuC
 * upload/start/reset, and WOPCM stay untouched. */
int device_i915_guc_ggtt_pte_update(
    struct thread *t, int device_handle, int staged_memobj_handle,
    uint64_t reservation_cookie, uint32_t action,
    kernel_intel_i915_guc_ggtt_pte_v1_t *pte_out);
/* Call with scheduler lock held. */
int device_mmio_user_mapping_allowed(void *device_owner, int writable);
/* Trusted AArch64 manager entry point for one reserved, non-DMA platform
 * MMIO window and its optional GIC SPI. Use UINT32_MAX when it has no IRQ.
 * Platform Device capabilities do not grant DMA authority. */
int device_install_platform_cap(struct thread *t, uint64_t phys,
                                uint64_t pages, uint32_t irq_line,
                                uint8_t rights);
/* Trusted driver-manager check: require an MMIO range to lie inside a memory
 * BAR belonging to the referenced Device capability. */
int device_mmio_range_authorized(struct thread *t, int device_handle,
                                 uint64_t phys, uint64_t pages);
/* True only when a protected MMIO range is inside the exact platform-device
 * aperture granted to this driver. PCI BARs never use this exception. */
int device_platform_mmio_range_authorized(struct thread *t, int device_handle,
                                         uint64_t phys, uint64_t pages);
int device_mmio_bar_range_authorized(struct thread *t, int device_handle,
                                     uint8_t bar, uint64_t offset_pages,
                                     uint64_t pages, uint64_t *phys_out);
int device_io_range_authorized(struct thread *t, int device_handle,
                               uint16_t first, uint16_t count);
/* Confirm that a PCI Device resource advertises the requested legacy INTx
 * line before a driver manifest receives that IRQ capability. */
int device_irq_line_authorized(struct thread *t, int device_handle,
                              uint32_t irq_line);
/* Return a stable kernel-only PCI source token for a derived IRQ cap; platform
 * devices use a null token because their driver controls the source registers. */
int device_irq_source_authorized(struct thread *t, int device_handle,
                                 uint32_t irq_line, void **source_out);
/* Mask/unmask only the PCI INTx source associated with a live derived IRQ cap. */
int device_irq_source_set_masked(void *source, int masked);
/* Return the BDF and cached identity only for a live, owned PCI device cap. */
int device_msi_authorized(struct thread *t, int device_handle,
                          uint8_t *bus, uint8_t *dev, uint8_t *fn,
                          uint32_t *identity, uint64_t *msix_table_phys,
                          uint32_t *msix_table_entries);

/* Map pages of a MemoryObject into the isolated domain named by a Device cap.
 * The object must have no user mappings or other active DMA map. */
int device_dma_map(struct thread *t, int device_handle, int memobj_handle,
                   uint64_t iova, uint64_t object_offset_pages,
                   uint64_t pages, uint8_t permissions);
/* Select a free, page-aligned IOVA in this device's owned domain. `address_bits`
 * constrains the returned DMA address width (32..48 on VT-d, 32..39 on SMMUv3).
 * Returns the IOVA or -1. */
uint64_t device_dma_map_auto(struct thread *t, int device_handle,
                             int memobj_handle, uint64_t object_offset_pages,
                             uint64_t pages, uint8_t permissions,
                             uint8_t address_bits);
uint64_t device_dma_map_auto_aligned(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t object_offset_pages, uint64_t pages, uint8_t permissions,
    uint8_t address_bits, uint64_t alignment_pages);
int device_dma_unmap(struct thread *t, int device_handle, uint64_t iova,
                     uint64_t pages);
/* Prove that an exact live lease for this Device maps the named MemoryObject
 * read-only over the complete IOVA/page range. This is a read-only query; it
 * creates, changes, or revokes no mapping. */
int device_dma_verify(struct thread *t, int device_handle, int memobj_handle,
                      uint64_t iova, uint64_t pages, uint8_t permissions);
/* Read one of the four pinned Navi 31 PSP SMN C2PMSG dwords through the
 * kernel's exact-device BAR5 allowlist. The function requires a live
 * read-only DMA lease, Memory Space Enable on, and Bus Master off; it never
 * writes PCI configuration, MMIO, or Bus Master. */
int device_amd_navi31_psp_mailbox_read(struct thread *t, int device_handle,
                                       uint32_t selector,
                                       uint32_t *value_out);
/* Read-only exact Navi 31 geometry query. The caller must identify its exact
 * sealed read-only DMA lease; the kernel validates the live Device ledger.
 * Returns measured geometry only when owned and proven, otherwise typed
 * blockers with geometry fields left unknown. */
int device_amd_gart_geometry_query(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t iova, uint64_t pages,
    kernel_amd_gart_geometry_v1_t *query_out);
/* Read the fixed default Navi 31 IP Discovery TMR using the kernel-owned
 * BAR5 MM_INDEX selector path. Requires the caller's exact live sealed
 * read-only DMA lease, MSE-on/BME-off, no writable BAR aliases, and bounded
 * BAR5/MSI-X ranges. */
int device_amd_navi31_ip_discovery_tmr_read(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t iova, uint64_t pages,
    kernel_amd_ip_discovery_tmr_v1_t *snapshot_out);
/* Derive the SEC2 ucode fuse version for the exact 10de:28a0 / 030000 AD107
 * device. This reads one pinned BAR0 dword after proving the caller's live
 * sealed read-only DMA lease, exact BAR0/MSI-X bounds, and Bus Master off. If
 * Memory Space Enable is clear, the kernel may set only that bit through the
 * checked decode helper; callers do not need CAP_WRITE and get no PCI-write
 * or MMIO API. It returns only NVIDIA's derived version (raw 0 -> 0, otherwise
 * highest-bit-index + 1), never the raw fuse value, and never maps an
 * arbitrary BAR or writes MMIO. */
int device_sec2_ucode_fuse_version_read(struct thread *t, int device_handle,
                                        uint32_t ucode_id,
                                        uint32_t *fuse_version_out);
/* Read the pinned AD107 WPR input registers through a narrow kernel path.
 * Requires a sealed read-only device DMA lease, BAR0 decode, and Bus Master
 * off. Returns only the derived framebuffer/VGA/MMU-lock state. */
int device_nvidia_wpr_hw_state_read(
    struct thread *t, int device_handle,
    kernel_nvidia_wpr_hw_state_v1_t *state_out);
/* Perform direction-aware cache synchronization only for a tracked DMA
 * range owned by the caller's Device capability. `mapping_iova` plus the byte
 * range must remain inside live IOMMU mappings for that device. */
int device_dma_sync(struct thread *t, int device_handle,
                    uint64_t mapping_iova, uint64_t byte_offset,
                    uint64_t byte_length, int before_device);
/* Enable/disable PCI bus mastering for the function represented by a writable
 * Device capability. Enabling additionally requires CAP_DMA, a live isolated
 * domain, and at least one pinned DMA mapping. */
int device_set_bus_master(struct thread *t, int device_handle, int enable);
/* Quarantine a requester after an IOMMU fault; caller holds the scheduler lock. */
uint64_t device_quarantine_requester(uint8_t bus, uint8_t dev, uint8_t fn);
/* Quarantine every PCI requester owned by a failed driver; caller holds the
 * scheduler lock. */
void device_quarantine_owner(uint64_t owner_id);
/* Quarantine every active PCI requester after unidentifiable IOMMU overflow;
 * caller holds the scheduler lock. */
void device_quarantine_all(void);
/* Caller holds scheduler and capability-table locks. Revoke DMA mappings
 * created from a MemoryObject capability before its authority is removed. */
void device_memobj_cap_revoke(struct cap *authority, uint8_t rights);
void device_memobj_cap_move(struct cap *authority);
void device_cap_revoke(uint8_t type, void *object, uint8_t rights);
/* Capability table lifetime hooks; callers hold the capability-table lock. */
void device_cap_acquire(uint8_t type, void *object);
void device_cap_release(uint8_t type, void *object);
/* Device authority may only be handed off within its owning thread group. */
int device_cap_transfer_allowed(void *object, uint64_t source_group,
                                uint64_t destination_group);

#endif
