# osu!lazer 2026.1231.0-lazer AppImage on the OS Linux/Wayland stack

## Status

**Host analysis and extraction staging complete; no OS run, launcher, ESP or
QMP acceptance built yet.** The official AppImage was verified, extracted
without FUSE, staged in the independent Linux-apps data image, and run on the
WSL host with a null-ALSA/Wayland environment. The host run reached the osu!
main menu. This is explicitly a host result, not an OS result.

Priority for this integration round: **second after VS Code**, because the
package is self-contained (its own .NET, SDL, BASS and FFmpeg libraries) and
gives an independent SDL/.NET/OpenGL/audio-fallback probe. It is lower risk
than Chrome/OBS on dependency closure but depends on the OS GPU presentation
and on a null-ALSA fallback.

## Package

- File: `C:\Users\scree\Downloads\osu.AppImage`, **191,838,712 bytes**
  (182.95 MiB).
- SHA-256: `101d7fcf15445be403300664c9e5b27d298581ad2f4cd923999445363734e0da`.
- ELF64 x86-64, AppImage type 2 (the ELF header carries the AI type-2 magic,
  ABI version 65); the embedded filesystem is squashfs. `--appimage-extract`
  works without FUSE, which matters because the OS has no FUSE service.
  `--appimage-signature` and `--appimage-updateinfo` printed no data on the
  host; treat the file as unsigned until a signature is supplied/verified.
- Desktop entry: `Exec=osu! %u`, `StartupWMClass=osu!`,
  `X-AppImage-Version=2026.1231.0-lazer`.
- Extracted tree: 316 MiB, `/data/osu/app` in the image. `.DirIcon` was the
  only symlink and is materialized/removed for lwext4.

## Bundled runtime and missing system libraries

`usr/bin/osu!` is a tiny ELF apphost whose `NEEDED` set is only libc/libm/
libstdc++/libgcc_s/libpthread/libdl plus the bundled runtime; the actual game
is the .NET app in `osu!.dll` with:

- self-contained .NET **Microsoft.NETCore.App 10.0.16** in
  `osu!.runtimeconfig.json` (the host runtime log prints "Running osu
  2026.1231.0.0 on .NET 10.0.12"; this is recorded as observed);
- bundled `libcoreclr.so`, `libclrjit.so`, `libhostfxr.so`, `libhostpolicy.so`,
  `libclrgc.so`/`libclrgcexp.so`, `libmscordaccore.so`/`libmscordbi.so`,
  `libSystem.Native.so` and the .NET crypto/network native shims;
- bundled SDL2 and SDL3, BASS/BASS_FX/BASSMIX, FFmpeg sonames
  `libavcodec.so.58`, `libavformat.so.58`, `libavutil.so.56`,
  `libswscale.so.5`, and Veldrid files;
- no bundled ICU or OpenSSL, and no bundled `libEGL`/`libGL`/`libGLESv2`.
  The OS runtime must provide them.

`ldd` of the apphost and all bundled libraries resolved on the host with **no
missing entries**. Dynamic references found in the bundled SDL/BASS binaries
include: EGL/GL/GLESv2, X11/XCB/Xcursor/Xext/Xfixes/Xi/Xrandr (X11 path),
Wayland client/cursor/EGL, xkbcommon, DRM/GBM, ALSA, PulseAudio, PipeWire,
Vulkan and D-Bus. The OS image supplies the graphics/Wayland/X11/ALSA set from
the shared Linux runtime, plus Mesa 26.3.1/GLVND 1.7.0/libdrm 2.4.133.

New system pieces staged specifically for this target:

- ICU 74 (`libicuuc.so.74`, `libicui18n.so.74`, `libicudata.so.74`) for .NET;
- OpenSSL 3 (`libssl.so.3`, `libcrypto.so.3`);
- `libstdc++.so.6`;
- unversioned `libasound.so` alongside `libasound.so.2` for the .NET
  `DllImport("asound")` MIDI probe (its absence is nonfatal);
- `/data/osu/alsa.conf`: a null default PCM/CTL so BASS can open a stream with
  no sound card or audio server. This is a silent fallback, **not** audio
  output.

The OS still lacks real ALSA/PulseAudio/PipeWire playback and capture. There
is no `/dev/snd`, no audio daemon and no mixer. A null-ALSA osu! run can only
demonstrate UI/game startup and silent input, not audible gameplay, BASS
mixer behavior or capture.

## Host run (not an OS result)

The extracted tree was launched with:

```text
HOME=/data/users/osu
XDG_RUNTIME_DIR=/mnt/wslg/runtime-dir
LD_LIBRARY_PATH=/data/linux-runtime/mesa:/data/linux-runtime/lib:/data/osu/app/usr/bin
SDL_VIDEODRIVER=wayland SDL_AUDIODRIVER=dummy
ALSA_CONFIG_PATH=/tmp/osu-alsa.conf (null default)
DOTNET_ROOT=/data/osu/app/usr/bin
LIBGL_ALWAYS_SOFTWARE=1 (host has no /dev/dri)
EGL_PLATFORM=wayland, EGL vendor, XKB/fontconfig/CA paths as for VS Code
```

Observation: it stayed alive for the 30-second host timeout and its per-run
runtime log reached `OsuScreenStack ... entered MainMenu`. Warnings were:

- `MESA-EGL: warning: egl: failed to create dri2 screen` (host has no
  `/dev/dri`, expected);
- `sh: 1: udevadm: Permission denied` (host only; nonfatal);
- MIDI: `Unable to load shared library 'asound'` (the unversioned library was
  not in the image at that point; the final image adds it);
- root warning from osu! (nonfatal).

It also attempted online API requests and succeeded on the host network. The
OS has no Linux network grant/CA/resolver configuration for this app and those
requests will need a later network gate; local gameplay should not require
them. Full host log:
[20261231-osu-host-wayland-null-alsa.log](../evidence/osu/20261231-osu-host-wayland-null-alsa.log).

## Planned launcher, ESP and QMP (not implemented yet)

1. `tests/linux_osu_launcher.c`, static glibc x86-64 ET_EXEC:
   - set HOME/XDG, `DOTNET_ROOT=/data/osu/app/usr/bin`,
     `LD_LIBRARY_PATH=/data/linux-runtime/mesa:/data/linux-runtime/lib:/data/osu/app/usr/bin`,
     `WAYLAND_DISPLAY=/os-wayland-0`, `SDL_VIDEODRIVER=wayland`,
     `SDL_AUDIODRIVER=dummy`, `ALSA_CONFIG_PATH=/data/osu/alsa.conf`,
     `EGL_PLATFORM=wayland`, the Mesa EGL vendor JSON, fontconfig, XKB,
     GSettings schema dir and `SSL_CERT_FILE`;
   - wait for `osu!` window/main-menu readiness by polling
     `/data/users/osu/share/osu/logs/*.runtime.log` for
     `entered MainMenu` (no `--version` option exists in this build);
   - launch `/data/osu/app/usr/bin/osu!`, wait, print exit/signal markers.
2. `scripts/build-linux-osu-launcher.ps1` and StageOnly
   `build/wayland-only-osu-esp` using the current `build/vscode-kernel` kernel
   and `build/vscode-wayland-demo` compositor/welcome/input-method.
3. QMP helper: wait for `linux-osu: GUI MainMenu ready`, capture
   `main-menu.ppm/png`, click the main-menu Play area (relative pointer), optionally
   send a menu/navigation key, capture a second screenshot, close with Alt+F4
   and require a `linux-osu:` exit-status/final marker in the serial log.
   Audio is null; no audible check is claimed.
4. OS gate should thereafter verify `game.ini`, realm/SQLite state under
   `/data/users/osu/share/osu`, the main-menu screenshot, and an explicit
   statement of the silent audio fallback and network absence.

## Open items

- OS kernel/.NET: membarrier/rseq, large GC reservations, `/proc/self/fd`,
  inotify, thread table and 4 GiB guest RAM are unverified for the .NET 10
  runtime. No OS run has been attempted.
- GPU: the host run used software GL with host Mesa; the OS must use Mesa
  virgl through EGL/Wayland. Krita's real-GL dmabuf path is currently
  black-frame blocked, so osu! graphics presentation is an open risk.
- Audio: only the null ALSA fallback; real playback/mixer/capture are missing.
- Network: app startup attempts online requests; no Linux network grant, DNS
  or CA integration exists yet. Offline behavior is not yet verified.
- AArch64: AppImage is x86-64 only; no AArch64 evaluation.
- No launcher/ESP/QMP implementation yet; only the host tree is staged.
