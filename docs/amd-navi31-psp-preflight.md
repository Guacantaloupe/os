# Navi 31 PSP SOS firmware preflight

This is an optional, isolated Ring 3 preflight for the exact AMD PCI profile
`1002:744C` (Navi 31). It binds one read-only `firmware_blob` capability to
that PCI identity and validates the AMDGPU PSP SOS container before a future
driver stage can consume it.

## Current boundary

The service does only the following:

- reads PCI identity through a read-only `pci_match` capability;
- verifies firmware ID, exact byte length, and SHA-256 metadata against the
  generated build profile;
- maps the immutable firmware object read-only;
- validates the common firmware header and PSP v2.0 descriptor table,
  including the required non-empty SysDrv and SOS components and all six
  component spans;
- requires the PSP firmware IP major/minor pair `13.0` used by this profile;
- unmaps the firmware object and exits.

It does not map GPU MMIO, allocate or map DMA, enable PCI Bus Master, write any
register, issue PSP mailbox commands, copy firmware into a device-visible
buffer, or start the PSP. A successful result is structural/hash preflight
only; it is not firmware signature/authenticity validation and is not hardware
bring-up. The binary and manifest are opt-in artifacts under `build/`; the
normal image and Limine configuration are not changed by the builder.

## Build

Use the workspace LLVM toolchain for a fail-closed compile-only artifact:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build-amd-navi31-psp-preflight.ps1 `
  -CompileOnly `
  -OutputDirectory build/amd-navi31-psp-preflight-compile
```

To produce an opt-in runtime artifact, supply an existing
`psp_13_0_0_sos.bin` from a firmware installation. The script copies that file
only into the ignored build output, hashes the copy, and emits a firmware
capability manifest and `limine-snippet.txt`. Review the generated files
before explicitly adding the modules to a boot configuration. No firmware blob
is vendored by this repository.

## Upstream basis

The source review was pinned to ROCm/amdgpu `master` commit
`f818e1c3fa05eb652ece8680f63a5eae22daadba`:

- [`drivers/gpu/drm/amd/amdgpu/psp_v13_0.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/psp_v13_0.c)
  declares `amdgpu/psp_13_0_0_sos.bin` and routes MP0 IP version 13.0.0
  through `psp_init_sos_microcode()`. The v2.0 component table identifies
  SysDrv and SOS independently, and the upstream loader consumes SysDrv before
  SOS. This preflight checks those spans and intentionally stops before any
  device transfer or mailbox/register command.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.h`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.h)
  defines `common_firmware_header`, `psp_fw_bin_desc`, and
  `psp_firmware_header_v2_0` used by the parser.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_psp.c)
  parses the SOS microcode container and adds the PSP SOS descriptor offset to
  the `ucode_array_offset_bytes` base; the preceding bytes are the SysDrv
  image.
- [`drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.c`](https://github.com/ROCm/amdgpu/blob/f818e1c3fa05eb652ece8680f63a5eae22daadba/drivers/gpu/drm/amd/amdgpu/amdgpu_ucode.c)
  checks the common header's `size_bytes` against the complete firmware blob.

The exact PCI selector is deliberately narrower than the PSP family: only
`1002:744C` is accepted, and all unknown IDs fail closed. The upstream PSP
source is the basis for the image family and container layout; no claim is
made that this artifact implements the full Navi 31 PSP initialization flow.

## Validation status

Compile-only and real-firmware profile builds succeeded. The official
`psp_13_0_0_sos.bin` image is pinned to linux-firmware commit
`f567178d07c4873df35be4c7ae6bf2f3d289e860`, with SHA-256
`4a51299f6d0a15bbba9694419f7891e6accc01dbd2dd67c06add7bfd75a45ac6`; the
profile records all six decoded components. The firmware and generated
artifacts remain under ignored `build/`, and the optional manifest was not
installed in the boot image. No AMD GPU is available, so there is no hardware
validation or PSP initialization evidence.
