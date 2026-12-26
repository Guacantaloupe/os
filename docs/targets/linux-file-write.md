# Linux write/pwrite64 bounded staging

> Status: **candidate on branch `glibc/write-chunking`; host tests pass and the
> x86-64 kernel compiles. QEMU and W5 validation are pending the lead/W5 slot.**
> No merge or W5/WoW64/SteamSetup pass claim is made.

## Problem

The W5 noinf helper copy writes about 560 KiB through `SYS_WRITE`/`pwrite64`.
The x86-64 write paths staged only 256 bytes per `vfs_write`, so lwext4 started
and stopped a filesystem transaction for every 256-byte chunk. The observed
copy rate was roughly 1.5-1.7 KiB/s; the partial destination data was correct,
so this was write amplification rather than corruption or a hard stall. The
read/pread path was already changed to 4 KiB/64 KiB staging in
`linux-large-file-read.md`; this slice applies the equivalent bounded policy to
write/pwrite64.

## Patch scope

- `kernel/src/syscall/linux_file_write.h` (new): a pure, host-testable
  source-copy/write chunk loop. The copy callback runs before the write callback
  and no guest pointer is passed to a VFS backend.
- `kernel/src/syscall/syscall.c` (x86-64 only):
  - `SYS_WRITE` regular-file path uses the write chunk helper. Requests up to
    4 KiB use a 4 KiB stack buffer; larger requests use a page-rounded heap
    buffer capped at 64 KiB, with the 4 KiB stack buffer as the allocation
    failure fallback.
  - `PWRITE64`'s write path uses the same helper and staging. It preserves the
    existing pwrite seek/append save-and-restore behavior around each chunk.
  - Console `write` keeps its old 256-byte staging (the helper is called with a
    256-byte chunk), preserving console partial-write behavior. The W5 copy is
    a regular-file write.
  - The `LINUX_FILE_IO_MAX` 64 KiB request cap for write/pwrite is unchanged.
  - The read/pread helper, AArch64 paths, `writev`, sockets, `getdents`, VFS and
    lwext4 are unchanged.
- No VFS/lwext4 code is changed. The lwext4/bcache and open-fast-path work
  remain separate.

## Semantics and invariants

1. Guest data is copied into kernel staging before the VFS lock is acquired and
   before `vfs_write`. A `copy_from_user` failure returns the bytes already
   written, or `EFAULT` if none were written.
2. A backing-store error or an oversize `written` result returns the bytes
   already written, or `EIO` if none were committed. This keeps the old
   partial-write policy: if the VFS reports a short but successful write, the
   helper stops and reports the short count; callers retain their previous
   zero-byte mapping (`SYS_WRITE` returns `EIO`, `pwrite64` returns 0).
3. The 64 KiB request limit stays in force. The staging policy never allocates
   more than 64 KiB and falls back to a 4 KiB stack buffer if heap allocation
   fails.
4. `PWRITE64` saves and restores the file position and append flag around each
   chunk, including on write/restore failure, matching the old path. It keeps
   the whole-buffer `user_range` validation. `SYS_WRITE` keeps lazy per-chunk
   validation and append/current-position behavior.
5. The copy window is the staging chunk size (up to 64 KiB). A fault inside a
   chunk fails that chunk before it is written; earlier chunks remain
   committed. The 4 KiB fallback gives finer granularity. This is analogous to
   the read path's window granularity and is called out as a limit.
6. The VFS lock is held for one VFS write per chunk, so fewer lock acquisitions
   and fewer lwext4 transactions occur. A 64 KiB write is one VFS write instead
   of 256; a 4 KiB fallback is one VFS write instead of 16.
7. No ABI/request-limit change is made. Rollback is a single branch revert; the
   helper is isolated and the read path is untouched.

## Tests and benchmark

- Host test `tests/linux_file_write_host_test.c` and
  `scripts/test-linux-file-write-host.ps1`: mock chunk loop with 64 KiB one
  chunk, 4 KiB fallback (16 chunks), 4097-byte tail, 1 MiB loop policy, zero
  length, short writes (including zero), backing-store errors, oversize writes,
  copy errors before/after a chunk, source overflow and invalid ops. Current
  result: `Linux file write chunk tests PASS`.
- Guest probe `tests/linux_file_write_probe.c`, built by
  `scripts/build-linux-file-write-probe.ps1` (local sysroot override supported):
  checks 560 KiB `write` and `pwrite64` in 64 KiB calls on the `/ext` lwext4
  volume, pwrite position restoration, readback contents, `O_APPEND`, the
  unchanged 64 KiB cap (`65537` returns `EINVAL`), and a bad guest buffer
  (`EFAULT`). It prints `WRITE-BENCH` lines with elapsed microseconds and call
  count. Build artifact: `build/x86-file-write-probe/file-write-probe.elf`,
  SHA-256 `2230A3F6C1207999642DE1D4F7CA5E8D7CC4EB1B06DF022D8ABED799CCB04C01`.
- Candidate kernel build (default-off, local worktree, clean shared libraries):
  `build/x86-write-kernel/kernel.elf`, SHA-256
  `35270D711A76DF0EC4F7CFEA7DC2D1B005F81E9173583EE27492F9439E2E3A2E`.
  No IODIAG/BLOCKIO/AHCI-DIAG strings.
- Matched parent baseline (same shared libraries, no write changes):
  `C:/Users/scree/Desktop/os-write-baseline/build/x86-write-baseline-kernel/kernel.elf`,
  SHA-256 `D74502D97D277D6D94F5B4E354DC29D46C20D14CDD75C17E519EAD0E91C1037C`.
  This baseline is built from parent commit `40146066`; candidate-vs-baseline
  therefore isolates the write/pwrite staging change. The earlier shared-tree
  E93D57EA kernel was built at a different time/library state and is not used
  for this controlled pair.
- Planned QEMU (not run by this slice while w3 owns the W5 slot): run the probe
  on the base ESP with the candidate kernel, then run the W5 noinf launcher
  copy with the candidate and compare the helper-copy completion and timing
  against the baseline. The controlled write comparison should use the same
  base ESP/data disk and should not combine with unrelated bcache/open changes.
- Probe's 560 KiB old-path baseline is intentionally slow (the symptom itself);
  a short old/new pair may use the W5 copy or a smaller request, while the new
  path is measured with this probe.

## Limits

- x86-64 `SYS_WRITE`/`PWRITE64` regular-file staging only. AArch64 and
  `writev`/socket/console chunking are not enlarged; console explicitly retains
  256-byte staging.
- Request size above 64 KiB still returns `EINVAL`; this is not a MAX_RW_COUNT
  write expansion.
- Guest copy validation granularity is the staging window, not the whole
  request, for `SYS_WRITE`. A page fault inside a 64 KiB window loses the valid
  bytes in that window (they are not written); earlier windows remain.
  `PWRITE64` still pre-validates the whole range, so a bad range fails before
  any write.
- Shared-mapping/file-position semantics are preserved by the old VFS checks
  and pwrite save/restore, but larger chunks can make a VFS short/limit error
  occur at coarser granularity than the old 256-byte loop. No new shared-mapping
  guarantee is claimed.
- No QEMU or performance result is claimed yet. No merge is performed without
  lead review.
