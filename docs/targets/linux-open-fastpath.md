# Linux open pre-stat reduction (candidate)

> Status: **candidate implemented and built; controlled benchmark and QEMU
> semantics probe are pending the exclusive slot**. The kernel is frozen at
> `build/x86-open-syscall-kernel-final/kernel.elf`, SHA-256
> `C19635E239D473C895B492E5C65570D0F24C8229679D90437F620D947D56FB12`.
> No performance claim is made until the compat32 FCF2-vs-C19635E pair and the
> missing controls are measured. This is not a Wine, WoW64, W3-pass or
> SteamSetup claim.

## Problem

`lwext4_fstat` now refreshes an open inode instead of walking the path, and
`lwext4_open_file` no longer pre-stats unless it creates a file. Existing
regular-file opens still pay the Linux syscall layer's unconditional pre-open
`vfs_stat` before `vfs_open`/`ext4_fopen2`. W3's remaining Linux-side open
cost is now dominated by path/metadata walks, so the syscall is removing that
extra walk for ordinary read-only opens.

## Patch scope

`kernel/src/syscall/syscall.c` x86-64 `open`/`openat` only:

- `fast_read_open` is true only when:
  - the access mode is exactly `O_RDONLY`;
  - every other flag bit is within `{O_CLOEXEC, O_LARGEFILE, O_NONBLOCK}`;
  - the path is not `/proc/self/maps`, `/proc/thread-self/maps` or a parsed
    proc-special path.
- The fast path calls `vfs_open` directly. On success it returns the file fd.
  On failure it calls `vfs_opendir` directly: a read-only directory open still
  returns a directory fd; if that also fails, the existing `ENOENT` mapping
  remains.
- `O_CREAT`, `O_EXCL`, `O_NOFOLLOW`, `O_DIRECTORY`, `O_TRUNC`, `O_APPEND`,
  write access modes and `/proc`/`proc_special` opens keep the existing full
  pre-stat and error-precedence path.
- `O_NONBLOCK` propagation, `O_CLOEXEC`, symlink following (via the existing
  path resolver) and fd installation are unchanged.
- No VFS/lwext4 code is touched. `lwext4`/bcache work remains compat32-kernel's
  scope.

## Invariants and tradeoff

1. The fast path preserves the flag-specific behavior of the pre-stat path:
   directory with write flags is still `EISDIR`; `O_DIRECTORY` on a non-directory
   is still `ENOTDIR`; `O_NOFOLLOW` on a symlink is still `ELOOP`;
   `O_CREAT|O_EXCL` on an existing name is still `EEXIST`.
2. For a fast `O_RDONLY` open the VFS backends reject directory handles, so
   `vfs_open` failure can be classified as a directory by trying `vfs_opendir`.
   The candidate backends (lwext4, tmpfs, FatFs, module_vfs, null_vfs) all
   reject directory opens; the QEMU open probe is the regression guard.
3. Existing regular-file opens go from `vfs_stat` + `vfs_open` to one
   `vfs_open`. Read-only directory opens keep the same two path traversals
   (`vfs_open` failure + `vfs_opendir`) as the old `vfs_stat` + `vfs_opendir`.
   Missing/denied opens are the expected tradeoff: they now traverse once for
   the failed `vfs_open` and once for the failed `vfs_opendir` instead of one
   pre-stat. The controlled benchmark must quantify that delta.
4. If the missing/denied delta is unacceptable, the clean follow-up is a
   VFS/backend distinct result for directory/missing so the syscall can skip
   the `vfs_opendir` fallback on non-directory failures; compat32-kernel owns
   that VFS change and would expose it for this syscall code.

## Tests / artifacts

- Open semantics probe source: `tests/linux_open_fastpath_probe.c`, built by
  `scripts/build-linux-open-fastpath-probe.ps1`. Probe SHA-256:
  `5A8DDFA0BA72E2FF8B9BD99772080C3902F492DA25A3F8C472755B31FD501195`.
  It exercises `/ext` regular O_RDONLY, the allowed flag subset, directory
  O_RDONLY without/with `O_DIRECTORY`, symlink follow and `O_NOFOLLOW`,
  missing-file/missing-prefix controls, `O_CREAT|O_EXCL`, directory write
  `EISDIR`, `/dev/null`, `/proc/self/maps`, `/proc`/`/dev` ENOENT, and
  `openat` with a directory fd. Pending QEMU run in the coordinated slot.
- Clean default-off candidate:
  `build/x86-open-syscall-kernel-final/kernel.elf`, SHA-256
  `C19635E239D473C895B492E5C65570D0F24C8229679D90437F620D947D56FB12`.
  compat32-kernel is benchmarking it against the open-fix FCF2 kernel using
  the guest I/O open protocol with fresh data disks and missing-prefix/
  missing-file controls.
- Existing read-staging/large-read behavior is unchanged by this slice; the
  controlled guest benchmark includes the `read64k-data` and `read1m-data`
  labels.

## Limits

- x86-64 only; AArch64 open retains its existing path.
- The candidate does not combine with the bcache128 candidate for the first
  controlled pair; lead's sequence characterizes them separately. Note that
  C19635E was built at 11:26 after the working-tree lwext4 build default had
  already moved to bcache 128, while the open-fix FCF2 kernel was built at
  11:03 before that default change. A matched baseline/candidate build at the
  same bcache size is required for a clean open-path comparison.
- Missing/denied open latency is expected to increase by one path traversal
  per open until a VFS distinct result is available. Do not claim a win until
  the missing controls are measured.
- No QEMU result or performance number is claimed yet in this document.
