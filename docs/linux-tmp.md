# Linux `/tmp` filesystem semantics

## Current implementation

`/tmp` is now a minimal in-memory **tmpfs** mounted at boot, not the root FAT
view. The x86-64 `main.c` and AArch64 `main_aarch64.c` kernels call
`tmpfs_vfs_mount("/tmp")` after the boot volumes are registered and before
`vfs_seal_mounts()`. The VFS mount-table limit was raised from 12 to 16 so the
new mount cannot crowd out existing `/ext`, `/data`, `/usr`, `/sata`, `/nvme`,
`/lib` and `/dev` mounts. `/proc/mounts` already advertised `/tmp` as `tmpfs`;
that entry is now true (`vfs_is_mount_point("/tmp")`).

The x86-64 Linux persona keeps an additional `/tmp` mode rule from the earlier
FAT work: directories below `/tmp` are reported as `0700` regardless of the
stored mode. The tmpfs stores real mode bits, but the VFS `mkdir`/`chmod`
interface still carries no creation mode, so the Linux ABI normalizes the
private Wine namespace as before. The root `/tmp` itself is mode `0755`.

## Why a tmpfs instead of FAT

Wine's server creates temp files in `/tmp/.wine-<uid>/server-<dev>-<ino>`,
grows them, truncates them, **unlinks them while the descriptor is still
open**, and its clients map the remaining descriptor with `MAP_SHARED`. The
1,327,104-byte console-proxy anonymous section and the 4,096-byte shared
sections / shared-user-data (USD) mapping both follow this sequence.

FAT cannot provide the required POSIX lifetime:

- FatFs has no inode. A file's start cluster and size live in the `FIL` object
  after it is opened; the on-disk directory entry is only refreshed by
  `f_sync()`/`f_close()`. If an open file is unlinked before a sync, `f_unlink()`
  reads the old directory entry (start cluster 0) and skips `remove_chain()`,
  so the open descriptor still reads its data but the cluster chain is leaked.
  Our first same-process regression probe therefore passed on the FAT `/tmp`
  even though the semantics were wrong.
- If FatFs does persist the directory entry (an `f_sync()`/`f_close()`, or
  another path that writes the directory sector), `f_unlink()` reads the real
  start cluster and frees the chain. A still-open descriptor for a
  multi-cluster file (Wine's 324-page mapping) then follows freed FAT entries
  and `vfs_shared_get_pages()` fails while reading the file into shared
  frames. If the chain was leaked instead, other file activity can still reuse
  clusters that belong to the unlinked file. Either way the open descriptor's
  contents are not guaranteed. The x86-64 mmap path reports the read failure
  as `EINVAL` at `stage=backing`.
- FAT's path-hash inode fallback is stable only while the path exists; a new
  file at the same path can reuse the identity. A real inode is needed for the
  shared-file bookkeeping that `vfs_shared_get_pages()`/`vfs_close()` key on.

Thus the mapping failure was a filesystem-semantics gap in `/tmp`, not a Wine
quirk and not an mmap address/accounting issue. The new probe now calls
`fsync()` before `unlink()` so the FAT directory entry is persisted and the
open-descriptor data loss is deterministic; the immediate (unsynced) sequence
was only passing because of FatFs's leak quirk.

## What the tmpfs implements

`kernel/src/storage/tmpfs_vfs.c` is a small in-memory filesystem mounted at
`/tmp`:

- **Nodes and identity.** Each file/directory has a monotonically allocated
  inode (in a high range that cannot collide with the FAT FNV-1a fallback),
  mode bits (type + permissions), timestamps, parent/child links, and page
  frames for file data. It supports create/read/write/seek/close, `stat`/
  `fstat`, `mkdir`, `unlink` (files and empty directories), `rename`,
  `chmod`, `set_times`, `opendir`/`readdir`/`closedir`, `statfs`, `sync`,
  `truncate` and `allocate`.
- **POSIX unlink-while-open.** A directory entry holds one node reference and
  every open descriptor (or directory handle) holds another. `unlink()` removes
  the directory entry and drops only the link reference; the inode and its
  frames remain valid for the open descriptor, the VFS shared-file cache, and
  every mapping until the last reference closes. Closing the last reference
  frees the frames. An unlinked path is immediately absent from `stat` and the
  parent `readdir`.
- **Shared mappings.** File-backed `MAP_SHARED` still goes through
  `vfs_shared_get_pages()`: it snapshots the file into a coherent shared frame
  cache keyed by `(backend, mount_context, inode)`. Descriptors, forks and
  multiple mappings of the same unlinked node share those frames; read/write
  on a still-open descriptor goes through the same cache, and the last file
  close flushes the cache back to the tmpfs node before the frames are
  destroyed. This is what makes the 4,096-byte USD `MAP_SHARED|MAP_FIXED`
  remap and the 1,327,104-byte mapping work after the directory entry is gone.
- **No memory reuse while referenced.** Because inodes and frames are held by
  reference count rather than by FAT cluster reuse, another file created
  before the mapping cannot take over the unlinked file's bytes.

## Preserved FAT and Linux-ABI fixes

These earlier changes are kept:

- `linux_tmp_directory_mode_override()`, the stable `SYS_FSTAT` inode fallback,
  and the `SYS_GETCWD` length ABI in `kernel/src/syscall/syscall.c`. The mode
  override still applies to the tmpfs view of `/tmp`.
- `fatfs_path_inode()` deterministic FNV-1a inodes and `fatfs_file_inode()`
  in `kernel/src/storage/fatfs_vfs.c`.
- `FF_FS_LOCK=0` in `third_party/fatfs/include/ffconf.h` and the rebuilt
  `build/x86_64/fatfs.a` / `build/aarch64/fatfs.a`. This still matters for the
  FAT mounts that remain (`/ext/fat`, SATA/NVMe FAT aliases).
- `fatfs_allocate` / `.allocate` in `kernel/src/storage/fatfs_vfs.c`. It is no
  longer on the `/tmp` path, but it still satisfies the `vfs_shared_get_pages()`
  backend gate for file-backed shared mappings of non-unlinked FAT files.

## Files

- New in-memory filesystem: `kernel/src/storage/tmpfs_vfs.c`,
  `kernel/src/storage/tmpfs_vfs.h`.
- Boot mounts: `kernel/src/main.c` (x86-64), `kernel/src/main_aarch64.c`
  (AArch64).
- Mount-table capacity: `kernel/src/storage/vfs.c` (`VFS_MOUNT_LIMIT` 12 -> 16).
- AArch64 explicit source lists: `scripts/build-aarch64.ps1`,
  `scripts/build-aarch64-kernel-isolated.ps1` (the x86-64 isolated script
  globs `kernel/src/storage`).
- FAT/Linux-ABI fixes retained: `kernel/src/storage/fatfs_vfs.c`,
  `kernel/src/syscall/syscall.c`, `third_party/fatfs/include/ffconf.h`.
- Probe: `tests/linux_glibc_shared_mmap_probe.c`; build switch
  `-SharedMmapProbe` in `scripts/build-linux-glibc-probe.ps1`.

## Validation

Build the probe:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-glibc-probe.ps1 `
  -OutputDirectory build/x86-glibc-shared-mmap-probe -Dynamic -SharedMmapProbe
```

The probe is a dynamic glibc PIE (SHA-256
`3E8BDC1752BECF2F5AA3A76930AEB294801EECAE361E4E625F12EC467CD25ACB` at the time
of writing). It covers both Wine temp-file sizes:

- **Small (4,096 bytes):** `open(O_CREAT|O_EXCL)`, pattern `pwrite`, grow one
  byte past the page, `ftruncate(4096)`, `fsync`, `unlink`, verify the path is
  gone while `fstat` still reports 4096, `mmap(MAP_SHARED)`, verify the pattern,
  then a second `mmap(MAP_SHARED|MAP_FIXED)` at a chosen free address to model
  Wine's USD remap, and check coherence between mappings, `pread` and the
  unmapped/close path.
- **Large (1,327,104 bytes = 324 pages, matching the Wine console-proxy
  anonymous section):** the same sequence, plus mapping writes visible to
  `pread`, a forked child that maps the same unlinked descriptor and
  cross-checks the shared pages, a `MAP_SHARED|MAP_FIXED` remap, and
  `munmap`/`close` cleanup.

Markers expected on a correct filesystem:

```text
glibc shared mmap probe: starting
glibc shared mmap probe: small create/pwrite/ftruncate PASS
glibc shared mmap probe: small unlink-while-open PASS
glibc shared mmap probe: small unlinked MAP_SHARED PASS
glibc shared mmap probe: small USD-like remap coherent PASS
glibc shared mmap probe: big create/pwrite/ftruncate PASS
glibc shared mmap probe: big unlink-while-open PASS
glibc shared mmap probe: big unlinked MAP_SHARED PASS
glibc shared mmap probe: big mapped data survives unlink PASS
glibc shared mmap probe: big mapping-to-fd coherence PASS
glibc shared mmap probe: big fork shared mapping coherence PASS
glibc shared mmap probe: big MAP_SHARED|MAP_FIXED remap PASS
glibc shared mmap probe: big munmap/close cleanup PASS
glibc shared mmap probe: PASS
```

Observed runs:

- **Pre-tmpfs FAT kernel** `build/x86-w3-kernel-socket2/kernel.elf` (SHA-256
  `950D3EE65F355A0A4683B7F1906AD218BD0D380E839BF6ABC0FDFD841B35D7F9`): the
  earlier **unsynced** variant of this probe passed all markers
  (`build/qemu-x86-wayland-only-shared-mmap-fat-before.log`). That is the
  FatFs leak quirk described above, not evidence that FAT is POSIX-correct;
  the probe now syncs before unlink to make the failure deterministic.
- **W3 on the tmpfs + console-SCM kernel**
  `build/x86-w3-kernel-console/kernel.elf` (SHA-256
  `9A7CA01734B9B8C1D120A4E5DE545018055A7B861937BD8BF44BBEF8578524FF`), serial
  `build/qemu-x86-wayland-only-w3-socket-console-9a7c.log`: the boot log has
  `storage: tmpfs mounted at /tmp`; `/tmp` state reports the tmpfs inode range
  and mode `040755`; the run contains **no** `linux mmap failed: stage=backing
  bytes=1327104 ... errno=22` line at the Console-proxy point; Wine advances
  past the mapping. Wine still fails later at
  `wine client error:24: sendmsg: Operation not supported`, which is a
  socket/SCM_RIGHTS slice owned by `w3-socket-node`, not this filesystem work.
- **Probe on the tmpfs kernel** `build/x86-w3-kernel-scmfix/kernel.elf`
  (SHA-256 `0A60EB9D2766B720891661FEF060E7EC6AD3689A7926FEC9DE05E2C312413337`,
  which contains this tmpfs plus the socket-slice SCM_RIGHTS updates): serial
  `build/qemu-x86-wayland-only-shared-mmap-tmpfs.log` has
  `storage: tmpfs mounted at /tmp` and **all** `glibc shared mmap probe`
  markers through `glibc shared mmap probe: PASS` (small and big, unlink while
  open, unlinked `MAP_SHARED`, fork sharing, `MAP_SHARED|MAP_FIXED`, cleanup).
  This is the probe variant with `fsync()` before unlink, so it would expose
  the FAT directory-entry/chain problem had `/tmp` still been FAT.
- **Regression on the same tmpfs kernel:** serial
  `build/qemu-x86-wayland-only-glibc-tmp-tmpfs.log` has all
  `glibc tmp probe` markers through `glibc tmp probe: PASS` (directory mode
  and inode identity, getcwd, relative open, concurrent lock open, fork cwd
  lock, fcntl lock identity); serial
  `build/qemu-x86-wayland-only-glibc-socket-node-scmfix.log` has all
  `glibc socket probe` markers including the console-stdio SCM_RIGHTS cases
  through `glibc socket probe: PASS`; serial
  `build/qemu-x86-wayland-only-glibc-proc-tmpfs.log` has all
  `glibc proc probe` markers through `glibc proc probe: PASS`.
  The tmpfs probe serials show `storage: tmpfs mounted at /tmp` and tmpfs
  directory inodes (`st_ino=8389485266179457027` for the tmp-probe server dir).
- The pre-tmpfs W3 serials with the old failure are
  `build/qemu-x86-wayland-only-w3-socket-950d.log` (1,327,104-byte
  `stage=backing` `EINVAL`) and
  `build/qemu-x86-wayland-only-w3-socket-4871.log` (4,096-byte USD remap
  failure before `fatfs_allocate`).

A full W3 `exit 0` run remains outstanding (the latest scmfix W3 serial
`build/qemu-x86-wayland-only-w3-socket-scmfix.log` still has no console-probe
success and wineboot exits 53); the FAT metadata/lwext4/memfd paths are
unchanged, and the tmp/socket/proc regressions above passed on tmpfs.

## Remaining limits

- `/tmp` is volatile: contents are lost on reboot. File data is limited to
  `VFS_MEMFD_MAX_SIZE` (64 MiB) per file, and frames are not reclaimed (no page
  cache, no swap).
- The tmpfs is minimal: no symlinks, hard links, xattrs, ACLs, sparse holes,
  quotas, or full permission enforcement. Owner is the single kernel credential.
- Directory creation modes still come through a VFS interface without a mode
  argument; the existing Linux `/tmp` override reports directories below `/tmp`
  as `0700`. `fchmod` remains a no-op at the Linux ABI.
- `MAP_SHARED` of a regular file still snapshots into the shared frame cache
  rather than mapping the tmpfs node's frames directly. It is coherent for
  mappings, forks, and read/write through the file, but costs one additional
  copy of the file's pages and requires the VFS shared lock.
- FAT files outside `/tmp` still cannot provide unlink-while-open data
  lifetime. The `FF_FS_LOCK=0` tradeoff remains: concurrent writers to the same
  FAT file are serialized by the VFS but FatFs per-handle caches are not a POSIX
  page cache.
- The AArch64 build includes and mounts the same tmpfs, but the current W3
  evidence and Wine runs are x86-64 only.
