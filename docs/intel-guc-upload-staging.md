# Intel ADLP GuC upload-preparation service

`kernel/user/intel_guc_upload_stage.c` is a separate, opt-in Ring 3 service for
PCI `8086:A7A8` (Raptor Lake-P). It is one step beyond CSS preflight: after the
kernel-installed, hash-bound firmware capability and exact PCI profile pass,
the service copies the complete CSS image into an 84-page broker-backed
MemoryObject. It unmaps the writable alias, revokes `CAP_WRITE`, verifies that
a writable mapping is denied, remaps read-only, compares every firmware byte
with the verified source, checks that allocation padding is zero, and exports
only `CAP_READ` through private endpoint slot 1.

The private endpoint's local Ring 3 protocol is:

- Request label `0x4f53494755435010`, `data[0] = 1`, other data words zero, no
  capability.
- Reply label `0x4f53494755435011`; `data[0]` packs protocol version 1 in the
  high word and status in the low word; `data[1]` is the exact CSS file size;
  `data[2]` packs upstream's CSS-plus-uKernel DMA span in the high word and
  RSA scratch span in the low word. A successful response transfers one
  read-only MemoryObject capability.

The data layout is for a future kernel-authorized loader to consume. Upstream
i915 specifies one DMA transfer containing the 128-byte CSS header plus
uKernel, and copies the 64-dword RSA signature through MMIO scratch registers.
The target `0x2000` is documented by the upstream GuC upload path. This service
only calculates and reports those spans; it does not perform either transfer.

The service also calls the read-only `SYS_I915_GUC_PLAN` ABI. The kernel
rechecks PCI `8086:A7A8`, the immutable stage's exact SHA-256 and CSS fields,
calculates the ADLP WOPCM plan, and decodes GGTT geometry from the documented
BAR0/GGMS layout. In CPU-only mode it returns seven explicit blockers:
missing GT ownership, missing trusted GGTT reserved range, missing DMA IOVA,
disabled hardware writer, unknown hardware WOPCM lock/layout state, missing
GuC reset path, and missing GuC interrupt/communication path. `WOPCM_VALID`
means the firmware's software layout fits the assumed ADLP partition; it does
not mean the device's WOPCM registers were programmed. The plan does not consume
live WOPCM state. A separate fixed-register `SYS_I915_GUC_HW_STATE` query can
observe the current WOPCM size/lock and GuC offset, but that observation does
not prove ownership or authorize a state change. In CPU-only plan mode the GGTT
offset and DMA IOVA stay `UINT64_MAX`, and all plan hardware-action flags
remain zero.
The separate PTE-update syscall can install and remove only the exact 84 PTEs
in the live zero-range reservation for the sealed object, under GT forcewake
and the upstream Gen12 invalidation register. That is not an upload writer: it
does not choose a GuC-visible address, program WOPCM, or leave a PTE installed.
A real upload still needs GT/display ownership plus the reset, WOPCM, and
interrupt paths. See
[Intel ADLP GuC GGTT PTE install/remove](intel-guc-ggtt-pte.md).

The separate DMA-stage service may call the same plan with its sealed
device-read-only object. In that mode the kernel validates the exact live
IOMMU mapping from its own Device ledger, returns the mapped IOVA, and clears
only the missing-IOMMU-IOVA blocker. That IOVA is not the GGTT offset used for
GuC upload; the other six blockers remain.

## Safety boundary

The CPU-only stage remains the hash/format preflight. A separate opt-in
[ADLP GuC read-only DMA staging](intel-guc-dma-staging.md) service keeps the
same exact PCI identity and firmware profile, adds PCI `read,dma` with no
BAR/MMIO resource, installs a sealed `DMA_DEVICE_READ` IOMMU lease, and proves
that exact live lease with `SYS_DEVICE_DMA_VERIFY`. It still does not upload or
start GuC.

The manifest grants only a read-only exact `8086:A7A8` PCI capability, an
84-page memory broker, the one hash-pinned ADLP firmware blob, and a private
endpoint. It contains no BAR/MMIO, DMA, IRQ, or Bus Master authority. The
read-only plan syscall does not create those rights. The service never writes
GT registers, resets the device, uploads or starts GuC, submits commands,
changes display state, or edits the default boot image.

The existing display handoff and GT execution lease gates still apply. This
artifact is CPU-side staging only and is not an Intel rendering driver or a
GuC loader. The object is kept alive by the service; stopping the service
revokes its capability tree and makes the staged image unavailable.

## Build the opt-in artifact

Use the pinned firmware already fetched from linux-firmware, or pass the same
file explicitly:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-intel-guc-upload-stage.ps1
```

The builder checks the official file's exact size, SHA-256, GuC version and
submission ABI before compiling. It creates the ELF, binary, runtime manifest,
staged firmware, Limine snippet, `staging.json`, and source provenance only
under `build/intel-guc-upload-stage-adlp-guc-70-r397a1b97/`. The snippet is not
included in the normal image; review and append it explicitly to opt in.

For a compiler-only check with a zero-size, fail-closed profile:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-intel-guc-upload-stage.ps1 -CompileOnly
```

## Upstream references

- Intel's archived `intel-gpu/kernel` GuC upload path, including the shim
  preparation, RSA scratch transfer, CSS+uKernel DMA, and GuC startup wait:
  [intel_guc_fw.c](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_guc_fw.c).
- Intel's CSS size parsing and upload-size checks:
  [intel_uc_fw.c](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c).
- Current Linux i915 ADLP firmware profile selection:
  [intel_uc_fw.c](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c).
- Pinned firmware origin is recorded in the generated `firmware-provenance.json`.

No physical `8086:A7A8` device, firmware upload, GuC execution, QEMU run, or
GPU test is part of this build check.
