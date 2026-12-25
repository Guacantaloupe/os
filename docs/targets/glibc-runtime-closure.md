# G3 milestone: glibc runtime closure for Wine (dlopen + pthread/TLS)

> Status: **verified in x86-64 QEMU** (2026-12-24) for a dynamic glibc 2.39
> probe that dlopens the additional glibc DSOs and exercises pthread/TLS.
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

They are staged alongside the existing loader/libc/libm runtime as distinct
boot-module tags:

```text
libdl.so.2       -> lib:libdl.so.2
libpthread.so.0  -> lib:libpthread.so.0
librt.so.1       -> lib:librt.so.1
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
- `dlopen`/`dlclose` of `libdl.so.2`, `libpthread.so.0` and `librt.so.1`
  from the boot-module `/lib` namespace;
- `pthread_create`/`pthread_join`, a worker with its own `gettid` and TLS
  value, parent TLS value preserved, and a distinct main/worker TLS address.

Serial markers from `build/qemu-x86-wayland-only-glibc-runtime.log`:

```text
glibc runtime probe: dlopen libm PASS
glibc runtime probe: dlsym sin PASS
glibc runtime probe: dlopen libdl PASS
glibc runtime probe: dlopen libpthread PASS
glibc runtime probe: dlopen librt PASS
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
  -StageLabel glibc-runtime
```

Evidence: `build/qemu-x86-wayland-only-glibc-runtime.log`; probe SHA-256
`0889D3818D0D8A708C8331CB83C81AFB4A65CD88D90024DCDE444185507AC312`.
An existing-gate regression re-ran the signal probe
(`build/qemu-x86-wayland-only-glibc-signal-regression.log`) with the expanded
runtime directory; all signal/pthread markers passed and Wayland acceptance
completed.

## Remaining limits

- `libgcc_s.so.1` cannot be staged from the pinned packages; a pinned
  `libgcc-s1` runtime package (and its hash) is still required if Wine's ELF
  closure needs it. C++/unwind-dependent Wine Unix libraries are therefore not
  yet covered by the staged runtime.
- `module_vfs` remains flat: only exact `/lib/<soname>` names are available,
  with no subdirectories, symlink resolution, `$ORIGIN`/RPATH trees or
  `ld.so.cache`. The probe relies on glibc's default `/lib` search.
- `dlopen` covers only the staged libc/libm/libdl/libpthread/librt set; Wine's
  X11/XCB/fontconfig/freetype closure has not been staged or tested.
- `libdl.so.2`, `libpthread.so.0` and `librt.so.1` are compatibility shims in
  glibc 2.39; staging them does not add new functionality beyond libc.
- Wine, WoW64, 32-bit Windows and SteamSetup remain unsupported/untested.
