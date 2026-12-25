# Linux regular-file large read/pread

> Status: **syscall-layer fix implemented and validated**. The host
> chunk/partial-transfer unit tests pass; the x86-64 QEMU probe marker capture
> passed on `/tmp`; and the final clean default-off kernel (SHA-256
> `328200FA...D444671A`) matches the handoff kernel measured by the combined
> compat32/w3 run (64 KiB read: one blockdev read; 1 MiB: 16 x 64 KiB). This
> is not a Wine, WoW64, SteamSetup or W3-pass claim.

## Problem

`read(fd, buf, 1 MiB)` returned `EINVAL` because the x86-64 VFS read path
rejected `length > LINUX_FILE_IO_MAX` (64 KiB) and `pread64` had the same cap.
The 256-byte staging buffer also turned a 64 KiB read into 256 `vfs_read`
calls. With `lwext4_fstat` doing a full path lookup per call, one 64 KiB read
was measured as 5632 block-device reads (~224 MiB fetched). The VFS/lwext4
per-read fstat fix is owned separately by compat32-kernel; this slice fixes
the syscall-side staging and request cap without editing VFS or lwext4.

## Patch scope

- `kernel/src/syscall/linux_file_read.h` (new): `LINUX_FILE_READ_MAX`
  (`0x7ffff000`, Linux `MAX_RW_COUNT`) and the pure chunk loop used by the
  x86-64 syscall paths. It is host-testable without kernel headers.
- `kernel/src/syscall/syscall.c`:
  - x86-64 `SYS_READ` regular-file path uses the chunk helper.
  - x86-64 `PREAD64` read path uses the same helper; `PWRITE64` keeps the old
    write path.
  - Staging for a request up to 4 KiB is a 4 KiB stack buffer. Larger requests
    use a page-rounded heap staging buffer capped at 64 KiB; allocation failure
    falls back to the 4 KiB stack buffer. Small syscalls therefore do not pay a
    large heap allocation, and a 64 KiB read is one VFS read instead of 256.
  - Reads validate guest memory at `copy_to_user` for the bytes actually
    received. EOF short reads therefore need only the returned bytes to be
    present in the guest buffer; a copy fault returns the bytes committed by
    earlier chunks. `pread64` no longer rejects a whole large range before
    reading; reads validate at copy time per chunk.
  - `pread64` restores the previous file position around every chunk.
  - No VFS/lwext4/fstat code, Windows files, W3 launcher files, FAT or `/tmp`
    code was changed. No `BLOCK_IO_DIAG` hooks remain in `syscall.c`.
- `tests/linux_file_read_host_test.c` and `scripts/test-linux-file-read-host.ps1`
  (new): deterministic mock test of the actual chunk helper.
- `tests/linux_large_file_read_probe.c` and
  `scripts/build-linux-large-file-read-probe.ps1` (new): deterministic static
  x86-64 probe usable on a Linux host or as the OS `linux:smoke` module.

## Invariants

1. `user_buffer + length` and `pread offset + length` are checked without
   overflow before I/O; guest pointers are never passed to VFS backends.
2. `copy_to_user` validates the exact received window before copying it. An
   EOF short read never requires bytes beyond the returned data to be mapped.
   Other error precedence (`EBADF`, `EACCES`, `EISDIR`, `ESPIPE`) is checked
   before guest-buffer validation for reads, matching Linux closer than the
   old whole-buffer precheck.
3. Staging is a fixed stack buffer or a bounded 64 KiB heap buffer; request
   size never controls a kernel allocation. If the heap allocation fails, the
   syscall remains correct with the 4 KiB fallback.
4. Read lengths up to `LINUX_FILE_READ_MAX` are accepted; larger lengths still
   return `EINVAL`. Zero length returns 0 without touching the buffer.
5. EOF or a short backing read returns the bytes obtained. A backing-store or
   copy error after earlier windows returns the partial count; if no bytes were
   committed the syscall returns the negative error (`EIO` or `EFAULT`).
6. A requested read larger than the file returns the file bytes, not `EINVAL`,
   and a subsequent read at EOF returns 0.
7. Sockets, `sendto`/`recvfrom`, `readv`/`writev` totals, `write`/`pwrite` and
   `getdents` retain their existing 64 KiB policy. This slice is read/pread
   only.
8. The helper is used on x86-64 only; AArch64 retains its existing 64 KiB read
   and pread caps.

## Tests

Host chunk-policy test (Windows host, no QEMU):

```powershell
scripts\test-linux-file-read-host.ps1
```

Result: `Linux file read chunk tests PASS`. It covers the root-cause 64 KiB
read with one VFS chunk, 1 MiB with 64 KiB staging (16 chunks), 64 KiB+1
(2 chunks), the 4 KiB fallback (256 chunks), EOF short reads, a 100-byte EOF
tail into an exactly 100-byte guest buffer (no false `EFAULT`), exact-EOF zero
reads, I/O failure after two chunks, copy failure after one chunk, oversized
VFS return, zero length and wrapped destination.

Kernel compilation:

```powershell
scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory build/x86-large-file-read-kernel
$env:OS_IO_DIAG = '1'
scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory build/x86-large-file-read-kernel-iodiag
```

Both default and `OS_IO_DIAG=1` builds exited 0. Final clean default-off
kernel: `build/x86-large-file-read-kernel-final/kernel.elf`, SHA-256
`328200FA8A1CDBCDFC9512C31CEC8BFD195F40E478EFDAC1CF4D2215D444671A`.
This is the same clean default-off image handed to w3-socket-node as
`build/x86-after-kernel/kernel.elf` and measured by the combined compat32/w3
run. Final `OS_IO_DIAG=1` build: `build/x86-large-file-read-kernel-iodiag-final/kernel.elf`,
SHA-256 `619897BC96A5F2C81E22FEFFF445C86E9A19045977B33E496F09B6FAE8DF7CC1`.
The probe marker capture below predates the final removal of the redundant
pre-read validation and used the staging build
`build/x86-large-file-read-kernel/kernel.elf` (SHA-256
`DBEA0E9C5EEFFCB006C5EB3CB2C61000F34605CE40A76E755037168088C8B18F`).

QEMU probe:

```powershell
scripts\build-linux-large-file-read-probe.ps1 `
  -OutputDirectory build/x86-large-file-read-probe
scripts\run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 120 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-large-file-read-kernel/kernel.elf `
  -LinuxSmokeImage build/x86-large-file-read-probe/large-file-read-probe.elf `
  -StageLabel large-file-read-probe
```

Serial markers from `build/qemu-x86-wayland-only-large-file-read-probe.log`:

```text
glibc large file read probe: start
glibc large file read probe: 64 KiB + 1 read PASS
glibc large file read probe: 1 MiB read PASS
glibc large file read probe: 1 MiB pread PASS
glibc large file read probe: EOF short and zero read PASS
glibc large file read probe: EOF short pread PASS
glibc large file read probe: guest-buffer EFAULT PASS
glibc large file read probe: PASS
```

The probe run used a 120-second harness timeout for slot brevity; the probe
finished and passed, while the independent full Wayland suite had not
completed when the timeout ended. Probe SHA-256:
`EED40516932794351AA26EAFC128C109104F8AA0184F6A17927F603F5E7E6937`.
It uses `/tmp` only and creates no `/data` or Wine files.

The final clean default-off kernel was measured by the combined compat32/w3
run: a 64 KiB read performs one blockdev read (about 10 ms), 1 MiB reads work
as 16 x 64 KiB, and the kernel32 copy is about 0.82 s versus 173 s baseline.
No full profile was run by this slice.

## Limits

- The QEMU probe ran on `/tmp` only. `/data` uses the same x86-64 syscall
  path, but was not separately re-run here; the W3 benchmark/dataset remains
  owned by the W3 work.
- The static probe binary was not run on the Windows host (it is a Linux ELF);
  the host-side validation is the mock chunk test. The QEMU run is the actual
  syscall validation.
- Only `read` and `pread64` are enlarged. `readv`, `writev`, `write`, `pwrite64`
  and socket paths retain 64 KiB staging/caps; AArch64 read/pread retain their
  own existing caps.
- Requests above `MAX_RW_COUNT` return `EINVAL` rather than being clamped.
- This slice did not independently measure performance; the lwext4 per-chunk
  inode-refresh fix is compat32-kernel's scope. The 64 KiB staging reduces the
  syscall-side VFS call count independently.
- Guest copy validation is performed when a received staging window is copied.
  If a 64 KiB window contains an invalid page after valid bytes, the copy of
  that window fails and bytes from that window are not committed; EOF short
  reads are not affected because only received bytes are validated. The 4 KiB
  fallback naturally gives finer copy granularity.
- No W3 pass, Wine, WoW64 or SteamSetup claim is made.
