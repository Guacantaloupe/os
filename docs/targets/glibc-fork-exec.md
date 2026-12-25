# G3 milestone: Linux fork/exec/exit/wait process slice

> Status: **verified in x86-64 QEMU** (2026-12-24) for a dynamic glibc 2.39
> probe using `fork`, `waitpid`, `execve`, `_exit` and `getppid`. The
> registered `linux-glibc-fork` G3 gate passed twice at commit `92ab9610`
> (`dirty: True` because other agents' uncommitted work was present); evidence:
> [linux-glibc-fork summary](../evidence/linux-glibc-fork/20261224-233815.md).
> This is a process-creation slice only; it is not a Wine, WoW64, 32-bit
> Windows or SteamSetup claim.

## Verified slice

Under the OS Linux ABI, a dynamic glibc probe now:

1. forks a child with a separate address space and waits for its `_exit(42)`
   status (`WIFEXITED`, `WEXITSTATUS == 42`);
2. forks a child that `execve`s the existing static 64-bit Linux fixture
   `/ext/linux-exec-child` (it verifies argv and envp), then reaps it with
   status 0;
3. forks a child that verifies `getppid()` in its new thread group, then
   reaps it with status 0.

The process lock that the x86-64 syscall entry holds around most Linux
syscalls is **not** held for fork-style `clone`, `wait4`, exit or signal
kills, so the parent can block and the child can run. Thread-only
`clone(CLONE_THREAD)` still takes the outer process lock and its existing
path is unchanged.

Required probe markers:

```text
glibc fork probe: fork PASS
glibc fork probe: wait exit status 42 PASS
glibc fork probe: fork+exec+wait child PASS
glibc fork probe: child getppid PASS
glibc fork probe: PASS
Linux execve argv/envp: PASS
```

## Changes

- `kernel/src/syscall/syscall.c`:
  - dispatch fork-style `clone` (no `CLONE_THREAD`) into a new
    `linux_x86_64_fork` path;
  - copy the parent process resource table (open files/dirs/sockets/epoll/
    eventfd references, mmap metadata, brk, cwd, VFS roots, signal mask);
  - add the pid/ppid/exit-status child registry (128 slots, bounded), `wait4`
    with WNOHANG and blocking modes, `getppid`, zombie reaping and lazy
    orphan cleanup (no pid 1 exists in this OS);
  - record exit/exit_group and fatal standard-signal status for wait4;
  - exclude fork-style `clone` and `wait4` from the outer process-lock wrapper;
  - write `CLONE_CHILD_SETTID` into the child's copied frame (the active CR3
    is still the parent's at fork time).
- `kernel/src/sched/sched.c` and `sched.h`: new
  `thread_create_linux_fork_locked()` creates the child thread group leader
  in the new address space and inherits FS/GS base, FP state, prctl fields and
  signal mask.
- `kernel/src/arch/x86_64/vmm.c` and `kernel/src/mm/vmm.h`: new
  `vmm_clone_user_addrspace()` deep-copies user-owned pages and aliases
  unowned shared mappings; 2 MiB huge leaves are rejected for now.
- `scripts/build-linux-glibc-probe.ps1`: added `-Dynamic -ForkProbe`, which
  builds `tests/linux_glibc_fork_probe.c` as a PIE against the pinned glibc
  2.39 sysroot and emits the same boot-module runtime tree.
- `tests/linux_glibc_fork_probe.c`: new probe.

## Commands

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-glibc-probe.ps1 `
  -OutputDirectory build/x86-glibc-fork-probe -Dynamic -ForkProbe

powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64-kernel-isolated.ps1 `
  -OutputDirectory build/x86-glibc-fork-kernel

powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 240 -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-glibc-fork-kernel/kernel.elf `
  -LinuxSmokeImage build/x86-glibc-fork-probe/glibc-fork-probe.elf `
  -GlibcRuntimeDirectory build/x86-glibc-fork-probe/runtime `
  -StageLabel glibc-fork-final
```

Evidence log: `build/qemu-x86-wayland-only-glibc-fork-final.log`. The run
also completed the Wayland-only acceptance and the mlibc pthread/TLS test, so
thread-only clone and the existing Wayland clients were not displaced. The
kernel build and test ran on the lead's shared working tree, which contains
other agents' uncommitted kernel/user changes; only the files listed above are
this slice's source changes.

## Not implemented (blockers for Wine/posix_spawn)

- A later committed slice (`6ae19cf3`) implements `SYS_fork`, `SYS_vfork` and
  `SYS_clone3`, including glibc `posix_spawn` via clone3 and glibc `vfork` via
  SYS_vfork (see [glibc-clone3-vfork.md](glibc-clone3-vfork.md) and its
  `linux-glibc-spawn` gate). `waitid` still returns `ECHILD`; process-group and
  32-bit Linux fork semantics remain missing.
- The x86-64 signal slice (`6ae19cf3`) now emits `SIGCHLD` for child exit/kill,
  but wait4/vfork completion still use scheduler-tick polling and `waitid`
  remains `ECHILD`.
- pidfd, setpgid/process-group waits (pid <= 0 is approximated as "any child")
  and full stopped/continued/core-dump wait statuses remain missing.
- 32-bit Linux personality fork is rejected (`user_compat32`); huge-page user
  mappings and display-mapped Linux processes cannot fork yet.
- File-descriptor and pipe inheritance is implemented (references retained)
  but the probe has no open fd beyond stdio, so that path is not exercised by
  the verified run.
- Orphan reaping is lazy: there is no pid 1 or subreaper. The child registry is
  a bounded 128-entry table, and zombie slots are reclaimed when the parent
  waits or another table sweep notices the parent is gone.
- Still required before Wine: the remaining G3 syscall surface (threads are
  present but signal handling/futex/epoll/TLS interactions are incomplete),
  then the pinned Wine build and the G5 32-bit Windows/WoW64 sub-gate.
