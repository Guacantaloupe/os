# Graphics support

## Current display path

The desktop compositor renders its scene in CPU memory. The default path sends
each packed frame through `OS_LINUX_SYS_DISPLAY_PRESENT`, and the kernel copies
the rows into Limine's linear firmware framebuffer. Mesa uses the `softpipe`
software renderer.

An opt-in x86-64 Wayland path can submit compositor frames to a Ring 3
VirtIO-GPU 2D service. The compositor still renders on the CPU; the driver
uploads and presents those frames. This is 2D presentation support, not 3D
hardware acceleration. The guest path has not yet had QEMU runtime acceptance.

The compositor and driver communicate through the vendor-neutral GPU Output
ABI in `kernel/include/abi/gpu_output.h`. ABI v1 remains supported, while v2
adds bounded output and mode enumeration, generation-based stale-object
detection, and a set-mode request. Present transfers a read-only MemoryObject
capability and a sequence number; PCI, MMIO, DMA, and firmware authority stay
inside the driver. The x86-64 compositor can receive up to four provider
endpoints and selects the first provider with an output mode matching the
firmware framebuffer. This is provider discovery, not multi-monitor composition.

The current v2 provider is still VirtIO-GPU-specific and x86-64-only. It
reports one connected scanout. When the device offers EDID, the provider
validates the EDID blocks and exposes bounded progressive resolutions from
base and CTA timings that fit its DMA budget. A mode change creates a new 2D
resource, uploads a cleared frame, switches the scanout, then advances the
output generation; control-queue commands require matching VirtIO fences. Only
control queue 0 is enabled; the cursor queue is not used. The driver reads back
the negotiated control-queue size and accepts only a power-of-two value no
larger than it requested, so descriptor and ring indexing cannot diverge from
the device. A command timeout or malformed completion permanently faults the
queue; shutdown resets the device and confirms Bus Master disable before
revoking DMA and MMIO. If EDID is absent or invalid, only the active resolution
is reported. Refresh rate is reported as unknown because this 2D VirtIO path
selects a scanout rectangle, not a physical monitor timing. Settings now reads
a bounded mode list through a versioned Desktop Session operation; only the
compositor holds the provider capability and forwards `SET_MODE`. It allocates
replacement scene, present, and frame MemoryObject storage before switching.
If a request is stale or fails, the current desktop state remains active.
After a successful switch, a later GPU present failure falls back to scaling
the scene into the original firmware framebuffer dimensions. The desktop and
Wayland output resources are updated after a successful switch. This code has
not had runtime acceptance. Hotplug, multi-monitor composition, persistent
mode preferences, and hardware cursor support are absent. Intel, AMD, and
NVIDIA drivers do not yet implement this contract. The VirtIO path remains
CPU-rendered 2D presentation, without 3D hardware acceleration.

To try an x86-64 QEMU session with VirtIO-VGA as the only display device, run:

```powershell
scripts/run-wayland-qemu.ps1 -VirtioVgaFramebuffer -ShowDisplay
```

`-VirtioVgaFramebuffer` disables QEMU's default VGA adapter and adds VirtIO-VGA
as the only VGA display behind a dedicated PCIe root port. UEFI GOP supplies
the framebuffer Limine passes to the OS. This firmware framebuffer profile has
not yet had guest boot/runtime acceptance. `-ShowDisplay` opens QEMU's GTK
window; without it the profile stays headless for serial-driven acceptance.

For the separate VirtIO-GPU path, run:

```powershell
scripts/run-wayland-qemu.ps1 -VirtioGpu -ShowDisplay
```

This stages the optional driver and manifest, enables the Wayland compositor
endpoint handoff, and adds `virtio-gpu-pci`. It has compile/build evidence but
has not yet been run for guest acceptance.

## Not implemented yet

- Native Intel, AMD, or NVIDIA GPU drivers. The development host reports an
  NVIDIA RTX 4060 Laptop GPU (`10DE:28A0`) and Intel UHD Graphics (`8086:A7A8`).
  The opt-in probes described below bind those exact PCI functions and map one
  BAR0 page read-only for inventory; they do not initialize or drive the GPUs.
  An x86-64 i915 `.ko` packaging and Limine staging path exists, but it needs an
  exact Linux ABI profile and matching firmware bundle; no vendor module has
  been loaded or hardware-validated yet. The Linux `.ko` runner also has
  bounded multi-BAR and BAR-subrange grant plumbing (up to six independent
  ranges with explicit BAR indices and offsets; NVIDIA/i915 emit extra
  `mmio_bar` grants after firmware resources), but this only authorizes and
  maps ranges; it does not initialize a GPU, boot GSP firmware, program
  BAR0/BAR1, submit commands, or provide display/3D support.
- Mesa hardware userspace integration. The opt-in x86-64 profile builds static
  Nouveau and RadeonSI driver/winsys objects plus softpipe. Intel Iris is gated
  off until native `mesa_clc` and `vtn_bindgen2` tools are available. These
  archives are not linked into a runtime library or packaged, and cannot talk
  to hardware without a matching device ABI and kernel backend.
- DRM/KMS mode setting, hardware cursor, GPU memory management, 3D command
  submission, Mesa virgl, and hardware-accelerated rendering.
- AArch64 VirtIO-GPU DMA; per-device SMMU isolation is not enabled there.

The VirtIO-VGA option remains a firmware-framebuffer path. The separate
VirtIO-GPU option exercises a 2D driver path when enabled, but neither is native
Intel/NVIDIA support or 3D acceleration. Vendor source references are listed
in [GPU upstream references](gpu-upstream.md).

Opt-in x86-64 probes can bind Intel UHD (`8086:A7A8`) and NVIDIA RTX 4060 Laptop
(`10DE:28A0`) functions. Each gets a Device capability with read access and the
limited write authority needed by the kernel to enable PCI memory decoding,
plus a separate read-only capability covering only the first page of BAR0.
The probes report cached PCI identity and BAR descriptors and enumerate
conventional PM/MSI/PCIe/MSI-X and extended AER/Resizable-BAR capability
metadata. The Intel probe only maps and unmaps BAR0. The NVIDIA probe reads
only the read-only `PMC_BOOT_0` register at BAR0+0 and stops unless it reports
the Ada architecture expected for the bound model. Neither probe writes a GPU
register or receives interrupt, Memory Broker, or DMA authority; neither
initializes or drives the GPU, and the firmware framebuffer remains active. Build
and include the optional probes by setting `OS_GPU_PCI_PROBES=1` for
`scripts/build-x86_64.ps1`; the default image does not start them. QEMU's
VirtIO profile cannot validate the host's physical Intel/NVIDIA identity, so
hardware evidence still needs a physical boot. This validates the bounded
BAR capability and MMIO page-table path only, not GPU initialization or
display support.
