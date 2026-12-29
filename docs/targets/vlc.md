# VLC on the glibc Wayland GPU stack

## Status

**Host bring-up only.**  The official Ubuntu 24.04 `vlc 3.0.20-3build6`
package closure is pinned, assembled, and passes host `--version`, module-list
and headless dummy-output playback probes.  It is **not yet staged on the OS
`/data` image and has not run inside the OS**: there is no OS QEMU probe, no
Wayland window, no audio-device test and no GPU context yet.  The shared data
image was not modified in this phase.

Evidence:

- [host runtime summary](../evidence/vlc/20261229-vlc-host-runtime-summary.txt)
- [version launcher log](../evidence/vlc/20261229-vlc-host-launcher-version.log)
- [module probe log](../evidence/vlc/20261229-vlc-host-launcher-modules.log)
- [headless playback log](../evidence/vlc/20261229-vlc-host-launcher-probe.log)
- [full host module list](../evidence/vlc/20261229-vlc-host-module-list.txt)
- [stage-script self-test on a throwaway image](../evidence/vlc/20261229-vlc-host-stage-selftest.log)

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

- 115 base packages from
  `apt-get -s install --no-install-recommends vlc` (47.4 MB compressed).
- 80 extra DSO-provider packages found by resolving the base tree's `ldd`
  closure (31.9 MB compressed).  Their 87 required sonames are listed in
  `scripts/linux-vlc-runtime-dsos.txt`.
- Every `.deb` is pinned by SHA-256, size and exact package version in
  `scripts/linux-vlc-runtime.lock` (195 entries).  The verified debs are also
  retained in the WSL host cache under `/root/vlc-3.0.20/debs` (115) and
  `/root/vlc-3.0.20/debs-extras` (80); the fetch script reuses them and only
  downloads missing files, so the runtime can be rebuilt without the network.
- Assembled host runtime: `/root/vlc-3.0.20/runtime`, 1,281 files, 129
  symlinks, 199,706,572 bytes (~190 MiB apparent).
- The lwext4 `/data` filesystem is file/directory-only.  Materializing the
  symlinks as regular files and breaking hard links gives an OS-ready tree of
  311,497,276 bytes (~297.1 MiB apparent; one dangling `qtchooser` symlink is
  removed).  The VLC tree + extra DSOs have no unresolved `ldd` dependencies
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
  `linux:smoke`.  Default mode runs `vlc --version` and then a generated
  0.25 s 44.1 kHz mono 16-bit PCM WAV through the real WAV demux/decoder with
  `--intf dummy --aout dummy --vout dummy --no-dbus --play-and-exit`.  The
  `-VersionOnly` build runs only `vlc --version`; the `-Modules` build runs
  `vlc --list` and checks for the `gl`, `egl_wl`, `wl_shm`, `pulse`, `alsa`,
  `avcodec`, `wav` and `dummy` module descriptions.
- `tests/linux_vlc_nonroot_shim.c` - small x86-64 ET_DYN shim for the OS's
  missing uid model (see below).
- `scripts/build-linux-vlc-launcher.ps1` - cross-builds the launcher variants
  and the shim with the pinned glibc 2.39 sysroot; verifies the launcher is a
  static x86-64 ET_EXEC with no `PT_INTERP` and the shim is ET_DYN with no
  `NEEDED` entries.
- `scripts/fetch-linux-vlc-runtime.sh` - downloads and verifies the 195 pinned
  debs, assembles the runtime, and installs the shim.
- `scripts/stage-linux-vlc-image.sh` - guarded `/data` image merge (backup by
  default, in-use and free-space checks, `/vlc` materialization).  **Not run.**

Launcher SHA-256 values (from `build/vlc-launcher/`):

```text
vlc-launcher.elf          d7caec9a43af117311e9d7380714492ceebc3b9e198dd9bede42355f5bd96c45
vlc-version-launcher.elf  5f97559a6f31b578c4ad78005fd1b2206bea7a4a0fa68938e92d0dc09ebc2ec1
vlc-modules-launcher.elf  bccd4090c20a68b6a2f17674c786c1b93bfd9903e9ba92467a485970e95e266b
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
linux-vlc: headless WAV playback exit status 0
linux-vlc: playback opened PASS
linux-vlc: playback demux-wav PASS
linux-vlc: playback decoder-araw PASS
linux-vlc: playback audio-out-dummy PASS
linux-vlc: vlc-probe PASS
```

`vlc` returns 0 even when a media file cannot be opened, so the headless probe
runs with `-vv`, captures the log, and requires the `successfully opened`,
`using demux module "wav"`, `using audio decoder module "araw"` and
`using audio output module "adummy"` lines before reporting PASS.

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
a uid model or VLC is rebuilt with `ALLOW_RUN_AS_ROOT`.  OS loader acceptance
of this `/data` `LD_PRELOAD` has not been tested in QEMU.

## OS staging and remaining work

The shared data image `/root/blender-data-gpt.img` is a 4 GiB ext4 image at
offset 1 MiB.  At the time of this check it had 528,240 KiB (~516 MiB) free, no
`/vlc` directory, and was attached to several loop devices by other work; its
journal also required recovery.  The stage script refuses to modify an attached
image, so **no image write was made**.  The OS-ready VLC tree (~297 MiB) would
consume most of the remaining space; with the script's 64 MiB reserve it needs
about 361 MiB, leaving roughly 215 MiB after the merge.  Coordinate with the
other image users and free space before merging.  Materializing every symlink
is the safer complete tree; skipping the 24 symlink names that are not in any
`DT_NEEDED` set (unversioned development links, intermediate Qt version links
and some optional modules) would save about 29 MiB but was not applied.

The stage script was self-tested on a throwaway 1.5 GiB ext4 image: it staged
the materialized tree with zero symlinks and zero hard links, preserved an
existing `/blender` file, and refused a second run because `/vlc` already
existed.  The shared data image was not involved.

Remaining OS work:

1. Run `scripts/stage-linux-vlc-image.sh` when the shared image is free; it
   backs up by default and refuses to replace an existing `/vlc`.
2. Boot the x86-64 Wayland-only profile with
   `-LinuxSmokeImage build/vlc-launcher/vlc-launcher.elf` and the VLC-staged
   data image attached as `/data`; require the version, module and headless
   playback markers in OS serial output.  QEMU was deliberately not started in
   this phase.
3. Wayland GUI: add Ubuntu's `qtwayland5` package (Qt5 Wayland platform plugin;
   its dependency closure is not in the current no-recommends set), set
   `QT_PLUGIN_PATH`, add a GUI launcher mode, and test a real window, input and
   video output on virtio-gpu.  The current `gl`/`egl_wl`/`wl_shm` modules only
   prove compiled-in support.
4. Audio: the `pulse` and `alsa` plugins load, but the OS has no audio service
   or device path (`Recorder` is still Missing).  Headless probes use the dummy
   audio output.  Add a virtio-sound/ALSA or PulseAudio service and retest real
   output.
5. Codecs and media: the pinned closure includes FFmpeg 6.1 (`libavcodec60`) and
   VLC's native modules; only a generated PCM WAV (and, in an earlier host
   check, a 64x64 BMP) has been played.  No H.264/HEVC/VP9/AV1 or container
   acceptance has been run on the OS.
6. GPU: `/data/blender/lib` already provides Mesa 26.3.1, GLVND, EGL/GL and the
   virtio_gpu DRI driver, and the launcher sets the same Mesa environment as
   the Krita/Blender launchers, but no GPU context was created in this phase.
   The OS QEMU wayland-only acceptance remains open.
7. Update to 3.0.24 (source build or glibc 2.39-compatible package) and consider
   `ALLOW_RUN_AS_ROOT` to remove the uid shim.
8. AArch64 is not addressed: only amd64 packages are pinned.
9. Integrate VLC and its media handlers into the Desktop Session app catalog.

The system-apps VLC row remains "Missing in the OS (host bring-up only)" until
step 2 produces an OS marker.
