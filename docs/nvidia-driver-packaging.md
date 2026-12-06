# NVIDIA Linux driver staging

> **Module groups are disabled.** `--group-profile` and `.kog` staging are
> rejected. The current group design uses separate per-member guest address
> spaces and a shared guest-address-keyed runner context, so cross-module
> pointers and resource ownership are unsafe. Only the single-`nvidia.ko` path
> below is available; no multi-module NVIDIA compatibility is claimed. See
> [`linux-driver-module-groups.md`](linux-driver-module-groups.md).

`scripts/package-nvidia-linux-driver.py` adds an opt-in, exact x86-64 profile
for a caller-selected NVIDIA PCI display device, an externally built NVIDIA
open `nvidia.ko`, and caller-supplied matching GSP firmware. The selected PCI
device is no longer pinned to the RTX 4060 Laptop (`10de:28a0`): the packager
requires vendor `10de` and checks that the supplied module's `.modinfo` PCI
alias and `MODULE_VERSION` match the selected identity and release. The current
firmware profile remains Ada-only: callers must supply the exact Linux request
name `nvidia/<release>/gsp_ad10x.bin`. The tool does not guess a generation from
an arbitrary PCI ID: it uses the explicit Ada device-ID list in
[`config/nvidia-ada-pci-device-ids.json`](../config/nvidia-ada-pci-device-ids.json),
which records its NVIDIA upstream source release, as the Ada-family gate; it
then requires the exact selected device to match the supplied module's `.modinfo`
PCI alias as a second check. Firmware bytes are not downloaded, copied from
another driver release, or included in this repository.

NVIDIA firmware IDs are reserved to `0x4e000000..0x4effffff`, disjoint from
the i915 packager's `0x49000000..0x49ffffff` range. The image builder resolves
every active driver manifest to a config or staged descriptor and rejects
duplicate driver IDs, duplicate active firmware references, missing firmware
modules, or reused firmware IDs across both staged GPU bundles and the base
Limine configuration. The kernel repeats firmware ID uniqueness checks across
accepted manifests before resolving or caching payloads.

The script reuses the Linux module import audit, target-kernel BTF/layout
profile, bounded Ring 3 DBT runner, capability-scoped BAR-grant/DMA/IRQ
resources, and read-only `firmware_blob` resources. The original `.ko` is staged
as a separate read-only boot artifact, not embedded into the runner; group
`.kog` bundles are rejected. Its manifest resource ID equals the driver ID,
and the 64 MiB artifact size, filename, SHA-256 digest, and
`driver-module:<id>:<sha256>` Limine tag are cross-checked by the image builder. The runner uses module capability slot 5, with firmware
capability handles beginning at slot 6. The image builder requires the fixed
slots 0 through 5 (`pci_match`, `mmio_bar`, `irq`, `mem_broker`,
`endpoint_private`, `driver_module_image`) with the expected per-slot rights
and orderly-stop/group-exit endpoint, and exactly one `firmware_blob` per
staged image. Additional MMIO BAR grants, when supplied, must use the
consecutive `mmio_bar` capability slots after the firmware resources; each is
checked for its explicit slot, BAR index, BAR-relative offset, page count,
`parent_resource: 0`, and read/write rights. Staging metadata is cross-checked
against the same slot/BAR/offset/pages and the absolute profile address. Extra
or reordered resources are otherwise rejected. Each
firmware image gets its own opaque ID and verified SHA-256 Limine tag. Firmware is capped at 64 MiB
per manifest and per contiguous MemoryObject; the global MemoryObject budget
remains 128 MiB. The x86-64 image builder checks the staged release, selected
GPU identity, runner/module/manifest/firmware file names, and artifact digests
before adding the runner, separate `.ko`, manifest, and firmware blobs to Limine.
It also recompiles the staged manifest configuration and requires the same
binary manifest bytes, rejects a non-`.ko` module image, and checks each staged
firmware file's actual length as well as its digest. It cross-checks each
staged firmware slot, opaque ID, and exact byte size against the corresponding
`firmware_blob` resource in the staged manifest, requires the canonical
`6 + index` slot and lowercase SHA-256 tags, and therefore rejects a descriptor
whose slots, IDs, sizes, or digests no longer match instead of producing a
package with an unparseable firmware tag. The build does not re-parse
`nvidia.ko`'s `.modinfo` or rerun the Ada alias/release audit against the staged
module; those remain construction-time packager checks.

The packager reads the supplied `nvidia.ko` once into a size-bounded byte
snapshot. The same bytes drive `.modinfo` PCI alias/version checks, SHA-256
identity, module audit, runner packaging, and the staged read-only `.ko`, so
replacing the input path during packaging cannot make those artifacts describe
different module bytes.

Example invocation (all ABI, BAR, IRQ, DMA, BTF, symbol allowlist, and firmware
inputs must come from the same target build/device profile):

```powershell
python scripts/package-nvidia-linux-driver.py path/to/nvidia.ko `
  path/to/Module.symvers `
  --kernel-btf path/to/vmlinux `
  --kernel-config path/to/.config `
  --allowlist path/to/audited-symbol-allowlist.txt `
  --vermagic 'exact-target-vermagic modversions' `
  --nvidia-release 620.85.02 `
  --firmware-release 620.85.02 `
  --profile-id 0x... --driver-id 23 `
  --module-image-max 65536 `
  --page-offset-base 0xffff888000000000 --vmemmap-base 0xffffea0000000000 `
  --struct-page-size 64 --struct-page-flags-offset 0 --struct-page-mapcount-offset 20 `
  --struct-page-refcount-offset 24 `
  --pci-bus 1 --pci-device 0 --pci-function 0 `
  --pci-vendor-id 0x10de --pci-device-id 0x28a0 `
  --bar-index 0 --bar-offset-pages 0 --bar-physical-base 0x... --bar-pages 4096 `
  --mmio-grant 7:1:262144:0x...:4096 `
  --pci-irq-line 11 --linux-irq-number 43 `
  --dma-address-bits 48 --dma-broker-pages 32768 `
  --firmware 'nvidia/620.85.02/gsp_ad10x.bin=0x4e000001:6:path/to/gsp_ad10x.bin'
```

`--group-profile` is rejected. The packager does not stage a `.kog` group
bundle: the current runtime gives each member a separate guest address space,
forwards raw cross-module pointers without translation, and shares one
guest-address-keyed runner context without member ownership. The reserved
[schema](../config/nvidia-linux-module-group.schema.json) and the
[future-work notes](linux-driver-module-groups.md) describe what must be
implemented before a group can be considered. Do not claim NVIDIA multi-module
compatibility from the current code.

The optional repeated `--mmio-grant HANDLE:BAR_INDEX:[OFFSET_PAGES:]BASE:PAGES`
form adds independent BAR subrange grants, up to six total including the primary
`--bar-*` grant. The primary grant is at `--bar-offset-pages` (default 0, which
preserves old full-BAR-at-offset-zero profiles); for a nonzero offset,
`--bar-physical-base` is the absolute base of that subrange, not the BAR base.
Each grant must use a disjoint
BAR-relative page interval and a disjoint page-aligned physical interval;
multiple disjoint subranges of one BAR may use distinct handles, but duplicate
BAR/offset grants and overlaps fail closed. Additional handles must be the
consecutive capability slots after the firmware resources
(`6 + firmware count + index`), because the packager appends their `mmio_bar`
resources after the firmware entries. Manifest `mmio_bar` resources encode the
exact BAR offset and page count, and staging metadata records the handle, BAR,
offset, absolute base, and pages. `pci_iomap_range`/`pcim_iomap_range` must fit
wholly inside one grant; a full-BAR `pci_iomap` requires one grant covering the
entire BAR and is never silently shortened to a subrange. `pci_request_region(s)`
only claims the exact device resource and does not grant mapping authority.
Omitting `--mmio-grant` preserves the legacy single-range behavior.

`--pci-irq-line` and `--linux-irq-number` are an optional pair. Supplying both
preserves the validated legacy INTx resource and runner IRQ capability at slot
2. Omitting both, or passing `--no-legacy-irq`, emits an `irq_optional`
manifest slot with zero rights/arguments/parent and leaves the runner's IRQ
capability and Linux IRQ number at `UINT32_MAX`; slot 2 still occupies the same
manifest index, so firmware and additional MMIO handles do not move. This is
for devices that allocate device-scoped MSI/MSI-X through `SYS_IRQ_MSI`; it
does not add any manifest IRQ authority. Supplying only one of the pair, or
combining either with `--no-legacy-irq`, is rejected.

The example is a schema illustration, not a ready-to-run hardware profile; its
PCI BDF, BAR size/base, IRQ, Linux IRQ mapping, target-kernel offsets, release,
and module must be measured/provided for the actual machine. The GSP release
argument must match the module `.modinfo` version, but this is metadata
matching and SHA-256 integrity, not a firmware signature or authenticity
check.

This path still has major blockers before it can drive a GPU:

- The external `.ko` artifact is capped at 64 MiB; its relocated code/data
  image remains capped at 32 MiB. Separate boot loading removes the prior
  runner-ELF size coupling, but does not guarantee a particular NVIDIA release
  fits these limits or its ABI/profile checks.
- Multi-module staging is disabled: `--group-profile` is rejected and the image
  builder rejects `.kog` and group staging metadata. The package still does not
  supply the matching NVIDIA user-space driver stack, a complete cross-module
  export/CRC table, or a real module set. See
  [`linux-driver-module-groups.md`](linux-driver-module-groups.md).
- The runner still rejects imports, Linux kernel services, instructions, and
  NVIDIA module-to-module interfaces that its bounded DBT shims do not support.
  A future group implementation must first provide a shared guest address space
  plus member-scoped ownership for PCI, MMIO, IRQ, DMA, firmware, workqueue,
  lock, page, and custom-profile state; the current code does not.
- No exact NVIDIA module, target kernel ABI profile, or matching GSP image has
  been supplied in this workspace; no module initialization, display, GPU
  command submission, or physical hardware validation is claimed.
- Multi-BAR and BAR-subrange plumbing is present, but it only grants and maps
  up to six disjoint capability-scoped ranges. It does not add NVIDIA
  BAR0/BAR1 programming, GSP boot, GPU memory management, interrupts beyond
  the existing limited shims, or display/3D support. Offset-zero single-BAR
  defaults remain compatible.

NVIDIA documents that its open modules must be paired with GSP firmware and
userspace components from the corresponding driver release, and that
`nvidia.ko` includes a prebuilt OS-agnostic object separate from its Linux
kernel-interface layer. See the [official NVIDIA open GPU kernel module
README](https://github.com/NVIDIA/open-gpu-kernel-modules#how-to-build) and the
[official GSP firmware documentation](https://download.nvidia.com/XFree86/Linux-x86_64/580.82.09/README/gsp.html).
