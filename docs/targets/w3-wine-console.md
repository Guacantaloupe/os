# W3: first OS-side Wine 11.0 console attempt

> Status: **not yet a clean W3 console pass.** Latest update: 2026-12-25.
> Kernels in play: `B81AF159...` (fix2, high-address mmap),
> `2E7DF831...` (multi-region mprotect range split) and
> `24DE1A02...` (local-TLB invalidation). The mprotect range-splitting fix is
> validated: all kernelbase/kernel32 ntdll IAT protections, including the
> previously failing kernel32 ntdll range `0x6ffffff11000`, return result=0.
> The remaining ntdll IAT store fault (`c0000005` at `0x6ffffff71e84`) after a
> successful mprotect was traced to a stale local read-only TLB entry: the
> x86-64 `protect_user_range()` updated PTEs and IPI'd other CPUs but skipped
> local `invlpg`. compat32 built and probe-validated the TLB fix.
>
> On TLB-fixed kernel 24DE1A02 the normal minimal W3 run reaches and passes all
> kernelbase/kernel32/services IAT protections (no mprotect failures), and the
> child progresses past the services IAT protection, but the parent wineboot
> still fails `kernel32 c0000135` / exit 53 and the console probe later fails,
> ending `W3 console probe FAILED`; no Win32 marker. A TLB-fixed minimal
> diagnostic (serial SHA `D3A81BED...`) confirmed services.exe no longer hits
> the ntdll c0000005 / `start_services_process Unexpected termination`; the
> 5-minute `__wineboot_event` wait timeout remained the sole observed W3 gate,
> for both the parent (wait 0x102 at tick 365.410) and the console probe (wait
> 0x102 at tick 782.320). Several DIAGNOSTIC-ONLY timeout-extended Wine runs
> were then tested (not baseline evidence): a full-rebuild 30-minute package
> (`7407fffa...`) was much slower and never reached services IAT by 36 min even
> exclusively (parent timed out; contaminated and clean-exclusive runs); the
> HYBRID package (baseline package + only timeout-30m ntdll.so, image
> `2089b9a2...`) reached services IAT at ~5m19s but its parent 30-minute wait
> still timed out (serial `7C0F178...`); the HYBRID 60-minute binary-patched
> ntdll (image `823b478a...`) also reached services IAT at ~5m but its 60-minute
> parent wait timed out at ~69m (serial `A1180618...`). The console probes were
> stopped after the parent outcomes per lead direction. Timeout extension alone
> is therefore not the fix; startup is too slow for wineboot to complete. The
> lead is pivoting to a startup-performance investigation (VMM/I/O/wait cause)
> with wine-services. CONTROL-5m was not run. The full profile remains blocked
> until minimal produces the actual `wine wow64 console test PASS`; that marker
> remains unobserved. SteamSetup remains unsupported.

This is an attempt report for the W3 slice, not a support claim and not a passed
gate. No Wine source was patched; the procfs/readlink, layout-slice, `/tmp`
identity, socket-node and FAT changes were kernel-side work by the respective
slices, recorded below.

## Staged inputs

| Input | Path | SHA-256 / identity |
| --- | --- | --- |
| Wine package | `build/wine-wow64/wine-11.0-wow64-console-only.tar.gz` | `eba55a6d22f40737d768430c3d869168ef7039f28750fd12cd7111df0b1d860f` |
| OS data disk (768 MiB ext4, OS_DATA GPT) | `build/wine-wow64/w3-data-gpt.img` | `58678aca6ef3d587c4e67454e345abad6a1e3e521c7f569e7d289404477d6e82` |
| Wine + probe seed image | `build/wine-wow64/w3-data-seed.img` | `983e081d63bba38dac866ac950dc88c41cf8195702025a60806d50771ed0f147` |
| Ext4 image manifest | `build/wine-wow64/w3-data-manifest.txt` | 3,581 entries |
| W3 static Linux launcher (clean) | `build/x86-wine-console-probe/wine-console-launcher.elf` | `3c118d5201243ae9e68048e8b20e83351b162212c219bc42c7d08d101526bfe0` |
| W3 static Linux launcher (Wine debug) | `build/x86-wine-console-debug/wine-console-launcher.elf` | `279e1fbb79c5f7cceb1ec80f8668c9a5dc443b3f6ac32e22eaf4195d710cb8ba` |
| Kernel used for the second attempt | `build/x86-w3-kernel/kernel.elf` | `804ce3f884e4c274326e749ecf30d91df29020adcd2302440375b89a2b5965fb` |

The data disk image is written during Wine runs, so the table hash is the
initially seeded image. The attempts in "Attempt 4" used the diagnostic
launcher `build/x86-wine-console-statediag/wine-console-launcher.elf`
(SHA-256 `883269624D4A4FE198E5BD8DA9658A69F587C968EC1C8724C7FBF9B81F156386`)
and `build/wine-wow64/os-glibc-runtime`; the post-run data image hash observed
after the 950D run was
`157B3CC37C10B00126757694593047734E91B6B114798B166ADC0A067CE80E25`.
The latest W3 runs (Attempts 6/7) use the prefix-cleaning statediag launcher
SHA-256 `C4E83B987F656D303AA1C7C58713D9358BDEA44B7ADB6831719F764921948D93`
and kernel `00510FD2...`; see below.

The data disk contains:

- `/data/system/wine/11.0/` — the complete built Wine 11.0 console-only tree,
  including both `x86_64-windows` and `i386-windows` PE modules.
- `/data/tests/wine-console-x86_64.exe` — the pinned console probe.
- `/data/users/w3/wineprefixes/w3/` — the prefix directory. It was created by
  the launcher and by Wine's first-run path; no pre-initialized registry files
  were seeded.
- `/data/users/w3/{tmp,run}/` — per-user temporary and runtime directories.

The Wine package's `bin` symlinks (`wineboot`, `winecfg`, etc. pointing to
`wine`) were materialized as copies of `bin/wine` because the host ext4 image
tool only accepts regular files and directories. `wineboot` therefore behaves
like the normal installed symlink when invoked as `/data/system/wine/11.0/bin/wineboot`.

The launcher is a static glibc ELF (no `PT_INTERP`) booted as the OS
`linux:smoke` module. It creates `/tmp` and the prefix directories, sets
`WINEARCH=wow64`, `WINEPREFIX`, `WINESERVER`, `WINEDLLPATH`, `HOME`, `PATH`,
`TMPDIR`, `XDG_RUNTIME_DIR`, then runs:

1. `/data/system/wine/11.0/bin/wineboot --init` via fork/exec/wait;
2. `/data/system/wine/11.0/bin/wine /data/tests/wine-console-x86_64.exe`;
3. `/data/system/wine/11.0/bin/wineserver -k` for cleanup.

The launcher and probe are test harnesses only. They do not unpack or copy
SteamSetup.

## glibc runtime and Wine Unix dependencies

Runtime modules staged as Limine `lib:<name>` modules under `/lib`:

- glibc 2.39 (`libc6 2.39-0ubuntu8.14`, Ubuntu noble pinned packages):
  `ld-linux-x86-64.so.2`, `libc.so.6`, `libm.so.6`, `libdl.so.2`,
  `libpthread.so.0`, `librt.so.1`, `libresolv.so.2`.
- `libgcc_s.so.1` from **Ubuntu Base 24.04.5**:
  - package `libgcc-s1`, version `14.2.0-4ubuntu2~24.04.1` (amd64, source
    package `gcc-14`);
  - Ubuntu Base capture: `build/wine-builder/ubuntu-base-24.04.5-base-amd64.tar.gz`
    (SHA-256 `e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86`),
    member `usr/lib/x86_64-linux-gnu/libgcc_s.so.1`;
  - exact `.deb`: `libgcc-s1_14.2.0-4ubuntu2~24.04.1_amd64.deb`, SHA-256
    `AA7FADBE33B78BCF99885318040601C550C208929565B179891D9A3CC2AA68CD`,
    from
    `https://launchpadlibrarian.net/843554443/libgcc-s1_14.2.0-4ubuntu2~24.04.1_amd64.deb`.
    Its `data.tar.zst` payload member `usr/lib/x86_64-linux-gnu/libgcc_s.so.1`
    has SHA-256
    `d93224d2b0dab4247598be683adca02f5cf00586f99c187579cd7e92058fb7cb`;
  - staged file SHA-256:
    `d93224d2b0dab4247598be683adca02f5cf00586f99c187579cd7e92058fb7cb`;
  - staged path: `build/wine-wow64/os-glibc-runtime/glibc-libgcc_s.so.1`;
  - the Ubuntu Base member and the pinned `.deb` payload have the same hash.
    See [glibc-runtime-closure.md](glibc-runtime-closure.md).

Wine ELF `DT_NEEDED` closure from
`build/wine-wow64/logs/console-only/elf-needed.txt` (all installed Unix
libraries, not only the console path):

| NEEDED library | Direct dependants |
| --- | --- |
| `libc.so.6` | 34 files, including `bin/wine`, `bin/wineserver`, `x86_64-unix/ntdll.so`, `x86_64-unix/win32u.so` |
| `ntdll.so` | 24 files, including `win32u.so` |
| `win32u.so` | `winevulkan.so`, `wineps.so`, `opengl32.so` |
| `libm.so.6` | 2 files, including `ntdll.so`/`win32u.so` |
| `libgcc_s.so.1` | `x86_64-unix/ntdll.so` |
| `libresolv.so.2` | `x86_64-unix/dnsapi.so` |

`libresolv.so.2` is staged for the Wine Unix closure but was not necessarily
loaded by the console path. `libdl.so.2`, `libpthread.so.0` and `librt.so.1`
are glibc 2.39 compatibility DSOs staged for `dlopen`/TLS paths (see the
separate runtime closure work). The console path needs at least
`ld-linux-x86-64.so.2`, `libc.so.6`, `libm.so.6` and `libgcc_s.so.1`.

After `libgcc_s.so.1` was added, **no other Wine ELF `DT_NEEDED` library is
missing** from the staged `/lib` namespace: the complete external NEEDED set is
`libc.so.6`, `libm.so.6`, `libgcc_s.so.1`, `libresolv.so.2` plus the Wine
internal `ntdll.so` and `win32u.so`. `ld-linux-x86-64.so.2` is the `PT_INTERP`.
No NSS module (for example `libnss_files.so.2`) is in `DT_NEEDED`; `HOME`, `USER`
and `TMPDIR` are supplied by the launcher so the console path does not depend on
`getpwuid`/NSS. If a future path calls `getpwuid` without those variables, a
POSIX NSS view may become an additional runtime requirement.

## Attempt 1 — kernel built before readlink

The first run used a kernel built at 21:56:00, before the uncommitted
procfs/readlink code landed in `kernel/src/syscall/syscall.c` at 21:57:54.

Serial log: `build/wine-wow64/w3-serial-first-missing-readlink.log`.

Relevant result:

```text
linux-wine: launcher start
linux-wine: /tmp mkdir result=0 errno=0 (ok)
linux-wine: prefix directories ready
linux-wine: running wineboot --init: /data/system/wine/11.0/bin/wineboot
wine: cannot get path to ntdll.so
linux-wine: wineboot --init exit status 1
linux-wine: running x86_64 console probe: /data/system/wine/11.0/bin/wine
wine: cannot get path to ntdll.so
linux-wine: x86_64 console probe exit status 1
linux-wine: W3 console probe FAILED
```

`ntdll.so` loaded through `WINEDLLPATH`, but ntdll's `init_paths()` failed
because glibc 2.39 `realpath()` calls `readlink` for each component and the
kernel had no `readlink`/`readlinkat` syscall handler. This was fixed by the
concurrent, uncommitted procfs/readlink work (it also added
`thread_set_linux_exec_path` for `/proc/self/exe`). The second attempt used
that code.

## Attempt 2 — procfs/readlink kernel (pre-layout-slice)

Kernel: working tree at HEAD `776a8a1c` plus the uncommitted
procfs/readlink/process-metrics work; built at 21:58:46. Later commits
`c4ccbd36`/`07fd6c0f` pin the glibc runtime/libgcc closure and its gate but do
not change the stack/mmap code; the current tree was at `07fd6c0f` during the
server-directory investigation. Launcher: debug build with default Wine debug
output. Serial log: `build/wine-wow64/w3-serial-debug-shared-user-data.log`.

The launcher and `/data` mount succeeded. Wine then failed before the Wine
server, prefix creation or `/tmp` permission check:

```text
linux-wine: launcher start
linux-wine: /tmp mkdir result=0 errno=0 (ok)
linux-wine: prefix directories ready
linux-wine: running wineboot --init: /data/system/wine/11.0/bin/wineboot
preloader: Warning: failed to reserve range 0000000000110000-0000000068000000
linux mmap failed: stage=page-tables bytes=16711680 hint=7f000000 flags=4032 pages=4080 regions=1 mapped_pages=256 brk_pages=0 global_pages=9533 pmm_used=12060 pmm_total=497047 errno=12
preloader: Warning: failed to reserve range 000000007f000000-000000007fff0000
err:virtual:map_fixed_area mmap error Invalid argument for 0x7ffe0000-0x7ffe1000, unix_prot 0x1
err:virtual:virtual_alloc_first_teb wine: failed to map the shared user data: c000000d
linux-wine: wineboot --init exit status 1
...
linux-wine: running x86_64 console probe: /data/system/wine/11.0/bin/wine
preloader: Warning: failed to reserve range 0000000000110000-0000000068000000
linux mmap failed: stage=page-tables bytes=16711680 hint=7f000000 flags=4032 pages=4080 regions=1 mapped_pages=256 brk_pages=0 global_pages=9661 pmm_used=12189 pmm_total=497047 errno=12
preloader: Warning: failed to reserve range 000000007f000000-000000007fff0000
err:virtual:map_fixed_area mmap error Invalid argument for 0x7ffe0000-0x7ffe1000, unix_prot 0x1
err:virtual:virtual_alloc_first_teb wine: failed to map the shared user data: c000000d
linux-wine: x86_64 console probe exit status 1
linux-wine: W3 console probe FAILED
```

Both the clean and debug launchers fail identically; `WINEDEBUG=-all` simply
suppressed the `err:virtual` lines.

## Attempt 3 — layout slice + dirfd normalization

Kernel: `build/x86-w3-kernel-layout/kernel.elf`, SHA-256
`3f19401ef7f6aad9a69b740c5f01fe79444c57072a0b0fc1c8e2aec24e91df2d`, built at
22:53:54 from the tree at HEAD `d90df6d6` plus the uncommitted layout slice and
the `linux_copy_path_at` dirfd normalization (zero-extended `AT_FDCWD`).
Serial log: `build/wine-wow64/w3-serial-layout-slice.log` (33,335 bytes,
SHA-256 `46066876f0c5924e4f010341451439ad1d9f86ae557423e29806dd8fe6309c31`).
Same staged data disk, debug launcher and glibc runtime as Attempt 2. The
runner's warm Wayland QMP acceptance did not complete (`Wayland=False`) and the
wrapper exited 1; the W3 result is read from the serial markers above, before
that and independent of the Wayland test.

The boot-time layout selftests passed:

```text
linux layout: lazy PROT_NONE/MAP_NORESERVE reservation PASS (base=1000000000 bytes=67ef0000)
linux layout: MAP_FIXED_NOREPLACE EEXIST-on-collision/free-map PASS
linux layout: MAP_FIXED commit/mprotect/munmap of lazy reservation PASS
```

The earlier blockers are gone. There is no `wine: cannot get path to ntdll.so`,
no `err:virtual:...shared user data` failure, no warning for the
`0x7f000000-0x7fff0000` range, and no dirfd `EBADF` failure. `/tmp` is created
by the launcher (`mkdir` result 0), and Wine reaches the Wine server.

### Remaining preloader warning (non-fatal)

> **Resolved by a later loader-policy slice.** Static PIE images (`ET_DYN` with
> no `PT_INTERP`, the `wine-preloader` form) now load at
> `ELF64_STATIC_PIE_BASE = 0x555555554000`; dynamic PIE/interpreter bases stay
> `0x40000000`/`0x60000000`. A W3 rerun with
> `build/x86-w3-kernel-preloader/kernel.elf` has zero `preloader: Warning` /
> `linux mmap failed` lines and advances to the `/tmp` `fcntl` lock failure.
> See [wine-preloader-layout.md](wine-preloader-layout.md). The text below is
> retained for provenance.

```text
linux mmap failed: stage=address bytes=1743716352 hint=110000 flags=4032 pages=425712 regions=1 mapped_pages=0 brk_pages=0 global_pages=11450 pmm_used=14012 pmm_total=497045 errno=22
preloader: Warning: failed to reserve range 0000000000110000-0000000068000000
```

It appears once for `wineboot --init` and once for the console probe. The range
is the preloader's low-memory reservation `0x110000-0x68000000`; the remaining
failure is at the `address` stage with `EINVAL`.

Cause: `lib/wine/x86_64-unix/wine-preloader` is an ELF PIE (`ET_DYN`). The OS
Linux ELF loader maps PIE images at `ELF64_PIE_BASE = 0x40000000`
(`kernel/src/arch/x86_64/elf.c`), which lies inside the requested
`0x110000-0x68000000` range. The new lazy-fixed path rejects a reservation that
would overlap an ELF mapping
(`fixed && lazy_mapping` → `linux_x86_64_user_gap_state` must be all free).
This is a loader-policy issue (where the PIE preloader is placed), not an
`mmap` missing-feature issue anymore. Wine treats this warning as non-fatal and
continues to the Wine server. No loader-policy change was made in this rerun.

### Next exact failure — POSIX permission check on /tmp

Both Wine invocations, and the final `wineserver -k`, end at the same check:

```text
sock_init: ERROR in sock_check_pollhup()
wineserver: /tmp/.wine-0 must not be accessible by other users
linux-wine: wineboot --init exit status 1
...
wineserver: /tmp/.wine-0 must not be accessible by other users
linux-wine: x86_64 console probe exit status 1
...
wineserver: /tmp/.wine-0 must not be accessible by other users
linux-wine: W3 console probe FAILED
```

The failing path is the **base server directory `/tmp/.wine-0`**, not yet the
per-prefix `/tmp/.wine-0/server-<dev>-<ino>` directory. The launcher created
`/tmp` as a directory on the root FAT. Wine's server calls `mkdir(..., 0700)`
for `/tmp/.wine-0`, but FAT directories report mode `0755`
(`fatfs_mode_from_attrs` in `kernel/src/storage/fatfs_vfs.c`), so
`create_dir()` rejects it at its `st_mode & 077` check. The Wine server and
prefix were never initialized. The prefix-local redirection question is
addressed in the next section: stock Wine has no env/config/CLI override.

### Other non-fatal diagnostics observed

- `sock_init: ERROR in sock_check_pollhup()` comes from the Wine server's
  `socketpair`/`shutdown`/`poll` probe (`server/sock.c`); it falls back to
  `SOCK_SHUTDOWN_EOF` and is non-fatal, but it indicates a Unix-socket
  `poll`/`shutdown` semantic difference to track.
- Wine's address probing produces many
  `linux mmap noreplace miss: stage=address ... hint=<very high> ... errno=22`
  lines. These are out-of-range `MAP_FIXED_NOREPLACE` probes (hints such as
  `0x8000000000000000`) and did not stop startup. The in-range collision
  selftests returned `EEXIST` and passed.

## Root causes / missing OS interfaces (pre-layout-slice history)

Items 1-3 were addressed by the layout slice and the Attempt 3 rerun; item 4 is
now the observed failure. The details remain for provenance.

1. **Linux stack occupies the Windows low-address range.**
   `kernel/include/abi/linux_stack.h` defines 128 stack pages and
   `kernel/src/arch/x86_64/elf.c` sets `ELF64_STACK_TOP = 0x80000000`. The ELF
   stack is therefore `0x7ff80000-0x80000000`. Wine's x86-64 preloader reserves
   `0x7f000000-0x7fff0000`, and Wine requires its shared user data page at
   `0x7ffe0000`. Both overlap the OS Linux stack. The first preloader warning
   is for `0x110000-0x68000000`; the second warning and the shared-user-data
   failure correspond to this collision. A real Linux stack lives high in
   canonical user space; the low 2GiB region must be left to the Windows
   process layout for Wine.
2. **`MAP_FIXED_NOREPLACE` is not accepted.**
   Wine's `anon_mmap_tryfixed()` uses `MAP_FIXED_NOREPLACE` (0x100000) when it
   is defined. The x86-64 mmap `allowed_flags` in `kernel/src/syscall/syscall.c`
   omits it, so the mapping returns `EINVAL`; this is the `Invalid argument`
   for `0x7ffe0000-0x7ffe1000`. Even after moving the stack, this flag must be
   supported (or Wine must be proven to fall back without it).
3. **Large `PROT_NONE`/`MAP_NORESERVE` reservations are not lazy and have a
   128MiB per-mapping limit.** `LINUX_MMAP_MAX_PAGES` is 32768 (128MiB); Wine's
   preloader asks for a ~1.6GiB reservation `0x110000-0x68000000`. The 16MiB
   reservation at `0x7f000000` fails in `stage=page-tables` with `ENOMEM`.
   These reservations must not eagerly allocate physical pages/page tables, and
   the OS must tolerate the Windows address-space reservation sizes.
4. **POSIX `/tmp` is required for unmodified Linux Wine.** In the layout-slice
   rerun this is the observed failure: Wine 11.0 stops at
   `wineserver: /tmp/.wine-0 must not be accessible by other users`. The
   launcher created `/tmp` on the root FAT; FAT directories report mode `0755`
   (`fatfs_mode_from_attrs`), while Wine's base server directory must be mode
   `0700` and owned by the user. The current `/proc/mounts` text lists
   `/tmp tmpfs`, but there is no actual tmpfs or POSIX `/tmp` mount. Wine has no
   env/config/CLI redirection for this path; see the server-directory
   investigation below.

In Attempt 2 (before the layout slice), the Wine server and prefix were never
reached. The `wineserver -k` step failed with
`wineserver: open /data/users/w3/wineprefixes/w3: Bad file descriptor` because
the prefix was never initialized by the failed Wine process.

## Server-directory redirection investigation

Question: can Wine 11.0's server directory be redirected away from `/tmp`
without a kernel mount, using an environment variable, configuration, or
wineserver option?

**No, not in the stock Linux Wine 11.0 build.** Evidence from the pinned source:

- **Client side** (`wine-11.0/dlls/ntdll/unix/server.c`,
  `init_server_dir()`, lines 1304-1312) computes:

  ```c
  #ifdef __ANDROID__
      asprintf(&dir, "%s/.wineserver/server-%llx-%llx", config_dir, dev, ino);
  #else
      asprintf(&dir, "/tmp/.wine-%u/server-%llx-%llx", getuid(), dev, ino);
  #endif
  ```

  Linux takes the `/tmp` branch. The same directory is used for the
  `WINESERVERSOCKET`-less connection and its mode checks
  (`st.st_uid == getuid()` and `(st.st_mode & 077) == 0`, lines 1420-1421).
- **Server side** (`wine-11.0/server/request.c`, `create_server_dir()`,
  lines 597-670) independently derives the same path. `WINEPREFIX` is used
  only to open the prefix and obtain its `st_dev`/`st_ino`; the base directory
  is still `/tmp/.wine-<uid>` on non-Android builds (lines 643-654). The server
  creates that directory with mode 0700 and rejects an existing directory whose
  owner/mode is wrong (`create_dir()`, lines 575-590).
- The server always binds its AF_UNIX socket to the relative name `socket`
  inside that server directory (`server/request.c`, `open_master_socket()`,
  around lines 842-855). `WINESERVERSOCKET` only lets a process that already
  has a connected descriptor skip the client-side `server_connect()` call; the
  wineserver process still creates and uses the `/tmp` directory.
- No environment variable controls the server directory. Searches of the Wine
  source show no use of `TMPDIR`, `XDG_RUNTIME_DIR`, or a server-dir override
  in `dlls/ntdll/unix/server.c` or `server/request.c`. `TMPDIR` is used by
  build tools (`tools/tools.h`) and for temporary files, not for the Wine
  server directory.
- `wineserver` has no directory option. Its usage lists only `-d`, `-f`,
  `-h`, `-k`, `-p`, `-v`, and `-w` (`server/main.c`). There is no `--socket`,
  `--server-dir`, or `--prefix` option.
- The only other non-test `/tmp` occurrence in the wine-11.0 runtime sources
  is `tools/tools.h`'s `TMPDIR` fallback for build tools; a `wineps.drv` string
  is PostScript matrix text, not a path. `dlls/ntdll/unix/server.c` and
  `server/request.c` are the only server-directory sites.
- The `__ANDROID__` branch is the only stock prefix-local alternative
  (`<prefix>/.wineserver/server-...`), and it is compiled out for Linux.

Consequences:

1. **A POSIX `/tmp` view is the clean requirement** for unmodified upstream
   Wine 11.0 on Linux. It must support directories with owner/mode 0700 (and
   the AF_UNIX socket operations the current in-memory socket namespace
   already supports).
2. The only non-kernel-mount alternative is a **source patch + rebuild**:
   change both the client `init_server_dir()` and server `create_server_dir()`
   to use the prefix-local `.wineserver` location (the existing Android path),
   then rebuild and repackage at least `ntdll.so` and `wineserver`. This is a
   Wine source divergence, not an env/config switch. Defining `__ANDROID__`
   globally is not a clean substitute because it would enable unrelated Android
   code paths. It would avoid `/tmp` for Wine but would not help X11, XWayland,
   D-Bus or other Unix programs that also expect a POSIX `/tmp`.
3. A user-space `/tmp -> /data/tmp` symlink is not a workaround in this OS yet:
   the Linux ABI currently has no `mount`, `chroot`, `pivot_root`, or symlink
   creation syscall, and `/` is a FAT volume with fixed directory modes. An
   `LD_PRELOAD` path-rewriting shim could theoretically rewrite libc path
   calls in both processes, but it is not a supported Wine configuration and
   would have to intercept `stat`, `mkdir`, `chdir`, `lstat`, `open`, and
   `connect`/socket path handling consistently in the client, server and child
   processes. It is not recommended as a compatibility-gate solution.

**Recommendation:** implement the POSIX `/tmp` interface (the general G3
runtime requirement), rather than carry a Wine-specific server-directory patch.
No kernel changes were made during this investigation.

## Attempt 4 — `/tmp` identity, FF_FS_LOCK and the AF_UNIX socket node

The `/tmp/.wine-0` permission check and the `chdir did not end up in
/tmp/.wine-0/server-0-e23` identity check were addressed by the `/tmp` mode
override, the stable FAT inode fallback for path vs. descriptor stat, and the
`getcwd` ABI fix (see [linux-tmp.md](../linux-tmp.md)). The next state
diagnostic run, on the kernel SHA `7F3B6637...2E4CCD`, showed:

```text
linux-wine: state after wineboot base (/tmp/.wine-0) mode=040700 ...
linux-wine: state after wineboot server-0-e23 (/tmp/.wine-0/server-0-e23) mode=040700 ...
linux-wine: state after wineboot lock-0-e23 (/tmp/.wine-0/server-0-e23/lock) mode=100644 ...
linux-wine: state after wineboot socket-0-e23 (/tmp/.wine-0/server-0-e23/socket) lstat=-1 errno=2
wine: for some mysterious reason, the wine server never started.
wineserver: error creating /tmp/.wine-0/server-0-e23/lock: No such file or directory
```

Two independent causes, both diagnosed and fixed:

1. That kernel was built at 23:48:02, 16 s before the VFS socket-node code
   landed; `llvm-nm` shows no `vfs_socket_node_*` symbols, so `lstat("socket")`
   could not see the in-memory listener.
2. The `lock` `ENOENT` was not a cwd/relative-path failure. FatFs with
   `FF_FS_LOCK=32` rejected the second writable open of the already-open lock
   (`FR_LOCKED`, reported by the Linux open path as `ENOENT`). steam-launch
   changed `FF_FS_LOCK=0` in `third_party/fatfs/include/ffconf.h` and rebuilt
   the x86_64/AArch64 `fatfs.a` archives. The tradeoff (unlink/rename of open
   FAT files no longer rejected by FatFs) is recorded in `docs/linux-tmp.md`.

The socket-node slice added a synthetic `S_IFSOCK` VFS node table used by
`vfs_stat`/`vfs_chmod`/`vfs_unlink`, and wired AF_UNIX pathname `bind`/
`connect`/`close` to it. The Linux ABI probe
`tests/linux_glibc_socket_probe.c` now passes all its explicit markers under
the OS; full evidence is in
[w3-wine-server-socket.md](w3-wine-server-socket.md).

| Kernel | Serial log | Observed W3 result |
| --- | --- | --- |
| `7F3B6637...2E4CCD` (pre-socket-node) | `build/qemu-x86-wayland-only-w3-state-7f3b.log` | Lock `ENOENT`; `socket` `lstat=-1`; server never started. |
| `build/x86-tmp-identity-kernel/kernel.elf`, SHA `4871E83F7BE99BF1E118BD06E70318982B01AFF683009C73D7B0C07D61FDEE70` (socket node + `FF_FS_LOCK=0`) | `build/qemu-x86-wayland-only-w3-socket-4871.log`, SHA `058CCDC094C80B56E0F0B0F59CCEC8D15EDEE9A77082DFFCDA0B07DD635169CD` | Lock and socket now work: the post-run state shows `socket` mode `140600`, `uid=0`, and Wine gets past server connect. `wineboot` and the console proxy then fail at the shared-user-data remap: `linux mmap failed: stage=backing bytes=4096 hint=7ffe0000 flags=11 ... errno=22`, `0024:err:virtual:virtual_map_user_shared_data failed to remap the process USD: 0`. `linux-wine: W3 console probe FAILED`. |
| `build/x86-w3-kernel-socket2/kernel.elf`, SHA `950D3EE65F355A0A4683B7F1906AD218BD0D380E839BF6ABC0FDFD841B35D7F9` (4871 plus FAT `allocate`) | `build/qemu-x86-wayland-only-w3-socket-950d.log`, SHA `A84B6C6CEA124C1A3E25452E6D175C41401A777BF71DF54229DC947676661195` | The 4,096-byte server temp mapping and the `0x7ffe0000` shared-user-data remap now succeed. `wineboot` advances to `Warning: could not find DOS drive for current working directory '/', starting in the Windows directory.` then `wine client error:24: sendmsg: Bad file descriptor`. The console proxy still logs `linux mmap failed: stage=backing bytes=1327104 hint=0 flags=1 pages=324 ... errno=22` and the same sendmsg error. `linux-wine: W3 console probe FAILED`. |
| `build/x86-w3-kernel-console/kernel.elf`, SHA `9A7CA01734B9B8C1D120A4E5DE545018055A7B861937BD8BF44BBEF8578524FF` (950D plus tmpfs `/tmp` and console-stdio `SCM_RIGHTS`) | `build/qemu-x86-wayland-only-w3-socket-console-9a7c.log` | `/tmp` is now tmpfs (`storage: tmpfs mounted at /tmp`); there is no `linux mmap failed` line, so the 1,327,104-byte mapping no longer blocks. Wine now fails at `wine client error:24: sendmsg: Operation not supported` (socket/SCM slice). `wineboot`/console still status 1; W3 not passed. |

### Attempt 5 — file-backed `MAP_SHARED` of unlinked temp files (resolved by tmpfs)

`kernel/src/storage/fatfs_vfs.c` gained `fatfs_allocate` (exposed as the FAT
backend `.allocate`), extending an open FAT file to the requested range through
`fatfs_truncate`. `vfs_shared_get_pages()` requires a regular-file backend with
`allocate`; FAT lacked it, so every file-backed `MAP_SHARED` of a regular FAT
file failed with `EINVAL` at `stage=backing`. This fixed the 4,096-byte server
temp mapping and the client shared-user-data remap in the 950D run.

The remaining 1,327,104-byte mapping also failed at `stage=backing` with
`EINVAL` on the FAT `/tmp`. The cause was FAT's inability to keep an unlinked
open file's data valid: Wine's server creates, grows, truncates, unlinks and
then maps its temp files. FatFs only persists an open file's start cluster and
size on `f_sync`/`f_close`; an unsynced unlink leaks the chain, while a synced
unlink frees it and makes the still-open multi-cluster descriptor unreadable
(and leaked clusters can be reused by later files). The `posix-tmpfs` slice
now mounts a minimal in-memory tmpfs at `/tmp`; `/tmp` is no longer the root
FAT view. On kernel
`build/x86-w3-kernel-console/kernel.elf` (SHA-256
`9A7CA01734B9B8C1D120A4E5DE545018055A7B861937BD8BF44BBEF8578524FF`) the serial
`build/qemu-x86-wayland-only-w3-socket-console-9a7c.log` logs
`storage: tmpfs mounted at /tmp`, has no `linux mmap failed` line and no
1,327,104-byte `stage=backing` error. Wine then fails later at
`wine client error:24: sendmsg: Operation not supported` (console-stdio
`SCM_RIGHTS`/console socket path, socket slice). W3 is still not passed; the
console probe marker remains unobserved. See
[linux-tmp.md](../linux-tmp.md) and
[`tests/linux_glibc_shared_mmap_probe.c`](../../tests/linux_glibc_shared_mmap_probe.c).

## Attempt 6 — symlink/readlink and SCM_RIGHTS directory transfer

After the tmpfs run (9A7CA), the next W3 failure was
`wine client error:24: sendmsg: Operation not supported` while Wine started a
process. The diagnostic kernel showed the unsupported descriptor was a
connected AF_UNIX socketpair end (`kind=2`), and later a directory descriptor
(`kind=1`). Kernel `0A60EB9D...` added local-socket fd transfer; W3 then got
past all SCM_RIGHTS errors but failed to find a DOS drive and to load kernel32
(`wine: could not load kernel32.dll, status c0000135`), because Wine creates
`dosdevices/c:` and `dosdevices/z:` as symbolic links. Prefix cleanup also
mattered: the shared data disk retained an empty `dosdevices` from earlier
attempts, so the launcher now removes the prefix contents
(`remove_tree`/`clean_directory`) and lets Wine perform first-run
initialization.

The symlink slice implemented:

- VFS `vfs_symlink`, `vfs_readlink`, `vfs_resolve_path` and backend ops;
  lwext4 `ext4_fsymlink`/`ext4_readlink` (with the nested mount-lock fix in
  `third_party/lwext4/src/ext4.c`).
- x86-64 `symlink` (88), `symlinkat` (266), `readlink`/`readlinkat`, and
  follow-final resolution for stat/statx/open and friends while `lstat`,
  `readlink`, unlink/rename/mkdir keep the final component unresolved.
- A probe `tests/linux_glibc_symlink_probe.c` (`-SymlinkProbe`). On kernel
  `build/x86-w3-kernel-symlink/kernel.elf`, SHA-256
  `2D02F45F09B7C824F8F9361A91FBE8D4481DC88352DDF2F8E6C933DBCBBCA887`,
  serial `build/qemu-x86-wayland-only-glibc-symlink14.log` (SHA-256
  `B804D7A56FC30397A96332AC7E9F81D2B20BBD2FFAB5C13472D3E8CAE11FBFBA`),
  prints `glibc symlink probe: PASS` with all follow/readlink/dir/absolute/
  dangling/loop/error/unlink markers. The earlier intermittent follow failure
  was a resolver bug: the scratch candidate buffer did not copy the resolved
  prefix, so its leading `/` could be stale heap; fixed before the 2D02 build.

W3 attempt on kernel 2D02 with the prefix-cleaning statediag launcher
(SHA-256 `C4E83B987F656D303AA1C7C58713D9358BDEA44B7ADB6831719F764921948D93`):
serial `build/qemu-x86-wayland-only-w3-symlink-2d02.log` (SHA-256
`28BD51E55331D23BE236913A7F6FD632E01972DBCAD9C4DEE39B459F6DD0CB07`).
Observed: `prefix cleaned for first-run initialization`,
`wineboot --init exit status 0`, server dir/lock/socket present, no
DOS-drive/kernel32 error, `x86_64 console probe exit status 0` and final
launcher marker `linux-wine: W3 console probe exit 0`. However, the Win32
marker `wine wow64 console test PASS` is absent and the serial shows:

```text
linux SCM_RIGHTS send: unsupported fd=25 kind=1 socket_backend=-1 pipe_end=-1
Protocol error: process 0020: sendmsg: Operation not supported
wineserver -k exit status 1
```

The launcher's final marker only reflects the Wine loader exit status; the
Win32 probe did not complete. Directory-fd support was then implemented in
`thread_linux_fd_batch_t`, `linux_local_socket_rights_from_control` and the
receive/close paths. On kernel
`build/x86-w3-kernel-dirscm/kernel.elf` (SHA-256
`00510FD232ADED0F5A73A3009DB4EBEB6AC5BA2653BCA70E9D582DDB37DB4EF9`) the
socket probe serial `build/qemu-x86-wayland-only-glibc-socket-node-dirscm.log`
(SHA-256 `5EF9C1432C0D852CB79B6F6B45ADCEDF6C895B5C9963C5C8E8E5BB34196057E9`)
marks `glibc socket probe: SCM_RIGHTS directory fd PASS` alongside the earlier
stdio/socket/invalid-fd markers.

## Attempt 7 — directory-fd SCM and the high-address mmap blocker

With kernel `00510FD2...` (directory-fd SCM) the SCM_RIGHTS protocol errors are
gone and Wine process startup gets past the directory descriptor. The standard
`-WaylandOnly` runs could not be used to completion: stage `w3-dirscm-0051`
(serial SHA-256
`717727CFECFBEA43DB2F0C0A764567446B44BD529EAC7E43566AC8B3D2865C98`)
ended at about 154 s with no launcher marker and no Wayland failure marker;
its last line was the high-address mmap line below, and the QEMU termination
was not attributed to the kernel. Stage `w3-dirscm-0051b` (serial SHA-256
`5AAC0C07901D05A5943A03D247E7CA9A083F9F3D7E06A325773E943947397E4F`) was
killed by the runner when the stale Wayland compositor demo in the staged ESP
(SHA-256 `831429F9...`) failed the xdg-decoration smoke; the fixed demo is
SHA-256 `300D7D1C4544D12D1647772D83AE725BEDCE0D4EE032BE49DB802B64F414EA5D`.
W3 was still inside `wineboot --init` at that point.

A manual boot of the same staged ESP/kernel/launcher (no Wayland acceptance
watchdog and no QMP injection) was then observed to completion of wineboot:
serial `build/qemu-x86-wayland-only-w3-dirscm-0051c-manual.log`, SHA-256
`4D5621BC881067FE02E6D09D291D179FFF502496BE432DADCA42967A0BE572A1`.
The VM ran 01:39:55–01:52:59 and was stopped after capture; QEMU stderr and
stdout were empty, and the first run's early exit did not recur. Wine then
reported:

```text
wine: could not load kernel32.dll, status c0000135
linux-wine: wineboot --init exit status 53
linux-wine: wineboot status=53
...
linux mmap failed: stage=address bytes=1327104 hint=7ffffe7f0000 flags=32 ... errno=22
linux mmap failed: stage=address bytes=1572864 hint=7ffffe7f0000 flags=32 ... errno=22
```

The first of these high-address failures (`bytes=4096`, `flags=4032`) also
appeared during the console-probe startup and did not stop the VM. No
`wine wow64 console test PASS` marker was produced. The failing fixed mappings
are at `0x7ffffe7f0000`, above `LINUX_MMAP_TOP`; this is the next W3 blocker
and is in the mmap/preloader-layout area, not the symlink or SCM_RIGHTS code.

No other independent W3 kernel blocker was found in this serial: there are no
`SCM_RIGHTS`/`Protocol error` lines (the `fd=25 kind=1` failure is gone), the
boot logs `storage: tmpfs mounted at /tmp`, `lwext4: journal recovery and
startup PASS`, the prefix-cleanup marker, and the `/tmp/.wine-0`
server directory/lock/socket are present. The remaining W3 failure is the
mmap/kernel32 pair above. The built-in Win32 PE smoke also passed in this
boot (`Windows PE -> msvcrt -> kernel32 malloc/free/string ABI PASS`), which
confirms the rebuilt lwext4 archives are consistent with kernel 00510FD2. The
Wayland xdg-decoration/ping failures and
`sock_init: ERROR in sock_check_pollhup()` are unrelated non-W3 noise. QEMU
stdout/stderr were empty and the process was stopped by us after capture, so
no autonomous QEMU exit code was available; the first 00510 run's early exit
did not recur in the 13-minute manual boot.

The manual harness used for this capture is
`build/run-w3-manual-esp.ps1`; it boots an already staged ESP with the same
QEMU devices/drives and no Wayland acceptance watchdog or QMP injection:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build/run-w3-manual-esp.ps1 `
  -EspDirectory build/wayland-only-w3-dirscm-0051b-esp `
  -DataDisk build/wine-wow64/w3-data-gpt-clean.img `
  -SerialLog build/qemu-x86-wayland-only-w3-compat-manual.log
```

The clean data disk generated from the seed for this handoff is
`build/wine-wow64/w3-data-gpt-clean.img`, SHA-256
`22D7ED558EFF3AD89186EF085D441BCCE99A099F5AC7DDB0ADF65F66AEE500AC`.

Kernel 00510FD2 also passes the symlink-probe regression: serial
`build/qemu-x86-wayland-only-glibc-symlink-dirscm.log`, SHA-256
`FF6850B628860BFD35E3D03604862E411B5D9A007FAA2BA356E3D75912676790`, with all
markers through `glibc symlink probe: PASS`. This closes the stable-kernel
regression record for the symlink slice on the directory-fd SCM kernel.

The mutable `build/wine-wow64/w3-data-gpt.img` was interrupted mid-wineboot
several times (post-run SHA-256 `7A629F4EBFAD3096146C2625251745FFC9488ED3D00754465D3F026F0EF35CBC`);
the pristine seed `build/wine-wow64/w3-data-seed.img` remains SHA-256
`983E081D63BBA38DAC866AC950DC88C41CF8195702025A60806D50771ED0F147`.
Use a fresh GPT image generated from the seed for the next clean W3 attempt.

## Attempt 8 — mmap fix1 and FILE_SHARED overlap at the high address

Kernel `build/x86-mmap-high-fix1/kernel.elf` (SHA-256
`9EECF2F828CB718649763D880F115C97A800F79748738DC1313731259B13A66F`)
carries compat32's general multi-region `MAP_FIXED` replacement and the
unmanaged-VMM preflight. The mmap high-layout probe with that kernel passes all
markers (`mmap high layout probe: PASS`). A manual W3 run with the clean
seed-derived data disk and the existing launcher/runtime printed the new
fixed-map diagnostic for the first W3 failure:

```text
533: linux mmap fixed reject: hint=7ffffe7f0000 bytes=4096 flags=4032 reason=file-shared region=7ffffe7f0000 pages=1 rflags=6
534: linux mmap failed: stage=address bytes=4096 hint=7ffffe7f0000 flags=4032 pages=1 regions=139 mapped_pages=5944 ... errno=22
```

So the general multi-region fix is working (the probe passes), but at W3 the
4096-byte mapping at `0x7ffffe7f0000` overlaps a tracked
`FILE_SHARED|SHARED` region (`rflags=6`) that the old code deliberately
rejected. compat32 is implementing `MAP_FIXED` replacement/splitting of
`FILE_SHARED` tracked regions for fix2 (unmap target pages, retain
`backing_file` for right fragments, adjust `file_offset`, release
`backing_file` when fully covered). W3 is not passed and no
`wine wow64 console test PASS` marker has been observed. Serial:
`build/qemu-x86-wayland-only-w3-mmapfix-9eec-manual.log`, SHA-256
`4DDEDD8BBD0BE8428C8094C3962DFF200A04276E70D2307A78F14795821736D1`.
The run was stopped after the diagnostic; the next W3 rerun waits on fix2.

## Attempt 9 — mmap fix2 clears the high-address overlap; kernel32 still missing

Kernel `build/x86-mmap-high-fix2/kernel.elf` (SHA-256
`B81AF1592E13E814425967DAFC7E136D5644C66BF1818287DE950444FE336DE3`)
adds `MAP_FIXED` replacement/splitting of tracked `FILE_SHARED` regions. The
standalone high-layout probe passes on this kernel. A manual W3 run with the
fresh seed-derived clean2 disk and the staged fix2 ESP produced:

- serial `build/qemu-x86-wayland-only-w3-mmapfix2-b81a-manual.log`, SHA-256
  `8C62DB1525D75BBE5AE82D97F88FAFD3BB32CE2DA15B2FB9163F3A0AC63540D6`,
  603 lines;
- **zero** `linux mmap failed` and **zero** `linux mmap fixed reject` lines:
  the `0x7ffffe7f0000` file-shared overlap is cleared and only the expected
  `MAP_FIXED_NOREPLACE` misses remain;
- remaining failure: `wine: could not load kernel32.dll, status c0000135`
  (line 552) and `linux-wine: wineboot --init exit status 53`; the console
  probe starts at line 565 but no `wine wow64 console test PASS` was printed
  before the run was stopped. The QEMU stdout/stderr logs were empty; the exit
  code was unavailable after the external stop.

The mmap fixes are no longer the active W3 blocker. The kernel32/loader
failure is under investigation with a diagnostic launcher built with
`WINEDEBUG=+loaddll,+module,err+all` (launcher SHA-256
`4B431CABA075CD30CE79CB60D45B498D452036B883BAFA54457580EEDA4072AE`;
ESP `build/wayland-only-w3-loaderdebug-4b43-esp`; fresh clean3 disk
`build/wine-wow64/w3-data-gpt-clean3.img`, SHA-256
`8D3733229321377405E148F8C55FCAD8DAA6A7908850C4B04B5F0AF47EDF4664`).
The loader-debug run completed (Attempt 10); the normal non-debug and WHPX
controls are recorded in Attempts 12 and 14.

## Attempt 10 — loader-debug W3: boot-event timeout, not a missing kernel32 file

Diagnostic launcher `build/x86-wine-console-loaderdebug/wine-console-launcher.elf`
(SHA-256 `4B431CABA075CD30CE79CB60D45B498D452036B883BAFA54457580EEDA4072AE`)
with `WINEDEBUG=+loaddll,+module,err+all`; fix2 kernel, ESP
`build/wayland-only-w3-loaderdebug-4b43-esp`, clean3 disk
`8D3733229321377405E148F8C55FCAD8DAA6A7908850C4B04B5F0AF47EDF4664`.
The manual QEMU run produced serial
`build/qemu-x86-wayland-only-w3-loaderdebug-4b43-manual.log`, SHA-256
`0955CF6A71905ACABFAC9BF9BB0EA8747D2352FE52499C13EEDD31CB6E42E551`
(1,660 lines; QEMU stdout/stderr empty; stopped after the final marker):

```text
924:  0024:err:environ:run_wineboot boot event wait timed out
981:  0024:warn:module:load_dll Failed to load module L"kernel32.dll"; status=c0000135
983:  linux-wine: wineboot --init exit status 53
1465: 003c:err:environ:run_wineboot boot event wait timed out
1528: 003c:warn:module:load_dll Failed to load module L"kernel32.dll"; status=c0000135
1530: linux-wine: x86_64 console probe exit status 53
1531: linux-wine: console status=53
1546: linux-wine: W3 console probe FAILED
```

The module trace shows other processes loading `kernel32.dll` successfully
(for example process 002c) and starting `services.exe` (0034); the failing
0024/003c processes load kernel32 only after their 5-minute `run_wineboot`
wait times out. The file is not missing; the timeout is the immediate cause.
No `wine wow64 console test PASS` occurred.

## Attempt 11 — targeted event-debug: parent waits, child waits for services

Launcher SHA-256
`03286F05B309723ED6FFA59013D8233F2F3B3C26C50A42119D2004A66BF1D273`
with `WINEDEBUG=+sync,+wineboot,+service,+process`; fix2 kernel, ESP
`build/wayland-only-w3-eventdebug-0328-esp`, clean4 disk
`98486A85E29722F94355837C726E93D895DDCAA49EEB3AB8EE52AA8E002A05EF`.
Serial `build/qemu-x86-wayland-only-w3-eventdebug-0328-manual.log`, SHA-256
`5FA059349CF99B8A86FCC5B760ABD5BFD7ADDC83D08F99953CD4CA5309F6B95A`
(625 lines; stopped after the parent failure; the console probe had started at
line 606 but did not run to completion):

```text
459: 0024:trace:sync:NtCreateEvent ... name L"\\KernelObjects\\__wineboot_event" ...
486: 0024:trace:sync:NtWaitForMultipleObjects ... timeout -300.0000000
548: 002c:trace:sync:NtCreateEvent ... name L"\\KernelObjects\\__wineboot_event" ...
586: 002c:trace:sync:NtCreateEvent ... name L"__wine_SvcctlStarted" ...
587: 002c:trace:sync:NtWaitForMultipleObjects ... handles {0x30, 0x2c}, timeout (infinite)
589: 0024:trace:sync:NtWaitForMultipleObjects -> 0x102
590: 0024:err:environ:run_wineboot boot event wait timed out
593: wine: could not load kernel32.dll, status c0000135
594: linux-wine: wineboot --init exit status 53
```

The parent 0024 creates the boot event and waits 300 s for it or the child
process; the child wineboot 002c starts `services.exe` (PID 0030/TID 0034) and
waits on the services-started event/process. In this window no `NtCreateEvent`
from 0034 for `__wine_SvcctlStarted` and no `NtSetEvent` for it or for
`__wineboot_event` appeared, and there was no service-channel progress: services
had not reached its SetEvent point before the parent timed out. The wait
primitive itself returned the correct timeout status (`0x102`); this is not a
lost event signal.

## Attempt 12 — normal non-debug control confirms the timeout is not debug-only

Official fix2 ESP (launcher SHA-256
`C4E83B987F656D303AA1C7C58713D9358BDEA44B7ADB6831719F764921948D93`), clean5
disk `B3ACC6875908816712EFEB239B89F8B43D2D824D52DF8A3A443DA523872636AE`.
Serial `build/qemu-x86-wayland-only-w3-normal-fix2-manual.log`, SHA-256
`6D5B61383888CB0001A60E6AF9E8725F3E52C25E1D92F039334EC86C59666287`
(640 lines; QEMU 02:53:21–03:08:04):

```text
552: wine: could not load kernel32.dll, status c0000135
553: linux-wine: wineboot --init exit status 53
623: wine: could not load kernel32.dll, status c0000135
624: linux-wine: x86_64 console probe exit status 53
625: linux-wine: console status=53
638: linux-wine: W3 console probe FAILED
```

No `linux mmap failed`/`linux mmap fixed reject` lines and no Win32 marker.
The wineboot failure occurred about 7 minutes after QEMU start, consistent with
the 5-minute boot-event timeout plus startup/module load. Normal non-debug and
debug runs fail at the same gate.

## Attempt 13 — longer TCG event-debug: services eventually signals, after the parent timeout

Same event-debug launcher/ESP, clean6 disk
`561AAA02137B06BA610BBA2C28B7EF659560202A7024A6134D05AADF388AC447`.
Serial `build/qemu-x86-wayland-only-w3-eventdebug2-0328-manual.log`, SHA-256
`5999771221B911FC6B9103CE8300488BBF224E753E35CB713B0E1230670D6D83`
(745 lines; QEMU 03:09:04–03:23:26):

- line 589/590: the parent 0024's 300 s wait returns `0x102` and logs
  `run_wineboot boot event wait timed out`; line 593 kernel32 failure and line
  594 `wineboot --init exit status 53`.
- line 628/629: the console probe 003c opens `__wineboot_event` and waits with
  the same 300 s timeout; line 724/725 its wait returns `0x102` and logs the
  timeout; line 728 kernel32 failure, 729 `x86_64 console probe exit status 53`,
  730 `console status=53`, 743 `W3 console probe FAILED`.
- line 635: services.exe 0034 creates `__wine_SvcctlStarted`; lines 637–644 log
  `scmdatabase_load_services Loading service L"Tcpip"` and config; lines
  652/661 set the service event; line 662 the wineboot child 002c's wait
  returns 0. This happened roughly 8–9 minutes after QEMU start, i.e. after the
  parent's 5-minute timeout.
- After line 662 the child wineboot started `rundll32.exe` and
  `explorer.exe /desktop`; no final `SetEvent(__wineboot_event)` or
  `wineboot:Operation done` was observed before the run was stopped.

The event/wait interface is working: the waits time out correctly and the
service event signal is observed. The interval before the first service-channel
message is dominated by services/wineboot initialization; the loader-debug
attempt shows services.exe still loading modules (through `setupapi.dll`) after
the parent's 5-minute timeout. The service DB/RPC/start signal phase itself is
short (lines 637–662). No internal services timeout was observed; the only
5-minute wait is Wine's `run_wineboot` parent wait. No Win32 console marker was
produced.

## Attempt 14 — WHPX acceleration: OS boots, natural timeout still hits

The manual harness now supports `-Accel tcg|whpx` (default `tcg`); the fix2 W3
full profile was rerun under `-accel whpx` with clean7 disk
`76DF85D336F3E6854E57B49C37C77EEA05F39E79598375DEABDEEE38C356EC0E`.
QEMU started 03:23:57 and was stopped 03:33:01. QEMU stderr contained only the
benign `host doesn't support requested feature: CPUID[eax=80000001h].ECX.svm`
warnings and `Ignoring request for interrupt vector 0`; there was no WHPX
initialization failure. Serial
`build/qemu-x86-wayland-only-w3-whpx-b81a-manual.log`, SHA-256
`D24DDDE78AE8A495AB4D20BDB826256E8A9F0825DD696CAFE7940BB34FDBB4C7`
(598 lines):

```text
528: wine: could not load kernel32.dll, status c0000135
529: linux-wine: wineboot --init exit status 53
581: wine: could not load kernel32.dll, status c0000135
582: linux-wine: x86_64 console probe exit status 53
583: linux-wine: console status=53
596: linux-wine: W3 console probe FAILED
```

WHPX moved the wineboot failure earlier (about 5m17s after QEMU start versus
about 7m13s for the TCG control) but still missed the natural 5-minute
`run_wineboot` window; the console probe also failed. No mmap failures and no
`wine wow64 console test PASS`.

## Attempt 15 — minimal profile and mandatory kernel boot modules

The first pruned minimal profile (20 module pairs) removed the Windows PE
smoke modules and `osapp:hello` along with the Wayland/demo suite. A WHPX run
panicked at `kernel/src/main.c:867` with `missing Windows PE EXE/DLL smoke
images` (serial `build/qemu-x86-wayland-only-w3-minimal-whpx-b81a-manual.log`,
SHA-256 `24BD4B64B3354ED71ECE76B3030698BFC8ED02E2F5B5E9017B347FB9F960D4AF`,
17 lines). The next attempt restored those modules but still lacked the UART
driver/manifest; it panicked at `kernel/src/main.c:3628` (`driver manager
failed to start UART manifest`, serial
`build/qemu-x86-wayland-only-w3-minimal2-whpx-b81a-manual.log`, SHA-256
`7A269CCA1D386EC09CEE2761E7CC6EFE2F6AF97E076C82A7201FBDD660EA18C5`,
line 287) after the W3 launcher had started. The fixed kernel unconditionally
requires the Windows PE smoke modules, UART driver+manifest, `osapp:hello`,
`user:root`/`supervisor`/`driver-control`, `linux:smoke`, the AHCI
driver+manifest, and the mlibc/glibc runtime; the fs demo volumes are optional
but were retained for the base VFS. The corrected minimal profile keeps 31
module pairs (32 verified paths) and removes only the optional
Wayland/Mesa/demo/welcome/input-method/autostart, mlibc-app and cherryusb
suite. Mandatory kernel selftests remain.

## Attempt 16 — minimal3 normal WHPX run: early wineboot/console failure

Corrected minimal profile, normal official launcher, clean9 disk SHA-256
`524ACB53BF3AE79A0C77DBA4155C4CCEB6951D00038135CF8B1F6855FD131840`.
QEMU started 03:37:48.54 and was stopped 03:43:46.99. Serial
`build/qemu-x86-wayland-only-w3-minimal3-whpx-b81a-manual.log`, SHA-256
`4F7CE7665483364B9C5A3FDB4927DA0F21D86A55C90F88A9CB802C48FFDC10B4`
(447 lines). Markers:

```text
333: linux-wine: running wineboot --init: /data/system/wine/11.0/bin/wineboot
377: wine: could not load kernel32.dll, status c0000135
378: linux-wine: wineboot --init exit status 53
430: wine: could not load kernel32.dll, status c0000135
431: linux-wine: x86_64 console probe exit status 53
432: linux-wine: console status=53
445: linux-wine: W3 console probe FAILED
```

Line 333 was present by 03:37:56; line 377 appeared between 03:39:45 and
03:40:49; the console-probe failure appeared between 03:42:15 and 03:43:18.
Both processes fail roughly 2–3 minutes after start, not at the 5-minute
timeout. No mmap failures, no kernel panic, and no `wine wow64 console test
PASS`.

## Attempt 17 — timestamp minimal diagnostic finds a child wineboot crash

Timestamp diagnostic launcher SHA-256
`36DC62F2A7164CB4061A754F5186CE36274E5CEF2D0A7715331B6EF6884C11BF`
(`WINEDEBUG=+timestamp,+module,+wineboot,+service,+sync,+process,err+all`);
minimal timestamp ESP; clean10 disk SHA-256
`0AB9B45C6E08DB85E84546A7BCB0A1E4D1ED3ECBD354777B66DB45561FBD8067`.
QEMU 03:44:29.83–03:48:09.19. Serial
`build/qemu-x86-wayland-only-w3-tsdebug-whpx-b81a-manual.log`, SHA-256
`8A6DCC24B1561687EF8CE3FC3D68CA9F65997BE46A6AE693038DB2D062F87249`
(527 lines):

```text
409:  80.670:0024:trace:sync:NtWaitForMultipleObjects ... handles {0x4, 0x10}, timeout -300.0000000
436: 134.950:002c:trace:module:load_dll looking for L"ntdll.dll" in (null)
437: 134.950:002c:trace:module:load_dll Found L"C:\\windows\\system32\\ntdll.dll" for L"ntdll.dll" at 00006FFFFFF40000, count=2
438: 134.950:002c:err:seh:NtRaiseException Unhandled exception code c0000005 flags 0 addr 0x6ffffff71e84
439: 134.970:0024:trace:sync:NtWaitForMultipleObjects -> 0x1
464: wine: could not load kernel32.dll, status c0000135
465: linux-wine: wineboot --init exit status 53
477: linux-wine: running x86_64 console probe: /data/system/wine/11.0/bin/wine
```

The earliest divergence is a child wineboot crash/exit: the parent wait returns
the child-process handle (`0x1`), not 0 (event signaled) and not `0x102`
(timeout). The child has just mapped kernel32/kernelbase and resolved ntdll; it
never reaches services, explorer or any display-startup path. At tick 134.950
child TID 002c raises an unhandled c0000005 at `0x6ffffff71e84`, and parent TID
0024's wait returns `0x1` at 134.970. The parent then fails kernel32 and
wineboot exits 53.

## Attempt 18 — crash-site disassembly points at the PE IAT/mprotect path

The fault PC `0x6ffffff71e84` is ntdll base `0x6ffffff40000` plus RVA
`0x31e84`. Disassembly of the staged ntdll (SHA-256
`1485BB336873346CF9352BA43818168E50AD6C0A729CD1FCBAAF9A7CF7FB28B0`) shows:

```text
170031e7f: e8 9c aa ff ff   call 0x17002c920 <find_ordinal_export>
170031e84: 48 89 45 00      mov qword ptr [rbp], rax
```

This is the IAT thunk store in Wine's `import_dll`/import fixup
(`dlls/ntdll/loader.c:1230`). The virtual trace (Attempt 20) places the crash
immediately after a sequence of IAT unprotect/restore calls: kernelbase's
ntdll IAT (`0x6fffffe3c5a0`, RVA `0x9C5A0`, size `0xd80`), kernel32's
kernelbase IAT (`0x6ffffff103c0`, RVA `0x403C0`, size `0x1910`), and then
kernel32's ntdll IAT (`0x6ffffff11cd8`, RVA `0x41CD8`, size `0x3d8`). The
crash follows the last call. `import_dll` calls `NtProtectVirtualMemory` for
each IAT range before writing but ignores the returned status. The write fault
is consistent with that last protect not making both IAT pages writable.
Kernel32's 123 ntdll imports are all by-name (`llvm-readobj --coff-imports`);
`find_named_export` calls `find_ordinal_export`, so the call site is the
inlined by-name path rather than an ordinal-import anomaly.

The kernel x86-64 mprotect handler returns `-EINVAL` when a range overlaps
tracked mappings but is not wholly inside one, `-EACCES` for `FILE_SHARED`
writes without backing-file permission, and can fail in
`vmm_protect_linux_user_range`. Any such failure would be silently ignored by
Wine and lead to exactly this write fault. The +virtual trace captured the
exact range (Attempt 20); the lead/compat32 accepted the multi-region
range-splitting hypothesis and compat32 is implementing range splitting. This
is not a missing event and not a display-startup failure; it occurs before
services and explorer. The full-profile 5-minute timeout and this minimal child
crash remain separate issues.

## Attempt 19 — compositor-only minimal control

The compositor-only minimal profile
(`build/wayland-only-w3-minimal-compositor-b81a-esp`, 33 verified paths) adds
`user:os-wayland-compositor` to the corrected minimal profile. The compositor
binary is the same 831429F9... build used as the Wayland demo (SHA-256
`831429F9FC8BB0626CA1370BC6C5CCD73876889F2E11C3C6622C49AEAB07D27E`); its
`DT_NEEDED` libraries are only mlibc `libpthread.so`/`libc.so`/`libm.so`, so
no Mesa/EGL modules were added. It uses the normal official launcher and clean11
disk SHA-256
`B6DB1406EB1F7751B3B8E0FA047B724280D2D38E9039BBF7960B4E30ABB153C0`.
QEMU started 03:53:43. The run still failed early:

```text
393: wine: could not load kernel32.dll, status c0000135
394: linux-wine: wineboot --init exit status 53
406: linux-wine: running x86_64 console probe: /data/system/wine/11.0/bin/wine
```

The same kernel32/wineboot-exit-53 failure occurred between 03:55:29 and
03:56:09, roughly 2–3 minutes after wineboot start. Adding the persistent
compositor did not remove the crash; it is not a missing-display dependency.
The console probe also failed early at lines 446–448 (kernel32 c0000135,
console probe exit 53, console status 53), and line 461 logged
`linux-wine: W3 console probe FAILED`. Serial SHA-256
`055611723666FCCFD0E0ABF406C3F4D8A68E951E89F5C0D80F6DC7A1162F1B32`
(463 lines; QEMU 03:53:43.69–03:58:12.55); no Win32 marker.

Also staged for the next diagnostic: a lighter virtual-trace minimal ESP
(`build/wayland-only-w3-minimal-virtualdebug-b81a-esp`, launcher SHA-256
`146B1C92AE7950282624B7D8644985EAAE7DF3FCA23A55CE8758388005BF71D9`,
`WINEDEBUG=+timestamp,+virtual,+wineboot,+sync,+process,err+all`, no +module)
on clean12 disk SHA-256
`BFF281D151EC938A3C5E1704CA8CFC9D17FC0471B5DE7A7ED6053D901372218A`
(32 paths).

## Attempt 20 — virtual-debug minimal trace: last unprotect before the crash

Launcher SHA-256
`146B1C92AE7950282624B7D8644985EAAE7DF3FCA23A55CE8758388005BF71D9`
(`WINEDEBUG=+timestamp,+virtual,+wineboot,+sync,+process,err+all`); ESP
`build/wayland-only-w3-minimal-virtualdebug-b81a-esp`; clean12 disk SHA-256
`BFF281D151EC938A3C5E1704CA8CFC9D17FC0471B5DE7A7ED6053D901372218A`.
QEMU 03:58:28.72–04:01:52.88. Serial
`build/qemu-x86-wayland-only-w3-virtdebug-whpx-b81a-manual.log`, SHA-256
`3916A8E81E5AB7D9DFAE962A1A90C1DF6F8B351AC2D7141AFF728F5782D79D67`
(696 lines):

```text
470:  92.850:002c:trace:virtual:NtProtectVirtualMemory 0xffffffffffffffff 0x6fffffe3c5a0 00000d80 00000004
480:  92.850:002c:trace:virtual:NtProtectVirtualMemory 0xffffffffffffffff 0x6fffffe3c000 00002000 00000002
488:  92.860:002c:trace:virtual:NtProtectVirtualMemory 0xffffffffffffffff 0x6ffffff103c0 00001910 00000004
498:  92.860:002c:trace:virtual:NtProtectVirtualMemory 0xffffffffffffffff 0x6ffffff10000 00002000 00000002
506:  92.860:002c:trace:virtual:NtProtectVirtualMemory 0xffffffffffffffff 0x6ffffff11cd8 000003d8 00000004
516:  92.880:002c:err:seh:NtRaiseException Unhandled exception code c0000005 flags 0 addr 0x6ffffff71e84
517:  92.900:0024:trace:sync:NtWaitForMultipleObjects -> 0x1
565: wine: could not load kernel32.dll, status c0000135
566: linux-wine: wineboot --init exit status 53
```

The addresses match: `0x6fffffe3c5a0` is kernelbase's ntdll IAT (RVA
`0x9C5A0`); `0x6ffffff103c0` is kernel32's kernelbase IAT (RVA `0x403C0`);
`0x6ffffff11cd8` is kernel32's ntdll IAT (RVA `0x41CD8`). The final unprotect
range `0x6ffffff11cd8-0x6ffffff120b0` crosses into page `0x6ffffff12000`; the
preceding restore at line 498 had made `0x6ffffff10000-0x6ffffff120000`
read-only. The write fault follows the final unprotect call at line 506. The
lead and compat32 accepted the multi-region mprotect range hypothesis, and
compat32 is implementing range splitting. No W3 marker.

## Attempt 21 — mprotect-fix minimal normal (2E7D): IAT points still missed

Official minimal launcher SHA-256 `C4E83B98...`; ESP
`build/wayland-only-w3-minimal-mprotectfix1-2e7d-esp`; fixed kernel SHA-256
`2E7DF831E1E6D39F91A84911445C324AB8AB9B1326DD82ED9ED6FD5389A5C952`;
clean13 disk SHA-256
`23DE0B369CCBB2345AF8ADCE82DF46B92FA51FF929B68CB7BDBFBB12C862FED7`.
QEMU 04:08:52.20–04:17:43.94. Serial
`build/qemu-x86-wayland-only-w3-minimal-mprotectfix1-whpx-manual.log`, SHA-256
`8C3A793AAEC1C6952D65026294452B7A627BE3BCD72F101CF7067AAB68DF8468`
(577 lines). Markers: 335 running wineboot; 445 `wine: could not load
kernel32.dll, status c0000135`, 446 `wineboot --init exit status 53`, 447
`wineboot status=53`; 458 console probe start; 559 kernel32, 560
`x86_64 console probe exit status 53`, 561 `console status=53`; 575 `W3 console
probe FAILED`. The kernelbase ntdll IAT protect `0x6fffffe3c000` succeeded
(line 428), but the kernel32 ntdll IAT protect `0x6ffffff11000` was not reached.
No nonzero mprotect results, no `linux mprotect failed`, no kernel panic, no
Win32 marker. This early failure led to the diagnostic below.

## Attempt 22 — mprotect-fix minimal diagnostic (2E7D): IAT protects succeed; services IAT write faults after mprotect

Diagnostic launcher SHA-256
`5A8E62FCB144A8135CE68F5B5958C03211E8F5BBA15BF505C3F84BDB051BC138`
(`WINEDEBUG=+timestamp,+virtual,err+all,+seh,+wineboot,+sync,+process`); ESP
`build/wayland-only-w3-minimal-mprotectfix1-diag-esp`; fixed kernel 2E7D;
same clean13 disk SHA-256 `23DE0B36...`. QEMU 04:18:06.105–04:32:48.216.
Serial `build/qemu-x86-wayland-only-w3-minimal-mprotectfix1-diag-whpx-manual.log`,
SHA-256 `73B7F87DA1EEF33D015267F1F066DA48014A2A5B3DFF7F8E97FB0F1DD6C78947`
(2861 lines). All tested IAT protections returned result=0: kernelbase
`0x6fffffe3c000` (lines 523/534), kernel32 kernelbase `0x6ffffff10000`
(543/554), kernel32 ntdll `0x6ffffff11000` (563/574), and services IAT
`0x6fffffce7000` (692/703 for the first child, and 1632 for the services child).
The parent wait returned `0x102` at tick 369.620 with
`err:environ:run_wineboot boot event wait timed out` (lines 1385/1386); the
child had started services.exe at tick 326.330 (line 1275). At tick 499.310 the
services child protected `0x6fffffce7fc0`/0xa0 to PAGE_READWRITE: kernel
mprotect `0x6fffffce7000` bytes=8192 prot=3 result=0 (line 1632) and the view
at line 1637 shows that page `c-rW-`; the next IAT store faulted:

```text
1641: 499.310:0034:trace:seh:dispatch_exception code=c0000005 (EXCEPTION_ACCESS_VIOLATION) flags=0 addr=00006FFFFFF71E84
1642: 499.310:0034:trace:seh:dispatch_exception  info[0]=0000000000000001
1643: 499.310:0034:trace:seh:dispatch_exception  info[1]=00006FFFFFCE7FC0
1644: 499.310:0034:trace:seh:dispatch_exception rip=00006ffffff71e84 rsp=00007ffffe1fddc0 rbp=00006fffffce7fc0 eflags=00010206
1665: 499.330:0034:err:seh:NtRaiseException Unhandled exception code c0000005 flags 0 addr 0x6ffffff71e84
1668: 499.390:002c:err:wineboot:start_services_process Unexpected termination of services.exe - exit code -1073741819
```

`info[0]=1` identifies a write fault at the just-protected IAT page, matching a
stale read-only local TLB entry; compat32 identified the missing local `invlpg`
in `protect_user_range` and built the TLB-fixed kernel. The parent then failed
kernel32 c0000135 / wineboot exit 53 (lines 1475/1476); the console probe 003c
also timed out (`0x102` at tick 770.270, lines 2477/2478), and the run ended
`W3 console probe FAILED` (line 2700). No Win32 marker.

## Attempt 23 — TLB-fixed minimal normal (24DE): IAT/services succeed, boot-event timeout remains

TLB-fixed kernel SHA-256
`24DE1A021E8D57B356001633756BBFBB9BDD0D443D4D321BD0EAA8E7CA35AA5F`;
official minimal launcher SHA-256 `C4E83B98...`; ESP
`build/wayland-only-w3-minimal-mprotecttlb-24de-esp`; fresh clean14 disk SHA-256
`7737258AF009DB821951291EE28DBBAFBDCA28E0BCA86374E960E3D5B92BA380`.
QEMU 04:44:27.477–05:01:23.655. Serial
`build/qemu-x86-wayland-only-w3-minimal-mprotecttlb-whpx-manual.log`, SHA-256
`1CF59B0DA394493BF56D7CCD7464E65D734281685BDC3E9355D3B300499D338D`
(746 lines). All IAT protections returned result=0, including kernelbase
`0x6fffffe3c000`, kernel32 kernelbase `0x6ffffff10000`, kernel32 ntdll
`0x6ffffff11000`, and services IAT `0x6fffffce7000` (lines 428–433, 465–466,
642–647, 688–689; restores all result=0). No nonzero mprotect results and no
kernel panic. The child progressed past the services IAT protection, but the
parent still failed:

```text
538: wine: could not load kernel32.dll, status c0000135
539: linux-wine: wineboot --init exit status 53
540: linux-wine: wineboot status=53
...
552: linux-wine: running x86_64 console probe: /data/system/wine/11.0/bin/wine
...
709: wine: could not load kernel32.dll, status c0000135
710: linux-wine: x86_64 console probe exit status 53
711: linux-wine: console status=53
725: linux-wine: W3 console probe FAILED
```

No Win32 marker. This is consistent with the boot-event timeout; WINEDEBUG=-all
suppresses `err:seh`, so a later child exit cannot be ruled out from this run
alone. The TLB fix removed the IAT write crash at the kernel level but not the
parent/console boot-event timeout; Attempt 24 confirms services.exe no longer
hits the ntdll c0000005 / `start_services_process Unexpected termination`.

## Attempt 24 — TLB-fixed minimal diagnostic (24DE): services IAT passes; only boot-event timeout remains

Diagnostic ESP `build/wayland-only-w3-minimal-mprotecttlb-diag-esp`; diagnostic
launcher SHA-256
`5A8E62FCB144A8135CE68F5B5958C03211E8F5BBA15BF505C3F84BDB051BC138`
(`WINEDEBUG=+timestamp,+virtual,err+all,+seh,+wineboot,+sync,+process`);
TLB-fixed kernel SHA-256
`24DE1A021E8D57B356001633756BBFBB9BDD0D443D4D321BD0EAA8E7CA35AA5F`;
fresh clean15 disk SHA-256
`37DB8DF0352C786F1DAAA28F2CBB6BE8DB0BD21C4EDBD5C10FE2242A8043D389`.
QEMU 05:01:57.635–05:17:23.841. Serial
`build/qemu-x86-wayland-only-w3-minimal-mprotecttlb-diag-whpx-manual.log`,
SHA-256
`D3A81BEDB0894D3039EF3A162FB089488D5735CB913823052EF564D60213DD35`
(3136 lines).

The services child 0034 passed the IAT write that faulted in Attempt 22:

```text
1630: 535.450:0034:trace:virtual:NtProtectVirtualMemory 0xffffffffffffffff 0x6fffffce7fc0 000000a0 00000004
1632: linux mprotect: address=6fffffce7000 bytes=8192 prot=3 regions=1 result=0
1641: 535.470:0034:trace:virtual:NtProtectVirtualMemory 0xffffffffffffffff 0x6fffffce7000 00002000 00000002
1643: linux mprotect: address=6fffffce7000 bytes=8192 prot=1 regions=1 result=0
```

No `Unhandled exception`, no `err:seh:NtRaiseException`, and no
`start_services_process Unexpected termination of services.exe` appear
anywhere in the log; services.exe continues. This confirms the TLB fix removes
the stale-TLB IAT crash. The boot-event timeout is independently reproduced for
both processes:

- Parent 0024: line 1295 wait `0x102` at tick 365.410, line 1296
  `err:environ:run_wineboot boot event wait timed out`; parent then fails
  kernel32 c0000135 / wineboot exit 53 (lines 1474/1475).
- Console probe 003c: line 2605 wait `0x102` at tick 782.320, line 2606 same
  timeout; console probe fails kernel32 c0000135 / exit 53 (lines 3101/3102),
  status=53 (3103), and line 3117 `W3 console probe FAILED`.

No Win32 marker. The 5-minute boot-event timeout is now the sole W3 gate
observed; the lead is preparing a diagnostic Wine build with a longer boot-event
timeout to test whether it is the only remaining blocker. QEMU was stopped after
the final marker; no full profile and no Wine package modifications.

## Attempt 25 — DIAGNOSTIC timeout-30m full rebuild, contaminated parent-timeout

Diagnostic-only (not baseline evidence): diagnostic console-only package SHA-256
`7407fffa384ec93648e744356658b0beaed69c7fe10d1d796f86b0c9320913dc`
(full rebuild; same file list, 3599 tar members; many PE hashes differ from
baseline due to build metadata/path/timestamps; only source edit is
`dlls/ntdll/unix/env.c` boot-event wait 5→30 min); diagnostic disk
`w3-data-gpt-DIAGNOSTIC-timeout30m.img` SHA-256
`e67d935b21e8bed8f02a31b63eefed85438af3c986453b40d1f1a3c128d8a6f2`; working
copy `...-run1.img`; TLB-fixed kernel SHA-256
`24DE1A021E8D57B356001633756BBFBB9BDD0D443D4D321BD0EAA8E7CA35AA5F`; minimal
official launcher SHA-256 `C4E83B98...`. QEMU 05:23:39.338–06:37:33.912.
Serial `build/qemu-x86-wayland-only-w3-minimal-mprotecttlb-DIAGNOSTIC-timeout30m-whpx-manual.log`,
SHA-256 `BAD70B6FEB5BD27BEFB1F6547F24379A2E887808B2D3C5B4F5F33A15B9D0F918`
(2471 lines). Kimi's QEMU interleaved throughout this run (PIDs 28652, 13088,
16784, 29556, 15792, 29188 observed; not touched). Markers: 1355–1357
`kernel32 c0000135` / wineboot exit 53 / status 53 (parent timed out); 1368
console probe start; 2408–2410 console probe `kernel32 c0000135` / exit 53 /
status 53; 2426 `W3 console probe FAILED`. No services IAT protect and no Win32
marker were observed. This run is recorded separately as a contaminated
parent-timeout diagnostic, not baseline evidence.

## Attempt 26 — DIAGNOSTIC timeout-30m full rebuild, clean exclusive parent-timeout (console probe stopped per lead)

Same diagnostic-only package/disk image as Attempt 25, fresh copy
`w3-data-gpt-DIAGNOSTIC-timeout30m-exclusive-run2.img` SHA-256 `e67d935B...`;
TLB-fixed kernel and minimal official launcher. QEMU
06:37:45.350–07:18:27.866. Serial
`build/qemu-x86-wayland-only-w3-minimal-mprotecttlb-DIAGNOSTIC-timeout30m-EXCLUSIVE-whpx-manual.log`,
SHA-256 `1E51C4BB04B85EE0BDC83E99B7F0248019042CEBB922875F412C4646DBE4DF23`
(1450 lines). Markers: 1265–1267 `kernel32 c0000135` / wineboot exit 53 /
status 53 (parent 30-minute timeout); 1278 console probe start. Lead directed
stopping the console probe after the parent timeout; no services IAT protect,
no console-probe final marker, no Win32 marker. Not baseline evidence.

## Attempt 27 — DIAGNOSTIC-HYBRID 30-minute (baseline package + only timeout-30m ntdll.so)

Diagnostic-only HYBRID: baseline console package with only the timeout-30m
`ntdll.so`; image
`build/wine-wow64-diagnostic-hybrid-ntdll30m/images/w3-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m.img`
SHA-256
`2089b9a289a57a84eb21bd5996e19ab94f4df95ea8af94746175f31376c9287b`; fresh copy
used for the run; TLB-fixed kernel SHA `24DE1A02...`; minimal official launcher
`C4E83B98...`; QEMU WHPX, exclusive. QEMU 07:18:44.219–08:32:35.956. Serial
`build/qemu-x86-wayland-only-w3-minimal-mprotecttlb-DIAGNOSTIC-HYBRID-whpx-manual.log`,
SHA-256 `7C0F178147E5ABA898AC1A830E54273B4CB0D0FA0223001782E5DF5C15E7E06C`
(2326 lines). It reached services IAT at ~5m19s (lines 465/466 result=0),
unlike the full-rebuild timeout-30m run; parent then timed out at 1281–1283;
console probe started 1294, failed at 2253–2255, and `W3 console probe FAILED`
at 2310. No Win32 marker. Not baseline evidence.

## Attempt 28 — DIAGNOSTIC-HYBRID timeout60m (binary-patched ntdll, no rebuild)

Diagnostic-only HYBRID contingency: baseline console package with only
baseline `ntdll.so` binary-patched at the timeout immediate from 5 to 60
minutes (no Wine rebuild; every other file byte-identical to baseline); package
SHA-256
`82fdc44dba03a6be655d5557a3608b8db0c842d32699f6412f950cd1c42ea70e`; image
`build/wine-wow64-diagnostic-hybrid-timeout60m/images/w3-data-gpt-DIAGNOSTIC-HYBRID-timeout60m.img`
SHA-256
`823b478a19515c36eb9bd51fe105f18f9bd15e0b5ef594ba2dcb25ca9cc41b3c`; fresh copy
used; TLB-fixed kernel `24DE1A02...`; minimal official launcher `C4E83B98...`;
QEMU WHPX exclusive. QEMU 08:32:50.498–09:43:09.963. Serial
`build/qemu-x86-wayland-only-w3-minimal-mprotecttlb-DIAGNOSTIC-HYBRID-timeout60m-whpx-manual.log`,
SHA-256 `A11806183E70702D261C9971DA4CC9467D7E057DB503723FF97286090CFD22E7`
(2243 lines). Services IAT at ~5m (lines 466/467); the parent's 60-minute
boot-event wait then timed out at lines 2157–2159 (`kernel32 c0000135`, wineboot
exit 53/status 53); console probe started 2170 and was stopped per lead. No
console-probe final marker and no Win32 marker. CONCLUSION: extending the
timeout alone is not the fix — 30-minute and 60-minute waits both failed to let
wineboot complete; HYBRID reached services IAT at ~5m, so the full-rebuild
30-minute package's much slower startup is a separate rebuild effect. The lead
is pivoting to a startup-performance investigation (VMM/I/O/wait cause) with
wine-services. CONTROL-5m (image SHA `15ac06fb...`) was not run. Not baseline
evidence.

## Commands used

Launcher build:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-wine-launcher.ps1 `
  -OutputDirectory build/x86-wine-console-probe
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-wine-launcher.ps1 `
  -OutputDirectory build/x86-wine-console-debug -WineDebug
```

Kernel build:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64-kernel-isolated.ps1 `
  -OutputDirectory build/x86-w3-kernel
```

QEMU run (warm Wayland profile used only as a staging vehicle; the W3 result is
taken from the serial log, not from a Wayland pass):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 180 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-w3-kernel/kernel.elf `
  -LinuxSmokeImage build/x86-wine-console-debug/wine-console-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -DataDisk build/wine-wow64/w3-data-gpt.img `
  -MemoryMiB 2048 -StageLabel w3-console-debug
```

The data image was generated by `scripts/lwext4-journal-image` from
`build/wine-wow64/w3-data-manifest.txt` and wrapped with
`scripts/make-os-data-gpt-image.py`. The launcher was compiled by
`scripts/build-linux-wine-launcher.ps1` against the pinned glibc 2.39 sysroot.
The layout-slice rerun used the same QEMU command with
`-KernelImage build/x86-w3-kernel-layout/kernel.elf` and
`-StageLabel w3-console-layout`; its serial log is
`build/wine-wow64/w3-serial-layout-slice.log`.

## Next minimal unblock actions

1. ~~Resolve file-backed `MAP_SHARED` of Wine's unlinked temp files
   (`posix-tmpfs` slice).~~ Resolved by a minimal in-memory tmpfs mounted at
   `/tmp`; the 1,327,104-byte `stage=backing` failure is absent from the 9A7C
   run. See [linux-tmp.md](../linux-tmp.md). The SCM_RIGHTS path is now
   implemented and probe-verified; on kernel 00510FD2 the next W3 failure is
   `wine: could not load kernel32.dll, status c0000135` together with
   high-address `linux mmap failed: stage=address ... hint=7ffffe7f0000 ...
   errno=22` mappings (mmap/preloader-layout slice). The Win32 console marker
   is still unobserved.
2. ~~Add a POSIX `/tmp` view so `/tmp/.wine-<uid>` and server directories can
   be mode `0700`.~~ First addressed as a Linux-ABI `/tmp` mode override plus a
   stable FAT inode fallback; `/tmp` is now a minimal tmpfs with real inode and
   unlink-while-open semantics. The Linux mode override and `FF_FS_LOCK=0`
   remain. See [linux-tmp.md](../linux-tmp.md).
3. ~~AF_UNIX pathname socket node (`lstat`, `chmod`, `unlink`, `close`,
   `connect`).~~ Implemented and verified by
   `tests/linux_glibc_socket_probe.c`; see
   [w3-wine-server-socket.md](w3-wine-server-socket.md).
4. ~~Low-range preloader warning / static PIE layout.~~ Resolved: static PIE
   images load at `0x555555554000`, so the preloader's
   `0x110000-0x68000000` reservation succeeds. See
   [wine-preloader-layout.md](wine-preloader-layout.md).
5. Track the `sock_init: ERROR in sock_check_pollhup()` Unix-socket
   `poll`/`shutdown` difference (non-fatal) and the missing
   `SO_PASSCRED`/`SCM_CREDENTIALS` (Wine ignored the `setsockopt` failure so
   far).
6. ~~Resolve the high-address fixed-mmap failure and rerun W3; require the
   Win32 `wine wow64 console test PASS` marker, not only the launcher exit
   code.~~ The fix2 kernel no longer rejects the high-address mappings.
   Full-profile W3 is blocked by Wine's 5-minute `run_wineboot` timeout
   (Attempts 10–14); the event/wait primitive is not losing signals. The
   minimal profile exposes a separate, earlier child wineboot crash at ntdll
   RVA `0x31e84` during PE import fixup (Attempts 16–18). Keep these issues
   separate; the minimal-profile crash was later traced and fixed in Attempts
   21–24 (mprotect range-splitting + stale local TLB); the 5-minute boot-event
   timeout remains the leading W3 blocker. Use a normal non-debug run for
   acceptance and require the Win32 marker; do not patch the original Wine
   package. W5/W6 and SteamSetup remain separate and unachieved.
7. The mprotect range-splitting fix (`2E7DF831...`) and local-TLB fix
   (`24DE1A02...`) are implemented and validated. Attempt 24 confirmed
   services.exe passes its IAT protection with result=0 and no ntdll c0000005 /
   `start_services_process Unexpected termination`. Diagnostic-only timeout
   extensions were then tested: full-rebuild timeout-30m (Attempts 25–26) was
   slow and never reached services IAT by 36 min even exclusively; HYBRID
   baseline+timeout-30m ntdll (Attempt 27) reached services IAT at ~5m19s but
   the parent 30-minute wait still timed out; HYBRID 60-minute binary-patched
   ntdll (Attempt 28) reached services IAT at ~5m but the parent 60-minute wait
   still timed out at ~69m. Timeout extension alone is not the fix; the lead is
   pivoting to a startup-performance investigation (VMM/I/O/wait cause) with
   wine-services. CONTROL-5m was not run. Keep the full profile blocked until
   minimal produces the actual `wine wow64 console test PASS`; diagnostic Wine
   runs are not baseline evidence and the original Wine package/images must not
   be modified.

The layout slice (stack at `0x7ff000000000`, `MAP_FIXED_NOREPLACE`, lazy
`PROT_NONE`/`MAP_NORESERVE` reservations) was landed by the kernel team and is
uncommitted at the time of this report.
