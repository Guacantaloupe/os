# G3 milestone: glibc runtime closure for Wine (dlopen + pthread/TLS)

> Status: **verified in x86-64 QEMU** (2026-12-24) for a dynamic glibc 2.39
> probe that dlopens the additional glibc DSOs and exercises pthread/TLS.
> The registered `linux-glibc-runtime` G3 gate passed twice at commit `776a8a1c`
> (`dirty: True` because other agents' uncommitted work was present); evidence:
> [linux-glibc-runtime summary](../evidence/linux-glibc-runtime/20261225-025156.md).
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

They are staged alongside the existing loader/libc/libm runtime as distinct
boot-module tags:

```text
libdl.so.2       -> lib:libdl.so.2
libpthread.so.0  -> lib:libpthread.so.0
librt.so.1       -> lib:librt.so.1
libresolv.so.2   -> lib:libresolv.so.2
```

These names do not collide with the mlibc modules (`libdl.so`,
`libpthread.so`, `librt.so`); no `module_vfs` change was required. In glibc
2.39 the pthread/dl/rt entry points are implemented by libc; these DSOs are
compatibility shims and still require the `/lib/<soname>` namespace for
`dlopen`.

**libgcc_s.so.1 is not provided by the pinned package set.** The pinned
`libgcc-13-dev` package contains only the linker script
`usr/lib/gcc/x86_64-linux-gnu/13/libgcc_s.so` whose body names
`libgcc_s.so.1`, plus static `libgcc.a`/`libgcc_eh.a`; there is no
`libgcc_s.so.1` anywhere in the cache or workspace. The runtime staging code
will include `glibc-libgcc_s.so.1` and `lib:libgcc_s.so.1` if a future pinned
`libgcc-s1` package supplies it, but the current image records it as not
staged.

## Probe

`tests/linux_glibc_runtime_probe.c` is linked without `-lm` so the libm
mapping is a real `dlopen` result; it verifies:

- `dlopen("libm.so.6", RTLD_NOW|RTLD_LOCAL)` and `dlsym("sin")`, calling the
  resolved function on 0.5, then `dlclose`;
- `dlopen`/`dlclose` of `libdl.so.2`, `libpthread.so.0`, `librt.so.1` and
  `libresolv.so.2` from the boot-module `/lib` namespace;
- `pthread_create`/`pthread_join`, a worker with its own `gettid` and TLS
  value, parent TLS value preserved, and a distinct main/worker TLS address.

Serial markers from `build/qemu-x86-wayland-only-glibc-runtime-final.log`:

```text
glibc runtime probe: dlopen libm PASS
glibc runtime probe: dlsym sin PASS
glibc runtime probe: dlopen libdl PASS
glibc runtime probe: dlopen libpthread PASS
glibc runtime probe: dlopen librt PASS
glibc runtime probe: dlopen libresolv PASS
glibc runtime probe: pthread+TLS PASS
glibc runtime probe: PASS
```

The run also completed the Wayland-only acceptance.

## Changes

- `scripts/build-linux-glibc-probe.ps1`: new `-Dynamic -RuntimeProbe` mode
  (`glibc-runtime-probe.elf`); runtime staging now includes `libdl.so.2`,
  `libpthread.so.0`, `librt.so.1`, plus optional `libgcc_s.so.1` if present in
  the sysroot; the runtime manifest records hashes (and the missing libgcc
  runtime).
- `scripts/run-wayland-qemu.ps1`: `-GlibcRuntimeDirectory` stages the three
  new modules and optionally `lib:libgcc_s.so.1`.
- `tests/linux_glibc_runtime_probe.c`: new probe.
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
  -StageLabel glibc-runtime-final
```

Evidence: `build/qemu-x86-wayland-only-glibc-runtime-final.log`; probe
SHA-256 `FB0493CC1C2F33C8F69073169E44C5F53B9E0EAC05FC95E3116FEDA3F145DE32`.
An existing-gate regression rebuilt the signal probe with the expanded runtime
directory and its signal/pthread markers passed
(`build/qemu-x86-wayland-only-glibc-signal-regression.log`); the full Wayland
acceptance for that signal regression was not completed before the session
window ended (the probe itself reached `glibc signal probe: PASS`).

## Remaining limits

- **`libgcc_s.so.1` is still missing and Wine's `ntdll.so` names it as
  `NEEDED`** (`build/wine-wow64/logs/console-only/elf-needed.txt`). The pinned
  packages contain only the `libgcc-13-dev` linker script that references it.
  A pinned `libgcc-s1` (and its `gcc-14-base` dependency if applicable) is
  required; the staging scripts already accept `glibc-libgcc_s.so.1` when
  present. Wine's console profile is therefore still blocked on this DSO even
  with the new libraries staged.
- `module_vfs` remains flat: only exact `/lib/<soname>` names are available,
  with no subdirectories, symlink resolution, `$ORIGIN`/RPATH trees or
  `ld.so.cache`. The probe relies on glibc's default `/lib` search.
- `dlopen` covers only the staged libc/libm/libdl/libpthread/librt set; Wine's
  X11/XCB/fontconfig/freetype closure has not been staged or tested.
- `libdl.so.2`, `libpthread.so.0` and `librt.so.1` are compatibility shims in
  glibc 2.39; staging them does not add new functionality beyond libc.
- Wine, WoW64, 32-bit Windows and SteamSetup remain unsupported/untested.
