# GPU upstream references

The OS uses these projects as technical references for future GPU drivers.
They are Linux driver stacks, not drop-in modules for this kernel: they depend
on Linux DRM/KMS, memory management, interrupt, firmware-loading, and userspace
interfaces that this OS does not implement.

## Intel

The [Intel GPU organization](https://github.com/intel-gpu/) contains several
different projects. In particular, [`intel-gpu/kernel`](https://github.com/intel-gpu/kernel)
is an archived Linux kernel fork (archived January 6, 2023) for the Iris Xe MAX
adapter; it is not a current general Intel GPU driver baseline. The
[i915 backports](https://github.com/intel-gpu/intel-gpu-i915-backports) and
[Xe KMD backports](https://github.com/intel-gpu/xekmd-backports) are Linux
out-of-tree/backport trees. They depend on the Linux DRM subsystem, firmware,
and other kernel interfaces; they are not OS-independent driver libraries.
For current native-driver work, use the active Linux mainline
[i915](https://github.com/torvalds/linux/tree/master/drivers/gpu/drm/i915)
and [Xe](https://github.com/torvalds/linux/tree/master/drivers/gpu/drm/xe)
implementations as implementation references. The Intel repos can still help
map their particular backport branches and firmware packaging, but are not a
replacement for those mainline references.

The i915 backports README focuses on Arc Alchemist, Data Center Flex, and Max
devices; it says the Alchemist backport path is without display and recommends
upstream i915 for normal use. Neither it nor the archived Xe MAX kernel fork
should be treated as a ready driver for this OS.

Intel's [`drm-uapi-helper`](https://github.com/intel-gpu/drm-uapi-helper)
publishes synchronized i915/Xe UAPI headers for user-space consumers. Those
headers are useful references when defining a stable OS GPU/Mesa interface,
but copying the UAPI alone does not provide the kernel implementation behind
its ioctls.

The [Intel GPU firmware repository](https://github.com/intel-gpu/intel-gpu-firmware)
contains firmware binaries rather than driver code. Its README ties those
binaries to the Linux i915 stack. Review its separate copyright terms before
bundling or redistributing any firmware.

## AMD

[`ROCm/amdgpu`](https://github.com/ROCm/amdgpu) is a fork of the upstream Linux
AMDGPU driver used by ROCm. It is useful as a reference for ASIC-specific
initialization, firmware, memory management, and command submission. It is a
large Linux kernel tree rather than a standalone driver library.

## NVIDIA

[`NVIDIA/open-gpu-kernel-modules`](https://github.com/NVIDIA/open-gpu-kernel-modules)
publishes NVIDIA's Linux open kernel modules. The repository documents support
for Turing and later GPUs and requires matching-version GSP firmware and NVIDIA
userspace components. The current Windows `Win32_VideoController` inventory on
the development host reports an RTX 4060 Laptop GPU (PCI `10DE:28A0`), which is
within the documented generation range, but this does not mean the Linux
module can load in this OS. Intel (`8086:A7A8`) and AMD GPUs are not present in
this inventory; the Intel identity remains a code profile only, and AMD cannot
be hardware-validated on this host.

## Use in this OS

The OS records PCI display devices and has an optional x86-64 VirtIO-GPU 2D
frame-presentation path. The x86-64 compositor discovers up to four GPU-output
providers through manifest role flags rather than a hard-coded VirtIO driver
ID or module name; it currently selects one output provider for the desktop.
It does not import or execute the Linux kernel modules listed above. Native
Intel, AMD, and NVIDIA support still needs device-specific initialization,
firmware handling, GPU memory management, command submission, and a userspace
ABI. In particular, Mesa Iris cannot run on the current OS: there is no DRM/KMS
render-device ABI for GEM buffer allocation/mapping, command submission, or
synchronization, and there is no native Intel GPU backend implementing it. UAPI
headers only define request layouts; they do not provide the corresponding
kernel objects, security checks, or DMA isolation. Any Intel submit path must
first be backed by a validated IOMMU/DMA boundary and command validation. Future
native drivers should use the OS's isolated Ring 3 driver boundary, retain
kernel control of DMA/IOMMU policy, and expose a DRM-like contract that Mesa can
target. Review each source file's license and firmware copyright terms before
copying code or redistributing binaries.

The opt-in `scripts/build-mesa.ps1 -EnableHardwareDrivers` profile has compiled
Mesa 26.3.1 Iris, Nouveau, RadeonSI, softpipe, and the corresponding winsys
objects on the current x86-64 toolchain. The pinned `mesa_clc` and
`vtn_bindgen2` native tools are built by
[`scripts/build-mesa-host-tools.ps1`](../scripts/build-mesa-host-tools.ps1).
The Windows SPIR-V text-mode corruption is fixed, and the full target build
completed. `libiris.a` is a thin archive referencing object files in the build
tree, as do the Nouveau, RadeonSI, softpipe, and winsys archives. They are not
standalone distributable libraries. These outputs are build artifacts only:
the image builder does not package or link them, and the OS does not yet
implement the DRM/KMS device ABI, GPU memory objects, context/command submission,
or GPU reset paths they expect. A successful archive build therefore does not
mean any Intel, AMD, or NVIDIA GPU can accelerate applications in this OS.

The opt-in Intel and NVIDIA inventory probes are scoped to exact PCI display
controller class `0x030000`; their manifests do not treat class as a wildcard.
The Intel probe currently enumerates PCI identity and creates only a read-only
BAR0 mapping. It does not initialize i915, enable DMA, handle interrupts, set
display modes, or render. The NVIDIA probe validates PMC_BOOT_0 architecture
and PMC_BOOT_42 chipset/revision identity (AD107 for `10DE:28A0`) through its
read-only BAR0 mapping. This is the chip/HAL identification stage only: it does
not initialize engines, load GSP firmware, handle interrupts, or submit work.

## First hardware targets and the binding gap

The Intel code profile targets `8086:A7A8`, but that device is absent from the
current host inventory, so its probe/service cannot receive physical-hardware
validation here. Linux mainline lists Raptor Lake-P IDs in i915's PCI table, so
the first reference should be mainline i915 rather than the archived Iris Xe
MAX kernel fork or a Xe KMD backport as a drop-in display driver. The detected
NVIDIA `10DE:28A0` is a separate target:
NVIDIA's open kernel modules still pair with version-matched GSP firmware and
NVIDIA user-space components. No AMD GPU is currently available for hardware
validation, so ROCm/amdgpu can guide a later port but cannot be runtime-checked
on this host. The opt-in [Navi 31 PSP boot-stage planner](amd-navi31-psp-boot.md)
now proves its live read-only DMA lease in the kernel, observes only the pinned
PSP `C2PMSG_35/36/58/81` status dwords, and records the exact upstream
SysDrv-then-SOS command sequence and wait bounds. Its execution gate remains
closed: the IOMMU IOVA is not a proven PSP-visible GPU MC firmware-primary
address, and Navi 31 device ownership/reset and Bus Master transition
authority are absent. That is source and profile work, not a firmware boot.
The separate opt-in [Intel ADLP GuC read-only DMA staging](intel-guc-dma-staging.md)
service uses the same exact `8086:A7A8` identity and pinned 341,696-byte ADLP
GuC 70.44.1 profile. Its manifest grants PCI `read,dma` only and no BAR/MMIO
resource; it copies and re-hashes the CSS+uKernel image, maps only
`DMA_DEVICE_READ`, seals the MemoryObject, proves the exact live IOVA/object
lease with `SYS_DEVICE_DMA_VERIFY`, and exports `CAP_READ`. It does not write
arbitrary GGTT PTEs, program WOPCM or GPU MMIO, enable Bus Master, upload/start
GuC, or render. A separate capability-gated syscall installs then removes only
the exact reserved 84 PTEs for that sealed object, with the upstream Gen12 GuC
TLB invalidation register; the service leaves no PTE installed. This staging
lease is not an i915 driver, is not part of the default image, and does not
satisfy the execution ownership gate; its IOMMU IOVA is not a GGTT/WOPCM
address.
Before any i915 command submission, follow the boot-display and
GPU execution ownership gate in
[`intel-i915-execution-ownership.md`](intel-i915-execution-ownership.md).

The Linux ET_REL package path can opt into a relocated module image up to
32 MiB, using an explicitly assigned Memory Broker for guest storage,
separate code/data staging, and instruction-boundary metadata. The default
remains 64 KiB. GPU packagers now keep the original `.ko` outside the runner
ELF as a read-only, SHA-256-tagged Limine module image, capped at 64 MiB; the
manifest resource and image builder bind its ID, size, file, digest, and boot
tag. The runner still needs a supported ABI profile and cannot initialize a
GPU merely because its image is staged.

The GPU packagers accept `--pci-irq-line` and `--linux-irq-number` only as a
pair. Supplying both keeps the legacy INTx resource and runner IRQ capability
in fixed slot 2. Passing `--no-legacy-irq` (or omitting both values) emits an
`irq_optional` placeholder in that same slot, reserves the handle index without
installing a capability, and leaves the runner IRQ handle/number at
`UINT32_MAX`; firmware and additional MMIO handles keep their existing indices.
MSI/MSI-X allocation remains tied to the exact PCI Device capability, and the
placeholder adds no interrupt authority.

An opt-in `scripts/package-i915-linux-driver.py` now accepts one externally
built i915 `.ko` together with its exact target-kernel `Module.symvers`, BTF,
configuration, vermagic, audited symbol allowlist, PCI BDF/BAR/IRQ/DMA values,
and explicitly supplied firmware images. It reads the supplied `.ko` once and
uses that snapshot for the `.modinfo` PCI/firmware checks, the SHA-256 identity,
the staged module, the module audit, and the runner build, so a replaced input
file cannot leave the runner and the staged `.ko` describing different bytes.
It requires every supplied firmware name to appear in the module's `.modinfo`
`firmware=` declarations, runs the module audit and per-driver Ring 3 packager,
then stages a runner, separate read-only `.ko` artifact, and capability
manifest. If that staging bundle exists, `scripts/build-x86_64.ps1` verifies
the runner, manifest, module, and firmware digests, recompiles the staged
manifest configuration and requires the same binary manifest, requires the
i915 PCI record to name Intel vendor `0x8086` with valid bus/device ranges,
function 0, and an exact `pci_match` resource, rejects a non-`.ko` module image,
and checks each firmware file's actual length as well as its digest and
slot/ID/size against the staged manifest before including the bundle in the
Limine image.
The build does not re-parse the runner's embedded firmware maps or re-run the
module `.modinfo` audit against the staged `.ko`; those remain construction-time
packager checks. No vendor module, exact Linux ABI profile, or firmware bundle
is currently supplied in this repository, so this packaging path has not
initialized or driven a GPU. These checks bind staged metadata and bytes; they
do not prove that the module's runtime probe, firmware generation, or GPU
initialization will succeed.

The i915 profile accepts at most 16 firmware images and caps their combined
payload at 16 MiB. It requires each `--firmware` entry to use capability slot
`6 + index` in CLI order, and the image builder independently requires each
staged firmware row to use that canonical `6 + index` slot and a lowercase
SHA-256 tag. The builder also requires the fixed slots 0 through 5
(`pci_match`, `mmio_bar`, `irq` or `irq_optional`, `mem_broker`,
`endpoint_private`, and `driver_module_image`) with the packager's exact
per-slot rights (PCI read/write/DMA; MMIO read/write; IRQ write, or no rights
for the optional no-cap slot; broker write; endpoint read/write; module read)
and the orderly-stop/group-exit endpoint. The optional slot keeps later
capability indices stable for MSI/MSI-X-only devices while installing no INTx
authority. Optional additional subrange grants are permitted only as
consecutive `mmio_bar` resources after the firmware resources; any other extra
or reordered resource is rejected, so a stale descriptor cannot reorder the
runner's fixed capability handles or add unexpected authority. This catches a
stale descriptor that points at the wrong manifest slot or emits a tag the
kernel's lowercase-hex parser cannot read; it does not bind the runner's
embedded firmware name map, which the build still does not re-parse.

The i915 staging tool reserves firmware IDs `0x49000000..0x49ffffff`; the
NVIDIA profile packager reserves `0x4e000000..0x4effffff`. The x86-64 build
resolves active config/staged manifests, rejects reused manifest IDs, checks
firmware references, rejects duplicate active firmware references, and rejects
repeated firmware IDs across the base Limine config and both staged bundles.
It also rejects reused driver module IDs/tags and requires every active
`driver_module_image` resource to match one checked boot path/tag pair.
Both x86-64 and AArch64 kernel driver managers also reject an ID used by more
than one accepted manifest before validating or caching the candidate blob.
See [NVIDIA staging limits](nvidia-driver-packaging.md). This prevents the
ID-keyed firmware cache from resolving a second driver's request to the first
driver's payload.

Before staging, the i915 packager reads the module's ELF `.modinfo` PCI aliases
and requires one alias to match the selected Intel vendor/device ID and display
class `030000`. It also requires every `--firmware` name to be declared by the
module's `.modinfo` `firmware=` entries, so an arbitrary or mistyped firmware
name cannot be staged as if it were reachable. The selected BDF must use a
valid bus/device and function 0, because upstream i915's probe rejects every
other function before initialization. These checks catch a profile that names
a PCI vendor/device/class combination or firmware name absent from the supplied
module's declared metadata; they do not validate subsystem-specific alias
constraints, the module's runtime probe path, firmware generation, or GPU
support beyond its declared metadata.

One concrete i915 gap was Linux workqueue execution: upstream initialization
creates ordered and unbound queues with `alloc_ordered_workqueue()` and
`alloc_workqueue()`, then tears them down with `destroy_workqueue()`.
The Ring 3 Linux runner now has a bounded serialized FIFO for
`__alloc_workqueue_key` (or older `alloc_workqueue`), `queue_work_on`,
`cancel_work_sync`, `work_busy`, and `destroy_workqueue`, and resolves the inline
`schedule_work()` dependency on
`system_percpu_wq` (or older `system_wq`) to an opaque guest handle. It validates
the pinned BTF `work_struct.func` offset and executable
entry before dispatching a callback through the normal fuel-limited DBT path.
This is only a workqueue subset: synchronous cancellation removes pending work
but fails closed if the item is currently running. `__flush_workqueue()` (the
current `flush_workqueue()` macro target) and the older exported
`flush_workqueue()` symbol now synchronously execute only the selected queue's
verified callbacks through the existing nested DBT callback path. A flush is
bounded to 128 callbacks, a 64 KiB guest stack, and a ten-second wall-clock
budget; each callback also has its own one-second deadline and yields/checks
after at most 32 translated blocks. Nested flush from a running callback fails
closed. There is no delayed work, concurrent worker execution, CPU affinity, or
synchronous draining from `destroy_workqueue()`. Upstream i915's display removal path explicitly flushes
its flip, modeset, cleanup, and unordered queues before teardown; see
[`intel_display_driver.c`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/display/intel_display_driver.c).
The target-BTF `work_struct.data` offset now lets
the runner mirror `WORK_STRUCT_PENDING_BIT` for inline `work_pending()`;
`work_busy()` reports pending/running state from the single runner's work table.
The rest of Linux's encoded data state remains unsupported. This fills one
specific cleanup API gap; it does not make i915 loadable. Mainline i915's
`i915_driver_create()` also calls `devm_drm_dev_alloc()`, which has no DRM-core
implementation in this OS. No exact upstream `.ko` or target ABI profile is
present, so this source-based gap cannot be asserted to be the first unresolved
symbol in a particular module. See upstream
[`i915_driver.c`](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/i915_driver.c).

A synthetic Ubuntu 6.8 ABI `.ko` fixture now exercises `alloc_workqueue`,
`queue_work_on`, `__flush_workqueue`, and `destroy_workqueue` through the Ring 3
runner in QEMU. Its callback sits at guest code offset zero; that exposed and
fixed a flush-path check that treated zero as an unset callback. The subset
limits above remain, and no real-world driver `.ko` or i915 run is claimed.

The current profile also exposes `dma_set_max_seg_size()` with per-runner
enforcement on single-buffer, page, and scatter/gather mappings, and legacy
`pci_enable_msi()`/`pci_disable_msi()` through a single Device-derived MSI
capability. These shims do not provide shared IRQ fanout or a complete Linux
interrupt subsystem.

The Linux `.ko` runner now accepts a bounded maximum of six independent MMIO
BAR grants per runner. Each grant carries an explicit capability handle, BAR
slot, BAR-relative page offset, page-aligned absolute physical base, and page
count, so a huge BAR1 or Intel/AMD aperture can be represented by bounded
subranges instead of granting the whole BAR. `ioremap` and `pci_iomap_range`
must select exactly one grant whose complete physical interval contains the
request and, for a BAR-backed grant, match that exact BAR and offset. A full-BAR
`pci_iomap` succeeds only when one grant covers the entire BAR; it is not
silently truncated to a granted subrange. `pci_request_region(s)` only claims
Linux resources and does not imply mapping authority. Overflow, cross-grant
spanning, duplicate/overlapping grants, capability aliasing, and unmapped BARs
fail closed. The legacy single-range
`--mmio-cap-handle`/`--mmio-physical-base`/`--mmio-pages` form still works. The
generic packager accepts repeated `--mmio-grant` forms with an optional BAR
index and offset; the NVIDIA and i915 packagers also accept
`--bar-offset-pages` for their primary grant and emit one manifest `mmio_bar`
resource per grant with the exact offset. This is capability-scoped multi-BAR
and subrange plumbing, not working Intel/NVIDIA support: it does not implement
GPU initialization, firmware execution, command submission, display, or 3D
acceleration.

The compatibility runner now has an optional PCI registration path. The
`linux_btf_pci_layout.py` utility extracts `pci_device_id`, `pci_driver`,
`pci_dev`, `device`, `pci_bus`, and `resource` layouts from the exact x86-64
target kernel BTF. Profile generation can extract layouts directly from
`vmlinux`; a supplied JSON copy is checked field by field against that BTF.
The `__pci_register_driver` and `pci_unregister_driver` shims match only the
manifest-authorized device, build guest-only PCI objects, expose only BARs for
which the driver has an explicit matching MMIO grant, and run synchronous
`probe`/`remove` callbacks on a separate guest stack with ten-second
wall-clock deadlines and periodic yields. DMA calls accept only
that synthetic `pci_dev` or its embedded `device`, and normalize both to the
same authorized device.

The runner also has opt-in, exact-name firmware mappings to read-only manifest
capabilities and capability-scoped DMA mapping through the device's configured
DMA/IOMMU boundary. Linux `pci_alloc_irq_vectors`, `pci_irq_vector`, and
`pci_free_irq_vectors` now use Device-derived IRQ capabilities: up to eight
MSI-X vectors, one MSI vector, or a manifest-provisioned INTx fallback. Each
vector has its own private endpoint; its capability remains in the runner and
never enters guest memory. IRQ callbacks are serialized, shared IRQs and CPU
affinity management are not implemented, and threaded callbacks are only
bounded serial guest calls. `IRQF_SHARED` is accepted only on a dedicated
MSI/MSI-X vector or the exclusively granted manifest INTx capability with one
registered handler; this does not provide IRQ fanout or actual sharing.
`PCI_IRQ_AFFINITY` is rejected rather than silently treated as implemented. The Linux device model and import surface remain
far from complete. No exact target kernel profile or real upstream
Intel/NVIDIA `.ko` has yet run through the path. GPU-specific memory
management, command submission, and the userspace driver ABI are still
missing. The Linux `ioremap_wc` import currently uses the same uncached mapping
as `ioremap`; `pci_iomap_wc` uses the same conservative BAR mapping as its
uncached form. These imports do not implement write
combining, so framebuffer throughput may be poor. This is compatibility
plumbing, not working Intel/AMD/NVIDIA support.
