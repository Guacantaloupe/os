# G3 milestone: glibc runtime closure for Wine (dlopen + pthread/TLS)

> Status: **verified in x86-64 QEMU** (2026-12-24) for a dynamic glibc 2.39
> probe that dlopens the additional glibc DSOs and exercises pthread/TLS.
> The registered `linux-glibc-runtime` G3 gate passed twice with libgcc_s at
> commit `07fd6c0f` (`dirty: True` because other agents' uncommitted work was
> present); evidence:
> [linux-glibc-runtime summary](../evidence/linux-glibc-runtime/20261225-030542.md).
> The earlier single-probe libgcc_s run is
> `build/qemu-x86-wayland-only-glibc-runtime-libgcc.log`.
> This is not a Wine, WoW64, 32-bit Windows or SteamSetup claim.

## Staged runtime

The pinned package set (`build/glibc-probe-cache/packages`, glibc
`2.39-0ubuntu8.14`) provides these additional libraries in
`usr/lib/x86_64-linux-gnu`:

- `libdl.so.2` (14,408 bytes, SHA-256
  `455C4F8C3DD06592F4DF04E95F8463E136952A8FBA254B884769290FDBE80534`)
- `libpthread.so.0` (14,408 bytes, SHA-256
  `675C84B191B4EA58C04D7B2D46A773BC34F14EE21F26A7E13C1C102E7F57C0DB`)
- `librt.so.1` (14,624 bytes, SHA-256
  `FB99CDDD3C9C88431EB028A766C55604DAAB8223A327E4B1970E99F9DD9DC384`)
- `libresolv.so.2` (64,008 bytes, SHA-256
  `5EB1DC9E2DEAF10F2EE7DF49CF653D26B7252C3A1BEBA45F1DB9C49A2D321079`) —
  Wine's `dnsapi.so` has `NEEDED libresolv.so.2` in
  `build/wine-wow64/logs/console-only/elf-needed.txt`, so it is staged too.
- `libgcc_s.so.1` (183,024 bytes, SHA-256
  `D93224D2B0DAB4247598BE683ADCA02F5CF00586F99C187579CD7E92058FB7CB`), now
  pinned from `libgcc-s1_14.2.0-4ubuntu2~24.04.1_amd64.deb` (package SHA-256
  `AA7FADBE33B78BCF99885318040601C550C208929565B179891D9A3CC2AA68CD`,
  URL `https://launchpadlibrarian.net/843554443/libgcc-s1_14.2.0-4ubuntu2~24.04.1_amd64.deb`).
  This matches the `libgcc_s.so.1` pin already staged by Wine-wow64 in
  `build/wine-wow64/os-glibc-runtime/glibc-libgcc_s.so.1`; the Wine-wow64 pin
  was not changed. `libgcc_s.so.1` has only `ld-linux-x86-64.so.2` and
  `libc.so.6` as `NEEDED`; `gcc-14-base` is package metadata and is not a
  runtime DSO needed by this file.

They are staged alongside the existing loader/libc/libm runtime as distinct
boot-module tags:

```text
libdl.so.2       -> lib:libdl.so.2
libpthread.so.0  -> lib:libpthread.so.0
librt.so.1       -> lib:librt.so.1
libresolv.so.2   -> lib:libresolv.so.2
libgcc_s.so.1    -> lib:libgcc_s.so.1
```

These names do not collide with the mlibc modules (`libdl.so`,
`libpthread.so`, `librt.so`); no `module_vfs` change was required. In glibc
2.39 the pthread/dl/rt entry points are implemented by libc; these DSOs are
compatibility shims and still require the `/lib/<soname>` namespace for
`dlopen`.

## Probe

`tests/linux_glibc_runtime_probe.c` is linked without `-lm` so the libm
mapping is a real `dlopen` result; it verifies:

- `dlopen("libm.so.6", RTLD_NOW|RTLD_LOCAL)` and `dlsym("sin")`, calling the
  resolved function on 0.5, then `dlclose`;
- `dlopen`/`dlclose` of `libdl.so.2`, `libpthread.so.0`, `librt.so.1`,
  `libresolv.so.2` and `libgcc_s.so.1` from the boot-module `/lib` namespace;
- `pthread_create`/`pthread_join`, a worker with its own `gettid` and TLS
  value, parent TLS value preserved, and a distinct main/worker TLS address.

Serial markers from `build/qemu-x86-wayland-only-glibc-runtime-libgcc.log`:

```text
glibc runtime probe: dlopen libm PASS
glibc runtime probe: dlsym sin PASS
glibc runtime probe: dlopen libdl PASS
glibc runtime probe: dlopen libpthread PASS
glibc runtime probe: dlopen librt PASS
glibc runtime probe: dlopen libresolv PASS
glibc runtime probe: dlopen libgcc_s PASS
glibc runtime probe: pthread+TLS PASS
glibc runtime probe: PASS
```

The run also completed the Wayland-only acceptance.

## Changes

- `scripts/build-linux-glibc-probe.ps1`: new `-Dynamic -RuntimeProbe` mode
  (`glibc-runtime-probe.elf`); package set now pins `libgcc-s1`
  14.2.0-4ubuntu2~24.04.1; runtime staging includes `libdl.so.2`,
  `libpthread.so.0`, `librt.so.1`, `libresolv.so.2` and `libgcc_s.so.1`; the
  runtime manifest records all hashes.
- `scripts/run-wayland-qemu.ps1`: `-GlibcRuntimeDirectory` stages the extra
  modules and the optional `lib:libgcc_s.so.1` path now resolves for the pinned
  runtime.
- `tests/linux_glibc_runtime_probe.c`: new probe; now also `dlopen`s
  `libresolv.so.2` and `libgcc_s.so.1`.
- `config/validation-gates.json`: `linux-glibc-runtime` now requires the
  `dlopen libresolv PASS` and `dlopen libgcc_s PASS` markers.
- No kernel or `module_vfs` source changes are needed for this slice.

## Commands

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-glibc-probe.ps1 `
  -OutputDirectory build/x86-glibc-runtime-probe -Dynamic -RuntimeProbe

powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64-kernel-isolated.ps1 `
  -OutputDirectory build/x86-glibc-runtime-kernel

powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 420 -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-glibc-runtime-kernel/kernel.elf `
  -LinuxSmokeImage build/x86-glibc-runtime-probe/glibc-runtime-probe.elf `
  -GlibcRuntimeDirectory build/x86-glibc-runtime-probe/runtime `
  -StageLabel glibc-runtime-libgcc
```

Evidence: `build/qemu-x86-wayland-only-glibc-runtime-libgcc.log`; probe
SHA-256 `8801D3A0C2156E705B3A3E3B8929849B677A4439B424CE50D82B95C78DBBB522`.
The runner exited 0 and reported `Wayland QEMU acceptance passed`.
An earlier signal-probe regression used the expanded runtime without libgcc_s;
its signal/pthread markers passed, but its full Wayland-harness completion was
not recorded.

## Remaining limits

- `libgcc_s.so.1` is now staged and matches the Wine-wow64 DSO pin, but Wine
  itself has not run under the OS. Its console closure still includes
  `libresolv.so.2` (staged) and `libgcc_s.so.1` (staged); Wine's
  X11/XCB/fontconfig/freetype closure is not staged.
- The `libgcc-s1` package URL is a Launchpad librarian artifact because the
  `14.2.0-4ubuntu2~24.04.1` version is no longer in the archive pool (which
  currently lists `~24.04.2`); the package is pinned by full SHA-256 and the
  extracted DSO hash matches Wine-wow64. `gcc-14-base` is a package metadata
  dependency only and is not staged.
- `module_vfs` remains flat: only exact `/lib/<soname>` names are available,
  with no subdirectories, symlink resolution, `$ORIGIN`/RPATH trees or
  `ld.so.cache`. The probe relies on glibc's default `/lib` search.
- `dlopen` covers only the staged
  libc/libm/libdl/libpthread/librt/libresolv/libgcc_s set; Wine's
  X11/XCB/fontconfig/freetype closure has not been staged or tested.
- `libdl.so.2`, `libpthread.so.0` and `librt.so.1` are compatibility shims in
  glibc 2.39; staging them does not add new functionality beyond libc.
- Wine, WoW64, 32-bit Windows and SteamSetup remain unsupported/untested.
