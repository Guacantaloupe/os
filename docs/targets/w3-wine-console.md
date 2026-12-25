# W3: first OS-side Wine 11.0 console attempt

> Status: **blocked; not passed.** Date: 2026-12-24. The OS boots the staged
> Wine 11.0 package from `/data`, but Wine fails while reserving its Windows
> address-space ranges and mapping the shared user data page at `0x7ffe0000`.
> No Wine console marker has been produced under the OS. SteamSetup remains
> unsupported.

This is an attempt report for the first W3 slice, not a support claim and not a
passed gate. No kernel code was changed for this attempt.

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

## Attempt 2 — current procfs/readlink kernel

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

## Root causes / missing OS interfaces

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
4. **POSIX `/tmp` is required for unmodified Linux Wine.** This was not
   reached because Wine failed earlier, but it remains a blocker. The launcher
   created `/tmp` on the root FAT; FAT directories report mode `0755`
   (`fatfs_mode_from_attrs`), while Wine's server directory
   `/tmp/.wine-<uid>/server-*` must be mode `0700` and owned by the user. The
   current `/proc/mounts` text lists `/tmp tmpfs`, but there is no actual
   tmpfs or POSIX `/tmp` mount. The expected Wine error is
   `'/tmp/.wine-0/server-<dev>-<ino>' must not be accessible by other users`.
   Wine has no env/config/CLI redirection for this path; see the
   server-directory investigation below.

The Wine server and prefix were never reached in this attempt. The
`wineserver -k` step failed with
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

## Next minimal unblock actions

1. Move the Linux x86-64 ELF stack out of the low 2GiB region (to high
   canonical user space) without breaking the existing glibc/mlibc acceptance
   tests.
2. Support `MAP_FIXED_NOREPLACE` (return `EEXIST` on collision) and lazy
   `PROT_NONE`/`MAP_NORESERVE` reservations for large Windows layout ranges.
3. Add a POSIX `/tmp` view (real tmpfs or equivalent), or otherwise make
   `/tmp/.wine-*` usable with mode `0700`. There is no stock Wine env/config/CLI
   redirect; the alternative is a tracked source patch to the two server-dir
   sites (use `<prefix>/.wineserver`) plus a rebuild of `ntdll.so` and
   `wineserver`. A POSIX `/tmp` is recommended because other Unix components
   need it too.
4. Re-run W3. Only after Wine reaches the console PE should the `/tmp` server
   check and the next failure be captured. W5/W6 and SteamSetup remain
   separate and unachieved.

No kernel code was changed for these attempts. The only kernel-related work used
here was the concurrent, uncommitted procfs/readlink/process-metrics tree.
