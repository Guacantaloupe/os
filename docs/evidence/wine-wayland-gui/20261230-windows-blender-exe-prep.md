# Windows Blender real-launch preparation (StageOnly, no QEMU/data mount)

Status: **host build and StageOnly preparation only** (2026-12-30). No QEMU was
started and `/root/windows-blender-data-gpt.img` was not mounted or modified.
Krita/VLC/File Manager/Settings files were not changed and nothing was
committed.

## Confirmed Blender inputs

The volume manifest and the host validation log confirm:

- executable: `/data/blender-win/blender.exe` (113,106,392 bytes, official
  Windows Blender 5.2.6 LTS tree under `/data/blender-win`)
- prefix: `/data/users/w3/wineprefixes/wblender` (prewarmed;
  `system.reg` present)
- host-validated argument: `--version`; host log
  `build/windows-blender-volume-host-blender.log` reports
  `Blender 5.2.6 LTS`, `build platform: Windows`, exit status 0 and
  `WINE_BLENDER_MIN PASS`
- background argument attempted on host:
  `--background --factory-startup --python /data/tests/blender_bg_probe.py`
  (host attempt `build/windows-blender-volume-host-blender-bg.log` timed out
  after 300 s with only the TBBmalloc warning; background startup is not
  validated)
- GUI probe script: `tests/blender_gui_probe.py` (not yet installed in the
  volume)

Blender's own tree is expected to contain its Python/scripts/add-ons. No
extra DLLs are staged. The first OS `--version` run uses `+loaddll` and will
show the actual module set; the already-proven WGL path uses
`opengl32.dll`/`win32u.so`/`winewayland.drv`. GUI-specific DLLs
(`dwmapi`, `winmm`, `wintab32`, `imm32`, `shell32`, `ole32`, etc.) will be
visible in the same log. The host `--version` pass proves the basic PE import
set resolves; it does not prove background/GUI Python startup.

## New independent Blender diagnostic launcher

Source: `tests/linux_wine_blender_diag.c`
Builder: `scripts/build-linux-wine-blender-diag-launcher.ps1`

Built static x86-64 glibc launcher:

- `build/x86-wine-blender-diag-launcher/wine-blender-launcher-diag.elf`
- SHA-256 `c45595a1c132da5320289bf646e5f4bd3c9b91224489f668a214270e1c0de045`
- build manifest:
  `build/x86-wine-blender-diag-launcher/wine-blender-launcher-diag.manifest.txt`

It is independent of the WGL probe launcher. It reads the same
`/data/tests/wine-gl-diag.conf` and supports:

```text
WINEDEBUG, WINEDLLOVERRIDES, PREFIX, SAMPLE_SECONDS, SAMPLE_WINEBOOT, LABEL,
BLENDER_MODE=version|background|gui (default version), XKB_CONFIG_ROOT
```

Modes:

```text
version:
  /data/system/wine/11.0/bin/wine /data/blender-win/blender.exe --version
background:
  /data/system/wine/11.0/bin/wine /data/blender-win/blender.exe \
    --background --factory-startup --python /data/tests/blender_bg_probe.py
gui:
  /data/system/wine/11.0/bin/wine /data/blender-win/blender.exe \
    --factory-startup --python /data/tests/blender_gui_probe.py
```

It sets the diagnostic environment (Wayland, glibc Mesa/EGL vendor, prefix,
`WINEDEBUG`/`WINEDLLOVERRIDES`, `XDG_CACHE_HOME=/data/users/w3/cache`,
`XKB_CONFIG_ROOT=/data/system/X11/xkb` by default), the v2 syscall-500
sampling loop, and the new markers:

```text
linux-wine-blender: WINE_BLENDER_MIN PASS / FAILED
linux-wine-blender: WINE_BLENDER_BG PASS / FAILED
linux-wine-blender: WINE_BLENDER_GUI PASS / FAILED
```

The existing WGL probe launcher, its ESP and its
`linux-wine-gl: WINE_GL_PROBE PASS` markers are untouched and remain the
rollback path.

## New ESP

- `build/windows-blender-exe-diag-esp` is a copy of
  `build/windows-blender-gl-diag-esp-futexfix` with only `linux-smoke.elf`
  replaced by the new Blender diagnostic launcher.
- Kernel unchanged: SHA-256
  `a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`
- AHCI LBA48 driver unchanged: SHA-256
  `7ed2a6aae477015e371e3ceb838578999456291c5cd5db8488c84ac64139bc58`
- `linux-smoke.elf` SHA-256
  `c45595a1c132da5320289bf646e5f4bd3c9b91224489f668a214270e1c0de045`
- Limine BLAKE2b-512 digest
  `db28093f0eff9aba5b67f8e74fa65162c3d95feca904b7b4b3dfc35acef8474047d1fef6b39f96ed7db6727c01e1276595b708ff41edc5d2dab5b3ff22ed580b`
- Limine config SHA-256
  `259c1d18938ff53110feb291122fc5d6c0046b9674ac250e1ed9781f46829264`
- Only the `linux:smoke` digest (plus one trailing blank line) differs from
  the WGL ESP.
- Manifest: `build/windows-blender-exe-diag-esp.manifest.txt`

## New runner

`scripts/run-windows-blender-exe-qemu.sh` is a copy of the GL runner with
Blender marker detection. It stops on
`linux-wine-blender: WINE_BLENDER_MIN/BG/GUI PASS|FAILED` and writes to
`build/windows-blender-exe-qemu-<UTC>/`. The original
`scripts/run-windows-blender-gl-qemu.sh` is unchanged.

SHA-256: `e57305518b15b1ce1016174317c9697f8773b904b92d7ac611cd25b516494654`

## New mode profiles (host-only, not staged yet)

`config/`:

- `prewarmed-no-winedevice-wgl-blender-version`
  SHA-256 `c023fd9c9273ae195aa67b4768e0d4cf8b8baab6d8a5f410ab4cc8417e68388a`
- `prewarmed-no-winedevice-wgl-blender-background`
  SHA-256 `ff1293f75ece266c20e7fc7b820fe516e65357aba3e14846aaebaf092a0235be`
- `prewarmed-no-winedevice-wgl-blender-gui`
  SHA-256 `c451f0b61304b44b3087fa3637c244b3956cdf27d2fc06811c1ea6ec4e24b809`

They inherit `+wgl,+loaddll,+threadpool,+server,+sync,err+all`,
`WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d;winedevice.exe=d`,
`BLENDER_MODE=...` and `XKB_CONFIG_ROOT=/data/system/X11/xkb`.

The first `--version` run does **not** need these new profiles: the existing
`prewarmed-no-winedevice-wgl` profile is already in the volume and the new
launcher defaults to `version`. The new profiles are not in the volume because
the data disk was not mounted. When a mount is allowed, stage them with the
existing `add-windows-blender-diag.sh`/profile selection path.

## XKB and GUI probe staging (not applied)

- XKB payload: `build/windows-blender-xkb-stage/system/X11/xkb` (3.8 MiB,
  290 files); sorted file-list digest
  `7a23d1287f32ec13484d9110788cf0fb4984a7d60c3a9658a173c7ccaaf3b062`
- Installer: `scripts/stage-windows-blender-xkb.sh` SHA-256
  `fbd8e005ec0b4cc969309c77f9d47032259665901fa291bdd614bf3e7f93a102`
  (supports `--apply`, `--rollback`, `--check`; backs up
  `/data/system/X11/xkb` to `xkb.bak` and records a marker).
- GUI probe payload: `build/windows-blender-tests-stage/blender_gui_probe.py`,
  SHA-256 `8d10600331678d7655248564a9063ae9d81014dbd761e8072641abbb8a907fa1`;
  the installer copies it to `/data/tests/blender_gui_probe.py`.
- The installer was **not** run because the data disk is not to be mounted in
  this StageOnly step. Until it is applied, the new launcher still emits XKB
  warnings but should not be blocked by them.

## Next commands

The current active volume profile is `prewarmed-no-menubuilder-trace`; it was
not changed in this StageOnly step. Before the first OS Blender run, when the
data disk is available:

```bash
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --profile prewarmed-no-winedevice-wgl
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --check --profile prewarmed-no-winedevice-wgl
scripts/run-windows-blender-exe-qemu.sh \
  --esp build/windows-blender-exe-diag-esp \
  --image /root/windows-blender-data-gpt.img \
  --timeout 3600 --display gtk --smp 8 --mem 4096
```

This runs `blender.exe --version` (default mode) under the no-winedevice-wgl
profile and the libzstd fix. Expected serial evidence:

```text
linux-wine-blender: config label=prewarmed-no-winedevice-wgl mode=version ...
linux-wine-blender: blender.exe bytes=113106392
linux-wine-blender: running Windows Blender --version ...
linux-wine-blender: Windows Blender --version: /data/system/wine/11.0/bin/wine
Blender 5.2.6 LTS
build platform: Windows
linux-wine-blender: Windows Blender --version exit status 0
linux-wine-blender: WINE_BLENDER_MIN PASS
```

For background/GUI, first stage the new profiles and XKB/GUI probe, then select
the corresponding profile and run the same runner. Expected final markers are
`WINE_BLENDER_BG PASS` / `WINE_BLENDER_GUI PASS`; the GUI probe additionally
prints `BLENDER_GUI_PROBE PASS`, `BLENDER_GPU_BACKEND`, `BLENDER_GPU_RENDERER`,
and the XKB data should remove the `/usr/share/X11/xkb` warnings.

## Still unfinished

- No OS run of `blender.exe` (version, background or GUI) yet.
- New background/GUI profiles are not staged in the volume.
- XKB data and `blender_gui_probe.py` are staged on the host but not installed.
- Background startup previously timed out on the host; Python/plugin startup is
  not validated.
- No Windows Blender window, viewport render or acceptance claim.
