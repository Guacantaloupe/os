# AMD GPU device-lease baseline

This is the first AMD-specific native component in this OS. It is a
capability-scoped device-lease baseline for a future `amdgpu` port, not a
working AMD GPU driver. It does not load firmware, program rings, handle
interrupts, scan out, or submit commands. It performs bounded read-only BAR5
register reads for the IP discovery protocol gate and VRAM capacity. For the
exact Navi 31 profile (`1002:744C`), a kernel-only path also reads the fixed
10 KiB IP Discovery TMR through MM_INDEX selectors, and the userspace service
now decodes the validated v4 IP discovery topology. The kernel writes only
those bounded address selectors, never MM_DATA or GPU VRAM; the service has no
general MMIO-write interface.

## What exists

- `kernel/user/amd_gpu_lease.c` binds one exact AMD display function, checks
  vendor `0x1002`, the compiled device ID, and class `0x030000`, refuses a
  device whose Bus Master bit is already set, and maps two separate read-only
  BAR5 pages: page `0x5A` for IP discovery and page `0x3` for VRAM capacity.
  Before mapping, it saves the PCI Command Memory Space Enable and INTx Disable
  bits, enables memory decode, and masks INTx.
- Only exact PCI IDs `1002:73BF` and `1002:744C` are admitted (Navi 21 and
  Navi 31 profiles). Unknown AMD display devices are rejected. GFX IP version
  is profile metadata. The live register is read once and must equal protocol
  version `4`, the value required by this bring-up path. Other values fail
  closed before DMA setup. This gate is not a claim that upstream defines a
  per-PCI-ID register-version mapping.
- After the one-page broker-backed DMA object is successfully mapped into the
  isolated IOMMU domain, the driver reads `mmRCC_CONFIG_MEMSIZE` from its
  read-only BAR5 page while Bus Master remains off. Zero and `U32_MAX` fail
  closed, matching the cases upstream treats as system-memory storage or an
  invalid capacity. This is an actual hardware-information read; it does not
  enable DMA or submit a GPU command.
- For Navi 31 only, the service removes writable CPU access, maps the broker
  object device-read-only, synchronizes it, and seals it before requesting
  syscall 88. The kernel requires an exact live sealed read-only lease, MSE
  on, BME off, no writable BAR alias, and BAR5 pages that pass PMM/protected
  range checks and do not overlap either MSI-X table or PBA. It reads only the
  default TMR at `VRAM bytes - 64 KiB`, exactly 10 KiB, after `C2PMSG_33`
  reports ready. The kernel uses a per-device operation gate and retained
  object references, releases the global scheduler lock during the bounded
  MMIO scan, then revalidates the exact capability-bound lease and device state.
  The kernel and service validate the signature, supported binary version,
  directory bounds, and additive checksum. The service retries a not-ready
  status for at most two seconds.
  Navi 21 (`1002:73BF`) does not call this Navi 31-only syscall.
- For the validated Navi 31 TMR, the service parses the pinned IP Discovery v4
  topology into a typed snapshot: binary/directory version, IP and GC table
  headers plus their additive checksums, dies, every valid IP record, and the
  GC/MMHUB blocks. It derives the Navi 31 GMC selection (`gmc_v11_0`) from GC
  instance 0 and copies the MMHUB instance 0 base addresses into a derived GMC
  view. Parsing is userspace-only and is bounded by the already-validated
  binary and table directory. No parsed address is programmed into hardware.
- The manifest builder grants only the two one-page read-only BAR5 ranges, a
  16-page Memory Broker quota, and PCI DMA rights. The driver allocates one
  broker-backed page, prepares it on the CPU, installs an IOMMU mapping with
  48-bit IOVA, syncs it for the device, verifies the CPU contents, and tears the
  lease down. Bus Master is never enabled.
- Teardown is ordered: confirm/stop Bus Master, remove device-visible DMA, then
  remove BAR5, then restore the saved PCI Command bits exactly. If Bus Master
  cannot be confirmed off, the driver leaves DMA, MMIO, and PCI state live for
  a retry or kernel capability teardown rather than performing a partial
  cleanup. A failed DMA unmap, MMIO unmap, or PCI restore also keeps its live
  state and reports failure.

## BAR5 and register source

ROCm `amdgpu_device.c` selects PCI BAR5 for ASICs at or newer than Bonaire;
it selects BAR2 only for older ASICs. Both exact profiles admitted here are
newer than Bonaire. The source assigns
`adev->rmmio_base = pci_resource_start(adev->pdev, 5)`. See
[`amdgpu_device.c`](https://github.com/ROCm/amdgpu/blob/master/drivers/gpu/drm/amd/amdgpu/amdgpu_device.c).
The ROCm PCI table identifies `1002:73BF` as `CHIP_SIENNA_CICHLID`; unlisted
AMD devices are rejected by this service.

ROCm's
[`amdgpu_discovery.c`](https://github.com/ROCm/amdgpu/blob/master/drivers/gpu/drm/amd/amdgpu/amdgpu_discovery.c)
defines `mmIP_DISCOVERY_VERSION` as `0x16A00` and notes the register offsets
are consistent across SoCs. The `mm*` constants are dword register indices:
the upstream `RREG32` path in
[`amdgpu_device.c`](https://github.com/ROCm/amdgpu/blob/master/drivers/gpu/drm/amd/amdgpu/amdgpu_device.c)
converts them to BAR byte offsets by multiplying by four. Therefore the
`mmIP_DISCOVERY_VERSION` index `0x16A00` is BAR5 byte offset `0x5A800`, on page
`0x5A` at in-page offset `0x800`. The service maps only that one page for the
protocol gate. ROCm defines IP discovery protocol values 2 and 4 and checks
for value 4 in its recovery path. This service accepts only value 4. Upstream
does not provide an explicit Navi 21/Navi 31 PCI-ID-to-register-value table
here, so `4` is the service's supported-protocol gate, not an upstream
per-device mapping.

The same `amdgpu_discovery.c` defines `mmRCC_CONFIG_MEMSIZE` as dword index
`0xDE3`; `RREG32` therefore reads BAR5 byte offset `0x378C`, on page `0x3` at
in-page offset `0x78C`. Upstream uses this register to obtain memory size in
MiB while preparing IP discovery data. This service reads it only after the
exact-profile and IP-version gates and after a successful isolated IOMMU DMA
mapping, then logs the MiB and byte values. The read is pre-firmware and
read-only; upstream itself uses it in the discovery path before loading GPU
firmware. The previous documentation's `0x16000`/`0x16A00` byte-offset
interpretation was incorrect; this version follows the upstream `reg * 4`
access semantics.

GFX IP metadata comes from the checked-in Mesa table at
`third_party/mesa-26.3.1/src/amd/common/amdgpu_devices.c`. Its
`ip_discovery_version` UAPI values `0x000A0300` and `0x000B0000` describe GFX
IP metadata; they are not values expected from the BAR register
`mmIP_DISCOVERY_VERSION`.

ROCm `gmc_v10_0.c` and `gmc_v11_0.c` obtain VRAM size through the NBIO
`get_memsize` callback for GMC setup:
[`gmc_v10_0.c`](https://github.com/ROCm/amdgpu/blob/master/drivers/gpu/drm/amd/amdgpu/gmc_v10_0.c),
[`gmc_v11_0.c`](https://github.com/ROCm/amdgpu/blob/master/drivers/gpu/drm/amd/amdgpu/gmc_v11_0.c).
This bounded lease reports the common discovery register value; it does not
initialize GMC/GART or make VRAM available to applications. It now parses the
validated Navi 31 topology, but no parsed register base or GMC selection is
programmed into hardware.

| PCI ID | Profile reference | GFX IP profile | Mesa `ip_discovery_version` | IP probe | VRAM capacity register | Topology parse |
| --- | --- | --- | --- | --- | --- | --- |
| `1002:73BF` | Navi 21 / Sienna Cichlid | `10.3.0` | `0x000A0300` | `4` | BAR5+`0x378C` | skipped, no TMR read |
| `1002:744C` | Navi 31 | `11.0.0` | `0x000B0000` | `4` | BAR5+`0x378C` | v4 GC/MMHUB plus derived GMC |

## IP Discovery topology parsing

The parser is pinned to ROCm/amdgpu commit
[`f818e1c3fa05eb652ece8680f63a5eae22daadba`](https://github.com/ROCm/amdgpu/tree/f818e1c3fa05eb652ece8680f63a5eae22daadba).
The authoritative layouts are
[`discovery.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/include/discovery.h)
and the table checks in
[`amdgpu_discovery.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_discovery.c).
It runs only after the existing binary signature, binary version, directory
bounds, and binary additive checksum pass. It then re-bounds every field it
reads against the 10 KiB copy and the relevant table directory entry.

What the service decodes:

- Binary headers version 0/1 with a fixed seven-entry table directory, and
  version 2 with the counted directory. This milestone interprets only the
  `IP_DISCOVERY` table (index 0) and the `GC` table header (index 1).
- `IP_DISCOVERY` table version 4 only: signature `0x53445049`, 80-byte packed
  header, `size`, `id`, `num_dies <= 16`, `die_info[16]`, and the version-4
  `base_addr_64_bit` flag. Versions other than 4, nonzero reserved version-4
  bits, zero/oversized die counts, die IDs that do not match their index,
  overlapping die ranges, and die or record ranges outside the table fail
  closed.
- For the two tables it decodes, the per-table additive byte checksum from the
  directory entry. The IP table checksum uses the table header's `size` exactly
  as upstream does. The GC table uses upstream's `le16_to_cpu()` interpretation
  of the 32-bit GC header `size` for the checksum extent; the full declared
  size and its lower-16-bit checksum extent must both fit the validated
  directory entry. A missing GC table is tolerated, matching
  upstream's table check, but a present table must have the GC signature,
  a valid checksum extent, and a matching checksum.
- Every IP record in each die: 8-byte packed header (`hw_id`, `instance`,
  `num_base_address`, `major`, `minor`, `revision`, `variant:4`,
  `sub_revision:4`) followed by 32-bit base addresses, or 64-bit addresses when
  the v4 header selects them. As upstream does, a 64-bit address is published
  as `lower_32_bits(value) & 0x3FFFFFFF`; the high bits are discarded.
  Records whose `hw_id >= 300` or instance `>= 48` are skipped using upstream's
  validity limits, while their bounded record size is still consumed.
- The typed snapshot retains up to 64 valid blocks, each with up to 16 base
  addresses. More blocks/addresses, duplicate `(hw_id, instance)` records, or
  an IP/GC table-range overlap fail closed rather than being truncated or
  trusted.
- GC is hardware ID 11 and MMHUB is hardware ID 34. The parser requires GC
  instance 0 and MMHUB instance 0 with at least one base address. It also logs
  every GC and MMHUB block and its base addresses.

There is no GMC hardware-ID record in `discovery.h`. Upstream selects the GMC
software block from `GC_HWIP` instance 0 in
`amdgpu_discovery_set_gmc_ip_blocks()`, and `gmc_v11_0.c` uses MMHUB instance 0
register bases. This service therefore reports a derived GMC view for GC
`11.0.0`-`11.0.4`: block `gmc_v11_0`, instance 0, version/revision from the GC
record, and address fields copied from the MMHUB instance 0 record. The view is
marked derived in the typed snapshot and is not a claim that the discovery
table contains an independent GMC record. No GMC register is written, no GART
is created, and no IP base address is installed into a runtime register table.

## ABI used

- `pci_match` with exact vendor/device/class and `read`, `write`, `dma`.
- Two `mmio_bar` children for BAR5, each read-only and one page: BAR page offset
  `0x5A` for IP discovery and page offset `0x3` for VRAM capacity. Each
  `SYS_MMIO_MAP` then maps local page offset `0` within its already narrowed
  one-page capability.
- One `mem_broker` quota; no `grant`.
- `SYS_DEVICE_INFO`, `SYS_DEVICE_PCI_CONFIG_READ`,
  `SYS_DEVICE_PCI_COMMAND_UPDATE`, `SYS_MMIO_MAP/UNMAP`,
  `SYS_MEMOBJ_CREATE/MAP/UNMAP`, `SYS_DMA_MAP_AUTO_ALIGNED`, `SYS_DMA_SYNC`,
  and `SYS_DEVICE_BUS_MASTER` only for the entry/teardown safety check.
- Navi 31 additionally uses `SYS_MEMOBJ_SEAL_WRITES` and
  `SYS_AMD_IP_DISCOVERY_TMR_READ`; the latter has no caller-selected VRAM
  range or raw MMIO write capability.
- `SYS_DEVICE_PCI_COMMAND_UPDATE` permits only Memory Space Enable and INTx
  Disable. The driver saves those two original bits, applies only the required
  deltas, and restores only those deltas. Other command bits are never written.

The topology parser is userspace-only. It adds no syscall, no new capability,
and no MMIO access; it consumes only the copied TMR bytes that syscall 88 and
the earlier binary validation already bound.

The manifest grants DMA, so the kernel manager must attach an isolated domain.
The x86 DMA backend can select either Intel VT-d or the native AMD-Vi backend
from ACPI. AMD-Vi now provides default-deny device-table entries, per-requester
second-level page tables, bounded command/event queues, synchronous device and
domain invalidations, fault quarantine, and per-device teardown. Domain
creation rechecks the IVRS requester scope, live PCI route, and ACS isolation;
unsupported or ambiguous IVRS routing is rejected before AMD-Vi MMIO setup.
The AMD GPU lease uses this generic backend, but the backend has not been
runtime-validated on QEMU or physical AMD hardware. This lease is still an
early bring-up slice rather than a functional AMDGPU driver. It reads the IP
version and VRAM capacity registers; the Navi 31 profile additionally reads
and validates the fixed default IP Discovery TMR through a kernel-controlled
read-only data path and parses its v4 topology in userspace. DMA setup requires
a successful version check, and the VRAM/TMR reads require the IOMMU lease to
be active. No firmware is started, no parsed register base is programmed, and
no hardware engine is initialized.

## Build

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-amd-gpu-lease.ps1
# Optional exact target ID:
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-amd-gpu-lease.ps1 -DeviceId 0x73BF
```

The builder accepts only `1002:744C` (Navi 31) or `1002:73BF` (Navi 21), and
grants read-only BAR5 pages at byte offsets `0x5A000` and `0x3000`. Output is under
`build/amd-gpu-lease-x86_64`.

On 2026-12-06 both exact profiles compiled with this script (Navi 21 first,
Navi 31 last so the staged output is the Navi 31 profile). Those were the only
builds performed for this milestone: no tests, kernel objects, ESP image, or
default image were built or run. The parser has not seen a real TMR on AMD
hardware.

## Optional formal x86-64 image integration

The default x86-64 image does not include this lease. To assemble an opt-in
image, set the explicit environment switch before running the normal build:

```powershell
$env:OS_AMD_GPU_LEASE = '1'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64.ps1
```

The standalone builder and the shared image builder both validate BAR5 and
accept only the two exact supported device IDs. The default build does not
include this opt-in AMD lease; use the command above to build it into an image.

When enabled, `build-x86_64.ps1`:

- calls `scripts/build-amd-gpu-lease.ps1` with manifest ID `24`;
- rejects an ID already used by any config or staged manifest; the standalone
  builder also rejects IDs already present in `config/driver-*.json`;
- recompiles the generated manifest config and requires the same SHA-256 as the
  staged `amd-gpu-lease.manifest` (the existing staged-manifest hash check);
- copies `amd-gpu-lease.bin` and `amd-gpu-lease.manifest` into `esp/`;
- appends exactly these base-Limine entries:

```text
module_path: boot():/amd-gpu-lease.bin
module_string: driver:amd-gpu-lease-x86_64
module_path: boot():/amd-gpu-lease.manifest
module_string: manifest:driver:amd-gpu-lease-x86_64
```

Unset `OS_AMD_GPU_LEASE` or set it to `0` to build the unchanged default image.
This switch stages the lease and its bounded hardware-information reads: it
does not initialize a GPU engine, load firmware, enable Bus Master, submit
commands, or provide display/3D.
Intel, NVIDIA, and Wayland sources are not modified by this integration.

## Not implemented

- PSP/SMU/GFX firmware loading, authenticated firmware, or firmware blobs.
- Installing parsed GC/MMHUB register bases into a runtime register table,
  programming MMHUB/GMC registers, GMC/GART/GTT initialization, VRAM
  management, GPU page tables, MEC/MES/KIQ rings, command submission, fences,
  or GPU resets.
- Decoding the HARVEST_INFO, VCN_INFO, MALL_INFO, NPS_INFO, or
  MEM_RESERVED_INFO tables. The parser stops at the IP and GC tables and does
  not infer fields from the other table slots.
- VBIOS/ATOM parsing.
- Interrupt allocation/acknowledgement, MSI/MSI-X, IH rings, or error recovery.
- Display/KMS/EDID/modeset, a compositor output provider, or a Mesa/DRM-like
  userspace ABI.
- Power management, BACO, clock/power gating, or fan/thermal control.
- Bus Master enablement. No hardware DMA has been performed.
- Native 2D/3D acceleration. This milestone is topology parsing only.

## Hardware verification gap

The current development-host inventory reports an NVIDIA RTX 4060 Laptop GPU
only; it does not report an AMD or Intel display device. This code has not run
against real AMD hardware. The AMD-Vi backend and lease compile, but there has
been no QEMU AMD GPU model or AMD-Vi DMA run, no BAR5 mapping or PCI command
restore on AMD hardware, no Navi 31 firmware, and no boot-module integration
exercise. The register offsets and parser layouts are source-verified against
the pinned ROCm commit, but the live register values, TMR bytes, die/IP layout,
GC/MMHUB records, and derived GMC selection have not been hardware-verified.
On 2026-12-06, only the two AMD lease profiles were built with
`scripts/build-amd-gpu-lease.ps1` (Navi 21 and Navi 31); no tests, kernel
objects, ESP image, or default image were built or run. The Navi 31 syscall is
currently x86-64 only; AArch64 has no read-only kernel MMIO mapping backend, so
its generic BAR-page helper uses a supervisor-only writable mapping and does
not expose this TMR syscall. Those compile checks do not exercise the hardware
path or the parser's runtime acceptance of a real discovery binary.
