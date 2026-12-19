# Intel ADLP GuC CSS and WOPCM preflight

`kernel/user/intel_guc_layout_preflight.c` is a CPU-only, Ring 3 preflight for
the Raptor Lake-P `8086:A7A8` / ADLP GuC 70.44.1 profile. It parses the
hash-bound firmware capability, checks the 128-byte CSS header, exact uKernel
and RSA spans, GuC 70.44.1 version and submission ABI `0x00011401`, then
calculates a planned WOPCM partition using upstream i915's initialization
algorithm. The normal i915 startup computes and writes these registers before
loading GuC, so a pre-existing locked-register snapshot is not required. An
explicit snapshot remains an optional offline check for a platform where
firmware has already locked the registers.

The snapshot schema is
`os-intel-i915-wopcm-readonly-snapshot-v1`; it must bind the exact PCI IDs and
firmware hash, identify the BDF and GT generation, record both raw registers
(`DMA_GUC_WOPCM_OFFSET` and `GUC_WOPCM_SIZE`) as hexadecimal strings, include
the intended HuC upload size, and state capture source/time. An offline match
against this snapshot is not proof that the live device still has those
register values. This service does not read the registers.

The size/layout constraints follow upstream i915: Gen11+ WOPCM is 2 MiB;
Gen11+ reserves 36 KiB of end space; the HuC image and 16 KiB WOPCM reserve
determine the GuC base, aligned to 16 KiB; the remaining usable region is
assigned to GuC and checked for its image plus 16 KiB and 8 KiB reserved areas.
With no HuC image selected in this preflight profile, the planned GuC base is
16 KiB. The CSS-plus-uKernel copy destination used upstream is WOPCM offset
`0x2000`. The calculated plan is not a hardware register write.

## Safety and current limitation

The C artifact has no GPU PCI capability, BAR/MMIO, IOMMU DMA, GGTT, Bus Master
or GuC-start path. It only validates CPU-visible firmware and an explicitly
provided offline snapshot. The existing i915 upload-preparation service still
stages a read-only firmware object, and the separate opt-in
[ADLP GuC read-only DMA staging](intel-guc-dma-staging.md) service proves a
sealed device-read-only IOMMU lease for those bytes. Neither produces an
address usable by the GT: an IOMMU IOVA is not a GGTT or WOPCM address.

Upstream i915 binds firmware pages into GGTT and programs the resulting GGTT
offset as `DMA_ADDR_0`, copies CSS plus uKernel into WOPCM, writes the RSA
signature through MMIO scratch registers, starts the internal DMA operation,
then polls `GUC_STATUS`. The OS IOMMU IOVA API is a different address space and
cannot substitute for GGTT. A future loader still needs a display/GT ownership
handoff, bounded GGTT allocation/bind and cache/TLB visibility, safe unbind and
drain, WOPCM register read/lock validation, a minimal GT MMIO lease for the
source/destination/size/start/status registers, and GuC failure/reset handling.
These are not implemented by this preflight.

## Build

Compile only, with a zero-size/no-snapshot profile:

```powershell
.\scripts\build-intel-guc-layout-preflight.ps1 -CompileOnly
```

Offline CSS analysis of the pinned firmware can be built with:

```powershell
.\scripts\build-intel-guc-layout-preflight.ps1 `
  -FirmwarePath build\intel-guc-source-397a1b97\adlp_guc_70.bin
```

Without `-WopcmSnapshotPath`, this emits a CPU-only report with a computed
WOPCM layout plan, no runtime manifest, and no default-image entry. Supplying
a snapshot adds an offline register-layout check; it does not authorize
hardware writes or GPU startup.

## Upstream references

- [Intel i915 CSS header ABI](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_uc_fw_abi.h)
- [Intel i915 CSS parsing and GGTT upload source](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c)
- [Intel i915 WOPCM layout and snapshot validation](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/intel_wopcm.c)
- [Intel i915 GuC MMIO transfer and status protocol](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_guc_fw.c)
- [Intel i915 GuC register definitions](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_guc_reg.h)
