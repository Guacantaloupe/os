# GPU upstream references

The OS uses these projects as technical references for future native GPU
drivers. They are Linux driver stacks, not drop-in modules for this kernel:
their hardware drivers depend on Linux DRM/KMS, memory-management, interrupt,
firmware-loading, and userspace interfaces that this OS does not implement.

## Intel

The [Intel GPU organization](https://github.com/intel-gpu/) publishes several
separate projects relevant to the Intel UHD device seen on the development
host: i915 and Xe kernel-driver backports, Intel GPU firmware, and an Intel
Mesa fork. Use those sources to map device generations, firmware requirements,
register programming, and the driver/userspace boundary. A native Intel path
still needs this OS's PCI, DMA, MMIO, interrupt, display-mode, and GPU-memory
interfaces.

## AMD

[`ROCm/amdgpu`](https://github.com/ROCm/amdgpu) is a fork of the upstream Linux
AMDGPU driver used by ROCm. It is useful as a reference for ASIC-specific
initialization, firmware, memory management, and command submission. It is a
Linux kernel tree rather than a standalone driver library.

## NVIDIA

[`NVIDIA/open-gpu-kernel-modules`](https://github.com/NVIDIA/open-gpu-kernel-modules)
publishes NVIDIA's Linux open kernel modules. The repository documents support
for Turing and later GPUs and requires matching GSP firmware and NVIDIA
userspace components. The RTX 4060 Laptop GPU detected on the development host
falls within that generation range, but this Linux module still cannot load in
the OS's current kernel.

## Use in this OS

The current work records PCI display devices and establishes a frame-presentation
boundary. It does not import or execute the Linux kernel modules. Future native
drivers should implement the OS's isolated Ring 3 driver ABI, retain kernel
control of DMA/IOMMU policy, and expose a DRM-like userspace contract that Mesa
can target. Review the license of each source file and any firmware before
copying code or redistributing binaries.
