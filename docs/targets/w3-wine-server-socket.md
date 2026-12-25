# W3: Wine server socket node and lock (observed)

> **Status (2026-12-25):** the AF_UNIX pathname socket node, server `lock`,
> console-stdio `SCM_RIGHTS`, local-socket transfer and directory-fd
> `SCM_RIGHTS` are implemented and probe-verified. On symlink kernel
> 2D02F45F... Wine gets past the DOS-drive/kernel32 failure: `wineboot --init`
> exits 0 and the launcher prints `linux-wine: W3 console probe exit 0`, but
> the Win32 marker (`wine wow64 console test PASS`) is absent because process
> startup failed with `sendmsg: Operation not supported` for a directory fd
> (fd=25, kind=1). Directory-fd `SCM_RIGHTS` is fixed in kernel 00510FD2... and
> the socket probe's directory marker passes; on W3 the SCM errors are gone,
> but `wineboot --init` now exits 53 with
> `wine: could not load kernel32.dll, status c0000135` and high-address fixed
> mmap failures (`hint=7ffffe7f0000`, `errno=22`). On mmap fix1 kernel
> `9EECF2F828CB718649763D880F115C97A800F79748738DC1313731259B13A66F` the first
> W3 mapping is rejected as a tracked `FILE_SHARED` overlap
> (`reason=file-shared`, `rflags=6`); fix2 kernel
> `B81AF1592E13E814425967DAFC7E136D5644C66BF1818287DE950444FE336DE3` clears that
> overlap (zero mmap failures/rejections in the fix2 W3 serial), but
> `wine: could not load kernel32.dll, status c0000135` still blocks wineboot. A
> loader-debug W3 run is pending; the kernel32 loader failure is outside the
> socket/SCM slice. `/tmp` is an
> in-memory tmpfs, so the 1,327,104-byte file-backed mapping failure remains
> gone. No Wine source patch is involved.

## Observed W3 sequence

| Kernel | Serial log | Observed result |
| --- | --- | --- |
| `build/x86-tmp-identity-kernel/kernel.elf` at the time of the 7F3B run (SHA `7F3B6637...2E4CCD`) | `build/qemu-x86-wayland-only-w3-state-7f3b.log` | Server dir `/tmp/.wine-0/server-0-e23` and `lock` exist, `lstat(socket)` = `-1/ENOENT`, and Wine prints `wineserver: error creating .../lock: No such file or directory` / `for some mysterious reason, the wine server never started.` This kernel **predates** the VFS socket-node code: `llvm-nm` on that image has no `vfs_socket_node_*` symbols (`vfs.c` was modified 16 s after the image was built). |
| `build/x86-tmp-identity-kernel/kernel.elf`, SHA `4871E83F7BE99BF1E118BD06E70318982B01AFF683009C73D7B0C07D61FDEE70` | `build/qemu-x86-wayland-only-w3-socket-4871.log` (SHA `058CCDC0...5169CD`) | Lock no longer fails; the socket node exists after both `wineboot` and the console proxy (mode `140600`, `uid=0`). W3 then fails in Wine's client at the shared-user-data remap: `linux mmap failed: stage=backing bytes=4096 hint=7ffe0000 flags=11 ... errno=22` and `0024:err:virtual:virtual_map_user_shared_data failed to remap the process USD: 0`. `linux-wine: W3 console probe FAILED`. |
| `build/x86-w3-kernel-socket2/kernel.elf`, SHA `950D3EE65F355A0A4683B7F1906AD218BD0D380E839BF6ABC0FDFD841B35D7F9` (4871 plus `fatfs_allocate` below) | `build/qemu-x86-wayland-only-w3-socket-950d.log` (SHA `A84B6C6C...661195`) | The 4,096-byte server temp mapping and the client `0x7ffe0000` `MAP_SHARED|MAP_FIXED` remap now succeed. `wineboot` advances to `Warning: could not find DOS drive for current working directory '/', starting in the Windows directory.` then `wine client error:24: sendmsg: Bad file descriptor`. The console proxy still logs `linux mmap failed: stage=backing bytes=1327104 hint=0 flags=1 pages=324 ... errno=22` and the same sendmsg error. `linux-wine: W3 console probe FAILED`. |
| `build/x86-w3-kernel-console/kernel.elf`, SHA `9A7CA01734B9B8C1D120A4E5DE545018055A7B861937BD8BF44BBEF8578524FF` (950D plus tmpfs `/tmp` and console-stdio SCM_RIGHTS) | `build/qemu-x86-wayland-only-w3-socket-console-9a7c.log` | Boot logs `storage: tmpfs mounted at /tmp`; `/tmp` state shows tmpfs inodes. The run has **no** `linux mmap failed` line and no 1,327,104-byte `stage=backing` error. Wine now fails later with `wine client error:24: sendmsg: Operation not supported` (console-stdio `SCM_RIGHTS`/console socket path). `/tmp` server dir, lock and socket node still exist. `linux-wine: W3 console probe FAILED`. |

The contradiction in the 7F3B log was therefore two independent issues:

1. **No socket node in that kernel.** The in-memory listener was bound, but
   the VFS layer had no `S_IFSOCK` entry, so `lstat("socket")` returned
   `ENOENT`. The failed 7F3B image was built just before the socket-node code
   landed, and it has no socket-node symbols.
2. **`lock` open `ENOENT` was not a cwd problem.** Directory identity and
   relative open/fork-cwd/fcntl all worked. FatFs with `FF_FS_LOCK=32` rejected
   a second writable open of the `lock` file while a wineserver still held it,
   returning `FR_LOCKED`, which the Linux open path reported as `ENOENT`.
   `FF_FS_LOCK=0` (steam-launch change, retained in the shared tree) and the
   rebuilt `fatfs.a` archives remove that rejection. `docs/linux-tmp.md`
   records the interim FAT tradeoff: unlink/rename of open FAT files is no
   longer rejected by FatFs.

The first fixed kernel (`4871E83F...`) already contains the socket-node code,
so the 7F3B `lstat(socket)` result is not evidence against the current socket
implementation.

After 9A7CA the remaining SCM_RIGHTS progression was: kernel `0A60EB9D...`
added local AF_UNIX socket-end transfer; W3 then reached the DOS-drive/kernel32
failure instead of `sendmsg: Operation not supported`. Kernel `2D02F45F...`
added symlink/readlink support and W3 reached `wineboot --init exit status 0`
plus the launcher marker `linux-wine: W3 console probe exit 0`, but the console
probe still failed on a directory-fd SCM_RIGHTS transfer
(`fd=25 kind=1`). Kernel `00510FD2...` implements directory-fd SCM_RIGHTS;
the socket probe directory marker passes, and on W3 the SCM errors are gone.
W3 then fails at `wine: could not load kernel32.dll, status c0000135` with
high-address fixed mmap failures (`hint=7ffffe7f0000`, sizes 4096, 1327104,
1572864, `errno=22`). The same 00510 kernel also passes the symlink-probe
regression (`build/qemu-x86-wayland-only-glibc-symlink-dirscm.log`, SHA-256
`FF6850B628860BFD35E3D03604862E411B5D9A007FAA2BA356E3D75912676790`).
On compat32's mmap fix1 kernel
`9EECF2F828CB718649763D880F115C97A800F79748738DC1313731259B13A66F` the
high-layout probe passes, but W3's 4096-byte mapping at `0x7ffffe7f0000` was
rejected as a tracked `FILE_SHARED` overlap (`reason=file-shared`,
`rflags=6`). The fix2 kernel
`B81AF1592E13E814425967DAFC7E136D5644C66BF1818287DE950444FE336DE3` clears that
overlap (zero `linux mmap failed`/`linux mmap fixed reject` lines in the fix2
W3 serial), but `wine: could not load kernel32.dll, status c0000135` still
blocks wineboot; a loader-debug W3 run is pending. See
[w3-wine-console.md](w3-wine-console.md) Attempts 6/7/8/9, the fix2 manual
serial `build/qemu-x86-wayland-only-w3-mmapfix2-b81a-manual.log`, the fix1
manual serial `build/qemu-x86-wayland-only-w3-mmapfix-9eec-manual.log`, and
the earlier `build/qemu-x86-wayland-only-w3-dirscm-0051c-manual.log`.

## AF_UNIX pathname socket-node implementation

The minimal POSIX view is implemented without a Wine patch:

- `kernel/src/storage/vfs.c`: a small synthetic node table (`vfs_socket_node_*`,
  32 entries) stores the normalized path, id and mode. `vfs_stat`, `vfs_chmod`
  and `vfs_unlink` consult it before the mount backend. `lstat`/`stat` report
  `S_IFSOCK` with the stored mode and the single-credential owner (`uid 0`).
  `chmod` changes the stored mode; `unlink` invalidates the entry.
- `kernel/src/storage/vfs.h`: declarations for the table helpers.
- `kernel/src/syscall/syscall.c` (`linux_local_socket_bind_name`,
  `linux_local_socket_connect`, `linux_local_socket_close`, plus the
  `thread_linux_socket_t` node fields): pathname `bind()` resolves the relative
  name against the process cwd, creates the node, then publishes the listener in
  the in-memory namespace. `connect()` requires the node to exist, then matches
  the listener by path (so an unlinked listener is no longer connectable while
  an open-but-unlinked listener may keep existing accepted peers). Node teardown
  on `close()` uses the stored node id, so a later bind at the same path is not
  disturbed by the old socket's close. A rebind drops stale namespace entries
  whose node no longer exists.

Compatibility notes: the node is not returned by `getdents64`; Wine's client
checks it with `lstat`/`stat` and `connect`, not by listing the server
directory. `bind()` uses mode `0777` and the OS has no umask; Wine immediately
calls `chmod("socket", 0600)`. `bind()` still adds its node without pre-checking
a real FAT file at the same path. These are documented limits of this minimal
slice.

### Socket probe (explicit markers)

Probe: `tests/linux_glibc_socket_probe.c`, built by
`scripts/build-linux-glibc-probe.ps1 -Dynamic -SocketProbe` into
`build/x86-glibc-socket-probe/glibc-socket-probe.elf`,
SHA-256 `EAC147D97569437D858960091BE8D7A83ECD58A931C2CD7A8F4E4226845649DF`.
Run on kernel `build/x86-w3-kernel-socket/kernel.elf` (SHA `2ABD88EB...`);
serial `build/qemu-x86-wayland-only-glibc-socket-node.log` (SHA
`2D4F86E3...E7879`). The same probe also passes on the final FAT-allocate
kernel `build/x86-w3-kernel-socket2/kernel.elf` (SHA `950D3EE6...D7F9`);
serial `build/qemu-x86-wayland-only-glibc-socket-node-950d.log` (SHA
`E5843ABE...4232`). Observed markers (first run):

```text
glibc socket probe: starting
glibc socket probe: bind/listen relative PASS
glibc socket probe: lstat/stat relative socket st_dev=0 st_ino=6003090817709768705 mode=140777 uid=0
glibc socket probe: bind lstat/stat S_IFSOCK owner PASS
glibc socket probe: socket chmod 0600 PASS
glibc socket probe: in-memory connect/accept PASS
glibc socket probe: absolute connect to relative bind PASS
glibc socket probe: unlink removes node and connect rejected PASS
glibc socket probe: rebind after unlink PASS
glibc socket probe: close removes node PASS
glibc socket probe: absolute bind/lstat/connect/unlink PASS
glibc socket probe: PASS
```

The QEMU wrapper exited with `Wayland=False` at the
150 s wait used for this probe run; the probe markers above are taken directly
from the serial before that, and are independent of the Wayland acceptance.

### SCM_RIGHTS: console stdio, local sockets and directory fds

Wine's process startup forwards initial stdio, a process-creation socketpair
end and a directory description over its AF_UNIX control stream. Three gaps
were fixed without Wine patches:

- **Console stdio (`0/1/2`)** has no `vfs_file_t`; it is represented by
  `stdio_open_mask`. `SCM_RIGHTS` now materializes `/dev/console` character
  file descriptions (`S_IFCHR`, mode `0620`) for those descriptors. The
  invalid-fd path still returns `EBADF`, and `/dev/null` remains
  `S_IFCHR`/`0666` with discard/EOF behavior.
- **Connected local AF_UNIX socket ends** are retained and transferred with
  `thread_linux_socket_t` references instead of returning `EOPNOTSUPP`.
- **Directory fds** are reference-counted `vfs_dir_t` handles. The pending
  SCM batch now retains the directory, the receiver installs it into
  `dir_fds`, and error/close paths release it with `vfs_closedir`.

Current probe binary:
`build/x86-glibc-socket-probe/glibc-socket-probe.elf`, SHA-256
`B0456E7BD761960149FDF8D68D3A3B48F5A1534656CC453A4D32420DA1526DF4`.
On kernel `build/x86-w3-kernel-dirscm/kernel.elf` (SHA-256
`00510FD232ADED0F5A73A3009DB4EBEB6AC5BA2653BCA70E9D582DDB37DB4EF9`)
the serial `build/qemu-x86-wayland-only-glibc-socket-node-dirscm.log` (SHA-256
`5EF9C1432C0D852CB79B6F6B45ADCEDF6C895B5C9963C5C8E8E5BB34196057E9`)
contains:

```text
glibc socket probe: SCM_RIGHTS stdio write PASS
glibc socket probe: SCM_RIGHTS stdio 0/1/2 PASS
glibc socket probe: SCM_RIGHTS invalid fd EBADF PASS
glibc socket probe: SCM_RIGHTS socket fd PASS
glibc socket probe: SCM_RIGHTS directory fd PASS
glibc socket probe: /dev/null unchanged PASS
glibc socket probe: PASS
```

The directory marker is the exact operation Wine needed: the 2D02 W3 run
failed with `linux SCM_RIGHTS send: unsupported fd=25 kind=1` (a directory
fd) → `Protocol error: process 0020: sendmsg: Operation not supported`.
The 2D02 run had already reached `wineboot --init exit status 0` and the
launcher marker `linux-wine: W3 console probe exit 0`, but the Win32 probe's
own `wine wow64 console test PASS` marker was still absent because of that
failed process startup. The console-probe evidence and the next run are
tracked in [w3-wine-console.md](w3-wine-console.md); the same document's
Attempt 7 records the directory-fd SCM result, the high-address mmap/kernel32
blocker on kernel 00510FD2, the no-watchdog manual harness, and the
seed-derived clean data disk used for the handoff.

### FAT `allocate` and the `/tmp` tmpfs

`kernel/src/storage/fatfs_vfs.c` implements `fatfs_allocate` and exposes it as
the FAT backend `.allocate` operation. `vfs_shared_get_pages()` requires a
regular-file backend with `allocate`; FAT previously lacked it, so every
file-backed `MAP_SHARED` of a regular FAT file (Wine's server temp files, and
the client shared-user-data mapping) failed with `EINVAL` at `stage=backing`.
`fatfs_allocate` extends an open FAT file to `offset + length` via
`fatfs_truncate`. In the 950D run this fixed the 4,096-byte server temp mapping
and the `0x7ffe0000` shared-user-data remap, but the 1,327,104-byte
file-backed shared mapping still failed.

That remaining case was a POSIX filesystem-semantics gap, not an mmap
problem: Wine creates/grows/ftruncates/unlinks its server temp files and then
maps the still-open descriptor `MAP_SHARED`. FAT cannot keep an unlinked
descriptor's data valid (see `docs/linux-tmp.md`). The `posix-tmpfs` slice now
mounts a minimal in-memory tmpfs at `/tmp`; `fatfs_allocate` is retained for
the remaining FAT mounts and the `vfs_shared_get_pages()` gate. On kernel
9A7CA the 1,327,104-byte mapping failure is gone.

## Wine server startup path (Wine 11.0 source)

Wine's initial (`wineboot`/probe) process uses `server_connect()` unless
`WINESERVERSOCKET` is already supplied:

1. `dlls/ntdll/unix/server.c:1402` `server_connect()` does
   `setup_config_dir()`, then `chdir(server_dir)`. If the server directory is
   missing it calls `start_server()`.
2. It stats `.` and requires mode `0700` and owner match
   (`server.c:1419-1421`).
3. It `lstat("socket")`s the relative server socket name
   (`server.c:1432`/`1436`). If absent it calls `start_server()` and retries up
   to six times.
4. It requires `S_ISSOCK(st.st_mode)` (or `S_ISFIFO`) at `server.c:1440`, checks
   ownership, then `connect()`s to the relative name `socket`
   (`server.c:1445-1460`).
5. On failure it calls `server_connect_error()` (`server.c:1468`), which opens
   the `lock` file and uses `fcntl(F_GETLK)` to produce a diagnostic.

The server side:

- `server/request.c` `open_master_socket()` calls `create_server_dir(1)`, then
  `acquire_lock()`.
- `acquire_lock()` creates the `lock` file, takes an `F_SETLK` write lock
  (`request.c:680-807`), unlinks any leftover `socket`, then:
  - `bind(fd, AF_UNIX, sun_path="socket")` (`request.c:820`)
  - `chmod("socket", 0600)` (`request.c:831`)
  - `listen(fd, 5)` (`request.c:832`)
- The socket is therefore a pathname Unix socket in the `server-<dev>-<ino>`
  directory; `socket_cleanup()` unlinks it on exit (`request.c:573-576`).

In the 4871 and 950D runs the server reached and passed the client `lstat` and
`connect` steps: the socket node is visible with `S_IFSOCK` and the process
continues into `virtual_map_user_shared_data()`. That function is called after
`server_init_process()` in `dlls/ntdll/unix/loader.c:1913-1916`, so the
subsequent USD failure is after a successful server connection.

## Remaining limits and follow-up

- **Resolved mapping slice:** the tmpfs at `/tmp` (kernel 9A7CA) removes the
  1,327,104-byte file-backed `MAP_SHARED` failure and the 4,096-byte USD
  remap works. The new Linux ABI probe is
  `tests/linux_glibc_shared_mmap_probe.c` (`-SharedMmapProbe`); see
  `docs/linux-tmp.md`. FAT files outside `/tmp` still have no POSIX
  unlink-while-open lifetime.
- **W3 console status:** directory-fd `SCM_RIGHTS` is fixed in kernel
  00510FD2... and the socket probe's `SCM_RIGHTS directory fd PASS` marker is
  observed. W3 now gets past all SCM_RIGHTS protocol errors, but
  `wineboot --init` exits 53 with
  `wine: could not load kernel32.dll, status c0000135`; the serial
  `build/qemu-x86-wayland-only-w3-dirscm-0051c-manual.log` showed high-address
  fixed mmap failures (`stage=address`, `hint=7ffffe7f0000`, sizes 4096,
  1327104, 1572864, `errno=22`). On mmap fix1 kernel `9EECF2F8...` the first
  W3 failure is diagnosed as a tracked `FILE_SHARED` overlap
  (`reason=file-shared`, `rflags=6`) at `0x7ffffe7f0000`; fix2 kernel
  `B81AF159...` clears that overlap (zero mmap failures/rejections in the fix2
  W3 serial), but kernel32 still fails. The fix2 W3 serial is
  `build/qemu-x86-wayland-only-w3-mmapfix2-b81a-manual.log`, SHA-256
  `8C62DB1525D75BBE5AE82D97F88FAFD3BB32CE2DA15B2FB9163F3A0AC63540D6`.
  A loader-debug W3 run is pending; this is outside the socket/SCM slice. The Win32 console
  `wine wow64 console test PASS` marker is still unobserved; W3 is not
  cleanly passed and SteamSetup is unsupported.
- `/tmp` is a minimal tmpfs, not the root FAT view; the Linux-ABI `/tmp`
  directory-mode override and `FF_FS_LOCK=0` remain. The tmpfs limits (64 MiB
  per file, no persistence, snapshot-based shared mappings) are recorded in
  `docs/linux-tmp.md`.
- `SO_PASSCRED`/`SCM_CREDENTIALS` are still not implemented (only
  `SO_PEERCRED`/`SCM_RIGHTS`); Wine ignored the `setsockopt` failure in these
  runs. `sock_init: ERROR in sock_check_pollhup()` is still printed and
  non-fatal.
- `sock_init`'s `poll`/`shutdown` semantic difference remains tracked.
- W5/W6, the console PE, SteamSetup, WoW64 and the GUI slice remain separate
  and unachieved.

## Reproduce

```powershell
# Kernel with socket nodes (and optionally fatfs_allocate):
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64-kernel-isolated.ps1 `
  -OutputDirectory build/x86-w3-kernel-socket2
# Socket probe:
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-glibc-probe.ps1 `
  -OutputDirectory build/x86-glibc-socket-probe -Dynamic -SocketProbe
# Probe run (the wrapper's Wayland acceptance needs longer than 150 s; the
# serial probe markers above are complete before that limit):
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 150 -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-w3-kernel-socket/kernel.elf `
  -LinuxSmokeImage build/x86-glibc-socket-probe/glibc-socket-probe.elf `
  -GlibcRuntimeDirectory build/x86-glibc-socket-probe/runtime `
  -MemoryMiB 2048 -StageLabel glibc-socket-node
# W3 run:
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 180 -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-w3-kernel-socket2/kernel.elf `
  -LinuxSmokeImage build/x86-wine-console-statediag/wine-console-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -DataDisk build/wine-wow64/w3-data-gpt.img -MemoryMiB 2048 `
  -StageLabel w3-socket-950d
```

Staged inputs: launcher `build/x86-wine-console-statediag/wine-console-launcher.elf`
SHA-256 `883269624D4A4FE198E5BD8DA9658A69F587C968EC1C8724C7FBF9B81F156386`;
runtime `build/wine-wow64/os-glibc-runtime`; data disk
`build/wine-wow64/w3-data-gpt.img` (mutable during Wine runs; current SHA-256
`157B3CC37C10B00126757694593047734E91B6B114798B166ADC0A067CE80E25`).
