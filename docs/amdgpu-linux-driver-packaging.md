# AMD amdgpu.ko packaging profile

[`scripts/package-amdgpu-linux-driver.py`](../scripts/package-amdgpu-linux-driver.py)
adds an opt-in x86-64 packaging profile for one externally supplied
`amdgpu.ko` targeting PCI `1002:744C` (Navi 31). It does not download or build
the AMD module or firmware. The checked-in profile is
[`config/amdgpu-navi31-linux-profile.json`](../config/amdgpu-navi31-linux-profile.json).

The wrapper reads one bounded ELF64 module snapshot and requires a
subsystem-unrestricted `.modinfo` PCI alias matching vendor `1002`, device
`744C`, class `030000`, and exactly one `vermagic` equal to the requested
target value. It requires one explicitly supplied file for every `.modinfo`
`firmware=` declaration, rejects missing or undeclared firmware, and verifies
each payload's exact size and SHA-256. Caller firmware IDs must be unique and
within the AMD-reserved `0x4A000000..0x4AFFFFFF` range. The current runner ABI
limits the inventory to 16 images and 64 MiB combined; a broader upstream
`amdgpu.ko` firmware table will fail packaging if it exceeds those limits.

The same snapshotted module bytes, `Module.symvers`, target `vmlinux` BTF,
kernel `.config`, symbol allowlist, and vermagic are passed to the existing
module auditor and generic Linux DBT packager. The staging descriptor records
SHA-256 fingerprints for the module, runner, manifest, profile, every firmware
payload, and each ABI input. It also records the caller-supplied upstream
commit as an assertion; that revision is not cryptographically proven to be
the source of the `.ko`.

The package grants PCI access only for `1002:744C` display-class hardware. Its
primary BAR grant is fixed to BAR5, the register aperture selected by the
ROCm [`amdgpu_device.c`](https://github.com/ROCm/amdgpu/blob/master/drivers/gpu/drm/amd/amdgpu/amdgpu_device.c)
for ASICs at or newer than Bonaire. The caller supplies
the measured page-aligned absolute BAR5 range and may add at most five explicit
BAR subranges. Each grant is limited to 4096 pages (16 MiB), ranges must not
overlap, and the manifest only grants the declared ranges. DMA is bounded by
the existing 32–48-bit IOVA ABI and an explicit Memory Broker quota. The IRQ
slot must be selected explicitly: provide a legacy IRQ pair, or pass
`--no-legacy-irq` to keep an `irq_optional` slot and use device-scoped
MSI/MSI-X. The host currently limits MSI/MSI-X to eight vectors. PCI matching,
DMA, BAR, and IRQ capabilities are scoped to the selected device by the
existing manifest manager.

## Required inputs

All Linux ABI artifacts must come from the same target kernel build: the
external `.ko`, `Module.symvers`, `vmlinux` with BTF, `.config`, exported-symbol
allowlist, and exact vermagic. The generic auditor checks the module's imports,
CRC/version requirements, allowlist, and vermagic; the generic packager checks
the supplied BTF/config-dependent layouts. The fingerprints make the selected
inputs reviewable, but the wrapper cannot independently prove that separately
provided BTF and `.config` files belong to the same build. The caller must
provide and verify that provenance.

The target device BDF and BAR ranges are also caller-supplied measurements.
The manifest binds by exact vendor/device/class, not by a persistent BDF; the
runtime must resolve one unique matching function before granting resources.
Do not use a BAR base or IRQ number copied from a different machine.

## Invocation

```powershell
python scripts/package-amdgpu-linux-driver.py path/to/amdgpu.ko `
  path/to/Module.symvers `
  --kernel-btf path/to/vmlinux `
  --kernel-config path/to/.config `
  --allowlist path/to/audited-symbol-allowlist.txt `
  --vermagic 'exact-target-vermagic modversions' `
  --upstream-revision 0123456789abcdef0123456789abcdef01234567 `
  --abi-profile-id 0x... --driver-id 25 `
  --module-image-max 65536 `
  --page-offset-base 0xffff888000000000 --vmemmap-base 0xffffea0000000000 `
  --struct-page-size 64 --struct-page-flags-offset 0 `
  --struct-page-mapcount-offset 20 --struct-page-refcount-offset 24 `
  --pci-bus 1 --pci-device 0 --pci-function 0 `
  --bar-physical-base 0x... --bar-offset-pages 0 --bar-pages 16 `
  --mmio-grant 7:0:0:0x...:16 `
  --no-legacy-irq `
  --dma-address-bits 48 --dma-broker-pages 32768 `
  --firmware 'exact-name-from-modinfo=0x4a000001:path/to/firmware.bin'
```

Repeat `--firmware` once for every distinct `firmware=` name in the module's
`.modinfo`; choose a unique ID in the reserved AMD range for each file. Repeat
`--mmio-grant` only for measured, required subranges; additional capability
slots must be consecutive, starting at `6 + firmware_count` (the example's
slot `7` assumes one firmware file). The primary BAR5
grant occupies slot 1. Legacy IRQ mode requires both `--pci-irq-line` and
`--linux-irq-number` and cannot be combined with `--no-legacy-irq`.

Successful output is staged under
`build/amdgpu-linux-compat-x86_64/`: a Ring 3 runner, manifest and manifest
configuration, read-only `.ko`, exact firmware payloads, profile JSON, and
`staging.json`. The generic Linux runner only accepts its implemented imports,
relocations, and instruction subset; unsupported requirements fail closed.
The x86-64 image builder automatically consumes this staging directory when it
is present: it verifies the exact Navi31 PCI/class identity, BAR5 primary
grant, AMD firmware ID range, payload sizes and digests, capability slots, and
the manifest against its configuration, then adds the runner, module, manifest,
and firmware Limine tags and ESP copies. If the directory is absent, no AMD
driver is claimed or packaged. This integration does not load the module,
initialize the GPU, or prove that runtime firmware loading succeeds.

## Compatibility limits

This is a packaging profile, not an AMD GPU driver. It does not prove that
`amdgpu.ko` imports are available, that the module can complete probe, or that
firmware loads successfully. It does not initialize PSP/SMU/GFX, validate
firmware signatures, configure GPU page tables or rings, submit work, perform
display modesetting, or provide 3D acceleration. BAR/MMIO and DMA access remain
bounded by manifest grants and the generic runner's checks. If the module needs
more than six BAR ranges, a range larger than 16 MiB, more than 16 firmware
images, more than 64 MiB of firmware, more than eight MSI/MSI-X vectors, or an
unimplemented Linux shim, packaging or runtime use will fail closed.

No vendor `amdgpu.ko` or AMD firmware files were present for an end-to-end
package in this workspace. Syntax/help checks do not validate a real AMD
module, its firmware, or hardware operation.
