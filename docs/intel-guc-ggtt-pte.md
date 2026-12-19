# Intel ADLP GuC GGTT PTE install/remove

This note covers only PCI `8086:A7A8` (Raptor Lake-P, upstream ADLP Gen12) and
the existing sealed 84-page ADLP GuC 70.44.1 staged MemoryObject. It adds a
kernel-owned, reversible GGTT PTE install/remove operation. It is not a GuC
loader and does not establish display or GT execution ownership.

## Upstream semantics used

Upstream i915 writes one 64-bit Gen8+ GGTT PTE with `writeq()` at
`gsm + offset / 4096` and then calls the GGTT invalidate callback
([`gen8_ggtt_insert_page()`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_ggtt.c)).
The PTE value is `dma_addr | GEN8_PAGE_PRESENT`, with the address in bits 45:12
([`gen8_ggtt_pte_encode()`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_ggtt.c),
[`GEN12_GGTT_PTE_ADDR_MASK`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_gtt.h)).
Gen8+ GGTT has no read-only PTE bit on this platform; the exact read-only IOMMU
lease remains the write barrier. The kernel requires that lease to still be
live and complete-object before writing any PTE.

For ADLP, i915 uses the GuC GGTT invalidation path. When the GuC H2G TLB
invalidation command is not available, the Gen12 fallback is a write of
`GEN12_GUC_TLB_INV_CR_INVALIDATE` to `GEN12_GUC_TLB_INV_CR` (`0xCEE8`, bit 0)
([`guc_ggtt_invalidate()`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_ggtt.c),
[`intel_guc_reg.h`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/uc/intel_guc_reg.h)).
That register is in the Gen12 GT forcewake range `0xB400..0xCFFF`
([`__gen12_fw_ranges`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/intel_uncore.c)).
The kernel therefore takes GT forcewake through `FORCEWAKE_GT_GEN9` (`0xA188`)
and `FORCEWAKE_ACK_GT_GEN9` (`0x130044`) around the invalidation, using the same
kernel bit 0 / fallback bit 15 protocol as the existing GuC hardware-state
reader
([`intel_gt_regs.h`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_gt_regs.h),
[`i915_reg.h`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/i915_reg.h)).

ADLP does not need the WC `GFX_FLSH_CNTL_GEN6` flush: upstream
`needs_wc_ggtt_mapping()` is false for Gen11+, and this kernel maps GSM
uncached. PTE and invalidation writes are CPU MMIO. Upstream does not require
PCI Bus Master for them; this path keeps Bus Master clear and never starts DMA.

## Kernel ABI

`SYS_I915_GUC_GGTT_PTE_UPDATE` (89) takes:

```
(device_cap, staged_memobj_cap, reservation_cookie, action,
 output_ptr, output_capacity)
```

`action` is `OS_INTEL_I915_GUC_GGTT_PTE_ACTION_INSTALL` or
`..._ACTION_REMOVE`. The output is
`kernel_intel_i915_guc_ggtt_pte_v1_t` with typed status, valid, blocker, and
action flags plus the exact GGTT offset, IOVA, page count, and reservation
cookie. A caller must hold the exact `CAP_READ|CAP_DMA` Device capability and
the `CAP_READ` staged MemoryObject capability. The kernel derives the IOVA from
its own DMA ledger; the caller cannot supply an IOVA or GGTT offset.

The install path revalidates, in order:

1. exact vendor/device/class, live PCI identity, BAR assignment, and no fault;
2. the exact sealed full-object `DMA_DEVICE_READ` lease, one DMA record, no
   writable or executable aliases;
3. the exact per-device reservation: same MemoryObject, IOVA, 84 pages, GSM
   physical base, PTE-table bytes, aperture bytes, start page, and cookie;
4. live `GMCH_CTRL` GGTT geometry, MSE on, BME off, no writable user MMIO, and
   no MSI-X table/PBA overlap on any mapped page;
5. on install only, the exact pinned firmware SHA-256, CSS header, uKernel/RSA
   spans, and zero allocation padding.

It maps only the already-scanned 32 KiB PTE window plus the three fixed GT
register pages, all supervisor-only. Install writes exactly the 84 reserved
qwords; remove writes zero only to entries proven to belong to this reservation,
followed by the one invalidation dword. No user mapping, generic BAR write,
WOPCM write, GuC command, reset, upload, or start is exposed.

## Remove, partial install rollback, and ownership

Install sets `i915_guc_ggtt_pte_installed` before the first PTE store and records
an 84-bit per-entry write ledger before each store. A failed readback or
invalidation confirmation can therefore leave a mix of installed and still-zero
entries without losing the record of which entries this reservation attempted to
own. A forcewake-release failure instead quarantines the Device while retaining
ownership and the reservation. `SYS_I915_GUC_GGTT_SCAN_RESERVE` returns
`RESERVATION_CONFLICT` while the installed-ownership bit is set, so a retry
cannot quarantine or clear the reservation that remove needs.

Remove:

- revalidates the same Device/stage/reservation, sealed DMA lease, and PCI state;
- classifies all 84 entries against the per-entry ledger and the exact PTE values
  derived from the same sealed lease and reservation cookie;
- zeroes only entries whose ledger bit is set and whose live value still equals
  the expected PTE; an untracked, zero, or replaced qword is never overwritten;
- writes the Gen12 invalidation and reads all 84 entries back;
- clears ownership and the reservation only after every entry reads zero, no
  foreign entry was observed, and the lease/PCI/GMCH state is still the same.

If a foreign value is present or the readback is not entirely zero, remove
reports `BLOCKED` with `OWNED_VALUE_MISMATCH` and/or
`PARTIAL_ROLLBACK_PENDING`, sets `PTE_PARTIAL_ROLLBACK` when it zeroed a subset,
and retains the installed-ownership bit, reservation, DMA pin, and Device
tombstone. While the owner and the exact Device/stage capabilities remain live,
the same remove may be retried with the same cookie once the foreign condition
is resolved. If the owner exits or revokes the stage capability, the Device is
kept in quarantine instead of recycling the IOVA.

Teardown paths refuse to disable the IOMMU domain, drop DMA pins, retire the
Device, unmap the staged lease, or clear the reservation while PTEs may remain.
A failed remove is therefore retryable; a killed owner leaves a quarantine
rather than a recycled IOVA.

## Opt-in service use

The existing `intel-guc-dma-stage` service calls install and then immediately
remove after the zero-range reservation succeeds. It verifies both result
structures and exits without leaving a PTE behind. This exercises the reversible
hardware path without turning the staging service into a loader. The service
still serves only the sealed read-only image and keeps Bus Master off.

Build evidence:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-intel-guc-dma-stage.ps1 `
  -CompileOnly -OutputDirectory build/intel-guc-dma-stage-pte-compileonly-v2
```

## Remaining blockers

- No GT/display execution ownership or handoff proof.
- No WOPCM hardware lock/layout programming.
- No GuC reset, upload, start, interrupt, or command path.
- No Bus Master enable or device-write DMA lease.
- The PTE path has not been run on a physical `8086:A7A8`; this is build-only
  evidence, not hardware validation or GPU support.
