# Navi 31 PSP SOS read-only DMA staging

This opt-in x86_64 service advances the Navi 31 PSP path from CPU-only SOS
staging to a broker-backed MemoryObject that is readable by the GPU through
the kernel's per-device IOMMU domain. It targets only AMD `1002:744C` and the
profiled `amdgpu/psp_13_0_0_sos.bin` blob. It is a firmware preparation step;
it does not load or start the PSP.

## Capability boundary

The PCI manifest grants exactly `CAP_READ | CAP_DMA`. The added ABI 1.39
feature `KERNEL_ABI_FEATURE_READ_ONLY_DEVICE_DMA` lets that capability:

- create `DMA_DEVICE_READ` mappings (the device may read host pages), and
  synchronize or unmap those DMA leases;
- never create `DMA_DEVICE_WRITE` or bidirectional mappings;
- never write PCI configuration or MMIO, or enable PCI Bus Master.

Device-write DMA still requires Device `CAP_WRITE | CAP_DMA` and writable
MemoryObject authority. PCI configuration writes and Bus Master enable still
require `CAP_WRITE`. `CAP_GRANT` and `CAP_INPUT` also remain dependent on
`CAP_WRITE`. Older PCI manifests that already request `CAP_WRITE | CAP_DMA`
keep their existing rights. The ABI feature bit is advertised on both
x86_64 and AArch64; the AMD service itself currently builds for x86_64.

On x86, the device capability is issued only when the kernel proves the
requester's DMA isolation path and can create its device domain. The kernel
IOMMU dispatcher uses AMD-Vi when the platform's IVRS setup selects that
backend; the manifest fails closed if requester isolation is unavailable.
The mapping uses the IOVA returned by `SYS_DMA_MAP_AUTO_ALIGNED`; the service
does not infer or hard-code a device address.

## Staging sequence

The service verifies the exact PCI ID and firmware ID, byte size, and SHA-256,
then checks the PSP v2.0 descriptor table and all component bounds. It requires
exactly one non-empty SysDrv and SOS component, validates each component span
relative to the ucode-array base, rejects duplicate/overlapping descriptors,
and reports all six component sizes and offsets. It allocates a 512-page
(2 MiB) broker object, aligned to 256 pages (1 MiB), independently of the
firmware source blob's page count. The read-only CPU alias stays available;
a temporary writable alias is used to zero both slots and copy the SysDrv
component to slot 0 and SOS to slot 1. It removes that alias before installing
the IOMMU mapping.

Each component occupies its own 1 MiB slot: SysDrv starts at object offset 0,
and SOS starts at offset 1 MiB. The builder reports source offsets, slot
offsets, component sizes and versions. `SYS_DMA_MAP_AUTO_ALIGNED` requests a
1 MiB-aligned IOVA base and the service checks that alignment before sealing.
The runtime IOVA is assigned by the kernel, so the generated profile marks it
as a runtime value. Under endpoint protocol version 3, `data[1]` is the aligned
base IOVA (SysDrv is at the base and SOS is at base + 1 MiB). `data[2]` packs
the valid sizes: SysDrv bytes in low 32 bits and SOS bytes in high 32 bits.
The service bounds each size to 1 MiB and `UINT32_MAX` before packing.

The mapping grants only `DMA_DEVICE_READ`. With the read-only CPU alias and
live DMA lease in place, the service permanently seals the MemoryObject using
`SYS_MEMOBJ_SEAL_WRITES`, confirms a writable remap is refused, compares both
components byte-for-byte, confirms the unused bytes in each slot are zero,
then synchronizes the full 2 MiB range in bounded chunks. It checks PCI Command
Bus Master remains clear before and after staging. The private endpoint returns
the sealed object attenuated to `CAP_READ` plus the aligned base IOVA and both
valid component sizes; the second IOVA is base + 1 MiB. The service retains the
Device capability and DMA lease. The IOMMU mapping requests 1 MiB
IOVA alignment, matching the alignment granularity used by the upstream PSP
primary-buffer mailbox, but this stage does not send that IOVA to the PSP and
does not claim it has been accepted as the PSP's firmware-primary/GPU-MC
address.

No PCI Bus Master enable, GPU MMIO map/write, PSP mailbox command, interrupt,
firmware upload, ring, or PSP start is performed. An IOMMU read mapping alone
does not make firmware execute; the active Bus Master bit deliberately stays
off.

## Build

Compile a fail-closed service artifact without a firmware blob:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-amd-navi31-psp-dma-stage.ps1 `
  -CompileOnly `
  -OutputDirectory build/amd-navi31-psp-dma-stage-compile
```

For an opt-in runtime profile, pass an installed `psp_13_0_0_sos.bin` using
`-FirmwarePath`. The builder profiles the source blob size and SHA-256, emits
a manifest with only PCI `read,dma` rights and a 512-page broker quota, and
creates a Limine snippet. It does not enable this service in the normal boot
image. Manifest ID 30 and firmware ID `0x4A003102` are reserved for this stage;
the builder also rejects the other AMD PSP profile IDs and firmware identities,
including the boot-stage planner's ID 34 / `0x4A003105`.

The builder's hash pins the supplied local file but does not prove AMD
signature trust. Structural parsing is not firmware signature validation.

## Upstream basis

Source review is pinned to ROCm/amdgpu commit
[`f818e1c3fa05eb652ece8680f63a5eae22daadba`](https://github.com/ROCm/amdgpu/tree/f818e1c3fa05eb652ece8680f63a5eae22daadba):

- [`drivers/gpu/drm/amd/amdgpu/psp_v13_0.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/psp_v13_0.c)
  names `psp_13_0_0_sos.bin` and implements the PSP v13 SOS bootloader path.
  Upstream parses each v2.0 descriptor as `ucode_array + offset`, loads SysDrv
  before SOS, waits for bootloader readiness, copies a component to the PSP
  firmware-primary buffer, writes that buffer's 1 MiB-unit address to
  `C2PMSG_36`, issues the load command through `C2PMSG_35`, then waits for the
  SOS-alive status in `C2PMSG_81`. This service prepares aligned read-only
  component slots but stops before those operations.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c)
  parses the SOS container and provides the wider PSP startup sequencing.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.h)
  defines the common firmware header, PSP v2.0 descriptor layout, component
  type IDs, and firmware header used by the shared preflight/staging parser.

## Validation and remaining work

The official `psp_13_0_0_sos.bin` input is pinned to linux-firmware commit
`f567178d07c4873df35be4c7ae6bf2f3d289e860` with SHA-256
`4a51299f6d0a15bbba9694419f7891e6accc01dbd2dd67c06add7bfd75a45ac6` and is
kept under ignored `build/`. Compile-only and real-firmware profile builds
succeeded for the PSP preflight, CPU-only stage, and device-read DMA stage. The
DMA profile reports source page count 67 and a separate 512-page staging quota;
its two exact component IOVAs are emitted by the runtime endpoint. The profile
parser reports the six expected components and exact descriptor spans. No AMD
GPU is available, so no runtime manifest was loaded, hardware DMA was
exercised, or PSP transfer/boot was attempted. No tests or QEMU were run.

The next hardware step still needs kernel-owned proof that the aligned IOVA is
the address space PSP firmware can reach as a firmware-primary address, plus
bootloader readiness and command-state checks, bounded mailbox polling, and a
reset/quarantine path after timeout. The endpoint returns the aligned base IOVA
and packed component sizes; the SOS IOVA is base + 1 MiB. The service does not
pass these addresses to the PSP or claim the PSP is bootable from this staging
lease alone.

The follow-on [Navi 31 PSP boot-stage planner](amd-navi31-psp-boot.md) adds a
kernel-verified live read-only DMA lease proof and read-only observation of the
pinned `C2PMSG_35/36/58/81` registers. It computes the upstream SysDrv-then-SOS
sequence but keeps the execution gate closed because the IOVA is not a proven
PSP-visible GPU MC firmware-primary address and there is no device
ownership/reset or Bus Master transition authority.
