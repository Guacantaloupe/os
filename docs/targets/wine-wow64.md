# Wine 11.0 new-WoW64 integration plan (G3/G5)

> Status: **blocked** as of 2026-12-24. A console-only Wine 11.0 package has
> been built in an isolated WSL2 builder and its x86_64 and i386 console
> probes pass there; the OS now passes dynamic glibc, fork/exec, posix_spawn/
> vfork and an initial x86-64 user signal-frame slice, but no Wine process has
> been run under the OS Linux ABI. This is a pinned plan and a set of build
> artifacts, not a support claim.
> **SteamSetup.exe is not installable or runnable, and general 32-bit Windows
> support is not claimed.**
>
> **GUI closure update (2026-12-25):** a `wayland-gui` profile, an exact
> 17-DSO external closure, DejaVu/fontconfig staging and a host-only Weston
> window pass now exist. No Wine window has been observed under the OS. W3's
> stable symlink kernel removes the earlier Wine-prefix/kernel32 blocker; the
> latest W4 OS attempt reaches `wineboot --init` and the GUI probe with exit
> status 0 but is blocked by directory-fd `SCM_RIGHTS` forwarding in the Linux
> ABI. The chosen minimum path is Wine's native Wayland driver, not
> XWayland/X11. See [w4-wine-wayland-gui.md](w4-wine-wayland-gui.md).
> The 32-bit module/readiness audit for W5/W6 is in
> [w5-w6-wow64-requirements.md](w5-w6-wow64-requirements.md).

This document answers the open question in
[roadmap.md](../roadmap.md) (G3 Wine feasibility) and defines the G5
32-bit Windows/WoW64 sub-gate for [SteamSetup.exe](steam-setup.md). It uses
only the approved route: G3 Linux/glibc runtime, then Wine + 32-bit
Windows/WoW64 on that runtime. It does not use a Linux or Windows kernel VM
fallback and does not treat host-side NSIS unpacking as installation.

Baseline for this plan: commit `6ae19cf3`. The G3 runtime has advanced with
committed gates for dynamic glibc (`8e521ba2`), fork/exec/wait (`92ab9610`),
posix_spawn/vfork (`6ae19cf3`) and x86-64 user signal frames (`6ae19cf3`);
commit `2c1cee22` landed x86 compat32 entry/segment-TLS support and
`ARCH_SET_GS`. The W0b console-only Wine package build is recorded below.
None of these is an OS Wine runtime acceptance; the ABI tables are updated
through the spawn and signal slices.

## 1. Pinned upstream and build mode

| Item | Pin |
| --- | --- |
| Project | Wine, <https://gitlab.winehq.org/wine/wine> |
| Version | `11.0`, released 2026-01-13 |
| Source | <https://dl.winehq.org/wine/source/11.0/wine-11.0.tar.xz> |
| SHA-256 | `C07A6857933C1FC60DFF5448D79F39C92481C1E9DB5AA628DB9D0358446E0701` |
| SHA-512 | `A2C3DB14F8CF0D19927466805C8F17C68EE7E93D1196D1162DD2279AF497C21EC611A63F7A9DE59953BBDFDB44C87D7BF55373C6533224A5D54E434C29428D1B` |
| Upstream checksum | <https://dl.winehq.org/wine/source/11.0/sha512sums.asc> (SHA-512 matches) |
| Detached signature | <https://dl.winehq.org/wine/source/11.0/wine-11.0.tar.xz.sign> (not verified on this host; no OpenPGP verifier installed) |
| Release notes | <https://gitlab.winehq.org/wine/wine/-/releases/wine-11.0> |
| License | LGPL-2.1-or-later |

Wine 11.0 is the pin because its release notes declare the new WoW64 mode
fully supported with feature parity, remove the separate `wine64` loader,
and allow 32-bit Windows applications in a 64-bit prefix without 32-bit Unix
libraries. Wine 9.x/10.x kept new WoW64 experimental; those are not suitable
pins for the first declared 32-bit sub-gate.

Build configuration:

```
--prefix=/system/wine/11.0
--libdir=/system/wine/11.0/lib
--enable-archs=i386,x86_64
--disable-tests
--disable-win16
```

`--enable-archs=i386,x86_64` builds:

- one x86-64 Unix host (`wine`, `wineserver`, `lib/wine/x86_64-unix/`),
- x86-64 Windows PE modules (`lib/wine/x86_64-windows/`),
- i386 Windows PE modules (`lib/wine/i386-windows/`).

It must **not** produce `lib/wine/i386-unix/` or require 32-bit Linux
libraries. The prefix is a 64-bit prefix with `WINEARCH=wow64`; pure
`WINEARCH=win32` prefixes are deprecated and unsupported in new WoW64.

### Does 32-bit Windows require 32-bit Linux support?

No 32-bit Linux ELF loader, 32-bit glibc, 32-bit X11/freetype libraries or
32-bit Wine Unix build is required. Wine runs i386 Windows PE code inside
the same x86-64 Unix process using x86 compatibility mode. The Linux ABI
does need the following kernel/CPU interface (see section 4.2):

- 32-bit user code segments and far transfers between 32-bit and 64-bit code;
- an LDT plus `set_thread_area`/`modify_ldt`, called through `int 0x80` with
  32-bit arguments, including calls made from 64-bit code;
- compat-aware exception and signal delivery into a 64-bit signal handler;
- low 4 GiB mappings for i386 PE modules and `wow64cpu`;
- `ARCH_SET_GS`/`ARCH_GET_GS` for the 64-bit TEB, plus x86 FS-base handling.

That is an extension of the x86-64 Linux persona, not 32-bit Linux support.

## 2. Upstream evidence for the host contract

The following are direct observations from the pinned Wine 11.0 tarball
(extracted under `build/wine-wow64-cache/wine-11.0/`):

- `dlls/ntdll/unix/signal_x86_64.c` hardcodes `cs32_sel = 0x23` on Linux.
  Its `alloc_fs_sel()` switches to a 32-bit stack and executes
  `int $0x80` with `eax=0xf3` (i386 `set_thread_area`); `modify_ldt()` uses
  `eax=0x7b` (`modify_ldt`). It sets the TEB with `arch_prctl(ARCH_SET_GS)`
  and installs `SA_SIGINFO|SA_ONSTACK|SA_RESTART` handlers for SIGINT, SIGFPE,
  SIGABRT, SIGQUIT, SIGUSR1, SIGTRAP, SIGSEGV, SIGILL and SIGBUS. The handler
  reads and writes the full `ucontext` register, segment and FPU state.
- `dlls/wow64cpu/cpu.c` refuses to run if the `wow64cpu` image is above 4 GiB,
  and its `syscall_32to64`/return paths `ljmp` between the 32-bit code segment
  and the saved 64-bit code segment, with an `iretq` back to 32-bit state.
- `dlls/ntdll/unix/loader.c` starts `wineserver` with `posix_spawn()` and
  `waitpid()`; `dlls/ntdll/unix/process.c` uses `fork()` + `execv()` to create
  Windows processes. Wine therefore needs real Linux process creation, not
  only `CLONE_THREAD`.
- `loader/main.c` uses `/proc/self/exe`; `loader/preloader.c` reads
  `/proc/self/maps`; ntdll and the server read `/proc/self/status`,
  `/proc/mounts`, `/proc/cpuinfo`, `/proc/stat`, `/proc/uptime`,
  `/proc/meminfo`, `/proc/<pid>/stat` and `/proc/<pid>/task/<tid>/stat`.
- `dlls/ntdll/unix/server.c` connects over the filesystem Unix socket
  `$XDG_RUNTIME_DIR`/`/tmp/.wine-<uid>/server-...`, checks that the server
  directory is owned by the user and is not group/other accessible, and
  uses `SO_PASSCRED` and `SCM_RIGHTS` where available.
- Wine's `configure.ac` accepts `--enable-archs=i386,x86_64` and uses
  clang with Windows targets (`i686-windows`, `x86_64-windows`), `lld-link`
  and `llvm-dlltool`. A 32-bit MinGW-w64 GCC installation is not required
  when this clang/LLVM path is used.

## 3. Build, packaging and current host feasibility

### 3.1 Builder requirements

The compile must run on an **x86_64 Linux G3 builder whose glibc matches the
runtime baseline (Ubuntu 24.04 noble, glibc 2.39)**. Building on a newer glibc
would raise the runtime symbol floor and break the frozen baseline.

Required commands: `make`, `clang`, `clang++`, `lld-link`, `llvm-dlltool`,
`llvm-strip`, `flex`, `bison`, `perl`, `pkg-config`, `python3`, `tar`, `xz`,
`sha256sum`, `readelf`, `find`, `sort`, `gzip`. The clang build must have
`i686-windows` and `x86_64-windows` targets; `scripts/build-wine-wow64.sh`
compiles a probe for both targets and stops if either fails.

Ubuntu package names that provide the above (verify the exact command
presence in the chosen builder image): `make`, `clang`, `lld`, `llvm` (CLI
tools including `llvm-dlltool`/`llvm-strip`), `flex`, `bison`, `perl`,
`pkg-config`, `python3`, `tar`, `xz-utils`, `binutils`.

Profiles:

- **console-only** — no X11/Wayland/font/audio development packages. It uses
  the extra `--without-*` options in `config/wine-profile-11.0-wow64.json`
  (X11, Wayland, OpenGL, Vulkan, SDL, GStreamer, GnuTLS, GSSAPI, Kerberos,
  SANE, CUPS, ALSA, PulseAudio, OSS, CoreAudio, CAPI, D-Bus, udev, USB,
  V4L2, pcap, OpenCL, fontconfig, FreeType, libunwind, inotify) and proves
  the console path only. `--without-x` is required: a builder without X11
  development files otherwise fails configure ("X 64-bit development files
  not found"); that was the first failure observed with the isolated WSL
  builder before the flag was added.
- **xwayland-gui** — same disabled features except FreeType/fontconfig, with
  X11 development packages available so the X11 driver (`winex11.so`) is
  built. It uses XWayland as the display path. The experimental Wayland
  driver is a separate later profile and is not required for the first GUI
  gate.
- **wayland-gui-gl** (2026-12-29): the `wayland-gui` configure set with
  `--with-opengl` instead of `--without-opengl` and Vulkan still disabled.
  This is the Windows Blender OpenGL prerequisite: it builds the Wayland/EGL
  WGL path (`winewayland.so` links `libwayland-egl.so.1`; `win32u.so` dlopens
  `libEGL.so.1`). A targeted three-module overlay from the pinned source
  creates a core-4.3 WGL context for both x86-64 and i386 under host
  WSL2/Weston (Mesa llvmpipe); no OS Wine OpenGL result exists yet. See
  [wine-graphics.md](wine-graphics.md).

X11 build packages for the GUI profile: `libx11-dev`, `libxext-dev`,
`libxrender-dev`, `libxrandr-dev`, `libxinerama-dev`, `libxcursor-dev`,
`libxi-dev`, `libxfixes-dev`, `libxcomposite-dev`, `libfreetype-dev`,
`libfontconfig-dev`.

Runtime dependency expectations, to be confirmed by `readelf -d` after the
build and then pinned by hash in the G3 runtime image:

- glibc 2.39 x86-64 dynamic loader and shared libraries (`ld-linux-x86-64.so.2`,
  `libc.so.6`, `libm.so.6`, `libdl.so.2`, `libpthread.so.0`, `librt.so.1` as
  present in the baseline), plus `libgcc_s.so.1` if the produced ELF closure
  names it;
- GUI profile: the X11 clients enabled by the build (at least `libX11`,
  `libXext`; expected to include `libXrender`, `libXrandr`, `libXinerama`,
  `libXcursor`, `libXi`, `libXfixes`, `libXcomposite` and their XCB/X11
  dependencies), `libfreetype6`, `libfontconfig1`, and a packaged font family
  such as `fonts-dejavu-core`;
- no audio, gnutls, gstreamer, dbus, udev or OpenGL/Vulkan runtime libraries
  for these minimal profiles. Networking/Steam S3 will need a separate
  dependency review.

`scripts/build-wine-wow64.sh` computes the staged file SHA-256 list and an
ELF `NEEDED` closure (`build/wine-wow64/work/logs/elf-needed.txt`); those
outputs are the source of truth for the final runtime package, not guesses
from this document.

### 3.2 Packaging layout and prefix

The system component is read-only:

```
/system/wine/11.0/
  bin/wine
  bin/wineserver
  lib/wine/x86_64-unix/        # 64-bit Unix host libraries
  lib/wine/x86_64-windows/     # AMD64 Windows PE modules
  lib/wine/i386-windows/       # i386 Windows PE modules
  share/wine/...
```

`lib/wine/i386-unix/` must be absent. Each user/application gets a separate
writable 64-bit prefix, for example:

```
/data/users/<uid>/wineprefixes/<app-id>/
```

Environment for a gate run:

```
WINEARCH=wow64
WINEPREFIX=/data/users/<uid>/wineprefixes/<app-id>
WINESERVER=/system/wine/11.0/bin/wineserver
WINEDLLPATH=/system/wine/11.0/lib/wine/x86_64-windows:/system/wine/11.0/lib/wine/i386-windows
WINEDEBUG=-all
WINEDLLOVERRIDES=mscoree,mshtml=
DISPLAY=:0                # xwayland-gui profile only
```

The Wine process must remain capability-scoped by the Linux ABI runtime: it
may see its prefix and user-approved files, not arbitrary host paths or
devices. The OS file handler/portal policy is a G5 prerequisite and is not
provided merely by building Wine.

### 3.3 Isolated WSL2 builder and actual console-only build

This Windows host has QEMU, LLVM 23.1.6, an x86_64-only MinGW GCC, 7-Zip and
Git Bash, but no native Wine and no native Linux toolchain. The pre-existing
Ubuntu WSL2 distribution is broken (its `ext4.vhdx` is missing;
`HCS/ERROR_FILE_NOT_FOUND`), so it was left untouched. A fresh, isolated WSL2
distribution named `os-wine-builder` was imported from Ubuntu Base 24.04.5:

```powershell
wsl --import os-wine-builder build\wine-builder\wsl `
  build\wine-builder\ubuntu-base-24.04.5-base-amd64.tar.gz --version 2
```

Rootfs SHA-256:
`e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86`.
The isolated builder was used only as a build host; it is not the OS runtime
and is not a compatibility VM fallback. It was unregistered after the
package, manifest, logs and smoke log were copied out, because host C: free
space fell below 1 GiB during concurrent QEMU work. The rootfs tar, source
tar, build scripts and results remain under `build/`; recreate the builder
with the import command above. Inside it: glibc 2.39-0ubuntu8.14,
Linux 6.18.33.1-microsoft-standard-WSL2, `build-essential`, `flex`, `bison`,
`perl`, `pkg-config`, `python3`, `ca-certificates`, `xz-utils`, `binutils`,
and clang/lld/llvm 20.1.2. Ubuntu noble's default clang/lld/llvm 18.1.3 were
also present but were not used: Wine 11.0 `make` crashed compiling
`dlls/msvcirt/x86_64-windows/msvcirt.o` with clang 18 (frontend exit 139).
`clang-20`, `lld-20` and `llvm-20` were installed from noble-updates and
`/usr/local/bin` symlinks for `clang`, `clang++`, `lld-link`, `ld.lld`,
`llvm-dlltool`, `llvm-strip`, `llvm-ar`, `llvm-lib` and `llvm-nm` pointed to
the 20.1.2 tools. `config/wine-profile-11.0-wow64.json` records the package
list and toolchain note. To recreate the builder, import the rootfs, then run
inside it as root:

```bash
apt-get update
DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
  build-essential clang lld llvm clang-20 lld-20 llvm-20 flex bison perl \
  pkg-config python3 ca-certificates xz-utils binutils
for t in clang clang++ lld-link ld.lld llvm-dlltool llvm-strip llvm-ar llvm-lib llvm-nm; do
  ln -sf "/usr/bin/$t-20" "/usr/local/bin/$t"
done
```

Copy `wine-11.0.tar.xz`, `scripts/build-wine-wow64.sh` and
`build/wine-wow64/configure-console-only.args` into `/root/wine-builder` and
run the builder command below. This recreation was not rerun after the
builder was unregistered.

| Step | Feasible here | Result |
| --- | --- | --- |
| Verify Wine source pin | Yes | SHA-256/SHA-512 match the pinned values and upstream listing |
| Build four minimal Win32 PE probes | Yes | Built deterministically, validated, and executed natively on Windows (section 5.1) |
| Build Wine 11.0 console-only profile | **Yes** (in the isolated WSL2 builder) | Configure, make, install, layout checks and packaging succeeded with clang 20.1.2 |
| Build Wine 11.0 xwayland-gui profile | Not yet | X11/Wayland/font development packages are not installed and the profile has not been built |
| Execute Wine under the OS Linux ABI | **No** | Kernel prerequisites and G3 runtime are incomplete; the successful smoke run was on WSL2, not the OS |
| Execute SteamSetup | **No** | Requires W3–W6 and then S2; not achieved |

Console build result (2026-12-24):

| Item | Value |
| --- | --- |
| Source | Wine 11.0, SHA-256 `C07A6857933C1FC60DFF5448D79F39C92481C1E9DB5AA628DB9D0358446E0701` |
| Builder | isolated WSL2 `os-wine-builder`, clang/lld/llvm 20.1.2, glibc 2.39-0ubuntu8.14 |
| Profile | `console-only` (`--without-x`, `--enable-archs=i386,x86_64`) |
| Package | `build/wine-wow64/wine-11.0-wow64-console-only.tar.gz` |
| Package size / SHA-256 | 132,282,425 bytes / `eba55a6d22f40737d768430c3d869168ef7039f28750fd12cd7111df0b1d860f` |
| ELF build ID | `21d5eee007c3b386368c01bf28c0334cad97e326` |
| `bin/wine` SHA-256 | `713fa997b85cc0a1c6ad0e7d3ce703d962a12d3823776d6034a107e92fbf87ec` |
| `bin/wineserver` SHA-256 | `de2c18410a7b231bd9287d3eef7679d9c61f10ea700f087a36b439ce0db55745` |
| Module directories | `i386-windows`, `x86_64-unix`, `x86_64-windows`; no `i386-unix` |
| Build manifest / logs | `build/wine-wow64/build-manifest-console-only.txt`, `build/wine-wow64/logs/console-only/` |

WSL2 Linux smoke (not OS acceptance): the package is laid out so that
extracting it at `/` creates `/system/wine/11.0`. The smoke executed the
equivalent installed stage tree through that `/system/wine/11.0` path:

- `wine --version` prints `wine-11.0` and `readelf -n bin/wine` reports the
  ELF build ID above.
- `wineboot --init` exits 0 and creates a 64-bit prefix.
- `win32-console-x86_64` prints the marker twice and exits 0.
- `win32-console-i386` (new WoW64, same 64-bit prefix) prints the marker twice
  and exits 0.
- `wineserver -k` leaves no Wine process behind.

The log is `build/wine-wow64/wsl-runtime-smoke.log`. The smoke ran from the
built stage tree through the `/system/wine/11.0` path; the tar member hashes
for `bin/wine` and `bin/wineserver` were verified to equal the stage hashes.
This proves the Wine build executes 64-bit and 32-bit console PE on a Linux
kernel; it does **not** prove the OS Linux ABI can run it, and it is not W3 or
W5 acceptance.

Added artifacts:

- `config/wine-profile-11.0-wow64.json` — pin, profiles, ABI requirements,
  test definitions, acceptance stages and blockers.
- `scripts/build-win32-wine-tests.ps1` — builds the four probes with
  LLVM/MinGW-free toolchain and validates PE headers/imports.
- `scripts/build-wine-wow64.ps1` — host pin verification/staging; optional
  `-RunWslBuild` path that fails honestly when WSL is unusable.
- `scripts/build-wine-wow64.sh` — Linux builder script (configure, make,
  install, layout checks, dependency closure, deterministic tar.gz package).
- `tests/win32/wine_console_test.c`, `tests/win32/wine_gui_test.c`,
  `tests/win32/wine_wow64_api.h`, and import definitions under
  `tests/win32/imports/`.
- `build/wine-wow64/wine-11.0-wow64-console-only.tar.gz` (the built package),
  its manifest and logs, and `build/wine-wow64/wsl-runtime-smoke.log`.
- `build/wine-builder/ubuntu-base-24.04.5-base-amd64.tar.gz` (the builder
  rootfs; the imported WSL distro itself was unregistered).

Host commands already run successfully:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-win32-wine-tests.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-wine-wow64.ps1 -Profile console-only
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-wine-wow64.ps1 -Profile xwayland-gui
```

The latter two verify the tarball and write `build/wine-wow64/stage-*.json`
and `configure-*.args`; they report `staged-not-built`. `-RunWslBuild` was
tested before the isolated builder existed and failed at the WSL preflight;
it has not been re-run with `-WslDistribution os-wine-builder`.

The console-only build actually run in the isolated WSL2 builder was:

```bash
export PATH=/usr/local/bin:$PATH
cd /root/wine-builder
bash build-wine-wow64.sh \
  --source-archive /root/wine-builder/wine-11.0.tar.xz \
  --sha256 C07A6857933C1FC60DFF5448D79F39C92481C1E9DB5AA628DB9D0358446E0701 \
  --configure-args-file /root/wine-builder/configure-console-only.args \
  --profile console-only \
  --output /root/wine-builder/out --jobs 4
```

It produced the package, manifest and module layout listed above. The script
also writes the `xwayland-gui` package using `configure-xwayland-gui.args`,
but that profile has not been built. A successful script run produces
`build-manifest-<profile>.txt`, an ELF `NEEDED` closure and a
`wine-11.0-wow64-<profile>.tar.gz` whose extraction at `/` creates
`/system/wine/11.0/`. It still is **not** OS runtime acceptance.

## 4. What the OS Linux ABI must provide

### 4.1 64-bit Unix host requirements

| Area | Requirement | Status at this baseline |
| --- | --- | --- |
| Dynamic glibc | `ld-linux-x86-64.so.2` + shared libc/libm/libdl/libpthread/librt, PIE/PT_INTERP relocations, IFUNC, TLS, `dlopen` of Wine Unix libraries | **Partial, substantially verified.** `linux-glibc-dynamic` (commit `8e521ba2`, [evidence](../evidence/linux-glibc-dynamic/20261224-225953.md)) proves `/lib64/ld-linux-x86-64.so.2`, `libc.so.6`, `libm.so.6`, `AT_BASE=0x60000000` and the probe reaching `main`. `linux-glibc-runtime` (commit `07fd6c0f`, [evidence](../evidence/linux-glibc-runtime/20261225-030542.md)) adds staged `libdl.so.2`, `libpthread.so.0`, `librt.so.1`, `libresolv.so.2` and `libgcc_s.so.1` (pinned `libgcc-s1`), plus `dlopen`/`dlsym` and pthread/TLS. Module VFS is flat and the X11/font closure is not staged. |
| Process creation | `clone`/`fork`/`vfork`/`posix_spawn` with `CLONE_VM` clear, `execve`, `wait4`/`waitid`, correct PID/TID/TGID parent/child relations, cross-process `kill` | **Partial.** fork/exec/wait at `92ab9610` (`linux-glibc-fork`) and posix_spawn/vfork/clone3 at `6ae19cf3` (`linux-glibc-spawn`) are verified ([fork evidence](../evidence/linux-glibc-fork/20261224-233815.md), [spawn evidence](../evidence/linux-glibc-spawn/20261225-004241.md)). `waitid`, process groups, stop/continue, `CLONE_PIDFD`/CGROUP/namespace flags and 32-bit Linux process creation remain missing. Wine uses `posix_spawn` for `wineserver` and `fork`+`execv` for Windows processes. |
| Signals | `rt_sigaction` with `SA_SIGINFO`, `SA_ONSTACK`, `SA_RESTART`; `sigaltstack`; `rt_sigreturn`; complete user signal frames (registers, segment state, FPU/XSAVE); per-thread masks/pending; `tgkill` across threads; cross-process `kill`; interrupted blocking syscalls; SIGSEGV/SIGILL/SIGFPE/SIGBUS/SIGTRAP/SIGUSR1/SIGUSR2/SIGCHLD/SIGINT | **Partial.** The x86-64 signal slice at `6ae19cf3` passed `linux-glibc-signal` ([evidence](../evidence/linux-glibc-signal/20261225-004241.md), [details](../linux-signals.md)): `rt_sigaction`/signalfd, siginfo/ucontext/mask, altstack, `rt_sigreturn`, fatal defaults, SIGCHLD, cross-process signals and `tgkill` cross-thread delivery. `SA_RESTART`/EINTR wiring, asynchronous delivery to spinning user threads, stop/continue, compat32 frames and full UID/process-group permissions still remain. Current source also adds x86-64 real-time signal delivery 32-64 (including SIGCANCEL/SIGSETXID), full 64-bit `rt_sigreturn` mask and RT signalfd; host validation passes and the guest rerun is pending. Multi-instance real-time queueing and AArch64 signal frames remain missing. |
| Threads, TLS, sync | `clone` with `CLONE_THREAD` plus `CLONE_SETTLS`/`CLONE_CHILD_SETTID`/`CLONE_CHILD_CLEARTID`, futex wait/wake (private/shared/robust), `set_robust_list`, per-thread FS base and GS base, `arch_prctl` `ARCH_SET_FS/GET_FS/SET_GS/GET_GS` | Partial. Thread clone, futex, robust-list and per-thread FS/GS bases exist; commit `2c1cee22` adds `ARCH_SET_GS`/`GET_GS` and int 0x80 set/get_thread_area GDT TLS. The `linux-glibc-runtime` gate verifies glibc pthread create/join with per-thread TLS for the staged DSOs; full thread/signal/futex interactions and compat signal frames remain unverified. |
| Memory | `mmap`/`mprotect`/`mremap`/`madvise`, `MAP_FIXED` below 4 GiB, `PROT_NONE`, file-backed shared mappings, low-address allocation for i386 PE modules and `wow64cpu` | Partial. The syscalls exist; low-address layout and compatibility-mode mapping are untested. |
| Unix sockets | AF_UNIX filesystem sockets, `SCM_RIGHTS` fd passing, peer credentials/`SO_PASSCRED` when enabled, server directory ownership/mode checks, record locks | Partial. Socket and fd-passing support exists; Wine's 0700 server-directory ownership checks, uid/mode/umask and `SO_PASSCRED` behavior have not been exercised. |
| procfs and `/dev` | At least `/proc/self/exe`, `/proc/self/maps`, `/proc/self/stat`, `/proc/self/status`, `/proc/mounts`, `/proc/cpuinfo`, `/proc/stat`, `/proc/uptime`, `/proc/meminfo`, `/proc/<pid>/stat`, `/proc/<pid>/task/<tid>/stat`; `/dev/null`; others degrade safely | **Partial, x86-64 slice implemented.** The Linux persona now provides `readlink`/`readlinkat`, `/proc/self/exe`, all listed files plus `/proc/<pid>/status`, and preserved `/proc/self/maps`/`/proc/thread-self/maps` and `/dev/null` behavior. Most proc values are synthetic/approximate; `/proc/self/fd`, pagemap, net, `<pid>/maps`, thread `comm`, and AArch64 procfs are absent, and scoped App Manager roots still gate `/proc` and `/dev`. See [linux-procfs.md](../linux-procfs.md). No Wine W3 run has passed yet; the current W3 blocker is Wine's low-address stack/reservation layout, not `/proc/self/exe`. |
| POSIX file semantics | Writable per-user prefix, 0700 directory semantics, ownership/mode/umask reporting, `chmod`, rename/unlink, file-backed mmap, fsync; read-only system tree | Partial. The VFS implements the operations, but modes/ownership are informational in places (`fchmod` is a no-op). Wine refuses a server directory with wrong owner or group/other permissions, so prefix creation must be tested. |
| XWayland/display | Working XWayland server with X11 socket and X11 client libraries (or a verified Wayland Wine driver), input/window integration | **Missing** as a verified G3 baseline. The repository pins XWayland sources/scripts but has no XWayland runtime gate; the G5 GUI tests require this. |
| Fonts | FreeType + fontconfig and a packaged font family | **Missing** for the runtime. Only needed for GUI/SteamSetup, not console tests. |

Non-blocking for the minimal gate: NTSync (Linux 6.14; Wine falls back to
futex on the 6.8 UAPI baseline), userfaultfd write watches (optional), OpenGL,
Vulkan/DXVK/Proton, audio, D-Bus device enumeration, libunwind, ptrace/winedbg,
`process_vm_readv`, and inotify. The minimal profiles disable them.

### 4.2 New-WoW64 compatibility-mode contract

This is required only for the 32-bit Windows sub-gate, but it is what makes
Wine's new WoW64 possible without 32-bit Linux libraries:

1. **Linux-compatible user selectors.** New WoW64 hardcodes 32-bit CS `0x23`;
   it reads the 64-bit CS from its context and far-jumps between them. The
   kernel must provide a 32-bit user code descriptor (`L=0, D=1`) at `0x23`,
   user data at `0x2B`, and 64-bit user code at `0x33` (the Linux layout).
   Commit `2c1cee22` changed the GDT to this layout; at the plan baseline the
   kernel used a different selector layout, which cannot run Wine. This is an
   ABI change for all x86-64 user threads, not just Wine, and needs
   regression coverage for existing native/mlibc user code.
2. **32-bit/64-bit transitions.** User code must execute in compatibility
   mode and return to long mode via far transfers and `iretq` with the
   correct stack/segment state. The compat register/FPU/XMM state must be
   saved and restored across context switches. `wow64cpu` must be loadable
   below 4 GiB; i386 PE modules are in the low 32-bit address space.
3. **`int 0x80` compatibility syscall ABI.** Wine's `alloc_fs_sel()` and
   `modify_ldt()` switch to a 32-bit stack and issue `int 0x80` from 64-bit
   code with `eax=0xf3`/`0x7b` and 32-bit pointers. Commit `2c1cee22` accepts
   `int 0x80` from CS `0x23` and `0x33` and implements `set_thread_area` and
   `get_thread_area` through per-thread GDT TLS slots. `SYS_modify_ldt` (123)
   and LDT handling still need implementation, and selector/base semantics
   still need Wine-level validation.
4. **32-bit TEB addressing.** The i386 TEB is reached through the FS selector,
   not the 64-bit `IA32_FS_BASE` MSR. Commit `2c1cee22` allocates and restores
   GDT TLS descriptors per thread for `set_thread_area`; `modify_ldt`/LDT and
   exact selector/base behavior across context switches and far transfers
   still need validation. The 64-bit TEB uses `ARCH_SET_GS`.
5. **Compat-aware signal delivery.** Signals can interrupt CS=`0x23` code.
   Linux delivers them to a 64-bit handler with a frame that records the
   interrupted compat context (EIP/ESP/SS/segments) and restores it on
   `rt_sigreturn`. Wine's SIGSEGV/SIGUSR handlers are 64-bit in new WoW64 and
   must be able to inspect and modify the i386 context. This requires
   `SA_ONSTACK`/`sigaltstack`, user signal frames and segment/FPU state.
6. **Low-address memory.** `MAP_FIXED` allocations and `brk`-style low ranges
   below 4 GiB must work; Wine refuses to run `wow64cpu` above 4 GiB. The
   process layout must reserve enough low address space for i386 PE modules.
7. **No 32-bit Linux ELF or 32-bit system libraries.** The i386 Windows PE
   modules do not load through the Linux ELF loader. There is no `i386-unix`
   tree, no 32-bit `ld-linux`, no 32-bit X11/freetype. The only requirement is
   compatibility-mode execution inside an x86-64 process.

Commit note: commit `2c1cee22` (landed during preparation) adds the
Linux-style GDT, a compat32 `iretq` entry, an `int 0x80` gate accepting CS
`0x23`/`0x33`, `set_thread_area`/`get_thread_area` through GDT TLS,
`ARCH_SET_GS` and an x86_compat32 selftest. It still lacks `modify_ldt`/LDT,
compat signal frames and OS Wine acceptance. It is groundwork, not completion.

## 5. Minimal unmodified-PE tests

### 5.1 Test programs already built on this host

The four programs are minimal Win32 PE images with no CRT, no Windows SDK
and no .NET dependencies. They were built from the sources in
`tests/win32/` with LLVM `clang 23.1.6`, `lld-link` and `llvm-dlltool`,
using `/Brepro` for deterministic output. `scripts/build-win32-wine-tests.ps1`
validates the machine type, subsystem and undecorated import names after every
build. The i386 import library uses decorated import-definition symbols with
`-k`, so the PE import table contains the normal undecorated Win32 names.

| ID | File | Machine | Subsystem | Size | SHA-256 | Expected result |
| --- | --- | --- | --- | --- | --- | --- |
| `win32-console-x86_64` | `wine-console-x86_64.exe` | AMD64 | console | 2048 | `56EAB7CCDACA1183C79057A41983BA79EAD0BB3DE58DFA6158341DDCCC406994` | Writes `wine wow64 console test PASS` to stdout and stderr; exit 0 |
| `win32-console-i386` | `wine-console-i386.exe` | i386 | console | 2560 | `F53B7CD4FE23AC9F0A51393F192A274F9FB6EF0CE784881881802758EDF45622` | Same marker; exit 0 |
| `win32-gui-x86_64` | `wine-gui-x86_64.exe` | AMD64 | GUI | 3072 | `D8BA70E0D37B9378FB7F5953D67D087A56425C1EE31FAE02C3808633164E8E15` | Creates/shows a STATIC-class window, pumps messages, closes via 1500 ms timer, writes `wine-gui-test.marker` containing `wine wow64 gui test PASS`; exit 0 |
| `win32-gui-i386` | `wine-gui-i386.exe` | i386 | GUI | 3072 | `25C926D3917788D480367738A8238CE6A86E998D4A37EBCB200010A0B67E0D6D` | Same GUI marker; exit 0 |

Imports, as validated in `build/win32-wine-tests/manifest.json`:

- console probes: `KERNEL32.dll` — `ExitProcess`, `GetStdHandle`, `WriteFile`;
- GUI probes: `KERNEL32.dll` — `CloseHandle`, `CreateFileA`, `ExitProcess`,
  `GetModuleHandleA`, `WriteFile`; `USER32.dll` — `CreateWindowExA`,
  `DestroyWindow`, `DispatchMessageA`, `GetMessageA`, `PostQuitMessage`,
  `SetTimer`, `ShowWindow`, `TranslateMessage`, `UpdateWindow`.

The probes deliberately do not test threads, files, registry or installer
semantics themselves. Those platform capabilities are covered by the G3
Linux ABI work and the later Wine/SteamSetup workflow. Each probe is
unmodified by Wine; the source is included so the gate can pin the exact PE
hash.

Host sanity run (Windows, 2026-12-24): all four probes executed natively on
the Windows host. The console probes printed the marker and exited 0; the
x64 and i386 GUI probes created a window, self-closed after the timer, wrote
`wine-gui-test.marker` and exited 0. The i386 runs used Windows' own WoW64,
not Wine. This validates the probe definitions, PE machine type and import
encoding only; it is not OS, Wine or SteamSetup acceptance.

Build command:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-win32-wine-tests.ps1
```

### 5.2 Test commands (for the future OS runtime)

These commands are definitions, not executed results. They assume the
`/system/wine/11.0` package, a pre-created 64-bit prefix, and the four PEs
staged in a readable test directory. Run console tests first, separately
from GUI tests.

```sh
# Common environment; <uid>, <app-id> and <testDir> are test fixtures.
export WINEARCH=wow64
export WINEPREFIX=/data/users/<uid>/wineprefixes/<app-id>
export WINESERVER=/system/wine/11.0/bin/wineserver
export WINEDLLPATH=/system/wine/11.0/lib/wine/x86_64-windows:/system/wine/11.0/lib/wine/i386-windows
export WINEDEBUG=-all
export WINEDLLOVERRIDES=mscoree,mshtml=
/system/wine/11.0/bin/wineboot --init

# Console: expect exact stdout marker and exit 0.
/system/wine/11.0/bin/wine <testDir>/wine-console-x86_64.exe
/system/wine/11.0/bin/wine <testDir>/wine-console-i386.exe

# GUI (xwayland-gui profile): DISPLAY points at the verified XWayland server.
export DISPLAY=:0
cd <writable-test-dir>
/system/wine/11.0/bin/wine <testDir>/wine-gui-x86_64.exe
test -f wine-gui-test.marker && grep -q 'wine wow64 gui test PASS' wine-gui-test.marker
/system/wine/11.0/bin/wine <testDir>/wine-gui-i386.exe
test -f wine-gui-test.marker && grep -q 'wine wow64 gui test PASS' wine-gui-test.marker
```

For each test, the gate must additionally verify that `wineserver` exits
cleanly after the run and that no Wine process remains. A GUI screenshot is
useful evidence of a real window, but the marker file and clean exit are the
required machine-checkable result. A nonzero exit or a missing marker is a
failure, not a pass.

### 5.3 Staging and acceptance

- **W0b — Wine console build** (completed outside the OS): the console-only
  package was built in the isolated WSL2 builder and both console probes
  passed there. See [Wine 11.0 console-only build](../evidence/wine-console-build/20261224-233200.md).
  This does not satisfy any OS runtime stage.
- **G3 Wine feasibility** (requires W1–W4): build both the console-only and
  xwayland-gui profiles, then run the x86-64 console probe and the x86-64
  GUI probe through Wine on the G3 runtime. The console-only build and WSL2
  console smoke are done; the xwayland-gui build and all OS runtime runs
  remain. G3 also records the 32-bit host-interface assessment (section 4.2).
  Per the roadmap, if this fails, G5 does not start.
- **G5 32-bit Windows/WoW64 sub-gate** (requires W5–W6): run the i386
  console and i386 GUI probes in the same 64-bit prefix with new WoW64,
  after the kernel compat-mode, LDT/`set_thread_area` and compat-signal
  tests pass. The i386 console probe only passed on WSL2 so far.
- **SteamSetup S2** (W7): only after W6, run the exact
  `SteamSetup.exe` hash from [steam-setup.md](steam-setup.md) in an isolated
  prefix, record installer mode, files, registry, uninstaller and clean exit.
  S3 (installed `Steam.exe`) is a separate claim.
- Every gate runs twice for the critical Wine/G5 claims, records the Wine
  build ID, package SHA-256, prefix, environment, command and logs in
  `docs/evidence/<gate>/`, and uses the existing gate runner/evidence policy.
  No support-matrix entry is added before S2 (and S3 if claimed) passes.

## 6. Blockers

1. **No Wine under the OS Linux ABI yet.** The Wine 11.0 console-only package
   was built and passed x86_64/i386 console probes in the WSL2 builder; the
   first staged W3 attempt under the OS now executes `wineboot`/`wine` but fails
   before the Wine server in preloader/shared-user-data address-space setup.
   The exact stack/`MAP_FIXED_NOREPLACE`/lazy-reservation blockers and staged
   artifacts are in [w3-wine-console.md](w3-wine-console.md). W3 and W5 remain
   blocked.
2. **OS process creation is still partial.** fork/exec/wait and
   posix_spawn/vfork/clone3 are verified, but `waitid`, process groups,
   stop/continue, 32-bit Linux process creation and full SIGCHLD/wait semantics
   remain. Wine still needs procfs and a mounted per-user prefix to run.
3. **User signals are partially implemented.** The x86-64 signal slice at
   `6ae19cf3` passes `linux-glibc-signal`. Current source adds x86-64 real-time
   signal delivery 32-64 (SIGCANCEL/SIGSETXID), full 64-bit `rt_sigreturn`
   masks and RT signalfd; host validation passes and the guest rerun is
   pending. `SA_RESTART`/EINTR wiring, asynchronous delivery to spinning user
   threads, multi-instance RT queueing, stop/continue job control, compat32
   signal frames and full UID/process-group permissions still remain.
4. **New-WoW64 kernel interface is partial.** Commit `2c1cee22` adds
   compat32 entry, `set_thread_area`/`get_thread_area` GDT TLS,
   `ARCH_SET_GS` and `int 0x80` from a 64-bit CS; `modify_ldt`/LDT, compat
   signal delivery and OS-level verification remain.
5. **Remaining G3 host interfaces are missing.** procfs, a complete glibc
   runtime filesystem, XWayland/font runtime, socket/VFS semantics and full
   thread/TLS/GS interactions still need OS-level proof. No Wine process has
   run under the OS.
6. **xwayland-gui profile and fonts are not built/verified.** The console
   profile intentionally has no display driver. GUI acceptance and
   SteamSetup cannot start until XWayland, X11 dev/runtime packages, the
   `winex11` driver build and fonts exist.
7. **procfs and POSIX file semantics are partial.** Wine's loader, server
   directory checks and prefix creation depend on them.
8. **SteamSetup is untouched.** The target remains blocked by the SteamSetup
   document and the roadmap. Host-side payload extraction is not evidence.
   Even after Wine runs minimal 32-bit probes, the NSIS-3 installer and its
   Win32 GUI/installer stack must pass S2 before any SteamSetup support claim.

## 7. First actionable order

1. Complete the remaining x86-64 signal semantics (`SA_RESTART`/EINTR,
   async delivery, multi-instance RT queueing, stop/continue) and the W3 Linux
   stack/MAP_FIXED_NOREPLACE/lazy-reservation blockers recorded in
   [w3-wine-console.md](w3-wine-console.md).
2. Finish and commit the x86 compat32 kernel work: LDT, `set_thread_area`,
   `modify_ldt`, `ARCH_SET_GS`, compat signal delivery, low-address mmap, and
   add tests for both 32-bit and 64-bit `int 0x80` entry.
3. Add the `/proc` view, filesystem mode/ownership/umask semantics and the
   X11/XWayland plus font packages required by the G5 GUI profile.
4. Build the `xwayland-gui` Wine profile in the isolated builder, then install
   the console and GUI packages at `/system/wine/11.0` and execute W3–W6 in
   order on the OS.
5. Only then attempt SteamSetup S2 and, separately, S3.

Until W3–W6 and S2 are recorded as passing, the correct status is:
**Wine integration blocked; SteamSetup not supported.**
