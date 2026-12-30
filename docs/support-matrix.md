# Support matrix

> Generated from [`config/support-matrix.json`](../config/support-matrix.json) by `scripts/check-support-matrix.py --render docs/support-matrix.md`. Do not edit by hand.

Updated: 2026-12-24

This matrix is the canonical index of demonstrated support claims. See [evidence-policy.md](evidence-policy.md) for the status definitions and [roadmap.md](roadmap.md) for the staged gates.

## Counts

| Kind | Entries |
| --- | ---: |
| Features | 4 |
| Applications | 2 |
| Compatibility | 10 |
| Drivers | 0 |
| Hardware | 0 |

| Status | Entries |
| --- | ---: |
| `implemented` | 6 |
| `qemu-verified` | 10 |

## Entries

### Features

#### `desktop-wayland-shell` — Wayland compositor and desktop shell

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `aarch64`
- Scope: AArch64 QEMU virt, 1024x768, PL011 keyboard and compositor-dispatched synthetic touch
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate desktop-aarch64`
- Evidence:
  - `docs/evidence/desktop-aarch64/20261224-203511.md`
  - `docs/evidence/desktop-aarch64/20261224-212442.md`
  - `build/aarch64-wayland-touchfix-serial-pass1.log`
  - `build/aarch64-wayland-touchfix-serial-pass2.log`
  - `build/aarch64-wayland-touchfix-pass1.log`
  - `build/aarch64-wayland-touchfix-pass2.log`
- Limitations:
  - AArch64 -AppLaunchOnly still fails at cross-client clipboard (ClipboardCrossClient=False); this entry covers the -RequireInput profile only.
  - The gate rebuilds current desktop ELFs but uses a prebuilt AArch64 base/kernel and locally staged mlibc/Wayland inputs; the full source/toolchain gate is still pending.
- Doc: [window-manager-compositor-design.md](window-manager-compositor-design.md)

#### `desktop-wayland-shell-x86_64` — Wayland compositor and desktop shell (x86-64 QEMU)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU Wayland-only profile over build/desktop-settings-base with current-source kernel and Linux smoke
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate desktop-x86_64`
- Evidence:
  - `docs/evidence/desktop-x86_64/20261224-210917.md`
- Limitations:
  - The gate builds current kernel, Linux smoke and Wayland ELFs but uses the untracked build/desktop-settings-base for remaining modules; full base reproducibility is pending.
  - This is a Wayland/Linux-smoke baseline, not the full app-launch, Win32, or core/QEMU gate.
  - The gate passes explicit current LinuxSmokeImage and requires current Linux markers because the older checked-in esp/linux-smoke.elf image is stale.
- Doc: [window-manager-compositor-design.md](window-manager-compositor-design.md)

#### `file-manager-properties` — File Manager read-only Properties panel

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU File Manager search/sort/properties profile; panel opened for a file in read-only /data/.fixtures
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate file-manager-properties`
- Evidence:
  - `docs/evidence/file-manager-properties/20261224-212230.md`
  - `docs/evidence/host-desktop/20261224-212433.md`
  - `docs/evidence/desktop-aarch64/20261224-212442.md`
- Limitations:
  - Read-only and single-selection only; recursive folder size, multi-item properties and editable attributes remain out of scope.
  - The Properties UI is runtime-tested on x86-64 QEMU. The AArch64 build and -RequireInput desktop gate pass as regression, but Properties itself is not separately exercised on AArch64.
  - The QMP gate uses the untracked build/desktop-settings-base for remaining base modules; the wrapper builds the current x86-64 kernel and desktop.
- Doc: [native-file-manager.md](native-file-manager.md)

#### `software-framebuffer` — Firmware framebuffer and software compositing

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - No native GPU acceleration; VirtIO-GPU and vendor GPU paths are separate limited or preflight paths.
  - This entry is not a physical display-hardware claim.
- Doc: [graphics.md](graphics.md)

### Applications

#### `file-manager` — File Manager

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU File Manager window-controls profile, including native window controls and shortcut markers
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 -FileManagerOnly -NativeWindowControlsTest`
- Evidence:
  - `build/qemu-x86-wayland-file-manager-controls-20261224-083302-577.log`
- Limitations:
  - Evidence is a single x86-64 QEMU run of the File Manager window-controls profile; there is no two-run current-source gate and no AArch64 File Manager runtime gate.
  - It does not establish every File Manager operation or arbitrary filesystem contents.
  - The default UI is the modern Android Files-style 960x620 shell. `--compact-file-manager-ui` and the test-only `test:file-manager-compact-ui` boot marker preserve the legacy compact layout for old coordinate QMP tests; ordinary launches use the modern default.
  - Host layout, filtering, hit-test and render coverage runs under the host-desktop gate. There is no QEMU runtime gate yet for the modern File Manager; `scripts/test-file-manager-modern-qemu.ps1 -StageOnly` only prepares the ESP.
- Doc: [native-file-manager.md](native-file-manager.md)

#### `system-settings` — System Settings

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Only selected controls are backed by real services; most of the 50 category pages are partial or marked unimplemented.
  - Default UI is the modern grouped two-pane Settings app; --compact-settings-ui and the test-only test:settings-compact-ui boot marker preserve the legacy layout for QEMU regression tests.
  - Host-side layout, search, page-command and hit-test coverage runs under the host-desktop gate; no QEMU runtime gate yet for the modern Settings UI.
- Doc: [system-settings.md](system-settings.md)

### Compatibility

#### `linux-glibc-dynamic` — Linux glibc dynamic probe (G3 ld.so baseline)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU dynamic PIE glibc 2.39 probe with PT_INTERP /lib64/ld-linux-x86-64.so.2 loaded as linux:smoke; ld.so maps libc.so.6 and libm.so.6 through the boot-module VFS; the existing Wayland acceptance must also pass.
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate linux-glibc-dynamic`
- Evidence:
  - `docs/evidence/linux-glibc-dynamic/20261224-225953.md`
- Limitations:
  - Single-threaded dynamic startup only; no threads, signals/user signal frames, futex/robust lists, epoll/eventfd/timerfd, sockets, dlopen, NSS/locale/gconv data, Wine, WoW64 or 32-bit Windows. SteamSetup remains unsupported.
  - The flat boot-module VFS also mounts at /lib64 and stages only ld-linux-x86-64.so.2, libc.so.6 and libm.so.6 with distinct module tags; no /lib/x86_64-linux-gnu tree, ld.so.cache or complete glibc runtime package yet.
  - The probe reaches glibc main, uses malloc/snprintf/sin and enumerates loaded objects; it is not a Linux application support list.
  - The recorded gate run was dirty because concurrent agents' uncommitted work was present; the /lib64 module_vfs change was also isolated in a clean detached worktree at 7e449f40 and the dynamic QEMU probe passed twice there.
  - The gate uses build/desktop-settings-base for remaining modules; AArch64 has no equivalent dynamic glibc gate.
- Doc: [third-party-integration.md](third-party-integration.md)

#### `linux-glibc-fork` — Linux fork/exec/wait process slice (G3)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU dynamic glibc 2.39 PIE fork/exec/wait probe: fork-style clone with a separate address space, wait4 exit status, execve of the static Linux fixture and child getppid; the existing Wayland acceptance must also pass.
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate linux-glibc-fork`
- Evidence:
  - `docs/evidence/linux-glibc-fork/20261224-233815.md`
- Limitations:
  - First process slice only: no vfork/posix_spawn/clone3, no SIGCHLD delivery on child exit, waitid still returns ECHILD, and no pidfd, process-group waits, stopped/continued states or core dumps. Wine, WoW64 and SteamSetup remain unsupported.
  - The recorded fork gate run was dirty because other agents' uncommitted work was present in the shared tree; the slice's own shared-tree run and marker output are recorded in the target document.
  - 32-bit Linux personality fork, huge-page mappings and display-mapped Linux processes are rejected/unsupported; file-descriptor inheritance is retained but not exercised by the stdio-only probe.
  - The probe verifies fork/exec/exit/wait behavior only; it is not a complete POSIX process or signal support claim.
- Doc: [glibc-fork-exec.md](targets/glibc-fork-exec.md)

#### `linux-glibc-runtime` — Linux glibc runtime closure (dlopen/pthread/TLS)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU dynamic glibc 2.39 runtime-closure probe with boot-module libdl.so.2, libpthread.so.0, librt.so.1, libresolv.so.2 and libgcc_s.so.1: dlopen/dlsym libm and staged DSOs, pthread create/join with per-thread TLS; the existing Wayland acceptance must also pass.
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate linux-glibc-runtime`
- Evidence:
  - `docs/evidence/linux-glibc-runtime/20261225-030542.md`
- Limitations:
  - libgcc_s.so.1 is now pinned from libgcc-s1 14.2.0-4ubuntu2~24.04.1 (DSO SHA-256 D93224D2...FB7CB, matching Wine-wow64's staged copy) and included in the runtime probe. Wine's X11/XCB/fontconfig/freetype closure is not staged; Wine, WoW64 and SteamSetup remain unsupported.
  - module_vfs remains flat: only exact /lib/<soname> names are available, with no subdirectories, symlink resolution, $ORIGIN/RPATH trees or ld.so.cache; glibc relies on its default /lib search.
  - libdl.so.2, libpthread.so.0, librt.so.1 and libgcc_s.so.1 cover only the staged libc/libm and Wine NEEDED libraries; the probe does not run Wine.
  - The recorded gate run was dirty because other agents' uncommitted work was present; the gate was refreshed after marker fixes and libgcc_s pinning and passed twice.
- Doc: [glibc-runtime-closure.md](targets/glibc-runtime-closure.md)

#### `linux-glibc-signal` — Linux x86-64 user signal frames (G3)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU dynamic glibc 2.39 PIE signal probe: rt_sigaction/signalfd, siginfo/ucontext/mask, altstack, rt_sigreturn, fatal default delivery, SIGCHLD, cross-process and tgkill cross-thread delivery; the corrected signalfd smoke and existing Wayland acceptance must also pass.
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate linux-glibc-signal`
- Evidence:
  - `docs/evidence/linux-glibc-signal/20261225-004241.md`
- Limitations:
  - At the recorded 2026-12-25 gate this was the first x86-64 signal slice: SA_RESTART is stored but blocking syscalls are not interrupted/restarted; EINTR wiring, asynchronous delivery to user-spinning threads, signal stop/continue job control, rt_sigpending/pause/sigsuspend and compat32 signal frames remain missing. Current source also adds x86-64 real-time signal delivery 32-64 (SIGCANCEL/SIGSETXID included), full 64-bit rt_sigreturn mask and RT signalfd; host validation passes. The first guest probe run passed pthread_cancel, RT handler/mask, ordering and RT sigwait, but exposed a signalfd fd-argument ABI bug; the 5110 kernel now interprets signalfd4's 32-bit fd as int32. The second guest run passed RT signalfd but exposed a byte-count/record-limit bug in multi-record signalfd reads; the separate signalfdread kernel fixes it and the probe rerun is pending. Multi-instance RT queueing, AArch64 signal frames/rt_sigtimedwait and Wine/WoW64/SteamSetup remain unsupported.
  - Cross-process signaling permissions are limited to the same TGID or direct parent/child; there is no UID/session model, process-group broadcast, core dump or full SIGCHLD wait-status semantics.
  - The recorded gate run was dirty because other agents' uncommitted work was present in the shared tree; the signal slice's own signal/fork/spawn regression runs are described in docs/linux-signals.md.
  - The combined spawn and signal commit also includes posix_spawn/vfork work; this entry claims only x86-64 user signal frames.
- Doc: [linux-signals.md](linux-signals.md)

#### `linux-glibc-spawn` — Linux posix_spawn/vfork process creation (G3)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU dynamic glibc 2.39 PIE posix_spawn (clone3) and vfork (SYS_vfork) probes: each execs the static Linux fixture and waits; the existing Wayland acceptance must also pass.
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate linux-glibc-spawn`
- Evidence:
  - `docs/evidence/linux-glibc-spawn/20261225-004241.md`
- Limitations:
  - Process-creation slice only: covers successful posix_spawn/vfork exec and wait. posix_spawn file actions/attributes and exec-failure return, waitid, process groups, stop/continue, CLONE_PIDFD/CGROUP/namespaces and 32-bit Linux process creation remain missing. Wine, WoW64 and SteamSetup remain unsupported.
  - vfork shares the parent PML4 through a bounded 64-entry table; mmap/brk metadata is copied, VM changes before exec are not reflected in the parent, and huge-page/display-mapped forks are rejected.
  - The recorded gate run was dirty because other agents' uncommitted work was present in the shared tree; the slice's source changes and own verification runs are in the target document.
  - The combined spawn and x86-64 signal-frame commit also includes separate signal-frame work; this entry claims only posix_spawn/vfork process creation.
- Doc: [glibc-clone3-vfork.md](targets/glibc-clone3-vfork.md)

#### `linux-glibc-static` — Linux glibc static probe (G3 baseline)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU static ET_EXEC glibc 2.39 probe loaded as linux:smoke in the Wayland-only profile; Wayland acceptance must also pass.
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate linux-glibc-static`
- Evidence:
  - `docs/evidence/linux-glibc-static/20261224-222034.md`
- Limitations:
  - Static ET_EXEC only; no dynamic glibc ld.so/shared libraries, threads, signals, futex/epoll, Wine, WoW64 or 32-bit Windows. SteamSetup remains unsupported.
  - The probe reaches glibc main and exercises malloc/snprintf/strlen/write; it is not a Linux application support list.
  - The AArch64 mprotect change is built and an AArch64 -RequireInput QEMU run with the rebuilt kernel passed; this gate is x86-64 only and no AArch64 glibc runtime gate exists yet.
  - The probe build downloads pinned Ubuntu glibc/libgcc/linux-libc-dev packages and the QEMU profile uses build/desktop-settings-base for remaining modules.
- Doc: [third-party-integration.md](third-party-integration.md)

#### `linux-ko-runtime` — Linux .ko isolated DBT runtime (single-module profiles)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Multi-module groups remain disabled; there is no general .ko support claim.
  - Only specifically profiled modules and fixtures are covered; current AArch64 fixtures are reduced and build staging is local.
- Doc: [linux-ko-module-groups.md](linux-ko-module-groups.md)

#### `linux-userland` — Linux ELF userland ABI (subset)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Not a Linux application support list; pinned static and dynamic glibc probes now run on x86-64 QEMU, but there is no complete glibc runtime filesystem, XWayland/D-Bus Tier 1 baseline, Wine, WoW64 or 32-bit Windows.
  - Only the syscalls and behaviors recorded in current status and feature tests are covered; many POSIX paths remain incomplete.
- Doc: [third-party-integration.md](third-party-integration.md)

#### `windows-exe-dll` — Windows PE/Win32/UCRT compatibility (restricted)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64`
- Limitations:
  - Only a restricted PE/Win32/UCRT subset is implemented; there is no Wine/Proton integration and no general .exe/DLL support claim.
  - AArch64 Windows userland is not implemented.
- Doc: [windows-compatibility-stack.md](windows-compatibility-stack.md)

#### `windows-sys-isolated` — Windows .sys isolated DBT runtime (restricted)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Only selected drivers and profiles are covered (Null, volume, StorAHCI and partial StorNVMe); there is no arbitrary .sys support claim.
  - General PnP/power, IRP/MDL/direct and asynchronous/cancel I/O, generic device control, network/WDF/NDIS drivers and namespace behavior remain unsupported.
  - AArch64 driver I/O is not at x86-64 feature parity.
- Doc: [windows-driver-reimpl-integration.md](windows-driver-reimpl-integration.md)
