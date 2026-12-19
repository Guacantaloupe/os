# Intel ADLP GuC firmware preflight

`kernel/user/intel_guc_firmware_preflight.c` is a one-shot native Ring 3
firmware-capability consumer for the Raptor Lake-P `8086:A7A8` profile. The
upstream i915 firmware table selects the Alder Lake-P/ADLP GuC image family;
the current canonical filename is `i915/adlp_guc_70.bin`. The service checks
the read-only firmware capability identity, exact byte count, kernel-verified
SHA-256 metadata, MemoryObject page count, and the CSS image structure before
releasing the read-only source mapping.

The CSS parser follows the 128-byte `uc_css_header` layout. It validates
`header_size_dw`, the 64-dword RSA signature size expected by the upstream
scratch-register upload path, the modulus/exponent sizes, the total image
dword count, the complete uKernel and signature spans, and GuC major version
70. Modulus/exponent payloads may be omitted as upstream allows truncated
images; the mandatory header, uKernel, and RSA signature must all be present.
The submission ABI field is recorded for a future loader but does not add a
non-upstream version rejection rule. All untrusted dword arithmetic is widened
before bounds checks.

The generated artifact is opt-in and is not added to the default boot image.
Without a firmware file, build the fail-closed compile-only binary:

```powershell
.\scripts\build-intel-guc-firmware-preflight.ps1 -CompileOnly
```

With an upstream `adlp_guc_70.bin` from the intended firmware release:

```powershell
.\scripts\build-intel-guc-firmware-preflight.ps1 `
  -FirmwarePath path\to\adlp_guc_70.bin `
  -ManifestId 26 `
  -FirmwareId 0x4900f001
```

Review and append the generated `limine-snippet.txt` explicitly. The builder
binds the manifest capability to the exact staged file hash; the kernel
verifies the module tag before installing the read-only firmware MemoryObject.

## Current boundary

This implements firmware delivery and CSS validation only. It does not upload
or execute GuC, initialize the GT, enable PCI Bus Master, access GPU MMIO, or
submit GPU work. Upstream i915 loads GuC through a GGTT/WOPCM upload path and
then configures communication and submission; this OS does not yet implement
those pieces. The existing display ownership and engine execution gate remains
in force, and must be satisfied before any Intel GPU command submission or
reset.

Upstream references:

- [Intel GPU i915 firmware selection and CSS validation](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c)
- [Intel GPU i915 CSS header ABI](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_uc_fw_abi.h)
- [Intel GPU i915 GuC upload path](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_guc_fw.c)
- [Intel GPU firmware repository](https://github.com/intel/intel-linux-firmware)
