# Navi 31 PSP SOS CPU-side staging

This optional Ring 3 service handles the step after the read-only PSP SOS
preflight: it copies the profile-checked `amdgpu/psp_13_0_0_sos.bin` into a
broker-backed MemoryObject and exposes the verified object through a private
endpoint. The exact device selector remains AMD `1002:744C`.

## Staging and rights

At startup, the service:

1. Confirms the read-only PCI capability is exactly `1002:744C` and the
   firmware capability ID, size, and SHA-256 match the build profile.
2. Maps the immutable firmware source read-only and checks the PSP common
   header, IP version `13.0`, PSP v2.0 component table, and all offset/length
   bounds.
3. Allocates exactly `ceil(firmware_bytes / 4096)` pages from its manifest
   Memory Broker. It zeroes the page allocation, then copies exactly the
   firmware byte length.
4. Unmaps the writable alias and revokes `CAP_WRITE` from the newly created
   MemoryObject root capability.
5. Confirms a write mapping now fails, maps the object read-only, compares every
   firmware byte with the source, validates the staged PSP header again, and
   verifies all trailing page padding remains zero.
6. Unmaps both objects and waits on the manifest-private endpoint. For a valid
   version-1 request with no incoming capability, it replies with the staged
   MemoryObject capability attenuated to exactly `CAP_READ`.

The service root retains `CAP_READ | CAP_GRANT` so it can answer later private
endpoint requests. It has no `CAP_WRITE`; each recipient receives only
`CAP_READ`. No staging capability is exported before copy verification
completes. The caller must hold the private endpoint capability to request the
object. A successful version-1 reply reports exact firmware bytes in `data[1]`,
page count in `data[2]`, and transfers the MemoryObject in the capability slot
with rights exactly `CAP_READ`.

This is CPU-side staging only. It creates no DMA mapping, enables no PCI Bus
Master, maps no GPU MMIO, writes no device register, sends no PSP mailbox
command, and does not upload or start firmware. A successful service start
does not mean the PSP or GPU is initialized.

## Build

Compile a fail-closed artifact without a firmware blob:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-amd-navi31-psp-stage.ps1 `
  -CompileOnly `
  -OutputDirectory build/amd-navi31-psp-stage-compile
```

For an opt-in runtime artifact, pass an installed `psp_13_0_0_sos.bin` with
`-FirmwarePath`. The builder copies the supplied image into the ignored build
directory, computes a profile SHA-256, and emits a manifest, firmware module
tag, endpoint capability, and Limine snippet. It does not alter the checked-in
boot configuration or normal image. The binary is not vendored here.

The build script reserves manifest IDs 27/28/29 for the Intel GuC stage, AMD
PSP preflight, and AMD PSP staging artifacts respectively. It checks reserved
IDs, checked-in `config/driver-*.json` manifests, and generated
`build/**/*.manifest.json` profiles for collisions. The paired AMD firmware
IDs are also reserved so these profiles do not alias each other's firmware
identity.

## Upstream basis

Source review is pinned to ROCm/amdgpu commit
`f818e1c3fa05eb652ece8680f63a5eae22daadba`:

- [`drivers/gpu/drm/amd/amdgpu/psp_v13_0.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/psp_v13_0.c)
  declares `psp_13_0_0_sos.bin`; the PSP v13.0 initializer routes MP0 IP
  version 13.0.0 through SOS firmware parsing. Its `psp_v13_0_bootloader_load_sos`
  path checks bootloader readiness, copies the SOS image, writes the firmware
  address through `C2PMSG_36`, issues `PSP_BL__LOAD_SOSDRV` through
  `C2PMSG_35`, then waits for `C2PMSG_81` to change. This service intentionally
  stops before those hardware operations.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.h)
  defines `common_firmware_header`, `psp_fw_bin_desc`, component type IDs,
  and `psp_firmware_header_v2_0`.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c)
  parses PSP SOS containers and resolves the SOS descriptor relative to the
  `ucode_array_offset_bytes` base.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.c)
  checks the common header size against the complete firmware blob size.

The builder's SHA-256 pins the local firmware input into the generated
manifest. It does not establish vendor signature trust or prove that a
user-supplied file came from AMD. The PSP parser is structural validation, not
signature verification.

## What the next hardware stage needs

Upstream `psp_hw_start()` is a larger stateful sequence. Depending on which PSP
components are valid, it loads KDB/SPL/system/SoC/interface/debug/RAS and other
PSP components before SOS; after SOS it enables PSP interrupts, creates the
kernel-managed PSP ring, updates firmware reservations, and initializes the
Trusted Memory Region. The exact sequence and failure gates are in
`amdgpu_psp.c` at the pinned commit.

A future hardware loader therefore needs separate, reviewable authorities and
profiles for the additional firmware components, device-visible memory and an
IOMMU mapping, synchronization, a tightly allowlisted PSP MMIO/mailbox path,
and controlled interrupt/ring/TMR setup. PCI Bus Master must remain off until
the IOMMU domain and device-visible mappings are ready, and every transition
needs a bounded failure/reset/teardown path. None of those authorities are
granted by this CPU-side staging manifest.

The follow-on [Navi 31 PSP boot-stage planner](amd-navi31-psp-boot.md) adds
kernel-verified read-only DMA lease proof and read-only observation of the
pinned PSP `C2PMSG_35/36/58/81` dwords. It records the upstream SysDrv-then-SOS
sequence but deliberately leaves the execution gate closed on the missing PSP
firmware-primary address proof, device ownership/reset, and Bus Master
transition authority.

## Validation status

Compile-only and real-firmware profile builds succeeded. The official
`psp_13_0_0_sos.bin` image is pinned to linux-firmware commit
`f567178d07c4873df35be4c7ae6bf2f3d289e860`, with SHA-256
`4a51299f6d0a15bbba9694419f7891e6accc01dbd2dd67c06add7bfd75a45ac6`. The
profile records all six decoded components and remains under ignored `build/`;
the optional manifest was not installed into the boot image. No AMD hardware
was used. Runtime endpoint transfer and device initialization remain
unverified; no tests or QEMU were run for this slice.
