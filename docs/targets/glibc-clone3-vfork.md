# G3 milestone: clone3, vfork/fork and glibc posix_spawn

> Status: **verified in x86-64 QEMU** (2026-12-24) for glibc `posix_spawn`
> (clone3) and glibc `vfork` (SYS_vfork) against the static Linux exec fixture.
> The registered `linux-glibc-spawn` G3 gate passed twice at commit `6ae19cf3`
> (`dirty: True` because other agents' uncommitted work was present); evidence:
> [linux-glibc-spawn summary](../evidence/linux-glibc-spawn/20261225-004241.md).
> This is still not a Wine, WoW64, 32-bit Windows or SteamSetup claim.

## Verified slice

The new dynamic glibc probe (`tests/linux_glibc_spawn_probe.c`) runs under the
OS Linux ABI with these markers:

```text
glibc spawn probe: posix_spawn PASS
glibc spawn probe: posix_spawn wait PASS
glibc spawn probe: vfork PASS
glibc spawn probe: vfork wait PASS
glibc spawn probe: PASS
Linux execve argv/envp: PASS
```

The fixture marker appears twice: once from the posix_spawn child and once
from the vfork child, both after a successful `execve` of
`/ext/linux-exec-child`. The run also completed the Wayland-only acceptance
and the existing mlibc pthread/TLS test. The committed fork/exec/wait probe
was re-run on the same kernel as a regression check.

## Implementation

- `kernel/include/abi/linux_x86_64.h`: added `SYS_fork` (57), `SYS_vfork`
  (58), `SYS_clone3` (435), `CLONE_VFORK`, `CLONE_PIDFD`, `CLONE_PARENT`,
  `CLONE_CLEAR_SIGHAND` and `CLONE_INTO_CGROUP` constants.
- `kernel/src/syscall/syscall.c`:
  - `linux_x86_64_vfork()` creates a separate pid/tgid and process object
    while sharing the parent PML4, then blocks the parent until the child
    execs or exits (`vfork_done` in the child registry, checked with one-tick
    sleeps).
  - a small shared-PML4 reference table (`LINUX_MM_TRACK_LIMIT = 64`) keeps
    the parent address space alive across the child's `execve`/exit;
    `linux_mm_release_pml4()` is the single teardown entry point.
  - `linux_x86_64_clone3()` parses the 88-byte x86-64 clone args, validates
    stack/stack_size, exit signal and unsupported fields; clone3
    `CLONE_VM|CLONE_VFORK` uses the vfork path, plain clone3 uses the fork
    path, and clone3 `CLONE_THREAD` translates to the existing thread clone
    path under the parent process lock.
  - `linux_child_mark_vfork_done()` is called after a successful `execve`;
    `linux_child_mark_exited()` already covers exit/exit_group and fatal
    standard signals.
  - the outer process-lock wrapper now excludes `SYS_clone3`, `SYS_fork`,
    `SYS_vfork` (and keeps non-thread `clone` and `wait4` excluded); thread
    clone via clone(2) still holds the outer lock.
  - retired exec processes now free their copied `mmaps` array.
- `kernel/src/sched/sched.c` / `sched.h`: the reaper releases a Linux address
  space through `linux_mm_release_pml4()` so a shared vfork PML4 is not
  destroyed while the parent still uses it.
- `scripts/build-linux-glibc-probe.ps1`: added `-Dynamic -SpawnProbe`,
  selecting `tests/linux_glibc_spawn_probe.c` and `glibc-spawn-probe.elf`.
- `tests/linux_glibc_spawn_probe.c`: new posix_spawn/vfork probe.

## Commands

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-glibc-probe.ps1 `
  -OutputDirectory build/x86-glibc-spawn-probe -Dynamic -SpawnProbe

powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64-kernel-isolated.ps1 `
  -OutputDirectory build/x86-glibc-clone3-kernel

powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 420 -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-glibc-clone3-kernel/kernel.elf `
  -LinuxSmokeImage build/x86-glibc-spawn-probe/glibc-spawn-probe.elf `
  -GlibcRuntimeDirectory build/x86-glibc-spawn-probe/runtime `
  -StageLabel glibc-spawn-final
```

Evidence: `build/qemu-x86-wayland-only-glibc-spawn-final.log`; kernel SHA-256
`FC11EA3111CAE2756726E7EF5CD78E1021837C1F649032B3E017A66F08862FD9`; spawn
probe SHA-256 `5AF05A8793953323A1DCC78089A47999BEC9779BE89990BD118277BBABF6FF08`.

The committed fork/exec/wait probe was re-run with the same kernel and
`build/x86-glibc-fork-probe/glibc-fork-probe.elf` (log
`build/qemu-x86-wayland-only-glibc-fork-regression.log`); it keeps the
`glibc fork probe: PASS` markers and completed the Wayland acceptance.

## Remaining blockers

- User signal-handler frames/`rt_sigreturn`, LDT/`modify_ldt` and compat
  selector paths are deliberately not part of this slice (owned elsewhere).
- `waitid` still returns `ECHILD`; no `SIGCHLD` delivery or signal-interrupted
  waits (wait4/vfork completion use polling).
- `CLONE_INTO_CGROUP`, `CLONE_PIDFD`, `set_tid`/`set_tid_size` and namespace
  clone flags are rejected. `CLONE_VM` without `CLONE_VFORK` or `CLONE_THREAD`
  is rejected.
- A vfork child shares the PML4 but has a copy of the mmap/brk metadata; VM
  operations performed by the child before exec are not reflected in the
  parent's metadata. The tested posix_spawn path only execs.
- The shared-PML4 table is a fixed 64 entries; vfork completion is detected by
  polling a scheduler tick rather than an event wakeup.
- The clone3 `CLONE_THREAD` translation is implemented and takes the parent
  process lock, but this slice verified the existing clone(2) thread path via
  mlibc pthread/TLS only; a glibc-pthread clone3 thread test is still needed.
- Only the successful posix_spawn/vfork path is exercised; posix_spawn file
  actions, attribute paths and the exec-failure return convention are untested.
- 32-bit Linux personality fork/vfork/clone3 is still rejected; huge-page and
  display-mapped Linux processes cannot use this path.
- FD/pipe inheritance is implemented but the posix_spawn probe uses no extra
  open descriptors. Wine, WoW64, 32-bit Windows and SteamSetup remain
  unsupported/untested.
