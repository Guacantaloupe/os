# G3 milestone: dynamic glibc runtime probe (PIE + ld.so + shared libraries)

> Status: **verified in x86-64 QEMU** on 2026-12-24. This advances G3 only. It is
> not a Wine, WoW64, 32-bit Windows or SteamSetup claim; see
> [steam-setup.md](steam-setup.md) for the still-blocked target.

## Result

A pinned glibc `2.39-0ubuntu8.14` **dynamic** probe now runs under the OS Linux
ABI:

- ELF: x86-64 PIE (`ET_DYN`), `PT_INTERP = /lib64/ld-linux-x86-64.so.2`,
  `DT_NEEDED = libc.so.6, libm.so.6`.
- The kernel loads the interpreter through the boot-module VFS, maps it at
  `0x60000000` and reports `AT_BASE = 0x60000000`.
- glibc `ld.so` relocates itself and maps both shared libraries through the
  Linux `mmap`/`openat` syscall path. The probe then reaches `main`, allocates
  with `malloc`, formats with `snprintf`, evaluates `sin(0.5)` through
  `libm.so.6`, and enumerates the loaded objects.
- The same boot still runs the existing mlibc dynamic Linux app and completes
  the Wayland acceptance, so the mlibc runtime is not displaced.

Serial markers from `build/qemu-x86-wayland-only-glibc-dynamic-clean.log`:

```text
mlibc dynamic Linux main entered
glibc x86-64 dynamic Linux runtime probe: main PASS
glibc x86-64 dynamic Linux runtime probe: main PASS
glibc dynamic probe: AT_BASE=0x60000000 sin=0.479426
glibc dynamic probe loaded: base=0x40000000 <main>
glibc dynamic probe loaded: base=0x100000000 /lib/libm.so.6
glibc dynamic probe loaded: base=0x1000ec000 /lib/libc.so.6
glibc dynamic probe loaded: base=0x60000000 /lib64/ld-linux-x86-64.so.2
Wayland QEMU acceptance passed
```

## What changed

- `kernel/src/storage/module_vfs.c`: `module_vfs_mount()` now mounts the same
  immutable boot-module backend at `/lib` **and** `/lib64`. This exposes the
  standard glibc interpreter path without rewriting `PT_INTERP` in real
  binaries. The module namespace is still flat (`lib:<filename>` tags).
- `scripts/build-linux-glibc-probe.ps1`: added `-Dynamic`. It links the probe
  as PIE against the pinned sysroot (using `-static-libgcc` because the pinned
  package set has no `libgcc_s.so.1`), validates `PT_INTERP`, `ET_DYN` and the
  needed sonames, and emits `runtime/glibc-ld-linux-x86-64.so.2`,
  `runtime/glibc-libc.so.6`, `runtime/glibc-libm.so.6` plus a hash manifest.
  The static build path and output names are unchanged.
- `scripts/run-wayland-qemu.ps1`: added `-GlibcRuntimeDirectory`. When given, it
  stages the glibc runtime files as boot modules with distinct tags
  `lib:ld-linux-x86-64.so.2`, `lib:libc.so.6`, `lib:libm.so.6`. These coexist
  with the mlibc tags `lib:ld.so`, `lib:libc.so`, `lib:libm.so` already used by
  the Wayland profile.
- `tests/linux_glibc_dynamic_probe.c`: new probe. Output is printed to stdout
  and stderr; `dl_iterate_phdr` reports the loaded objects.

The mlibc/glibc separation is therefore by **module name**, not yet by a
directory tree: glibc needs `libc.so.6`/`ld-linux-x86-64.so.2` and mlibc needs
`libc.so`/`ld.so`, so both runtimes can be present at once. A real
`/lib/x86_64-linux-gnu` tree is still outstanding (see blockers).

## Exact commands used

```powershell
# Build the dynamic probe and the boot-module runtime tree.
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-glibc-probe.ps1 `
  -OutputDirectory build/x86-glibc-dynamic-probe -Dynamic

# Build a kernel carrying the /lib64 module alias.
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64-kernel-isolated.ps1 `
  -OutputDirectory build/x86-glibc-dynamic-kernel

# Run the Wayland-only profile with the dynamic probe as linux:smoke.
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 300 -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-glibc-dynamic-kernel/kernel.elf `
  -LinuxSmokeImage build/x86-glibc-dynamic-probe/glibc-dynamic-probe.elf `
  -GlibcRuntimeDirectory build/x86-glibc-dynamic-probe/runtime `
  -StageLabel glibc-dynamic
```

The probe manifest records:

- `glibc-dynamic-probe.elf` SHA-256:
  `F0C99F52F65D3202FC17467362E23BDB29F2DD7ECE9F7CD6480BBC0BAC182252`
- `glibc-ld-linux-x86-64.so.2` SHA-256:
  `F71B2E91EEB83B69F3AB1B68CB85E1092FCF7C722782F26C4621E6B4D1E0C978`
- `glibc-libc.so.6` SHA-256:
  `18840A43BDEAF17CA5FF5D8F05C1FAF72EBA59697D0F272594FD35AA6D3A8E8A`
- `glibc-libm.so.6` SHA-256:
  `9741A2484FF6349E54C4AD74EAE707C59F8E3E8B1CC690154B0100BB04DC0BF4`

## Runs

- Before the clean check, two QEMU invocations with the kernel built from the
  working tree (`build/x86-glibc-dynamic-kernel/kernel.elf`) passed, including
  the full Wayland acceptance. Both used `-StageLabel glibc-dynamic`, so the
  surviving log is `build/qemu-x86-wayland-only-glibc-dynamic.log`. A static
  glibc probe run with that kernel also passed
  (`build/qemu-x86-wayland-only-glibc-static-regression.log`), and the mlibc
  app passed in the same logs.
- A temporary detached worktree at HEAD `7e449f40` with **only** the
  `module_vfs.c` change built
  `build/x86-glibc-clean-tree/build/x86-glibc-clean-kernel/kernel.elf`
  (SHA-256 `21070AB9A396759B94B28A68D4D001CA2F6C76AD743359EA0C35CE1032A82557`).
  Two runs with that kernel and the dynamic probe passed with Wayland
  acceptance (`build/qemu-x86-wayland-only-glibc-dynamic-clean.log`,
  `build/qemu-x86-wayland-only-glibc-dynamic-clean2.log`). The temporary
  worktree was removed after the runs; it relied on the workspace's prebuilt
  `build/x86_64` kernel libraries.

Note: the working-tree kernel build included other agents' uncommitted kernel
changes (GDT/IDT/context/syscall and PE changes). The clean-worktree run is the
attribution baseline for this milestone.

## Gate entry

The lead registered `linux-glibc-dynamic` in `config/validation-gates.json`;
the registered command uses `build/x86-glibc-dynamic-gate-kernel` for the
kernel output to avoid sharing the static gate's directory. The proposal that
was integrated is:

```json
{
  "id": "linux-glibc-dynamic",
  "phase": "G3",
  "architectures": ["x86_64"],
  "runs": 2,
  "description": "Build the pinned glibc 2.39 dynamic PIE probe, its boot-module runtime tree, the kernel and x86-64 Wayland; run the Wayland-only profile twice. Markers prove PT_INTERP/ld.so, libc.so.6 and libm.so.6 loading plus existing Wayland acceptance.",
  "setup": [
    {
      "name": "build-x86-kernel",
      "command": ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "scripts/build-x86_64-kernel-isolated.ps1", "-OutputDirectory", "build/x86-glibc-gate-kernel"]
    },
    {
      "name": "build-glibc-dynamic-probe",
      "command": ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "scripts/build-linux-glibc-probe.ps1", "-OutputDirectory", "build/x86-glibc-dynamic-probe", "-Dynamic"]
    },
    {
      "name": "build-x86-wayland",
      "command": ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "scripts/build-wayland-framebuffer-demo.ps1", "-Architecture", "x86_64"]
    }
  ],
  "steps": [
    {
      "name": "glibc-dynamic-and-wayland-qemu",
      "command": ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "scripts/run-wayland-qemu.ps1", "-WaylandOnly", "-WaitSeconds", "420", "-BaseEsp", "build/desktop-settings-base", "-KernelImage", "build/x86-glibc-gate-kernel/kernel.elf", "-LinuxSmokeImage", "build/x86-glibc-dynamic-probe/glibc-dynamic-probe.elf", "-GlibcRuntimeDirectory", "build/x86-glibc-dynamic-probe/runtime", "-StageLabel", "glibc-dynamic"],
      "requiredMarkers": [
        "glibc x86-64 dynamic Linux runtime probe: main PASS",
        "glibc dynamic probe loaded: base=0x[0-9a-f]+ /lib/libc\\.so\\.6",
        "glibc dynamic probe loaded: base=0x[0-9a-f]+ /lib/libm\\.so\\.6",
        "glibc dynamic probe loaded: base=0x60000000 /lib64/ld-linux-x86-64\\.so\\.2",
        "glibc dynamic probe: AT_BASE=0x60000000 sin=0\\.479426",
        "Wayland QEMU acceptance passed"
      ]
    }
  ]
}
```

## Remaining blockers (not solved here)

- `module_vfs` is flat and read-only: no subdirectories, symlinks, `$ORIGIN`
  handling, `ld.so.cache`, or arbitrary SONAME trees. Real glibc packages expect
  `/lib/x86_64-linux-gnu`, `/etc/ld.so.cache`, locale data and more; these must
  come from a real read-only runtime filesystem (for example the planned
  `/system/linux/<baseline>`) or an extended module VFS.
- Only `libc.so.6`, `libm.so.6` and `ld-linux-x86-64.so.2` are staged. Common
  real dependencies (`libgcc_s.so.1`, `libstdc++.so.6`, NSS modules, locale
  gconv modules) are not present. `-static-libgcc` was used for the probe.
- The probe covers single-threaded startup only. Still missing: threads,
  signals, futex/robust lists, epoll/eventfd/timerfd, sockets, `dlopen`, and
  the rest of the G3 Linux syscall surface.
- Wine, 32-bit Windows/WoW64 and SteamSetup are not started. The i386 NSIS
  installer still requires the G5 32-bit Windows/WoW64 sub-gate after G3.
- `docs/targets/steam-setup.md` now records the dynamic glibc milestone while
  keeping S0/S2 blocked; this milestone does not meet S0.
