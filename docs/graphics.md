# Graphics support

## Current display path

The desktop compositor builds its scene in CPU memory and submits each packed
frame through `OS_LINUX_SYS_DISPLAY_PRESENT`. The kernel currently copies the
rows into the linear framebuffer that Limine receives from UEFI. Mesa uses the
`softpipe` software renderer. Firmware may have initialized a virtual or
physical display device, but the OS does not yet initialize a vendor GPU or
accelerate rendering itself.

To try an x86-64 QEMU session with VirtIO-VGA as the only display device, run:

```powershell
scripts/run-wayland-qemu.ps1 -VirtioVgaFramebuffer -ShowDisplay
```

`-VirtioVgaFramebuffer` disables QEMU's default VGA adapter and adds VirtIO-VGA
as the only VGA display behind a dedicated PCIe root port. The intended path is
for UEFI GOP to provide the framebuffer Limine passes to the OS. This profile
has not yet had a guest boot/runtime acceptance. `-ShowDisplay` opens QEMU's
GTK window; without it the profile stays headless for serial-driven acceptance.

For PCI/device development without changing the firmware framebuffer device,
`-VirtioGpu` adds a separate `virtio-gpu-pci` device behind the same dedicated
root port. The current guest does not bind a VirtIO-GPU driver to it, so this
option is only device exposure for future driver work.

## Not implemented yet

- A compositor-to-GPU handoff. The x86-64 Ring 3 VirtIO-GPU 2D service now has
  source and a compiled opt-in artifact for modern PCI transport, a control
  virtqueue, 2D resource setup, and frame transfer/flush. It is not included
  in the boot catalog, has not been run in a guest, and has no compositor
  endpoint wired to it. The normal display-present syscall still writes to
  the firmware framebuffer.
- Native Intel, AMD, or NVIDIA device drivers. The current boot path only
  discovers reachable display-class PCI devices and logs their IDs; it does
  not bind, initialize, or accelerate them.
- Mesa hardware userspace integration. The opt-in x86-64 profile builds
  static Nouveau and RadeonSI driver/winsys objects plus softpipe. Intel Iris
  is gated off until native `mesa_clc` and `vtn_bindgen2` tools are available.
  None of these archives are linked into a runtime library or packaged, and
  they cannot talk to a GPU until the OS provides a DRM/KMS-style device ABI
  and matching kernel backends.
- DRM/KMS mode setting, hardware cursor, GPU memory management, 3D command
  submission, Mesa virgl, or native Intel/AMD/NVIDIA kernel drivers.
- AArch64 VirtIO-GPU DMA: per-device SMMU isolation is not enabled there.

The VirtIO-VGA option is therefore a firmware-framebuffer output path, not a
VirtIO-GPU driver or hardware-acceleration claim. A Ring 3 driver remains the
intended device-driver boundary; it needs an explicit safe frame-presentation
service before it can replace the compositor's direct framebuffer mapping.

The vendor repositories supplied as references, and their role in a future
native driver effort, are listed in [GPU upstream references](gpu-upstream.md).
