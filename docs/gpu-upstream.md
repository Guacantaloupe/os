# GPU upstream references

The OS uses these projects as technical references for future GPU drivers.
They are Linux driver stacks, not drop-in modules for this kernel: they depend
on Linux DRM/KMS, memory management, interrupt, firmware-loading, and userspace
interfaces that this OS does not implement.

## Intel

The [Intel GPU organization](https://github.com/intel-gpu/) publishes distinct
projects. The [i915 backports](https://github.com/intel-gpu/intel-gpu-i915-backports)
are Linux out-of-tree driver snapshots and include a compatible DRM subsystem;
they also depend on Intel GPU firmware and other kernel drivers. The newer
[Xe KMD backports](https://github.com/intel-gpu/xekmd-backports) are organized
around Linux kernel backport branches, and their README says the DKMS release
branch does not support display. These sources can help map device generations,
firmware requests, initialization sequences, and the KMD/userspace boundary;
they are not OS-independent driver libraries.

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
userspace components. Windows PnP on the current development host reports an
RTX 4060 Laptop GPU (PCI `10DE:28A0`), which is within the documented generation
range, but this does not mean the Linux module can load in this OS. The host
also reports Intel UHD Graphics (PCI `8086:A7A8`); no AMD GPU was enumerated.

## Use in this OS

The OS records PCI display devices and has an optional x86-64 VirtIO-GPU 2D
frame-presentation path. The x86-64 compositor discovers the unique GPU-output
provider through a manifest role flag rather than a hard-coded VirtIO driver
ID or module name. It does not import or execute the Linux kernel modules
listed above. Native Intel, AMD, and NVIDIA support still needs device-specific
initialization, firmware handling, GPU memory management, command submission,
and a userspace ABI. Future native drivers should use the OS's isolated Ring 3
driver boundary, retain kernel control of DMA/IOMMU policy, and expose a
DRM-like contract that Mesa can target. Review each source file's license and
firmware copyright terms before copying code or redistributing binaries.
