# osu!lazer AppImage host audit (2026-12-31)

Host-only analysis; no QEMU was started and no OS run of osu!lazer is claimed.

## Package identity

```text
file: /mnt/c/Users/scree/Downloads/osu.AppImage (191,838,712 bytes / 182.95 MiB)
sha256: 101d7fcf15445be403300664c9e5b27d298581ad2f4cd923999445363734e0da
ELF64 x86-64 appimage type 2 (AI magic, ABI version 65), squashfs payload
desktop X-AppImage-Version: 2026.1231.0-lazer
```

`--appimage-signature` and `--appimage-updateinfo` produced no data. The
AppImage runtime's `--appimage-extract` succeeded without FUSE and produced a
316 MiB tree under `squashfs-root/` (`usr/bin/osu!`, bundled .NET 10 runtime,
SDL2/SDL3, BASS, FFmpeg, Veldrid and game DLLs).

## Closure findings

- `osu!` apphost `NEEDED`: glibc/libstdc++/libgcc only; bundled native runtime
  and game libraries are in `usr/bin`.
- `osu!.runtimeconfig.json` declares self-contained
  `Microsoft.NETCore.App 10.0.16`; the host runtime log reports
  `Running osu 2026.1231.0.0 on .NET 10.0.12`.
- `ldd` of the apphost and bundled libraries had **0 missing entries** on
  Ubuntu 24.04.
- System-side dynamic references in bundled SDL/BASS binaries include
  EGL/GL/GLES, X11/XCB, Wayland, xkbcommon, DRM/GBM, ALSA, PulseAudio,
  PipeWire, Vulkan and D-Bus.
- Missing from the AppImage and required from the system: ICU 74, OpenSSL 3,
  libstdc++, Mesa EGL/GL/GLES/GBM/DRM, Wayland/X11, ALSA, fonts/XKB,
  fontconfig. The final image stages these in `/data/linux-runtime` plus an
  unversioned `/data/linux-runtime/lib/libasound.so`.
- No real OS audio service, `/dev/snd`, PipeWire/PulseAudio endpoint or audio
  capture exists. `/data/osu/alsa.conf` defines a null ALSA default PCM/CTL so
  BASS can initialize silently.

## Host run

The extracted tree was run from a mount-namespace view of the final image at
`/data` with WSLg Wayland, host Mesa in software mode (no `/dev/dri`), a null
ALSA default, and `SDL_VIDEODRIVER=wayland`/`SDL_AUDIODRIVER=dummy`. It stayed
alive for the 30-second timeout and the runtime log reached:

```text
Running osu 2026.1231.0.0 on .NET 10.0.12
OsuScreenStack#192(depth:3) entered MainMenu#212
```

Warnings: host `MESA-EGL` dri2 screen failure (no `/dev/dri`), a host
`udevadm` permission denial, the root-user warning, and a nonfatal MIDI
`asound` shared-library lookup (fixed in the final image with the unversioned
`libasound.so`). It also made host online API requests; the OS has no Linux
network grant/CA/DNS configuration for these. The host log is
[20261231-osu-host-wayland-null-alsa.log](20261231-osu-host-wayland-null-alsa.log)
and the host runtime log is
[20261231-osu-host-runtime.log](20261231-osu-host-runtime.log).

## Staged result and remaining work

Staged in `/root/linux-apps-data-gpt.img` (same independent image as VS Code):
`/data/osu/app` (315 MiB), `/data/osu/alsa.conf`,
`/data/osu/README.integration`, `/data/users/osu/{config,cache,share,run,tmp}`.
No osu launcher, ESP or QMP acceptance has been built; the concrete plan is in
[the osu target](../../targets/osu-lazer.md). OS blockers include GPU
presentation (Krita real-GL dmabuf is currently black), real audio (null
fallback only), .NET/kernel ABI validation, network presence and TCG startup
time.
