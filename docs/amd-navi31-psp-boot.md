# Navi 31 PSP 13.0.0 SOS boot stage

This optional x86-64 service is the next slice after
[read-only DMA staging](amd-navi31-psp-dma-staging.md). It keeps the same exact
AMD `1002:744C` / `psp_13_0_0_sos.bin` identity and adds two kernel-proven
facts plus the upstream SysDrv-then-SOS boot plan:

- the aligned staging IOVA is proven by the kernel to be an exact-device,
  live, read-only DMA lease of the sealed MemoryObject;
- the four upstream PSP MP0 SMN `C2PMSG` status/command dwords can be observed
  through a kernel BAR5 allowlist that has no MMIO write or Bus Master
  authority.

The execution gate is deliberately closed. The service does not write
`C2PMSG_36` or `C2PMSG_35`, does not enable Bus Master, does not reset the
device, does not send a PSP command, and does not start the PSP or GPU. A
successful run is a validated preparation plan, never a firmware boot.

## Capability boundary

The generated `pci_match` manifest grants exactly `read,dma`. It grants no
Device `CAP_WRITE`, no user `mmio_bar` capability, and no generic writable
BAR/MMIO. The service allocates one 512-page broker object and maps only its
own staging bytes. The endpoint export is a sealed derivative with only
`CAP_READ`.

Two narrow kernel queries support the plan:

- `SYS_DEVICE_DMA_VERIFY(device, memobj, iova, pages, permissions)` succeeds
  only when the exact live `dma_mapping_t` record names the same MemoryObject,
  the same complete IOVA/page range, and exactly `DMA_DEVICE_READ`. It creates,
  changes, or revokes nothing.
- `SYS_AMD_PSP_MAILBOX_READ(device, selector, value_ptr)` accepts only four
  selectors: `C2PMSG_35`, `C2PMSG_36`, `C2PMSG_58`, and `C2PMSG_81`. The kernel
  resolves each selector to the pinned BAR5 dword, requires the exact AMD
  device class, a live read-only DMA lease, PCI Memory Space Enable already on,
  and Bus Master already off. It performs a single read-only 4-byte MMIO read
  and never enables decode, writes a register, or changes Bus Master. If the
  command register is not already prepared, the query fails closed.

The ABI feature bits are advertised only on x86-64:
`KERNEL_ABI_FEATURE_DEVICE_DMA_VERIFY` and
`KERNEL_ABI_FEATURE_AMD_PSP_MAILBOX_READ` (ABI 1.41). The Linux `.ko` and
Windows `.sys` compatibility runners are unrelated to this native path.

## Staging and verification

The service:

1. Verifies exact PCI ID/class and firmware ID, size, and SHA-256.
2. Parses the PSP v2.0 table and requires exactly one SysDrv and one SOS
   component, with all descriptor bounds and overlaps validated.
3. Allocates a 2 MiB broker object aligned to 1 MiB, copies SysDrv to slot 0
   and SOS to slot 1, removes the writable alias, and installs a 1 MiB-aligned
   `DMA_DEVICE_READ` mapping.
4. Permanently seals the object against CPU/device writes, proves a writable
   map is refused, compares both components byte-for-byte, checks slot
   padding, and synchronizes the full range in bounded chunks.
5. Calls `SYS_DEVICE_DMA_VERIFY` for the complete 512-page read-only lease.
6. Confirms Bus Master is still off, then performs read-only mailbox
   observation.

No device-visible write is made after the object is sealed. The source
firmware mapping is removed before the plan is exposed.

## Source-pinned boot sequence

Pinned upstream: ROCm/amdgpu commit
[`f818e1c3fa05eb652ece8680f63a5eae22daadba`](https://github.com/ROCm/amdgpu/tree/f818e1c3fa05eb652ece8680f63a5eae22daadba).

[`psp_v13_0.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/psp_v13_0.c)
is the authoritative sequence:

| Step | Upstream operation | This stage |
| --- | --- | --- |
| SOS-alive check | read `C2PMSG_81`; nonzero skips loading | read-only observation |
| Bootloader ready | wait for `C2PMSG_35` to equal `0x80000000` (bit 31 set, other bits clear); MP0 13.0.0 uses 10 retries of the 20000 us wait | bounded observation, same 200 ms budget |
| SysDrv command | copy SysDrv, write `fw_pri_mc_addr >> 20` to `C2PMSG_36`, write `0x00010000` to `C2PMSG_35`, wait ready | planned, not executed |
| SOS command | copy SOS, write `fw_pri_mc_addr >> 20` to `C2PMSG_36`, write `0x00020000` to `C2PMSG_35`, wait ready | planned, not executed |
| SOS handshake | `mdelay(20)`, wait for `C2PMSG_81` to change, 20000 us timeout | planned, not executed |
| SOS version | read `C2PMSG_58` after success | read-only observation |

When the initial `C2PMSG_81` read is nonzero, the upstream flow skips the
firmware load and bootloader-ready wait. This planner follows that branch and
compares the observed `C2PMSG_58` version with the SOS descriptor version in
the pinned firmware. A match or mismatch is only an observation of the
existing PSP; it does not mean this service loaded or started it. If SOS is
not alive, the planner performs the bounded bootloader-ready observation.

[`amdgpu_psp.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_psp.h)
defines `PSP_BL__LOAD_SYSDRV` as `0x00010000` and `PSP_BL__LOAD_SOSDRV` as
`0x00020000`. [`amdgpu_psp.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c)
defines `psp_wait_for()` as one 1 us poll per `adev->usec_timeout` iteration
and `psp_early_init()` sets that timeout to 20000 us for the v13 family; the
same file's `psp_hw_start()` loads SysDrv before SOS.

[`mp_13_0_2_offset.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/include/asic_reg/mp/mp_13_0_2_offset.h)
defines the MP0 SMN dword indices used here:

| Register | Dword index | BAR5 byte offset | Role |
| --- | --- | --- | --- |
| `regMP0_SMN_C2PMSG_35` | `0x0063` | `0x18C` | bootloader status / load command |
| `regMP0_SMN_C2PMSG_36` | `0x0064` | `0x190` | firmware-primary address in 1 MiB units |
| `regMP0_SMN_C2PMSG_58` | `0x007A` | `0x1E8` | SOS version |
| `regMP0_SMN_C2PMSG_81` | `0x0091` | `0x244` | SOS alive |

AMDGPU's `mm*` values are dword indices, so `RREG32`/`WREG32` use
`index * 4`. All four registers are in BAR5 page 0. The service does not map
that page; the kernel allowlist reads only the selected dword. BAR5 is the
`rmmio` aperture selected by
[`amdgpu_device.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_device.c)
for Bonaire-and-newer ASICs, including Navi 31.

## Why the execution gate is closed

The following hardware proofs are still absent:

1. **PSP-visible firmware-primary address.** The verified IOVA is an IOMMU DMA
   address for this PCI requester. Upstream writes
   `psp->fw_pri_mc_addr >> 20` to `C2PMSG_36`, where `fw_pri_mc_addr` is a
   GPU MC/aper address from the amdgpu buffer object path. The two 1 MiB slots
   here are a preparation layout; upstream copies the selected component into
   one `fw_pri_bo` and passes that single address. This kernel has not
   established GPU MC/GMC/GPUVM translation or proved that the PSP firmware
   reads its primary buffer through this IOMMU domain. Deriving the register
   value from the IOVA would be a guess, so the service leaves the value
   unresolved and writes neither address register.
2. **Device ownership and reset.** There is no Navi 31 GPU owner, PSP boot
   state machine, or reset/quarantine path for this function. A write without
   ownership could race firmware, hotplug, or another driver.
3. **Bus Master transition.** The staging path deliberately requires Bus
   Master off. A host-memory PSP handoff needs a controlled enable after the
   IOMMU domain and firmware-primary mapping are proven, with a bounded
   disable/quarantine path. No such authority or profile is granted.
4. **Hardware writer.** There is no kernel allowlist for the `C2PMSG_36` and
   `C2PMSG_35` writes, and no state machine for bootloader-ready,
   command-return, SOS-alive, or timeout reset. The read-only mailbox query
   must not be widened into a general MMIO writer.

Even if `C2PMSG_35` already shows bootloader ready or `C2PMSG_81` is already
nonzero, that is an observation of existing hardware state. It is not evidence
that this service loaded or started anything. The profile records
`psp_command_sent=false`, `psp_started=false`, `gpu_started=false`, and
`hardware_action_flags=0`.

## Build

Compile the fail-closed artifact without a firmware blob:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-amd-navi31-psp-boot.ps1 `
  -CompileOnly `
  -OutputDirectory build/amd-navi31-psp-boot-compile
```

Generate the opt-in runtime profile from an installed image:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-amd-navi31-psp-boot.ps1 `
  -FirmwarePath build/amdgpu-navi31-firmware/psp_13_0_0_sos.bin `
  -OutputDirectory build/amd-navi31-psp-boot-x86_64-final
```

The builder emits `amd-navi31-psp-boot.bin`, a `read,dma` manifest, a
`limine-snippet.txt`, and `profile.json`. It never edits the default boot
configuration or image. Manifest ID 34 and firmware ID `0x4A003105` are
reserved for this profile; the builder also rejects collisions with IDs 27-33
and firmware IDs `0x4A003100..0x4A003104`.

The builder hash pins the supplied local file. It does not prove AMD signature
trust, and structural parsing is not firmware authentication.

## Evidence status

| Layer | Status |
| --- | --- |
| Source review | Complete for the pinned PSP v13.0.0 sequence, command values, register indices, address shift, and wait bounds. |
| Kernel ABI/source | `SYS_DEVICE_DMA_VERIFY` and read-only `SYS_AMD_PSP_MAILBOX_READ` implemented; no MMIO writer or Bus Master authority added. The changed x86-64 `device.c` and `syscall.c` compiled into `build/amd-navi31-psp-boot-kernel-final`. |
| Build/profile | Compile-only service built in `build/amd-navi31-psp-boot-compile-final`; the real-firmware profile was generated in `build/amd-navi31-psp-boot-x86_64-final` (manifest 34, firmware `0x4A003105`, 272,400 bytes, SHA-256 pinned). Not added to the default image. |
| Real hardware PSP/GPU boot | **None.** No AMD GPU is present; no runtime module was loaded, no PCI/MMIO write was made, no DMA was exercised on hardware, and no PSP command or reset was attempted. |

No tests, QEMU, or physical-hardware operations were run for this slice. The
only validated claim is that the source and opt-in profile describe and stage
the upstream sequence while the execution gate remains closed.
