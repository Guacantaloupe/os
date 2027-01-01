# VLC on the glibc Wayland GPU stack

## Status

**VLC normal headless WAV playback now passes in the OS after the x86-64
real-time-signal / SIGCANCEL fix.** The earlier hang was diagnosed as
`pthread_join` waiting for the decoder thread because glibc's SIGCANCEL=32 was
not deliverable; the fix is verified by both the final `glibc signal probe:
PASS` and the VLC playback markers. The official Ubuntu 24.04
`vlc 3.0.20-3build6` package closure is pinned, assembled, and passes host
`--version`, module-list and headless dummy-output playback probes. The
materialized runtime was staged into `/root/blender-data-gpt.img:/vlc` on
2026-12-29. The first OS run failed at `vlc --version` with the libnuma
`sched_getaffinity` OOM; after that kernel fix the second run passed version.
The probe2 run identified the next blocker: the OS lacked x86-64
`rt_sigtimedwait`, so VLC's main-thread `sigwait()` returned and the playlist
was released before input read. The sigwaitfix kernel implements that syscall.
The sigwaitfix OS run now passes `sigtimedwait PASS`, probe-wav, version and
probe-wav-child.  Playback opens the WAV with filesystem access, runs wav/araw,
reaches EOF and initializes audio output, then stops at
`main input debug: waiting decoder fifos to empty`.  QMP showed the VLC main
thread in the rt_sigtimedwait polling sleep.  The later futex mapping (below)
identified `tid60` in `pthread_join` waiting for the decoder thread, not a
lock cycle; the join futex word 62 is tid62's TID in its pthread descriptor.
The playlist exit handler has not run, so no `pthread_kill(main, SIGTERM)` has
been sent.  The VLC QEMU was released after saving the evidence.  The `--no-audio` diagnostic run passed (`vlc-noaudio PASS`,
`headless WAV playback exit status 0`, opened/demux/eof/playlist-end PASS,
decoder-present no, audio-out-dummy-present yes), so input/ES/exit and dummy
audio-output initialization are not the blocker.  The normal run's extra
thread is the audio decoder thread; the araw/scaletempo/adummy/file modules
have no blocking primitives of their own, and the audio-output core has only
mutexes (no thread, condvar wait or timer).  The corrected diagnosis and the
kernel fix are in the
[pthread-cancel/SIGCANCEL fix record](../evidence/vlc/20261230-vlc-pthread-cancel-rt-signal-fix.md):
`tid60` is in `pthread_join` for `tid62`, whose futex word 62 is the target
TID, not a lock owner; `tid62` is idle on the empty `p_fifo` condition
variable.  The new RT-signal kernel and two ESPs ran successfully:
`build/run-wsl-qemu-vlc-rtsignal.sh` produced `headless WAV playback exit
status 0`, `playback opened/demux/decoder/audio-out-dummy PASS` and
`vlc-probe PASS`; `build/run-wsl-qemu-rt-signal-probe.sh` ended with
`glibc signal probe: PASS`.  A signalfd fd-argument ABI bug and a
two-record signalfd read loop were exposed by the extended probe and fixed in
the signalfdread kernel.  VLC does not use signalfd, so its playback evidence
is from the 5110 RT-signal kernel.  See
[the VLC OS headless-pass record](../evidence/vlc/20261230-vlc-os-rtsignal-pass.md).
There is still **no VLC window, no real audio-device test and no VLC GPU
context in the OS**.

Evidence:

- [host runtime summary](../evidence/vlc/20261229-vlc-host-runtime-summary.txt)
- [version launcher log](../evidence/vlc/20261229-vlc-host-launcher-version.log)
- [module probe log](../evidence/vlc/20261229-vlc-host-launcher-modules.log)
- [headless playback log](../evidence/vlc/20261229-vlc-host-launcher-probe.log)
- [full host module list](../evidence/vlc/20261229-vlc-host-module-list.txt)
- [stage-script self-test on a throwaway image](../evidence/vlc/20261229-vlc-host-stage-selftest.log)
- [OS data-image staging record](../evidence/vlc/20261229-vlc-os-staging.txt)
- [first OS run failure and affinity-fix record](../evidence/vlc/20261229-vlc-os-first-run-affinityfix.md)
- [host LD_DEBUG load chain for libx265/libnuma](../evidence/vlc/20261229-vlc-affinity-lddebug.txt)
- [second OS run and playback probe](../evidence/vlc/20261230-vlc-os-second-run-playback.md)
- [host failed-open marker log](../evidence/vlc/20261230-vlc-host-failed-open.log)
- [host VLC plugin-load evidence](../evidence/vlc/20261230-vlc-host-plugin-load.txt)
- [host VLC Wayland GUI validation](../evidence/vlc/20261230-vlc-gui-host-wayland.md)
- [host VLC Wayland GUI full log](../evidence/vlc/20261230-vlc-gui-host-wayland.log)
- [VLC GUI ESP manifest](../../build/wayland-only-vlc-gui-esp.manifest.txt)
- [VLC GUI QMP run script](../../build/run-wsl-qemu-vlc-gui.sh)
- [QtWayland overlay dry-run manifest](../../build/vlc-qtwayland-overlay.manifest.txt)
- [image vs host VLC plugin hashes](../evidence/vlc/20261230-vlc-image-plugin-hashes.txt)
- [host probe2 launcher log](../evidence/vlc/20261230-vlc-host-probe2-launcher.log)
- [host probe2 VLC verbose log](../evidence/vlc/20261230-vlc-host-probe2-vlc.log)
- [host probe2 forced-failure log](../evidence/vlc/20261230-vlc-host-probe2-failure-log.txt)
- [third OS run serial log with full VLC log](../evidence/vlc/20261230-vlc-os-third-run-serial.log)
- [sigwait root-cause record](../evidence/vlc/20261230-vlc-sigwait-root-cause.md)
- [host no-sigwait reproduction](../evidence/vlc/20261230-vlc-host-no-sigwait-repro.log)
- [glibc sigwait-to-syscall-128 disassembly](../evidence/vlc/20261230-vlc-glibc-sigwait-disasm.txt)
- [host sigwaitfix launcher log](../evidence/vlc/20261230-vlc-host-sigwaitfix-launcher.log)
- [sigwaitfix playback hang record](../evidence/vlc/20261230-vlc-os-sigwaitfix-hang.md)
- [sigwaitfix live VLC log](../evidence/vlc/20261230-vlc-os-sigwaitfix-live-vlc.log)
- [sigwaitfix QMP thread table](../evidence/vlc/20261230-vlc-os-sigwaitfix-hang-threads.txt)
- [QMP thread-inspection procedure](../evidence/vlc/qmp-thread-inspection.md)
- [pthread-cancel/SIGCANCEL root-cause and RT-signal fix](../evidence/vlc/20261230-vlc-pthread-cancel-rt-signal-fix.md)
- [RT-signal host probe log](../evidence/linux-glibc-signal/20261230-rt-signal-host-probe.log)
- [RT-signal VLC ESP manifest](../../build/wayland-only-vlc-esp-rtsignal.manifest.txt)
- [RT-signal VLC run script](../../build/run-wsl-qemu-vlc-rtsignal.sh)
- [RT-signal probe ESP manifest](../../build/wayland-only-rt-signal-esp.manifest.txt)
- [RT-signal probe run script](../../build/run-wsl-qemu-rt-signal-probe.sh)
- [offline playback futex analysis](../evidence/vlc/20261230-vlc-playback-futex-analysis.md)
- [host no-audio diagnostic log](../evidence/vlc/20261230-vlc-host-noaudio.log)
- [host no-audio launcher validation log](../evidence/vlc/20261230-vlc-host-noaudio-launcher.log)
- [OS no-audio diagnostic run serial log](../evidence/vlc/20261230-vlc-noaudio-run-serial.log)
- [audio-path isolation analysis](../evidence/vlc/20261230-vlc-audio-path-analysis.md)
- [no-audio diagnostic ESP manifest](../../build/wayland-only-vlc-esp-noaudio.manifest.txt)
- [no-audio diagnostic run script](../../build/run-wsl-qemu-vlc-noaudio.sh)
- [audio-path diagnostic ESP manifest](../../build/wayland-only-vlc-esp-audiodiag.manifest.txt)
- [audio-path diagnostic run script](../../build/run-wsl-qemu-vlc-audiodiag.sh)
- [VLC hang collection script](../../build/vlc-research/collect-vlc-hang.sh)
- [VLC next-round diagnostic runbook](../evidence/vlc/vlc-hang-diagnostic-runbook.md)

## Package base: no official Linux AppImage

VideoLAN does not publish an official Linux VLC AppImage.  The release tree has
no `linux/` or AppImage entry in any of the 24 of 25 `3.0.0`-`3.0.24` release
directories that were checked (the `3.0.9` directory fetch failed); the
`last/` and `3.0.24/` directories have none, and the VideoLAN Linux download
page links only distribution package pages.  Third-party AppImages exist but
were not used.  Sources:
<https://www.videolan.org/vlc/download-linux.html>,
<https://download.videolan.org/pub/videolan/vlc/>, and
<https://packages.ubuntu.com/noble/vlc>.

The pinned base is therefore the official Ubuntu 24.04 (noble) archive package
`vlc 3.0.20-3build6` (amd64), which matches the OS glibc 2.39 baseline.

Cache check before downloading: no VLC package was installed in the
`os-w6-driver-stage` WSL distro, and no VLC deb/AppImage cache was found in
`/root`, `/tmp`, `/var/cache/apt/archives`, `/opt` or the Windows user
Downloads/Desktop/Documents/Temp folders.  Network access to the Ubuntu
archive and VideoLAN worked; the pinned debs were fetched fresh.

- 117 base packages: 115 from `apt-get -s install --no-install-recommends vlc`
  (47.4 MB compressed) plus `qtwayland5 5.15.13-1` and
  `libqt5waylandclient5 5.15.13-1` for the Qt Wayland client QPA subset.
- 80 extra DSO-provider packages found by resolving the base tree's `ldd`
  closure (31.9 MB compressed).  Their 87 required sonames are listed in
  `scripts/linux-vlc-runtime-dsos.txt`.
- Every `.deb` is pinned by SHA-256, size and exact package version in
  `scripts/linux-vlc-runtime.lock` (197 entries).  The verified debs are also
  retained in the WSL host cache under `/root/vlc-3.0.20/debs` (117) and
  `/root/vlc-3.0.20/debs-extras` (80); the fetch script reuses them and only
  downloads missing files, so the runtime can be rebuilt without the network.
- Assembled host runtime: `/root/vlc-3.0.20/runtime`, 1,294 files, 131
  symlinks, 201,705,314 bytes (~192 MiB apparent).
- The lwext4 `/data` filesystem is file/directory-only.  Before the QtWayland
  overlay, materializing symlinks as regular files and breaking hard links
  gave an OS-ready tree of 311,497,276 bytes (~297.1 MiB apparent; one dangling
  `qtchooser` symlink was removed).  The QtWayland client overlay adds 15 files
  totaling 4,744,536 bytes (the lib symlink names are materialized; dry-run
  manifest under `build/`), and the current data image has not yet been
  overlaid.  The VLC tree + extra DSOs have no unresolved `ldd` dependencies
  and no DSOs outside the glibc 2.39 boot-module baseline plus the existing
  `/data/blender/lib` tree.

The Ubuntu 24.04 archive pin is 3.0.20.  VideoLAN's latest source release is
3.0.24 (published tarball SHA-256
`e7cab503d1d7d5849b89d2cf0e1ee60d0ef6d012407791b644b9cfc0cc225fdf`); newer
Ubuntu suites package 3.0.24 against newer glibc baselines, so an update needs
a glibc 2.39-compatible build.  This is follow-up work, not part of this
bring-up.

## Launcher and probes

New files:

- `tests/linux_vlc_launcher.c` - static x86-64 glibc launcher, booted as
  `linux:smoke`.  Default mode first runs a 100 ms `sigtimedwait` syscall
  probe, writes a generated 0.25 s 44.1 kHz mono 16-bit PCM WAV to
  `/data/users/vlc/tmp/vlc-probe.wav`, verifies it from the launcher and a
  forked child, runs `vlc --version`, then plays it with
  `--intf dummy --aout dummy --vout dummy --no-dbus --play-and-exit`.  It
  persists the `-vv` log to `/data/users/vlc/vlc-probe.log`, requires the
  generic `successfully opened`, `using demux module`, `using audio decoder
  module` and dummy audio output lines, and dumps the log tail to serial on
  failure.  The `-VersionOnly` build runs only `vlc --version`; the `-Modules`
  build runs `vlc --list` and checks for the `gl`, `egl_wl`, `wl_shm`, `pulse`,
  `alsa`, `avcodec`, `wav` and `dummy` module descriptions.  The `-Gui` build
  adds the QtWayland preflight and runs `--intf qt --aout dummy --no-dbus
  --loop --no-qt-privacy-ask --no-qt-error-dialogs`; it sets
  `QT_PLUGIN_PATH=/data/vlc/usr/lib/x86_64-linux-gnu/qt5/plugins`,
  `QT_QPA_PLATFORM=wayland`, `WAYLAND_DISPLAY=/os-wayland-0` and waits for the
  Wayland socket and the `using interface module "qt"` log marker before
  leaving VLC open for QMP screenshot/input/close.
- `tests/linux_vlc_nonroot_shim.c` - small x86-64 ET_DYN shim for the OS's
  missing uid model (see below).
- `scripts/build-linux-vlc-launcher.ps1` - cross-builds the launcher variants
  and the shim with the pinned glibc 2.39 sysroot; verifies the launcher is a
  static x86-64 ET_EXEC with no `PT_INTERP` and the shim is ET_DYN with no
  `NEEDED` entries.
- `scripts/fetch-linux-vlc-runtime.sh` - downloads and verifies the 197 pinned
  debs, assembles the runtime with the QtWayland client QPA subset, and installs
  the shim.
- `scripts/stage-linux-vlc-image.sh` - guarded full `/data` image merge (backup
  by default, in-use and free-space checks, `/vlc` materialization).  Used for
  the OS staging and self-tested on a throwaway image.
- `scripts/stage-linux-vlc-qtwayland-image.sh` - prepared guarded overlay that
  adds only the QtWayland client subset to an existing `/vlc` image tree; not
  run yet while the QEMU/data image is owned by the Windows Blender run.
- `build/qmp-vlc-gui-input.py` - QMP Unix-socket keyboard/relative-pointer
  helper for the GUI acceptance (`key spc`, `key alt f4`, optional `click`).
- `build/vlc-gui-qmp-acceptance.sh` - after the GUI QEMU starts, waits for the
  window marker, captures screenshots, sends space to toggle play/pause, closes
  with Alt+F4 and checks the final `vlc-gui PASS`.
- `build/run-wsl-qemu-vlc-gui.sh` and
  `build/wayland-only-vlc-gui-esp` - dedicated GUI ESP/run script.

Launcher SHA-256 values (headless variants from `build/vlc-launcher/`; GUI from
`build/vlc-gui-launcher/`):

```text
vlc-launcher.elf          9782869b007b350a6fa6ad1344cdcb42db8672b9bcd7863ec7ee52ab984f4fd3
vlc-version-launcher.elf  5f97559a6f31b578c4ad78005fd1b2206bea7a4a0fa68938e92d0dc09ebc2ec1
vlc-modules-launcher.elf  159718f8934fcb8fe371273f6d0eabef6baefda03ae9dd60d9c8226d3512d10f
vlc-gui-launcher.elf      afc451d41b6b4dbb54424b190f4e7d8c37ef5afa00b642188094b46e17500ed7
libvlc-nonroot.so         3a14695820c9131015b8dc5a221ece33874bb284fb72614939d0eab6fbd96c79
```

Host probe results (Ubuntu 24.04.5 WSL2, glibc 2.39, no `/dev/dri`, no GPU
context):

```text
VLC version 3.0.20 Vetinari (3.0.20-0-g6f0d0ab126b)
linux-vlc: module gl PASS
linux-vlc: module egl_wl PASS
linux-vlc: module wl_shm PASS
linux-vlc: module pulse PASS
linux-vlc: module alsa PASS
linux-vlc: module avcodec PASS
linux-vlc: module wav PASS
linux-vlc: module dummy PASS
linux-vlc: vlc-modules PASS
linux-vlc: sigtimedwait PASS
linux-vlc: probe-wav PASS bytes=22094 path=/data/users/vlc/tmp/vlc-probe.wav
VLC version 3.0.20 Vetinari (3.0.20-0-g6f0d0ab126b)
linux-vlc: vlc --version exit status 0
linux-vlc: probe-wav-child PASS
linux-vlc: headless WAV playback exit status 0
linux-vlc: playback opened PASS
linux-vlc: playback demux PASS
linux-vlc: playback decoder PASS
linux-vlc: playback audio-out-dummy PASS
linux-vlc: vlc-probe PASS
```

`vlc` returns 0 even when a media file cannot be opened, and a failed or empty
input still initializes the dummy audio output.  The current probe therefore
runs with `-vv`, persists the log at `/data/users/vlc/vlc-probe.log`, requires
the generic `successfully opened`, `using demux module`, `using audio decoder
module` and dummy audio output lines, and prints the log tail on failure.  The
older probe hard-coded the host's `wav`/`araw` module names and left the log in
guest `/tmp`; that was too specific and lost the second OS run's exact error
(see below).

Host validation used a host-only `/data/vlc` symlink to the assembled runtime
and a `/data/users/vlc` directory; it did not touch the OS data image.  The
WSL host has no `/data/blender/lib`, so the same sonames were satisfied by the
host's Ubuntu 24.04 libraries; the closure check above confirms the OS's
`/data/blender/lib` provides them.  The static launcher binaries from
`build/vlc-launcher/` were run from WSL.

The full host `--list` output has 1,009 module lines; the checked modules include
the Wayland (`egl_wl`, `wl_shm`), GL (`gl`), audio (`pulse`, `alsa`) and codec
(`avcodec`) plugins.  This proves only that the modules load in the host glibc
runtime.  It does not create an EGL/GL context or connect to a Wayland
compositor.

Build and host-fetch commands:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-vlc-launcher.ps1 -OutputDirectory build/vlc-launcher
# optional: -VersionOnly or -Modules
```

```bash
cd /mnt/c/Users/scree/Desktop/os
bash scripts/fetch-linux-vlc-runtime.sh
```

The fetch script uses the WSL's configured Ubuntu 24.04 apt lists and the
host cache; run `apt-get update` there first if the lists are empty.

## uid workaround

The OS has no user-identity model: `getuid()`/`geteuid()` report 0 and there is
no `setuid` syscall.  VLC refuses to start when `geteuid() == 0` unless built
with `ALLOW_RUN_AS_ROOT`; the Ubuntu package is not.  The launcher therefore
preloads `/data/vlc/libvlc-nonroot.so`, which reports uid/euid 1000 to the
unmodified VLC binary.  This was exercised by the host probes and is a
bring-up shim, not a security boundary.  It should be removed when the OS gains
a uid model or VLC is rebuilt with `ALLOW_RUN_AS_ROOT`.  The first OS run
accepted this `/data` `LD_PRELOAD`: the launcher reached preflight PASS and VLC
executed; it failed later in libnuma, not in the root check.

## Wayland GUI preparation

The headless acceptance binaries/ESP remain unchanged.  A dedicated `-Gui`
launcher build and a separate GUI ESP add the Qt Wayland client path:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-vlc-launcher.ps1 -OutputDirectory build\vlc-gui-launcher -Gui
```

The host runtime now includes the QtWayland client QPA subset
(`qtwayland5 5.15.13-1` + `libqt5waylandclient5 5.15.13-1`; 197 pinned
packages) and sets, in the GUI launcher:

```text
QT_PLUGIN_PATH=/data/vlc/usr/lib/x86_64-linux-gnu/qt5/plugins
QT_QPA_PLATFORM=wayland
QT_QPA_PLATFORM_PLUGIN_PATH=/data/vlc/usr/lib/x86_64-linux-gnu/qt5/plugins/platforms
WAYLAND_DISPLAY=/os-wayland-0
XDG_RUNTIME_DIR=/data/users/vlc/run
```

The GUI launcher runs `vlc --intf qt --aout dummy --no-dbus --loop
--no-qt-privacy-ask --no-qt-error-dialogs` with the generated WAV, waits for
the Wayland socket and the `using interface module "qt"` log marker, and stays
open until the window is closed through QMP.  Host WSLg validation passed
plugin loading (`libqwayland-generic`, `libxdg-shell`, `libbradient`,
`libqt-plugin-wayland-egl`), Qt interface initialization and WAV playback
through `adummy`; the host check invokes the runtime's VLC/Qt directly, while
the static `-Gui` launcher's socket/window/QMP-close flow awaits the guest run.
See [the host validation record](../evidence/vlc/20261230-vlc-gui-host-wayland.md).

The current data image has **not** been overlaid yet.  Once the image is free,
apply `scripts/stage-linux-vlc-qtwayland-image.sh` (dry-run manifest:
[`build/vlc-qtwayland-overlay.manifest.txt`](../../build/vlc-qtwayland-overlay.manifest.txt)),
then run:

```bash
bash build/run-wsl-qemu-vlc-gui.sh      # GUI ESP
bash build/vlc-gui-qmp-acceptance.sh    # after the GUI QEMU is running
```

Expected serial markers are documented in the
[GUI ESP manifest](../../build/wayland-only-vlc-gui-esp.manifest.txt):
`linux-vlc: preflight PASS`, `GUI waiting for /os-wayland-0`,
`GUI wayland socket ready`, `GUI window ready`, then after QMP Alt+F4
`GUI exit status 0`, `GUI interface-qt/opened/demux/decoder/audio-out-dummy PASS`
and `linux-vlc: vlc-gui PASS`.  The QMP helper can capture
`build/vlc-gui/window.png` and `build/vlc-gui/paused.png`, send `spc` for
play/pause, and send `alt f4` for close.  **No OS GUI window, screenshot,
input/close or GPU context is claimed until that guest run completes.**

## OS staging and remaining work

On 2026-12-29 the materialized VLC tree was staged into the shared
`/root/blender-data-gpt.img` at `/vlc` with:
`scripts/stage-linux-vlc-image.sh --image /root/blender-data-gpt.img --runtime /root/vlc-3.0.20/runtime --no-backup`.
The script reported 304,197 KiB staged, 524,159 KiB free before and 218,881 KiB
free after (including its 64 MiB reserve). A read-only mount confirmed
`/vlc/usr/bin/vlc` and `/vlc`; `df` reported about 214 MiB free. The image was
not attached to a loop device or mounted by another process when staging ran.
The resulting image SHA-256 is
`22685af3d64740fe61bebf1f32eef4447d0774125045a87c8caf69091c97c155`.
The `/users/vlc` HOME tree is created by the VLC launcher, not staged by this
script. `--no-backup` was used because host disk space is tight; there is no
pre-VLC copy of this image. A second stage is refused because `/vlc` already
exists. The first OS run later created the launcher HOME tree `/users/vlc` on
the image; the staging-time SHA above predates that run.

The stage script was self-tested on a throwaway 1.5 GiB ext4 image: it staged
the materialized tree with zero symlinks and zero hard links, preserved an
existing `/blender` file, and refused a second run because `/vlc` already
existed.

## First OS run and affinity fix

The first OS run used the futex/SYS_EXIT candidate kernel
(`build/isolated-x86_64-kernel/kernel.elf`, SHA-256
`a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`) and the
VLC-staged data image.  It reached `linux-vlc: preflight PASS` and the OS
Wayland compositor became ready, but `vlc --version` then failed with
`Out of memory allocating bitmask: Cannot allocate memory` and exit status 1.

The OOM message is from libnuma 2.0.18, not VLC and not actual memory pressure.
VLC's `--version` path loads its codec plugin bank, including
`libx265_plugin.so` -> `libx265.so.199` -> `libnuma.so.1`.  libnuma's
`set_numa_max_cpu()` probes the raw `sched_getaffinity` syscall with 4096-bit
(512-byte) masks and expects Linux to accept buffers larger than the kernel
cpumask.  The OS rejected every length above 128 bytes with `EINVAL`; libnuma
finished its retry loop with `cpumask_sz = -8`, called
`numa_bitmask_alloc((unsigned)-8)`, and the resulting huge `calloc` produced
the misleading OOM.  The QEMU stderr libEGL/GTK warnings are from the host
display path and are unrelated.

The compositor did start and became ready at `/os-wayland-0`.  The
`linux:smoke` module starts before the compositor service is ready; the welcome
client's `compositor connection failed (errno=111)` occurred before the
compositor service-ready line and is a separate client startup race.  The VLC
headless probe uses only dummy outputs and never waits for Wayland, so
compositor/linux-smoke order is not the cause of this VLC failure.

Fix: `kernel/src/syscall/syscall.c` now accepts oversized CPU-mask buffers for
both x86-64 and AArch64, copies/reads only the 64-bit mask, and returns 8 bytes
from `sched_getaffinity` like Linux.  Rebuilt artifacts:

- kernel: `build/isolated-x86_64-kernel-affinityfix/kernel.elf`,
  1,856,608 bytes, SHA-256
  `5b99388b39946563542fd593a6da6182b9a23bc5c595b9229aae230ba0a9c4e8`,
  Limine BLAKE2b-512
  `919e5bee09cb1c8914d3c7ffd95d437726f4444fd8a81f865a0448a5d73e9793624911357f0a5eee468d3e69846ac6aaa289c94062b2983b9f81d1bc1662ab6c`;
- ESP: `build/wayland-only-vlc-esp-affinityfix`, copied from the futexfix ESP;
  only `kernel.elf`/`limine.conf` differ, 38 Limine paths verify, and
  `linux-smoke.elf` (SHA-256 `d7caec...c45`) and its Limine module digest are
  unchanged;
- retry script: `build/run-wsl-qemu-vlc-affinityfix.sh`, with separate serial
  log `build/qemu-wsl-vlc-affinityfix.log`.

See the [first-run record](../evidence/vlc/20261229-vlc-os-first-run-affinityfix.md)
for the log line references and full diagnosis.  The affinity retry was
subsequently run; see the next section.

## Second OS run and playback probe

The affinity-fixed ESP (`build/wayland-only-vlc-esp-affinityfix`) and the
VLC-staged data image were run again.  The version path now passes:

```text
linux-vlc: vlc --version exit status 0
linux-vlc: headless WAV playback exit status 0
linux-vlc: playback opened FAIL
linux-vlc: playback demux-wav FAIL
linux-vlc: playback decoder-araw FAIL
linux-vlc: playback audio-out-dummy PASS
linux-vlc: vlc-probe FAILED
```

This is a real input failure, not merely a missing log line.  The `-vv`
capture worked (the dummy-audio debug line was present), but a host run with a
nonexistent input also exits 0 and prints the dummy audio output while omitting
the generic `successfully opened`/demux/decoder lines.  The OS marker pattern
matches that failed-input pattern.  The launcher's old `wav`/`araw` names were
over-specific and are now generic, but the generic `successfully opened` check
failed too.  Host `--version` loads all VLC plugins including
`filesystem`/`wav`/`araw`, and those plugin files in the image match the host
hashes ([evidence](../evidence/vlc/20261230-vlc-image-plugin-hashes.txt)), so
missing/corrupt plugins are not the leading cause.  The remaining
candidates are VLC file-open/VFS visibility and input-thread setup.

The old launcher kept the only useful VLC error in guest `/tmp/vlc-probe.log`
and never printed it; that log was lost when QEMU stopped.  Probe2 changes the
default launcher to

- write the WAV to `/data/users/vlc/tmp/vlc-probe.wav` and the VLC `-vv` log to
  `/data/users/vlc/vlc-probe.log` (persistent on the data image);
- write and `fsync` the WAV before the version run, then verify it from the
  launcher and from a separate forked child (`probe-wav`/`probe-wav-child`);
- accept any demux/decoder module while still requiring
  `successfully opened` and the dummy audio output;
- print the playback log tail on failure and leave the full log on `/data`.

Host probe2 passes.  New artifacts: ESP `build/wayland-only-vlc-esp-probe2`
(affinity-fixed kernel unchanged; only `linux-smoke.elf` and `limine.conf`
differ; 38 Limine paths verify), new launcher SHA-256
`95a805059fa2879581744f75572e163044ef4a9f14d48ca5f064e6f57460dac5` and
Limine module digest
`9b9275c9ea9bf7bb9277b76e305e681c417163809143731a53d3dc40fe353207538f449c5f9ff4d19d63f10ff92f8a2557c5cdfa97a655ba1840d1eaac789c39`,
and `build/run-wsl-qemu-vlc-probe2.sh` with serial log
`build/qemu-wsl-vlc-probe2.log`.  Probe2 was later run; see the next section.
See the
[second-run record](../evidence/vlc/20261230-vlc-os-second-run-playback.md).

## Third OS run and sigwait root cause

Probe2 ran with the complete `-vv` log persisted.  The filesystem access module
used `filesystem` and opened the WAV successfully; there was no `cannot open
file` or `read error`.  However, `main libvlc debug: exiting` appeared before
the playback/read, followed by playlist destruction and
`incoming request - stopping current input`.  `cache_read` then reported
0 bytes.  The 0-byte prefill is a shutdown symptom, not a read syscall
returning 0.

VLC 3.0.20's main thread calls glibc `sigwait()` (x86-64
`rt_sigtimedwait`, syscall 128) after `libvlc_playlist_play()`, and ignores
its return value.  The OS had no syscall 128, so `sigwait()` returned ENOSYS
immediately and VLC began `libvlc_release()` while the input was starting.
A host LD_PRELOAD reproduction with `sigwait()` forced to fail and the same
valid WAV reproduces the exact sequence (filesystem access success, early
main exit, playlist destruction, 0-byte prefill, no demux, dead input):
[host no-sigwait reproduction](../evidence/vlc/20261230-vlc-host-no-sigwait-repro.log).
The lseek/SEEK_END/fstat/read/O_NONBLOCK/stat-layout hypotheses are therefore
not the cause of this symptom.

Fix and new artifacts:

- kernel x86-64 `rt_sigtimedwait` implementation, dispatch and
  dispatch-without-process-lock entry in `kernel/src/syscall/syscall.c`;
  syscall constant in `kernel/include/abi/linux_x86_64.h`.  The earlier
  affinity fix remains.  The signal support record is
  [Linux signal support](../linux-signals.md).
- kernel: `build/isolated-x86_64-kernel-sigwaitfix/kernel.elf`, SHA-256
  `e09e7f845797815ba877defc1dd63b0cda0c78d8ae541b7623271e53243de5c0`,
  Limine BLAKE2b-512
  `98b3f6fe2dcb79c0b6cf4662bdcf1f52763e849423290c8bf9d0a0b4b2676a0ae089ff35649a705b1cbbe23cb6d51a0e1376410127e71095f895decbae3bf813`;
- launcher adds a 100 ms `sigtimedwait` probe: SHA-256
  `9782869b007b350a6fa6ad1344cdcb42db8672b9bcd7863ec7ee52ab984f4fd3`,
  Limine digest
  `8e9677b74f40903d06195c0ca5e934b8a4bd07e9434f33b490d0aa1d42d9bc311328aabca32146c0ed2e7d9d1bff91b3a254ceb340242b748c64706a8650a033`;
- ESP: `build/wayland-only-vlc-esp-sigwaitfix` (only `kernel.elf`,
  `linux-smoke.elf` and `limine.conf` differ from probe2; 38 Limine paths
  verify);
- retry script: `build/run-wsl-qemu-vlc-sigwaitfix.sh`, with serial log
  `build/qemu-wsl-vlc-sigwaitfix.log`.

Expected new marker `linux-vlc: sigtimedwait PASS`, then the probe-wav,
version, probe-wav-child, and `playback opened/demux/decoder/audio-out-dummy
PASS` markers.  The retry was run; see the next section.  See the
[sigwait root-cause record](../evidence/vlc/20261230-vlc-sigwait-root-cause.md).

## Fourth OS run and playback-thread futex hang

The sigwaitfix ESP/script run passed `linux-vlc: sigtimedwait PASS`,
probe-wav, `vlc --version exit status 0` and probe-wav-child, but never printed
`headless WAV playback` or `vlc-probe`.  The launcher was blocked in its
blocking `waitpid()`; it has no timeout.  The QEMU was idle and was released
via QMP after the evidence was saved.

The live VLC log reached filesystem access, `successfully opened`, wav demux,
araw decoder, EOF, audio-output initialization, and then:

```text
main input debug: Decoder wait done in 1500 ms
main input debug: waiting decoder fifos to empty
```

The host success log continues with `killing decoder fourcc`, `dead input`,
`end of playlist, exiting`.  The guest log does not, and it stopped growing.
QMP threads showed, in VLC group 54:

```text
linux-fork  tid 54  BLOCKED  futex_waiting=0  wake_deadline=130073
linux-clone tid 55  BLOCKED  futex_waiting=1  wake_deadline=0  futex 0x40030738
linux-clone tid 60  BLOCKED  futex_waiting=1  wake_deadline=0  futex 0x110495990
linux-clone tid 62  BLOCKED  futex_waiting=1  wake_deadline=0  futex 0x12cc1b0c4
```

The main thread is in the rt_sigtimedwait polling sleep (short wake deadline),
not in a futex wait.  The exit handler has not run, so no
`pthread_kill(main, SIGTERM)` was sent and the main thread has no signal to
receive.  This is not a missing-syscall failure and not file VFS: the file
path reached EOF and decoded.

The later futex-word mapping corrected the "playback-thread lock/futex wait"
interpretation: `tid62` is idle on the decoder `p_fifo` condition variable, and
`tid60` is in `pthread_join` waiting for `tid62`.  The join futex word
(`0x3e` in the later capture) is tid62's TID in its pthread descriptor, not a
mutex owner.  The blocker is the OS's rejection of glibc `SIGCANCEL`=32, not
a VLC lock cycle.  See the
[pthread-cancel/SIGCANCEL fix record](../evidence/vlc/20261230-vlc-pthread-cancel-rt-signal-fix.md).
The RT-signal kernel/ESPs and run scripts are listed above.

Evidence: [hang record](../evidence/vlc/20261230-vlc-os-sigwaitfix-hang.md),
[live VLC log](../evidence/vlc/20261230-vlc-os-sigwaitfix-live-vlc.log),
[QMP thread table](../evidence/vlc/20261230-vlc-os-sigwaitfix-hang-threads.txt),
[QMP thread-inspection procedure](../evidence/vlc/qmp-thread-inspection.md).

Remaining OS work:

1. Validate the built x86-64 real-time-signal kernel in the OS.  The normal
   VLC hang was corrected to `pthread_join` waiting for the decoder thread
   because SIGCANCEL=32 was not deliverable.  The kernel now accepts and
   delivers x86-64 signals 1-64, restores the full 64-bit mask in
   `rt_sigreturn`, and allows RT signalfd.  The new VLC ESP/script
   (`build/wayland-only-vlc-esp-rtsignal`,
   `build/run-wsl-qemu-vlc-rtsignal.sh`) and probe ESP/script
   (`build/wayland-only-rt-signal-esp`,
   `build/run-wsl-qemu-rt-signal-probe.sh`) have both passed in QEMU; the final
   `glibc signal probe: PASS` and the VLC playback markers are retained in
   `build/`.  AArch64 and the int80 compat ABI remain safe rejections; AArch64
   needs a separate signal-frame implementation for RT signals.
2. Wayland GUI: the host runtime now carries the QtWayland client QPA subset
   (`qtwayland5 5.15.13-1` + `libqt5waylandclient5 5.15.13-1`, 197 pinned
   packages), a dedicated `-Gui` launcher is built, and a separate GUI ESP is
   prepared.  Host WSLg validation passed Qt plugin loading (`libqwayland-generic`,
   `libxdg-shell`, `libbradient`, `libqt-plugin-wayland-egl`), Qt interface
   initialization and WAV playback through `adummy`.  The QtWayland overlay
   still has to be added to the data image, then the guest run must prove a
   real window, QMP input and close.  `gl`/`egl_wl`/`wl_shm` modules only prove
   compiled-in support; no OS GUI/window/GPU acceptance yet.
3. Audio: the `pulse` and `alsa` plugins load, but the OS has no audio service
   or device path (`Recorder` is still Missing).  Headless probes use the dummy
   audio output.  Add a virtio-sound/ALSA or PulseAudio service and retest real
   output.
4. Codecs and media: the pinned closure includes FFmpeg 6.1 (`libavcodec60`) and
   VLC's native modules; only a generated PCM WAV (and, in an earlier host
   check, a 64x64 BMP) has been played.  No H.264/HEVC/VP9/AV1 or container
   acceptance has been run on the OS.
5. GPU: `/data/blender/lib` already provides Mesa 26.3.1, GLVND, EGL/GL and the
   virtio_gpu DRI driver, and the launcher sets the same Mesa environment as
   the Krita/Blender launchers, but no GPU context was created in this phase.
   The OS QEMU wayland-only acceptance remains open.
6. Update to 3.0.24 (source build or glibc 2.39-compatible package) and consider
   `ALLOW_RUN_AS_ROOT` to remove the uid shim.
7. AArch64 is not addressed: only amd64 packages are pinned.
8. Integrate VLC and its media handlers into the Desktop Session app catalog.

The VLC status is now "Partial (OS staging; `vlc --version` passes; headless
WAV dummy-output playback passes with the real-time-signal/SIGCANCEL fix and
the recorded `vlc-probe PASS`; the QtWayland client subset, GUI launcher/ESP
and host WSLg GUI validation are prepared; no OS GUI window, QMP screenshot,
input/close, audio-device or GPU acceptance yet)".
