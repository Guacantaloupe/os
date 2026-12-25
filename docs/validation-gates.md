# Validation gates

`scripts/verify-gates.ps1` runs the gates declared in `config/validation-gates.json` (described by `config/validation-gates.schema.json`). It wraps existing build/test scripts; it does not replace their internal checks.

## Running

```powershell
# show configured gates
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -List

# inspect commands without executing them
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate host-desktop -DryRun

# run one gate
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate support-matrix

# continue after a failed gate to collect other gate summaries
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate all -ContinueOnFailure
```

The runner exits non-zero if any selected gate fails. By default it stops after the first failure. `-Gate` accepts one gate ID, a comma-separated list, or `all`.

## Configuration schema

Each gate has:

- `id`: stable gate ID.
- `phase`: roadmap gate (currently `G0`).
- `description`: what the gate proves.
- `architectures`: informational list (`host`, `x86_64`, `aarch64`).
- `runs` (optional, default 1): number of times the `steps` list is repeated. Use `runs: 2` for critical desktop gates.
- `setup` (optional): steps run once before the repeated `steps`, normally builds/staging.
- `steps`: steps repeated `runs` times.

Each step has:

- `name`: display name and log-file component.
- `command`: non-empty string array, e.g. `["powershell", "-NoProfile", "-File", "scripts/test-desktop-launcher-host.ps1"]`.
- `workingDirectory` (optional): relative to the repository root; default is the root.
- `requiredMarkers` (optional): regular expressions that must each appear in the step's captured output. Existing scripts normally return non-zero on failure, so markers are an additional guard for scripts that may print failure text while still returning zero.

Every command's combined stdout/stderr is written to a per-step log. A gate fails if a command returns non-zero or a required marker is missing. Setup failure prevents the gate's test runs.

## Output

For a gate `host-desktop` started at `2026-12-24T20:00:00Z`:

```text
build/validation/host-desktop/20261224-200000/
  summary.json
  summary.md
  01-run1-launcher.log
  ...
```

The summary records commit, dirty state, host, timestamps, every step/run command, exit code, missing markers and log paths. `summary.md` also lists the command line for each step; raw logs remain local and are not committed.

## Initial gates

- `support-matrix`: runs `scripts/check-support-matrix.py`; protects the matrix schema and evidence fields.
- `host-desktop`: runs the current desktop host test set. It requires `gcc` on `PATH` and the existing test sources; it does not run QEMU.
- `aarch64-bootstrap`: runs the pinned `scripts/bootstrap-aarch64.ps1` toolchain/runtime build from a clean checkout and then `scripts/bootstrap-aarch64-verify.ps1`, without QEMU or the prebuilt desktop base/kernel. The verifier checks the cached Ubuntu/GitHub pins, extracted package roots, the materialized mlibc source and C++23 patch, local versus MSYS clang-resource references, and the hash/ELF headers of every expected artifact. This is the focused clean-checkout toolchain gate.
- `desktop-aarch64`: in `setup`, runs the pinned `aarch64-bootstrap` steps, copies the prebuilt `build/aarch64-desktop-current-base` template to `build/aarch64-desktop-bootstrap-base` while replacing its mlibc runtime with the newly bootstrapped `libc.so`/`ld.so` family, rebuilds the AArch64 Wayland desktop, then runs the current `-RequireInput` QEMU profile twice (`runs: 2`). The QEMU profile still uses the host-staged desktop base template and the prebuilt `build/aarch64-kernel-fatfs-fstat/kernel.elf`; those two images are not produced by the bootstrap and remain the remaining untracked inputs.
- `desktop-x86_64`: builds the current-source x86-64 kernel and Linux smoke in `setup`, rebuilds the x86-64 Wayland ELFs, then runs `-WaylandOnly` twice (`runs: 2`) over `build/desktop-settings-base` with explicit current kernel/Linux-smoke overrides. Required Linux markers plus the Wayland acceptance line prevent the older checked-in Linux smoke image from passing. The Win32-compatible desktop base is still an untracked staging input; the full source/toolchain build gate is pending.
- `file-manager-properties`: a G1 feature gate. The existing `test-desktop-window-controls-qemu.ps1 -FileManagerSearch -BaseEsp build/desktop-settings-base` wrapper builds the current x86-64 kernel and desktop, seeds a data disk with fixtures, and opens/closes the read-only properties panel for a file outside writable home; it runs twice and requires the properties markers plus the wrapper's success line.
- `task-manager-metrics`: a G1 feature gate. `setup` builds the current x86-64 kernel and Wayland desktop; `scripts/test-task-manager-metrics-qemu.ps1` stages a desktop boot, runs the kernel process-metrics self-test, then launches Task Manager, Settings and Input Method over QMP. The boot self-test verifies single-thread CPU, a two-thread Linux clone's per-thread/group CPU sums, thread count and exact mapped page counts; it must not panic (early-boot serial capture can drop its marker lines under host load, so those markers are logged when present but are not required). Required markers prove real Task Manager rows (`flags=7`) for Task Manager/Input Method/Settings, self and system-service termination protection, Settings force-quit and the wrapper success line; it runs twice.
- `linux-glibc-static`: a G3 gate. `setup` builds the current x86-64 kernel, the pinned static glibc 2.39 probe (`scripts/build-linux-glibc-probe.ps1`), and the current x86-64 Wayland desktop. The `-WaylandOnly` profile then runs twice with the probe as `-LinuxSmokeImage`. Required markers prove the static ET_EXEC glibc probe reaches `main` under the OS Linux ABI and that the existing Wayland acceptance still passes. The probe build downloads and hash-verifies Ubuntu noble packages (`libc6`/`libc6-dev` 2.39-0ubuntu8.14, `libgcc-13-dev` 13.2.0-23ubuntu4, `linux-libc-dev` 6.8.0-31.31) into `build/glibc-probe-cache`; it is still a static probe and does not yet establish dynamic glibc, Wine, or 32-bit Windows.

- `linux-glibc-dynamic`: a G3 gate. `setup` builds the current x86-64 kernel, the pinned glibc 2.39 dynamic PIE probe and its boot-module runtime tree (`scripts/build-linux-glibc-probe.ps1 -Dynamic`), and current x86-64 Wayland. The `-WaylandOnly` profile then runs twice with the probe as `-LinuxSmokeImage` and the runtime tree as `-GlibcRuntimeDirectory`. Required markers prove the kernel resolves `/lib64/ld-linux-x86-64.so.2`, glibc `ld.so` maps `libc.so.6` and `libm.so.6`, the probe reaches `main`, and the existing Wayland acceptance still passes. This covers single-threaded dynamic startup only; threads, signals, futex/epoll, Wine, WoW64 and SteamSetup remain unverified.

- `linux-glibc-fork`: a G3 gate. `setup` builds the current x86-64 kernel, the pinned glibc 2.39 dynamic fork/exec/wait probe (`scripts/build-linux-glibc-probe.ps1 -Dynamic -ForkProbe`) and current x86-64 Wayland. The `-WaylandOnly` profile runs twice with the probe as `-LinuxSmokeImage` and its runtime tree as `-GlibcRuntimeDirectory`. Required markers prove fork into a separate address space, wait exit status 42, execve of the static Linux fixture, child getppid and existing Wayland acceptance. This is a first process slice only; vfork/posix_spawn/clone3, SIGCHLD delivery, user signal frames, Wine, WoW64 and SteamSetup remain unverified.

- `linux-glibc-spawn`: a G3 gate. `setup` builds the current x86-64 kernel, the pinned glibc 2.39 dynamic posix_spawn/vfork probe (`scripts/build-linux-glibc-probe.ps1 -Dynamic -SpawnProbe`) and current x86-64 Wayland. The `-WaylandOnly` profile runs twice with the probe as `-LinuxSmokeImage` and its runtime tree as `-GlibcRuntimeDirectory`. Required markers prove glibc `posix_spawn` (clone3) and `vfork` (SYS_vfork) each exec the static Linux fixture and wait, plus existing Wayland acceptance. It does not cover user signals, compat32 signal frames or SteamSetup.
- `linux-glibc-signal`: a G3 gate. `setup` builds the current x86-64 kernel, the pinned glibc 2.39 dynamic signal-frame probe (`scripts/build-linux-glibc-probe.ps1 -Dynamic -SignalProbe`) and current x86-64 Wayland. The `-WaylandOnly` profile runs twice with the probe as `-LinuxSmokeImage` and its runtime tree as `-GlibcRuntimeDirectory`. Required markers prove `rt_sigaction`/signalfd, siginfo/ucontext/mask, altstack, `rt_sigreturn`, fatal default delivery, SIGCHLD, cross-process signals and `tgkill` cross-thread delivery, along with the corrected signalfd smoke and Wayland acceptance. SA_RESTART/EINTR, compat32 signal frames and SteamSetup remain unverified.

- `linux-glibc-runtime`: a G3 gate. `setup` builds the current x86-64 kernel, the pinned glibc 2.39 dynamic runtime-closure probe (`scripts/build-linux-glibc-probe.ps1 -Dynamic -RuntimeProbe`) and current x86-64 Wayland; `-GlibcRuntimeDirectory` stages `libdl.so.2`, `libpthread.so.0`, `librt.so.1`, `libresolv.so.2` and `libgcc_s.so.1` (from the newly pinned `libgcc-s1` package) as distinct boot modules. The `-WaylandOnly` profile runs twice with the probe as `-LinuxSmokeImage`. Required markers prove `dlopen`/`dlsym` for libm and the staged glibc DSOs, pthread create/join with per-thread TLS and existing Wayland acceptance. Wine, X11/font closure, WoW64 and SteamSetup remain unverified.
- `linux-static-pie-layout`: a G3 gate. `setup` builds the current x86-64 kernel, a freestanding static PIE layout probe (`scripts/build-linux-static-pie-layout-probe.ps1`) and current x86-64 Wayland. The `-WaylandOnly` profile runs twice with the probe as `-LinuxSmokeImage`. Required markers prove the OS maps a static PIE (`ET_DYN` with no `PT_INTERP`, the Wine `wine-preloader` form) above 4 GiB and that the preloader's exact `0x110000-0x68000000` `PROT_NONE`/`MAP_FIXED`/`MAP_NORESERVE` reservation succeeds, plus existing Wayland acceptance. Dynamic PIE at `0x40000000`/interpreter at `0x60000000` remains covered by the glibc gates; Wine/WoW64 runtime support is not claimed.

Future desktop gates put build/staging steps in `setup`, the QEMU test script in `steps`, and set `runs: 2`.
