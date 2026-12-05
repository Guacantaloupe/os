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
ABI v1 in `kernel/include/abi/gpu_output.h`. Query negotiates dimensions,
XRGB8888 format, and a maximum frame size. Present transfers a read-only
MemoryObject capability and a sequence number; PCI, MMIO, DMA, and firmware
authority stay inside the driver. The current endpoint implementation is still
VirtIO-GPU-specific and x86-64-only; no Intel, AMD, or NVIDIA driver currently
implements this contract. ABI v1 is one fixed output mode matching the firmware
framebuffer dimensions; it does not enumerate modes or outputs, handle hotplug,
or set display modes.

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
  NVIDIA RTX 4060 Laptop GPU (`10DE:28A0`) and Intel UHD Graphics (`8086:A7A8`),
  but the boot path only discovers/logs PCI display devices; the inventory now
  includes revision, subsystem IDs, and firmware-assigned BAR bases for driver
  matching. It does not bind, size BARs, map, or initialize those GPUs.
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

Opt-in x86-64 PCI probes can bind read-only Device capabilities to Intel UHD
(`8086:A7A8`) and NVIDIA RTX 4060 Laptop (`10DE:28A0`) functions. They report
kernel-cached PCI identity and BAR descriptors from Ring 3. Each has only
`CAP_READ`: no PCI write, BAR/MMIO, IRQ, Memory Broker, or DMA authority. They
do not initialize the GPU and keep the firmware framebuffer active. Build and
include the optional manifests by setting `OS_GPU_PCI_PROBES=1` for
`scripts/build-x86_64.ps1`; the default image does not start them. QEMU's
VirtIO profile cannot validate the host's physical Intel/NVIDIA identity, so
hardware evidence still needs a physical boot.
