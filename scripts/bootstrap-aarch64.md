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

Some managed Windows sessions deny writes to the per-user `TEMP` directory when
an executable under the checkout spawns a compiler. The bootstrap sets `TMP`
and `TEMP` to `build/aarch64-bootstrap-tmp` for its own process tree, so it does
not depend on that host policy or on the location of the user's temp directory.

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

A read-only output verifier is available separately:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/bootstrap-aarch64-verify.ps1
```

It checks the cached pins, extracted package roots, the materialized mlibc
source marker and C++23 header patch, the repository-local versus MSYS
clang-resource references in `build.ninja`, and every expected artifact's
report hash and AArch64 ELF header.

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

## Gate integration

- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate aarch64-bootstrap`
  runs the documented bootstrap and then the verifier from a clean checkout. It
  does not need QEMU, the desktop base, or a kernel image.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate desktop-aarch64`
  runs bootstrap, verifier, `scripts/stage-aarch64-desktop-base.ps1`, and the
  Wayland build before its two QEMU runs. The staging helper copies the
  host-staged `build/aarch64-desktop-current-base` template to
  `build/aarch64-desktop-bootstrap-base` and replaces the template's mlibc
  runtime with the freshly bootstrapped `ld.so`, `libc.so`, `libpthread.so`,
  `libm.so`, `libdl.so`, and `librt.so`. The gate therefore exercises the
  bootstrapped runtime while leaving the base template untouched.

## Verification performed

On 2026-12-24 through 2026-12-25, in a clean `git worktree` of HEAD
`52e01438`:

- The first clean bootstrap attempt failed at the Meson C++23 compiler probe:
  a workspace-resident wrapper child process could not write its output to the
  per-user `TEMP` directory. Pointing `TMP`/`TEMP` at
  `build/aarch64-bootstrap-tmp` fixed this. A full clean run then completed
  with exit code 0 in 181.7 seconds, fetching and SHA-256 checking both Ubuntu
  packages and all four GitHub archives, resolving 542 `abi-bits` headers,
  materializing the four subprojects and C++23 patch, and rebuilding mlibc
  7.0.0, libffi 3.8.2, the Wayland 1.26 scanner/static libraries, and the three
  Wayland ELFs.
- `verify-gates.ps1 -Gate aarch64-bootstrap`: **PASS**, 107.8 seconds total
  (incremental bootstrap 105.73 s, verifier 0.94 s). The verifier matched 15
  artifact hashes, reported 10 AArch64 ELF images, and found 4 references to
  the repository-local clang-resource builtins and 0 references to the MSYS
  overlay path.
- `verify-gates.ps1 -Gate desktop-aarch64` from a clean checkout without the
  host-staged base: bootstrap and verifier PASSED, then the gate failed at
  `stage-aarch64-desktop-base` because
  `build/aarch64-desktop-current-base` is missing. This is the remaining
  untracked gate input.
- With the host-staged base template and kernel copied from the main workspace,
  `verify-gates.ps1 -Gate desktop-aarch64` **PASSED** in 589.2 seconds:
  bootstrap 161.49 s, verifier 2.06 s, base staging 1.07 s, Wayland build
  21.92 s, QEMU run 1 208.40 s, and QEMU run 2 192.80 s. Both runs emitted the
  required `AArch64 Wayland UART keyboard QEMU acceptance passed` marker.
- The full `scripts/build-aarch64.ps1` from a clean checkout failed after
  136.1 seconds at `scripts/build-mesa.ps1:123` because the host-staged
  `build/mesa-python-deps/mako` (and `yaml`) Python dependencies are missing.
  The focused bootstrap gate does not need Mesa.
- One QEMU attempt failed quickly (13.52 s, `Wayland=False`, no kernel panic)
  while another agent's AArch64 QEMU run was active. Re-running the identical
  `-RequireInput` command passed in 161.6 seconds, and the final gate then
  passed both runs.

Evidence from this round is under
`build/aarch64-bootstrap-verification/round2/` in the main workspace.

## Remaining work after this bootstrap

- `desktop-aarch64` still consumes the host-staged
  `build/aarch64-desktop-current-base` ESP template and
  `build/aarch64-kernel-fatfs-fstat/kernel.elf`. The gate now refreshes the
  runtime libs from the bootstrap, but those two images are not produced by
  this script; the focused `aarch64-bootstrap` gate is the clean-checkout gate.
- The full kernel/ESP path (`scripts/build-aarch64.ps1`) additionally needs a
  tracked recipe for `build/mesa-python-deps/{mako,yaml}` (and likely the Mesa
  host tools) before it can run from a clean checkout. It also needs Node.js,
  Python, QEMU (for DTB generation), and the other host tools listed above.
- This script performs no QEMU run. After the host-staged base/kernel inputs
  exist, use `scripts/verify-gates.ps1 -Gate desktop-aarch64` (the gate starts
  `run-aarch64-wayland-qemu.ps1`).
