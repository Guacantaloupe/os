# Navi 31 GART mapping planner

`kernel/user/amd_navi31_gart_plan.c` is a CPU-only planner for PCI
`1002:744c`. It emits typed GPU virtual addresses and candidate leaf GART PTEs
only from caller-claimed runtime geometry and a caller-claimed
`SYS_DEVICE_DMA_VERIFY` result. Those claims and the copied query buffer are
forgeable in user space. A future kernel PTE installer must independently
validate the live Device DMA ledger, own the GART root/table and reserved range,
and apply the PTEs itself.

The planner checks a nonzero, page-aligned IOVA below the 44-bit GPU DMA mask,
GC 11.0.0–11.0.4, 4 KiB pages, the 48-bit MC mask and hole, framebuffer
non-overlap, and AMDGPU's 4 GiB aligned high-placement formula. Aperture size
is runtime geometry: the 512 MiB default may gain the SMU private-buffer size,
be set by a module option, or be reduced to fit. This planner accepts only the
HIGH placement and rejects an aperture that cannot fit after framebuffer
memory. It does not implement LOW or BEST_FIT placement. Read-only leases do
not receive the PTE write bit; SNOOPED is set only for a claimed cached
policy. The read-only candidate still carries `EXECUTABLE`: pinned GFX11
`gmc_v11_0_gart_init()` seeds `gart_pte_flags` with `MTYPE_UC |
AMDGPU_PTE_EXECUTABLE`, and `amdgpu_ttm_tt_pte_flags()` adds `READABLE` plus
`WRITEABLE` only for non-read-only objects. The planned entry is therefore
read-only, but not non-executable.
Every CPU plan carries install blockers for missing exclusive/reset ownership,
known firmware state, runtime IP and MC discovery, a kernel-owned root/table,
CPU-visible VRAM table allocation, live-ledger validation, HDP/TLB flush, and
the ordered GART enable path. The corresponding blocker bits are defined in
`amd_navi31_gart_plan.h`; they are permanent status, not caller-clearable
permission.

## Kernel observation

`SYS_AMD_GART_GEOMETRY` independently checks the exact sealed read-only DMA
lease in the live Device ledger. With PCI Memory Space Enable already set and
Bus Master Enable clear, it can read only the two profile-pinned BAR5 dwords:
`IP_DISCOVERY_VERSION` at byte offset `0x5A800` and
`RCC_CONFIG_MEMSIZE` at `0x378C`. It validates BAR5 page bounds and excludes the
MSI-X table. It never changes PCI command bits or writes MMIO. The PSP boot
planner calls this query after its own `SYS_DEVICE_DMA_VERIFY` and logs the
valid fields and blockers for diagnosis.

The current query returns typed blockers and leaves GMC/GART geometry,
framebuffer range, cache policy and reserved offset unknown. The protocol
version dword does not parse the IP Discovery table or establish GC revision
and register bases. A separate bounded lease-service parser now decodes the
validated TMR topology, but this query/planner does not consume it. The
`RCC_CONFIG_MEMSIZE` value is only a VRAM capacity value; it does not establish
the framebuffer's MC address range. BAR reads also cannot prove
the current GART owner, table root, cache policy or that an aperture is
reserved. Therefore the current planner adapter rejects this query and emits
no PTE entries.

## IP Discovery table access audit

The BAR5 dword at `0x5A800` is `mmIP_DISCOVERY_VERSION`; its value selects an
IP Discovery protocol version, but the table bytes are not stored in that BAR5
register page. Pinned [`amdgpu_discovery.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_discovery.c)
obtains a separate TMR offset and size, then reads the binary from VRAM or a
reserved system-memory mapping.

For the generic bare-metal discrete-GPU path, upstream first reads
`RCC_CONFIG_MEMSIZE`. With nonzero VRAM size it tries a default TMR at
`VRAM_bytes - 64 KiB`, with a 10 KiB buffer, and accepts that location only if
the binary signature is present. If it is absent, driver-scratch dwords 0, 1
and 2 supply the TMR offset and size. If VRAM size is zero, upstream obtains a
TMR range through ACPI. Thus the fixed top-of-VRAM address is a conditional
fallback, not proof that the live table is there or reserved. The scratch and
ACPI alternatives are not interchangeable with the fixed BAR5 version read.
These rules and constants are in pinned
[`amdgpu_discovery.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_discovery.h)
and `amdgpu_discovery.c`.

Upstream `amdgpu_device_vram_access()` first uses the VRAM aperture. Its read
path is bounded by `visible_vram_size` and performs HDP invalidation, a memory
barrier, then the copy. In `gmc_v11_0_mc_init()`, the aperture base and size
come from PCI BAR0, while visible VRAM is `min(BAR0 length, real VRAM size)`.
The OS can inspect BAR0 metadata and the RCC capacity observation, but neither
proves the live aperture's usable VRAM extent or that the default TMR lies in
it. Upstream's temporary BAR0 read helper is a special SR-IOV early-init path
with extra checks; it does not establish a native-GPU read path for this OS.

The pinned HDP v5.0 operation is an MMIO write of `1` to
`mmHDP_READ_CACHE_INVALIDATE`, followed by a readback of that register. Its
local register offset is `0x00d1`, but `SOC15_REG_OFFSET(HDP, 0, ...)` adds the
runtime HDP base from `adev->reg_offset[HDP_HWIP]`. That base is populated by
`amdgpu_discovery_reg_base_init()`, which first calls `amdgpu_discovery_init()`
and reads the TMR being discovered. The HDP function version is also selected
from the parsed IP Discovery records. This creates a bootstrap cycle: the
coherent table read needs the HDP base, while the table supplies that base.
Using bytes from an un-invalidated table to choose the address of the
invalidation write would trust potentially stale data to select an MMIO target.
The available source does not provide an independent fixed Navi31 HDP base or
an earlier authenticated handoff for this code path. Therefore no direct BAR0
table read, guessed-base HDP write, or fallback MM_INDEX/MM_DATA access is
implemented. A kernel-authenticated firmware/ACPI handoff or a separately
source-proven base is required before a safe first-table-read operation can
be added.

The on-disk structures themselves are source-defined, but their checksums are
16-bit additive byte sums, not CRCs. `discovery.h` defines a binary header,
table directory, per-die offsets and IP records; IP Discovery table version 4
selects 64-bit base-address records through its `base_addr_64_bit` flag. The
binary header version is a separate field (upstream accepts versions 0/1 with
a fixed directory and version 2 with a counted directory). Upstream validates
the binary signature/checksum, each table's bounds/signature/checksum, and
record identifiers before publishing IP bases. Those checks can be
implemented once the kernel has a bounded, coherent copy of the actual
reserved TMR. No syscall or ABI feature was added for a status-only duplicate
of the existing two-dword BAR5 query.

## Pinned upstream semantics

The profile is pinned to ROCm/amdgpu commit
[`f818e1c3fa05eb652ece8680f63a5eae22daadba`](https://github.com/ROCm/amdgpu/tree/f818e1c3fa05eb652ece8680f63a5eae22daadba):

- [`gmc_v11_0.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/gmc_v11_0.c)
  accepts GC 11.0.0–11.0.4, sets the default GART size to `SZ_512M`, uses a
  48-bit MC mask and `0x0000FFFFFFFFF000` PTE address mask, and requires a
  44-bit DMA mask. It creates 8-byte PTEs for 4 KiB GPU pages. Its Navi 31
  `vram_gtt_location` selects `AMDGPU_GART_PLACEMENT_HIGH`; GART init seeds
  `gart_pte_flags` with `MTYPE_UC | AMDGPU_PTE_EXECUTABLE`.
- [`amdgpu_gmc.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_gmc.c)
  adds the SMU private-buffer size unless the GART module option overrides the
  default. `amdgpu_gmc_gart_location()` clamps MC addresses below
  `AMDGPU_GMC_HOLE_START`, computes free space before and after framebuffer
  memory, caps size to the larger space, then HIGH placement sets
  `gart_start = max_mc_address - gart_size + 1` and aligns it down to 4 GiB.
  The planner models that HIGH formula and requires sufficient post-framebuffer
  space so its result cannot overlap VRAM. It rejects cases that fit only before
  VRAM instead of inventing a fallback placement.
- [`amdgpu_gart.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_gart.h)
  defines the 4096-byte GPU page size.
- [`amdgpu_vm.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_vm.h)
  defines VALID, SYSTEM, SNOOPED, EXECUTABLE, READABLE, WRITEABLE and the
  GFX10/11 MTYPE field at bit 48. Pinned
  [`navi10_enum.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/include/navi10_enum.h)
  defines `MTYPE_UC` as 3.
- [`amdgpu_ttm.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_ttm.c)
  makes GTT PTEs VALID|SYSTEM, adds SNOOPED only for cached pages, adds
  READABLE and only adds WRITEABLE for a non-read-only object. It does not
  remove GFX11's `EXECUTABLE` bit seeded by `gmc_v11_0_gart_init()`.
- [`amdgpu_gart.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_gart.c)
  maps DMA addresses into GART entries and invalidates with a memory barrier,
  HDP flush and GPU TLB flush. GFX11 allocates the table in a VRAM BO with a
  CPU mapping; the MMHub path activates it.

## Source GART bring-up order

The pinned GC 11 path is a coordinated device initialization, not a safe
standalone register recipe:

1. `gmc_v11_0_sw_init()` establishes the MC/DMA masks, queries the framebuffer
   location through the MMHub/NBIO path, computes the GART placement and size,
   initializes BO management, then allocates the GART table. The HIGH placement
   math alone does not give this OS trusted inputs: it still needs the live MC
   framebuffer range, hardware limits and an exclusive reservation.
2. `gmc_v11_0_gart_init()` sizes the table from the GPU page count and 8-byte
   entries, then `amdgpu_gart_table_vram_alloc()` creates a kernel BO in
   `AMDGPU_GEM_DOMAIN_VRAM`, obtains a CPU mapping, and initializes its entries.
   The table root programmed into MMHUB is the BO's GPU/MC address. It is not
   the PCI BAR address, an IOVA, or a normal system-memory pointer. This OS has
   no VRAM BO allocator or proven CPU-visible VRAM mapping yet.
3. During hardware init, `gmc_v11_0_init_golden_registers()` runs before
   `gmc_v11_0_gart_enable()`. The latter refuses to continue without the VRAM
   table BO, then calls MMHUB GART setup. `mmhub_v3_0_gart_enable()` programs
   context-0 page-table root and aperture start/end, then system-aperture, TLB
   and cache registers, enables the system domain, disables the identity
   aperture, configures VMIDs and programs invalidation ranges. Those MMIO
   offsets are IP-discovery-relative; reading the IP-discovery protocol version
   does not parse the table or discover runtime register bases.
4. After MMHUB succeeds, GC 11 flushes HDP, sets default VM-fault behavior and
   flushes the GPU TLB. The generic GART invalidation path uses a memory barrier,
   tries to hold the reset-domain read lock for the HDP flush, then invalidates
   GPU TLBs. This is another reason that PCI MSE/BME checks and a BAR5 read-only
   probe cannot substitute for kernel reset-domain ownership.

The source-grounded order is therefore table ownership and initialization →
golden-register init → MMHUB root/aperture/system/TLB/cache programming and
enable → HDP flush → fault policy → GPU TLB flush. The OS has not implemented
these stages. It must first establish exclusive GPU/reset ownership, known PSP
and display-firmware state, trusted IP Discovery runtime bases, trusted MC
framebuffer geometry, and a VRAM allocator with a valid CPU mapping. Until then
it must not write GMC/MMHUB registers, enable GART, or set PCI Bus Master Enable.

## Current blockers

This kernel has no reset-domain or exclusive GPU ownership primitive, no
verified firmware/display handoff, no trusted MC framebuffer range, no live
aperture allocator, no VRAM table BO/root or CPU-visible VRAM allocator, no
cache-policy source, no kernel table writer, and no ordered
MMHUB/HDP/GPU-TLB initialization path. The opt-in lease service now has a
bounded userspace IP Discovery v4 topology parser, including GC and MMHUB
records and a derived GMC selection, but this planner does not consume that
snapshot and no parsed runtime register bases are installed or trusted here.
The BAR5 protocol-version and VRAM-capacity observations do not establish any
of those values. Firmware-owned display state means the OS also cannot assume a
numerically unused GPU VA range is free to claim. The planner adapter therefore
remains blocked and cannot install mappings. The PSP staging profiles use
44-bit IOVAs, but an IOMMU IOVA is still neither a GPU virtual address nor a
PSP-visible MC address.
