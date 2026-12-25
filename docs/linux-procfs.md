# Linux procfs and `/dev/null`

## x86-64 procfs surface

The x86-64 Linux persona now has a bounded synthetic procfs. The implementation
is in `kernel/src/syscall/syscall.c`; `readlink`/`readlinkat` numbers are in
`kernel/include/abi/linux_x86_64.h`. Proc files are snapshotted into a private
memfd at open time, matching the existing `/proc/self/maps` model. The existing
maps helper and the VFS `/dev/null` device remain authoritative for those two
surfaces.

Implemented paths:

- `/proc/self/exe`, `/proc/thread-self/exe` and `/proc/<pid>/exe`: symlink metadata, `readlink`,
  `readlinkat`, `stat`/`lstat`/`statx`, `access`, and read-only `open` of the
  recorded target (readlink does not require the target to exist; target-follow
  operations do).
- `/proc/self/maps` and `/proc/thread-self/maps`: existing open/read behavior is
  preserved. Synthetic `stat`/`access` metadata is also available.
- `/proc/self/stat`, `/proc/<pid>/stat`, `/proc/self/task/<tid>/stat`,
  `/proc/<pid>/task/<tid>/stat`, and `/proc/thread-self/stat`: 52-field
  `/proc/<pid>/stat`-format text. Process-level field 1 is the TGID; task-level
  field 1 is the TID.
- `/proc/self/status` and `/proc/<pid>/status`: process-level status, including
  `Name`, `State`, `Tgid`/`Pid`/`PPid`, `Threads`, `VmPeak`, `VmSize`, `VmHWM`,
  `VmRSS`, `RssAnon`, `RssFile`, `VmSwap`, signal masks, capabilities and CPU
  fields.
- `/proc/mounts`, `/proc/cpuinfo`, `/proc/stat`, `/proc/uptime` and
  `/proc/meminfo`.
- `/proc`, `/proc/self`, `/proc/thread-self`, `/proc/<pid>`,
  `/proc/<pid>/task` and `/proc/<pid>/task/<tid>` are recognized as directories
  for `stat`, `access` and `readlink` (`readlink` returns `EINVAL`). Opening
  those directories is not supported and fails with `EACCES`.

Unknown `/proc` paths fall through to the VFS and fail with `ENOENT`. Numeric
paths for a missing PID/TID fail with `ENOENT`, not a panic. Unknown `/proc`
files that currently exist are still not implemented: `/proc/self/fd`,
`/proc/self/pagemap`, `/proc/net/*`, `/proc/<pid>/maps`, `/proc/<pid>/mem`,
`/proc/<pid>/task/<tid>/comm`, `statm`, `smaps`, `limits`, `cgroup`, `cmdline`
and `environ`. `/proc/thread-self/status` and
`/proc/<pid>/task/<tid>/status` are not implemented.

### Proc file rules

- Proc files open read-only. Write/create/truncate/append and `O_DIRECTORY`
  open attempts fail with `EACCES`. `/proc/self/exe` with `O_NOFOLLOW` fails with
  `ELOOP`; otherwise open follows the recorded executable.
- Synthetic files are snapshotted at open. A 32 KiB text buffer bounds every
  text proc file; if content exceeds it, open fails with `ENOMEM` rather than
  truncating or panicking. Existing maps output is not subject to that limit.
- `stat` on a synthetic proc file reports a regular file of size 0, and `fstat`
  on the open memfd reports the snapshot length. This mirrors common procfs
  behavior.
- `access` follows `/proc/self/exe` to its target and checks the target's
  execute/write mode bits. The current `access`/`faccessat2` implementation does
  not honor `AT_SYMLINK_NOFOLLOW` for proc paths.
- `readlink` for a non-proc VFS node falls back to VFS existence: existing nodes
  return `EINVAL`, missing nodes return `ENOENT`. The VFS has no user-visible
  symlinks beyond the proc magic links above. `readlink` currently requires the
  Linux VFS read authority and is subject to the same scoped-root checks as
  other Linux path operations.

### Synthetic values and limits

The surface is deliberately sufficient for Wine's loader/server, not a general
procfs:

- `/proc/<pid>/stat` fields other than PID, comm, state, PPID, thread count,
  `utime`, `vsize`, `rss`, `rsslim`, stack/brk starts are zero. `utime` is the
  group's accumulated scheduling runtime; `stime` is zero. The Task Manager
  process metrics do not use this procfs approximation: they use scheduler
  per-thread/group CPU tick accounting (the process row shows the group total)
  and a present-user-page page-table walk; see [system-apps.md](system-apps.md).
- `VmSize`/`VmPeak`/`VmHWM`/`VmRSS`/`RssAnon` are
  `(mmap_pages + brk_pages + 128 stack pages) * 4 KiB`. All mapped pages are
  treated as resident; file-backed and shared memory are reported as zero.
  `VmSwap` is zero.
- `/proc/stat` reports only idle jiffies (all CPU time is idle); `user`, `nice`,
  `system` and the remaining categories are zero. `btime` is derived from the
  realtime clock minus uptime. The per-CPU count follows `smp_cpu_count()`.
- `/proc/uptime` reports uptime for both fields (idle time equals uptime).
- `/proc/meminfo` derives `MemTotal`/`MemFree` from PMM stats;
  `MemAvailable` equals `MemFree`, and buffers/cache/swap are zero.
- `/proc/cpuinfo` emits one block per online CPU using CPUID data from the
  current CPU and the calibrated TSC frequency. It omits XSAVE/AVX/FMA/F16C and
  other features the kernel does not manage, while retaining baseline SSE and
  x86-64 flags. Family/model/brand are replicated across CPUs; there is no
  per-CPU frequency or topology discovery.
- `/proc/mounts` always emits the root FAT and synthetic `proc /proc proc`
  lines, then a fixed candidate list (`/dev`, `/lib`, `/lib64`, `/ext`, `/data`,
  `/sata`, `/tmp`, `/sys`) filtered by `vfs_is_mount_point()`. There is no
  dynamic mount-table backend-type enumeration, so arbitrary mounts are not
  listed.
- `/proc/status` capability, `SigIgn`, `SigCgt`, `NoNewPrivs`, seccomp and
  context-switch fields are zero/placeholder; `Cpus_allowed_list` is rendered as
  the online CPU range rather than decoded per-mask. `Threads` counts live
  threads in the group. PPID comes from the existing child records and becomes
  zero when the parent is gone.
- `/proc` and its synthetic files are visible only when the calling Linux
  process has the existing VFS read authority and its scoped roots allow the
  path. App Manager's current Linux launch policy sets its read root to `/lib`,
  so confined App Manager/Wine launches must extend that policy to include
  `/proc` and `/dev` before this is usable there. The `/proc/self/maps` and
  `/dev/null` gating behavior is unchanged.
- The implementation is x86-64 only. AArch64 now stores/copies the executable
  path used by the common process model, but has no procfs/readlink surface.

## `/dev/null`

The null VFS contract is unchanged: `open` read-write, write consumes the full
count, read returns 0, `lseek` fails with `ESPIPE`, and `fstat` reports a
character device.

## Validation

Build the probe and kernel with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-glibc-probe.ps1 -OutputDirectory build/x86-glibc-proc-probe -Dynamic -ProcProbe
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory build/x86-glibc-proc-gate-kernel
```

Run the Wayland-only QEMU gate with the proc probe as the Linux smoke:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 420 -BaseEsp build/desktop-settings-base -KernelImage build/x86-glibc-proc-gate-kernel/kernel.elf -LinuxSmokeImage build/x86-glibc-proc-probe/glibc-proc-probe.elf -GlibcRuntimeDirectory build/x86-glibc-proc-probe/runtime -StageLabel glibc-proc
```

The final passing serial log is `build/qemu-x86-wayland-only-glibc-proc-5.log`.
The probe checks the executable link with both `readlink` and a direct
`readlinkat(AT_FDCWD, "/proc/self/exe", ...)` call. Observed markers:

- `glibc proc probe: /proc/self/exe readlink/realpath/stat PASS`
- `glibc proc probe: /proc/self/maps + /proc/thread-self/maps PASS`
- `glibc proc probe: /proc/self/stat PASS`
- `glibc proc probe: /proc/self/status PASS`
- `glibc proc probe: /proc/<pid>/status PASS`
- `glibc proc probe: /proc/mounts PASS`
- `glibc proc probe: /proc/cpuinfo PASS`
- `glibc proc probe: /proc/stat PASS`
- `glibc proc probe: /proc/uptime PASS`
- `glibc proc probe: /proc/meminfo PASS`
- `glibc proc probe: /proc/<pid>/stat PASS`
- `glibc proc probe: /proc/<pid>/task/<tid>/stat PASS`
- `glibc proc probe: /dev/null contract PASS`
- `glibc proc probe: unknown proc/dev graceful PASS`
- `glibc proc probe: PASS`

The same run completed with `Wayland QEMU acceptance passed`. That serial log
also contains the existing mlibc signalfd and Wayland signalfd-dispatch PASS
markers, confirming those paths were not regressed.

A fork/exec regression with the same kernel and a rebuilt
`glibc-fork-probe.elf` also passed in the Wayland-only gate
(`build/qemu-x86-wayland-only-glibc-fork-proc-regress.log`), including
`glibc fork probe: fork+exec+wait child PASS`,
`glibc fork probe: child getppid PASS`, and
`glibc fork probe: PASS`, plus `Wayland QEMU acceptance passed`. The dedicated
glibc signal-frame probe was not rerun for this slice; no signal code was
changed.

Test-fixture note: the x86-64 boot smoke image is loaded as a Limine module and
is not itself in the VFS root. For the probe, the kernel initializes that test
process's `/proc/self/exe` to the existing VFS ELF `/ext/linux-exec-child` so
that readlink, `realpath`, target-following `stat`, and target `open` are all
exercised against an existing file. Real processes get their path from
`execve`; App Manager launches get it from the catalog's executable path. The
smoke process's argv0 remains the boot module name.
