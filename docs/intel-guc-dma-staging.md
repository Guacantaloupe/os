# Intel ADLP GuC read-only DMA staging

`kernel/user/intel_guc_dma_stage.c` is a separate, opt-in x86_64 Ring 3
service for PCI `8086:A7A8` (Raptor Lake-P). It advances the pinned ADLP GuC
70.44.1 CSS+uKernel payload from the existing CPU-only staging step to a
sealed, device-read-only IOMMU DMA lease. It is a firmware-preparation step,
not an Intel GPU driver, GuC loader, or rendering path.

The Ring 3 service uses only the exact PCI Device capability and the
kernel-installed firmware capability. It has no direct BAR mapping or MMIO/PTE
write path. After the kernel proves a zero-range reservation, the service asks
the capability-gated kernel API to install and immediately remove the exact
84 GGTT PTEs. The kernel owns those MMIO writes. Neither component programs
WOPCM, enables PCI Bus Master, uploads or starts GuC, submits a command, changes
display state, or enters the default boot image.

## Capability boundary

The generated manifest contains exactly four resources:

| Resource | Rights | Value |
|---|---|---|
| `pci_match` | `read`, `dma` | `8086:A7A8`, class `030000` |
| `mem_broker` | `write` | 84 pages |
| `firmware_blob` | `read` | firmware ID `0x4900F004`, 341,696 bytes |
| `endpoint_private` | `read`, `write` | slot 1 |

There is no `mmio_bar` or `mmio_region` resource, no IRQ resource, and no PCI
write right. The `CAP_READ | CAP_DMA` Device grant authorizes only
`DMA_DEVICE_READ` mappings and their sync/unmap. It cannot create
`DMA_DEVICE_WRITE` mappings, write PCI configuration, or enable Bus Master;
those still require `CAP_WRITE`.

The service fails closed before staging unless `SYS_ABI_INFO` advertises the
features it relies on: firmware metadata, MemoryObject size, write seal,
read-only Device DMA, aligned auto-IOVA mapping, PCI config read, IPC sender
group, and `SYS_DEVICE_DMA_VERIFY`.

## Staging sequence

1. Recheck the exact vendor/device/class, the firmware ID, byte size and
   kernel-verified SHA-256, and the source MemoryObject page count.
2. Check PCI Command Bus Master is clear.
3. Map the firmware source read-only, re-hash the full 341,696 bytes, and
   validate the CSS header, 64-dword RSA signature size, exact CSS+uKernel
   span, RSA span, GuC 70.44.1 version, and submission ABI `0x00011401`.
4. Allocate an 84-page broker-backed MemoryObject, zero it, copy the exact
   firmware bytes through a temporary writable alias, then remove that alias.
5. Re-hash the staged object, compare every byte with the source, validate the
   staged CSS again, and require all allocation padding to be zero.
6. Install a `DMA_DEVICE_READ`-only IOMMU mapping with a kernel-selected
   page-aligned IOVA. Bus Master is still clear.
7. Permanently seal the MemoryObject with `SYS_MEMOBJ_SEAL_WRITES` and confirm
   a writable remap is refused. Then revoke the root `CAP_WRITE | CAP_GRANT`
   authority and re-prove the lease, leaving only `CAP_READ`.
8. Synchronize the full mapped allocation for the device in bounded chunks.
9. Prove the exact live mapping with `SYS_DEVICE_DMA_VERIFY`: same Device,
   same object capability, exact IOVA, exact page count, and
   `DMA_DEVICE_READ`. Shifted/short range and writable permission queries must
   fail. Recheck Bus Master is still clear.
10. Unmap the firmware source and serve only a `CAP_READ` derivative through
    private endpoint slot 1.
11. Call the read-only `SYS_I915_GUC_PLAN` with the sealed object. The kernel
    re-hashes it, finds the exact full-object `DMA_DEVICE_READ` mapping in the
    owned Device's ledger, rechecks that the mapping remains live, and derives
    the IOVA itself. This clears only the missing-IOMMU-IOVA blocker; the
    remaining blockers include GT ownership, trusted GGTT range, hardware
    writer, unknown hardware WOPCM state, and missing reset/interrupt paths.
12. Read the live GGTT through `SYS_I915_GUC_GGTT_SCAN_RESERVE`. The kernel
    maps only the bounded PTE window supervisor-only, scans at most 4096
    PTEs beginning at the 2 MiB WOPCM bias, and records one contiguous
    84-page all-zero range in a per-device software ledger. The returned GGTT
    offset and cookie are observations/reservation metadata only; this does
    not establish GT/display ownership.
13. Call `SYS_I915_GUC_GGTT_PTE_UPDATE` to install exactly the reserved 84
    PTEs for the sealed object's live read-only IOVA, write the Gen12 GuC TLB
    invalidation register under GT forcewake, then immediately remove the same
    entries and verify all 84 are zero again. The kernel revalidates the exact
    firmware hash/CSS, lease, reservation, geometry, MSI-X bounds, MSE-on, and
    BME-off before either action. The service exits this step with no PTE
    installed. See [Intel ADLP GuC GGTT PTE install/remove](intel-guc-ggtt-pte.md).

The service keeps the Device capability and the sealed DMA lease alive. Ending
the service revokes its capability tree and drops the staged image.

## Endpoint protocol

Private endpoint slot 1 uses local Ring 3 protocol version 1.

- Request label `0x4F534947444D4130`, `data[0] = 1`, other data words zero, no
  capability.
- Reply label `0x4F534947444D4131`; `data[0]` packs protocol version 1 in the
  high word and status in the low word (`0` success, `1` rejected request).
  `data[1]` is the kernel-assigned page-aligned IOVA. `data[2]` packs the
  upstream CSS+uKernel DMA span in the high 32 bits and the RSA scratch span
  in the low 32 bits. A successful reply transfers one read-only MemoryObject
  capability; the Device capability is never exported.

For the pinned profile the reported spans are:

- CSS header plus uKernel: **341,440 bytes** (128-byte CSS header plus
  341,312-byte uKernel).
- RSA scratch signature: **256 bytes** (64 dwords) at offset **341,440**.
- Exact firmware file: **341,696 bytes**, 84 pages.
- IOVA: a runtime value selected by `SYS_DMA_MAP_AUTO_ALIGNED`; it is not
  baked into the profile and is not available without running the service.

This IOMMU IOVA is not a GGTT/WOPCM address. Upstream i915 uploads GuC through
GGTT/WOPCM state and MMIO registers. The kernel performs a bounded GGTT
observation and a separate, reversible PTE install/remove of only the reserved
84 entries; the service verifies removal before it serves the image.

The kernel plan confirms the exact IOVA belongs to this sealed object and
read-only lease. It does not convert that IOVA to a GGTT offset. The separate
PTE-update syscall uses the reserved GGTT start page and writes only those
entries; the plan itself performs no write or hardware action.

## Deliberately not performed

- No user BAR mapping; the kernel uses a supervisor-only mapping for the
  bounded PTE scan and the exact reserved PTE install/remove. No user MMIO
  write authority is granted.
- No PTE is left installed after the service's install/remove proof, and no
  reservation is treated as proof of display/GT ownership or as permission to
  start hardware.
- No WOPCM register programming.
- No PCI Bus Master enable and no PCI configuration write.
- No GuC upload, start, command submission, reset, or interrupt.
- No display handoff, modesetting, or framebuffer ownership change.
- No default image integration; the generated Limine snippet is opt-in only.

An IOMMU read lease does not make firmware execute. The existing display
handoff and GT execution-ownership gate still applies, and this service does
not pass it.

## Build

Compile a fail-closed service with a zero-size profile, without a firmware
blob:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-intel-guc-dma-stage.ps1 `
  -CompileOnly -OutputDirectory build/intel-guc-dma-stage-compileonly-v1
```

Build the opt-in runtime profile against the pinned upstream file:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-intel-guc-dma-stage.ps1 `
  -FirmwarePath build/intel-guc-source-397a1b97/adlp_guc_70.bin `
  -OutputDirectory build/intel-guc-dma-stage-adlp-guc-70-r397a1b97
```

The builder verifies the exact filename, 341,696-byte size, SHA-256
`451ee39d1dcd0c8169dfb6af7b585e4873e8bf5ca72e7625e4d79b9cc66c2f4c`, CSS
version 70.44.1, and submission ABI before compiling. It writes the ELF,
binary, runtime manifest, staged firmware, Limine snippet, `staging.json`, and
provenance only under the requested `build/` directory. Manifest ID 35 and
firmware ID `0x4900F004` are reserved for this profile; the builder rejects
the other known opt-in Intel, AMD, and NVIDIA identities.

The snippet is not part of the normal image. Adding it is an explicit opt-in.
It starts only this staging service; it does not enable Intel rendering or
GuC execution.

## Upstream references

- [Intel i915 GuC CSS+uKernel DMA and RSA scratch path](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_guc_fw.c)
- [Intel i915 CSS parsing and upload-size checks](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c)
- [Current Linux i915 ADLP firmware profile selection](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c)
- Pinned firmware origin and local hash are recorded in the generated
  `firmware-provenance.json`.

No physical `8086:A7A8` device, firmware upload, GuC execution, QEMU run, or GPU
test is part of this build.
