# AArch64 desktop bootstrap

`scripts/bootstrap-aarch64.ps1` recreates the ignored `build/` inputs used by
the AArch64 desktop runtime and Wayland builds from a clean checkout. It is
pinned by `config/aarch64-bootstrap-manifest.json`.

The script does not commit, run QEMU, or change machine-global MSYS files. In
particular, the AArch64 compiler-rt builtins archive is written to
`build/aarch64-clang-resource` and selected by the local clang wrapper through
`-resource-dir`; an overlay is not installed into the MSYS clang tree.

## Prerequisites

The pinned Microsoft Windows toolchain is:

| Tool | Pinned version | Path |
| --- | --- | --- |
| MSYS2 clang (clang64) | 22.1.1 | `C:/msys64/clang64/bin/clang.exe` |
| MSYS2 meson (mingw64) | 1.11.1 | `C:/msys64/mingw64/bin/meson.exe` |
| MSYS2 ninja (mingw64) | 1.13.2 | `C:/msys64/mingw64/bin/ninja.exe` |
| Host LLVM | 23.1.6 | `C:/Program Files/LLVM/bin` |
| Host MinGW gcc | 15.1.0 | `C:/mingw64/bin/gcc.exe` |

Also required: Git on `PATH`, MSYS2 `bash`, `make`, and GNU `tar`, plus the
Windows system `tar.exe`. The host LLVM compiler is used by
`build-wayland-framebuffer-demo.ps1`; MSYS2 clang compiles the mlibc wrapper
and the libffi/Wayland archives. With `-SkipToolVersionCheck`, a different
toolchain is allowed, but the result is no longer the pinned build.

## Usage

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/bootstrap-aarch64.ps1
```

Useful switches:

- `-Force` re-downloads pinned archives and rebuilds the staged mlibc source.
- `-CleanMlibcBuild` removes the mlibc meson build and install directories
  before configuring.
- `-SkipMlibc`, `-SkipLibffi`, `-SkipWayland`, or `-SkipWaylandDemo` stop after
  selected phases.
- `-SkipToolVersionCheck` bypasses the pinned compiler version assertions.

Pinned archives are cached under `build/aarch64-bootstrap-cache`. A SHA-256
mismatch is fatal. The script also writes
`build/aarch64-bootstrap-report.json` with the manifest hash, selected tool
versions, and the SHA-256 of every produced artifact.

## Pinned inputs

All versions, URLs, and SHA-256 values live in
`config/aarch64-bootstrap-manifest.json`. The current set is:

| Input | Version / revision | Pinned archive |
| --- | --- | --- |
| `libgcc-14-dev-arm64-cross` | 14.2.0-19ubuntu2cross1 | Ubuntu archive `.deb` |
| `linux-libc-dev-arm64-cross` | 6.8.0-25.25cross1 | Ubuntu archive `.deb` |
| `freestanding-c-hdrs` | `5e951873194cf131d00abe4978426e5aaaf6e379` | GitHub archive tarball |
| `freestanding-cxx-hdrs` | `a1787cd05a88eed4548002fa1f6c80ab2d80d9e5` | GitHub archive tarball |
| `frigg` | `b9ce1199489f25add06d66c5cc355e2c17dbe027` | GitHub archive tarball |
| `libsmarter` | `f7d061bc37d485418344452c7ceb28d5df3ba85d` | GitHub archive tarball |

The four subproject commits match the mlibc `.wrap` files in
`third_party/mlibc/subprojects`.

## What the script materializes

1. Verifies and extracts the two Ubuntu cross packages into
   `build/libgcc-aarch64-root` and `build/linux-libc-dev-arm64-root`.
2. Copies the pinned `libgcc.a` into the local clang resource overlay, copies
   the MSYS clang builtin headers there, and compiles
   `scripts/bootstrap-aarch64-clang-wrapper.c` into
   `build/clang-aarch64-linux-wrapper.exe` and its C++ twin.
3. Exports only the tracked `third_party/mlibc` tree with `git archive`.
   The repository stores 542 `abi-bits` headers as text files containing
   relative symlink targets because Windows checkout used `core.symlinks=false`.
   The script resolves every placeholder to the real header content.
4. Downloads the four pinned wrap subprojects, applies the `packagefiles`
   overlays from `third_party/mlibc/subprojects/packagefiles`, and applies the
   tracked `freestanding-cxx-hdrs-cxx23.patch` so the C++23 freestanding
   headers provide `<algorithm>`, `<array>`, `<expected>`, `<optional>`,
   `<span>`, and `<variant>` as required by mlibc.
5. Generates the mlibc cross/native files, configures mlibc shared with Meson,
   compiles it, and installs the headers and libraries into
   `build/mlibc-aarch64-shared-stage`.
6. Calls the existing reproducible scripts for libffi 3.8.2, the host Wayland
   scanner, the AArch64 Wayland static libraries, and
   `build-wayland-framebuffer-demo.ps1 -Architecture aarch64`.

The script fails if the resolved `abi-bits` count differs from the manifest,
if any pinned hash differs, if the C++23 patch was not applied, or if an
expected library/ELF is missing.

## Outputs

- `build/mlibc-aarch64-shared/{ld.so,libc.so,libpthread.so,libm.so,libdl.so,librt.so}`
- `build/mlibc-aarch64-shared-stage/include/*` and `.../lib/*`
- `build/libffi-aarch64-stage/usr/lib/libffi.a`
- `build/wayland-scanner/src/wayland-scanner.exe`
- `build/wayland-aarch64-stage/usr/lib/libwayland-*.a`
- `build/aarch64/os-wayland-framebuffer-demo.elf`
- `build/aarch64/os-wayland-welcome.elf`
- `build/aarch64/os-wayland-input-method.elf`

## Verification performed

On 2026-12-24, from a clean `git worktree` of HEAD `7e449f40`, a full
`powershell -NoProfile -ExecutionPolicy Bypass -File scripts/bootstrap-aarch64.ps1`
run completed with exit code 0:

- Both pinned Ubuntu packages and all four GitHub archives were fetched,
  SHA-256 checked, and extracted.
- 542 `abi-bits` placeholders were resolved and the four subprojects plus the
  C++23 patch were materialized.
- mlibc 7.0.0, libffi 3.8.2, the Wayland 1.26 host scanner and AArch64 static
  libraries, and the three AArch64 Wayland ELFs were rebuilt.
- `llvm-readobj --file-headers` reported `Format: elf64-littleaarch64`,
  `Arch: aarch64`, `Machine: EM_AARCH64 (0xB7)` for all three ELFs.
- The generated mlibc `build.ninja` referenced
  `build/aarch64-clang-resource/lib/aarch64-unknown-linux-gnu/libclang_rt.builtins.a`
  and had zero references to the machine-global
  `msys64/clang64/lib/clang/22/lib/aarch64-unknown-linux-gnu` path.
- A second run completed with exit code 0, reusing the cached archives and the
  marked mlibc source tree, and reconfigured/relinked incrementally.

Evidence was copied to `build/aarch64-bootstrap-verification/`:
`clean-run.log`, `incremental-rerun.log`, `bootstrap-report.json` (artifact
sizes and SHA-256 values), and `elf-headers.txt`.

## Remaining work after this bootstrap

- Gate wiring: `config/validation-gates.json`'s `desktop-aarch64` setup still
  invokes only `build-wayland-framebuffer-demo.ps1`. A clean-checkout gate run
  needs a bootstrap step (or an auto-bootstrap fallback in that build script)
  before its setup can succeed. That gate configuration was not changed here.
- The kernel/ESP build is separate: run
  `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-aarch64.ps1`
  if the full `esp_aarch64/` image and current kernel are needed. That script
  also needs Node.js and Python, and it invokes several library build scripts;
  it is outside this bootstrap's verified slice.
- The G0 `desktop-aarch64` gate still consumes the prebuilt, untracked
  `build/aarch64-desktop-current-base` ESP and
  `build/aarch64-kernel-fatfs-fstat/kernel.elf`. Those two test images are not
  produced by this script, so the gate remains only partly reproducible until a
  tracked recipe for those images exists.
- This script performs no QEMU run. After a kernel/base image is available,
  use `scripts/verify-gates.ps1 -Gate desktop-aarch64` (the gate starts
  `run-aarch64-wayland-qemu.ps1`).
