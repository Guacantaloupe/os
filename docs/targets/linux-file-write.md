# Linux write/pwrite64 bounded staging

> Status: **candidate on branch `glibc/write-chunking`; host tests pass and the
> x86-64 kernel compiles. The single-request >64 KiB limit fix is included and
> the combined A906/2EC0-base + MAP_PRIVATE + write kernel has been built and
> verified clean. QEMU and W5 validation are pending the lead/W5 slot.** No
> merge or W5/WoW64/SteamSetup pass claim is made.

## Problem

The W5 noinf helper copy initially wrote about 560 KiB through
`SYS_WRITE`/`pwrite64`. The x86-64 write paths staged only 256 bytes per
`vfs_write`, so lwext4 started and stopped a filesystem transaction for every
256-byte chunk. The observed copy rate was roughly 1.5-1.7 KiB/s; the partial
destination data was correct, so this was write amplification rather than
corruption or a hard stall. The read/pread path was already changed to
4 KiB/64 KiB staging in `linux-large-file-read.md`.

The combined W3 tsdebug run then exposed a second blocker: 53
`err:setupapi:install_fake_dll failed to write ... (error=87)` failures, with
every failing source file larger than 65,536 bytes. Wine's setupapi passes the
whole file to `WriteFile`; the 64 KiB syscall request cap returned `EINVAL`
(Linux mapping to Wine error 87). The earlier 560 KiB probe used nine
64 KiB calls and did not exercise a single >64 KiB request. Regular-file
write/pwrite requests are therefore extended to Linux `MAX_RW_COUNT`; the
staging loop still uses at most 64 KiB chunks.

## Patch scope

- `kernel/src/syscall/linux_file_write.h` (new): a pure, host-testable
  source-copy/write chunk loop and `LINUX_FILE_WRITE_MAX` (`0x7ffff000`). The
  copy callback runs before the write callback and no guest pointer is passed
  to a VFS backend.
- `kernel/src/syscall/syscall.c` (x86-64 only):
  - `SYS_WRITE` regular-file path accepts requests up to `LINUX_FILE_WRITE_MAX`
    and uses the write chunk helper. Requests up to 4 KiB use a 4 KiB stack
    buffer; larger requests use a page-rounded heap buffer capped at 64 KiB,
    with the 4 KiB stack buffer as the allocation failure fallback. One large
    syscall loops internally over 64 KiB staging chunks.
  - `PWRITE64`'s write path uses the same helper, max and staging. It preserves
    the existing pwrite seek/append save-and-restore behavior around each
    chunk.
  - Sockets keep their existing 64 KiB `SYS_WRITE` cap. The pwrite path keeps
    the old 64 KiB `EINVAL` handling for socket and directory descriptors
    before its `ESPIPE`/`EISDIR` results.
  - Console `write` keeps its old 64 KiB request cap and 256-byte staging,
    preserving console partial-write behavior.
  - The read/pread helper, AArch64 paths, `writev`, `getdents`, VFS and lwext4
    are unchanged.
- No VFS/lwext4 code is changed. The lwext4/bcache, MAP_PRIVATE and
  open-fast-path work remain separate; the combined A906/2EC0-base kernel is
  built by compat32-kernel.

## Semantics and invariants

1. Guest data is copied into kernel staging before the VFS lock is acquired and
   before `vfs_write`. A `copy_from_user` failure returns the bytes already
   written, or `EFAULT` if none were written.
2. A backing-store error or an oversize `written` result returns the bytes
   already written, or `EIO` if none were committed. This keeps the old
   partial-write policy: if the VFS reports a short but successful write, the
   helper stops and reports the short count; callers retain their previous
   zero-byte mapping (`SYS_WRITE` returns `EIO`, `pwrite64` returns 0).
3. Regular-file write/pwrite requests may be up to `MAX_RW_COUNT`
   (`0x7ffff000`); larger lengths return `EINVAL`. The staging policy never
   allocates more than 64 KiB and falls back to a 4 KiB stack buffer if heap
   allocation fails. A single large request is internally chunked; it is not a
   single unbounded copy or VFS write.
4. `PWRITE64` saves and restores the file position and append flag around each
   chunk, including on write/restore failure, matching the old path. It keeps
   the whole-buffer `user_range` validation. `SYS_WRITE` keeps lazy per-chunk
   validation and append/current-position behavior.
5. The copy window is the staging chunk size (up to 64 KiB). A fault inside a
   chunk fails that chunk before it is written; earlier chunks remain
   committed. The 4 KiB fallback gives finer granularity. This is analogous to
   the read path's window granularity and is called out as a limit.
6. The VFS lock is held for one VFS write per chunk, so fewer lock acquisitions
   and fewer lwext4 transactions occur. A 64 KiB chunk is one VFS write instead
   of 256; a 4 KiB fallback is one VFS write instead of 16. A 557 KiB
   single call becomes nine 64 KiB VFS writes.
7. Rollback is a single branch revert; the helper is isolated and the read path
   is untouched. No VFS/ABI structure change is made.

## Tests and benchmark

- Host test `tests/linux_file_write_host_test.c` and
  `scripts/test-linux-file-write-host.ps1`: mock chunk loop with 64 KiB one
  chunk, 4 KiB fallback (16 chunks), 4097-byte tail, single-request 128 KiB /
  256 KiB / 557 KiB cases, 1 MiB loop policy, zero length, short writes
  (including zero), backing-store errors, oversize writes, copy errors
  before/after a chunk, source overflow and invalid ops. Current result:
  `Linux file write chunk tests PASS`.
- Guest probe `tests/linux_file_write_probe.c`, built by
  `scripts/build-linux-file-write-probe.ps1` (local sysroot override supported):
  - single-call 128 KiB, 256 KiB and 557 KiB `write` and `pwrite64` requests,
    with readback and pwrite position restoration;
  - 560 KiB `write`/`pwrite64` benchmark in nine 64 KiB calls on the `/ext`
    lwext4 volume; `WRITE-BENCH` lines include elapsed microseconds and call
    count;
  - `O_APPEND`, new-cap check (`MAX_RW_COUNT + 1` returns `EINVAL`),
    bad-buffer `EFAULT`, and socket caps (`65537`-byte socket write and pwrite
    still `EINVAL`; a 4096-byte socket write works and pwrite is `ESPIPE`).
  - Build artifact: `build/x86-file-write-probe/file-write-probe.elf`,
    SHA-256 `EED0403BF7E91D68A1749F362B1D952BD5A63309DA4061506498628F4AF4BBD7`.
- Candidate kernel build (default-off, local worktree, clean shared libraries):
  `build/x86-write-kernel-v2/kernel.elf`, SHA-256
  `B98C9341498B61C313304523AF7E82F1FFE10BCCF31D703C389A2339052A51FA`.
- Matched parent baseline (same shared libraries, no write changes):
  `C:/Users/scree/Desktop/os-write-baseline/build/x86-write-baseline-kernel/kernel.elf`,
  SHA-256 `D74502D97D277D6D94F5B4E354DC29D46C20D14CDD75C17E519EAD0E91C1037C`.
  It is built from parent commit `40146066`; candidate-vs-baseline isolates the
  write/pwrite change. E93D57EA is not the matched baseline for this pair.
- Combined A906/2EC0-base build (compat32-kernel): 64ac7b68 cherry-picked onto
  `compat32/map-private-coherence` as 78ff5d84. `build/map-private-writecap-2ec0-kernel/kernel.elf`,
  SHA-256 `E87011B2BD1325C7C0CFC52A73AD54D98B323622EB627053F5CE38D5AC99E05D`
  (frozen 2EC0 objects, pre-fastpath open + MAP_PRIVATE + write). The
  current-source combined build is `build/map-private-writecap-kernel/kernel.elf`,
  SHA-256 `E0F46A26693305605B6CC67394E9468489AC36FB165C15D9F0AE27330CE9E696`.
  Both have no IODIAG/BLOCKIO/AHCI-DIAG strings or lwext4 diagnostic symbol,
  and the probe EED0403B... host test passes. ESPs (kernel E87011B2...):
  `map-private-writecap-writeprobe-esp`, `map-private-writecap-probe-patched-esp`,
  `map-private-writecap-w3-esp`, `map-private-writecap-w5-noinf-v3f-esp` under
  `os-map-private/build/`. The prior combined `4FE457EB` predates the >64 KiB
  request fix and must not be used for the next test.
- Planned QEMU (not run by this slice; lead is stopping the current run): the
  single-call probe, then W3 first-run wineboot and W5 noinf helper-copy checks
  with the combined candidate. No full profile is planned.

## Limits

- x86-64 regular-file `SYS_WRITE`/`PWRITE64` only. AArch64 and `writev`
  remain at their old request cap; socket and console behavior remain 64 KiB.
- Regular-file requests above `MAX_RW_COUNT` return `EINVAL`.
- Guest copy validation granularity is the staging window, not the whole
  request, for `SYS_WRITE`. A page fault inside a 64 KiB window loses the valid
  bytes in that window (they are not written); earlier windows remain.
  `PWRITE64` still pre-validates the whole range, so a bad range fails before
  any write.
- Shared-mapping/file-position semantics are preserved by the old VFS checks
  and pwrite save/restore, but larger chunks can make a VFS short/limit error
  occur at coarser granularity than the old 256-byte loop. No new shared-mapping
  guarantee is claimed.
- No QEMU/performance or W3/W5 pass result is claimed yet. No merge is
  performed without lead review.
