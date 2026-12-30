# Blender background-profile and XKB/GUI-probe staging

Status: **host/data-volume staging complete; no QEMU started.** The next OS
run should use the active background profile. The original base profile and
the WGL probe ESP/runner remain available for rollback.

## 1. Active profile and staged mode profiles

`scripts/add-windows-blender-diag.sh` staged all config profiles and set the
active profile to:

```text
prewarmed-no-winedevice-wgl-blender-background
```

`--check` result:

```text
active-label: prewarmed-no-winedevice-wgl-blender-background
active-sha256: ff1293f75ece266c20e7fc7b820fe516e65357aba3e14846aaebaf092a0235be
manifest-active: prewarmed-no-winedevice-wgl-blender-background
profile-match: ...=yes
manifest-match: yes
```

The active config now has:

```text
PREFIX=/data/users/w3/wineprefixes/wblender
WINEDEBUG=+wgl,+loaddll,+threadpool,+server,+sync,err+all
WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d;winedevice.exe=d
BLENDER_MODE=background
XKB_CONFIG_ROOT=/data/system/X11/xkb
SAMPLE_SECONDS=30
SAMPLE_WINEBOOT=1
```

The `version` and `gui` mode profiles are also now in the volume. The base
`prewarmed-no-menubuilder-trace` profile is preserved; rollback is:

```bash
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --profile prewarmed-no-menubuilder-trace
```

## 2. XKB and Blender probes

`scripts/stage-windows-blender-xkb.sh --apply` installed:

- `/data/system/X11/xkb` (290 files; `/data/system/X11/xkb.stageonly-installed`
  marker; no previous XKB tree existed)
- `/data/tests/blender_bg_probe.py` with SHA-256
  `9da891f5364a53e59ca08ca8a32875e95b52f3c68a0f0512f4eb76a09b910ba5`
  - previous file backed up at
    `/data/tests/blender_bg_probe.py.stageonly-bak`, SHA-256
    `1e7915453bb9ffb3d8fa09a3704ee31c4981b2aecf2236606b2f37b70d8c724f`
- `/data/tests/blender_gui_probe.py` with SHA-256
  `8d10600331678d7655248564a9063ae9d81014dbd761e8072641abbb8a907fa1`
  - no previous GUI probe existed; rollback removes it

Rollback:

```bash
scripts/stage-windows-blender-xkb.sh --rollback
```

That restores the prior background probe, removes an installed GUI probe, and
removes/restores the XKB tree according to the recorded marker/backup. The
`--check` status after install is:

```text
installed_xkb=yes
backup_xkb=no
installed_bg_probe=yes
installed_gui_probe=yes
backup_bg_probe=yes
backup_gui_probe=no
```

## 3. Background mode and library environment

The new diagnostic launcher (`build/windows-blender-exe-diag-esp`, unchanged
from the previous StageOnly build) now receives `BLENDER_MODE=background` and
will execute:

```text
/data/system/wine/11.0/bin/wine /data/blender-win/blender.exe \
  --background --factory-startup --python /data/tests/blender_bg_probe.py
```

The profile keeps the proven no-winedevice/WGL environment, including
`WINEDEBUG=+wgl,+loaddll,+threadpool,+server,+sync,err+all`,
`WINEDLLOVERRIDES=...winemenubuilder.exe=d;winedevice.exe=d`,
`LD_LIBRARY_PATH=/data/wine-runtime/gl:/data/wine-runtime/lib`, the EGL
vendor JSON and glibc GLVND/Mesa runtime. `/data/wine-runtime/lib/libzstd.so.1`
is present (755,864 bytes; SHA-256
`05321a36c964ac042689b635bb13a90d4cc550c4d4cef8d099f8f3a413333114`), and
`XKB_CONFIG_ROOT=/data/system/X11/xkb` is set.

No new launcher/ESP is needed for background mode: the existing
`build/windows-blender-exe-diag-esp` launcher supports
`BLENDER_MODE=background`. The new runner
`scripts/run-windows-blender-exe-qemu.sh` recognizes
`WINE_BLENDER_BG PASS | FAILED`.

## 4. Next run command (only after the lead releases QEMU)

No QEMU is running now. The background command is:

```bash
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --check --profile prewarmed-no-winedevice-wgl-blender-background
scripts/run-windows-blender-exe-qemu.sh \
  --esp build/windows-blender-exe-diag-esp \
  --image /root/windows-blender-data-gpt.img \
  --timeout 3600 --display gtk --smp 8 --mem 4096
```

Expected serial evidence:

```text
linux-wine-blender: config ... mode=background ...
linux-wine-blender: blender.exe bytes=113106392
linux-wine-blender: running Windows Blender background: /data/system/wine/11.0/bin/wine
WINE_BLENDER_BG 5.2.6 LTS
WINE_BLENDER_BG_PLATFORM Windows
linux-wine-blender: WINE_BLENDER_BG PASS
```

Failure results in `linux-wine-blender: WINE_BLENDER_BG FAILED`; if it again
stalls in the `win32u.so` `0x1000effa7` client stub, the launch banner/profile
will show mode background and the sample/QMP logs should distinguish the
background path from the prior version stall. No new launcher or ESP is
anticipated unless background shows a different failure.

## 5. State and rollback

- Active: `prewarmed-no-winedevice-wgl-blender-background`; base
  `prewarmed-no-menubuilder-trace` preserved and selectable.
- Data volume SHA-256:
  `d8273e05fed851244d9acdb50115603a03bfc4dbccdbd71ca774bb355288c168`
- XKB/Probe rollback: `scripts/stage-windows-blender-xkb.sh --rollback`
- Profile rollback: select `prewarmed-no-menubuilder-trace`.
- WGL probe ESP/runner untouched.
- No QEMU started; Start menu/Krita/VLC/File Manager/Settings files untouched;
  no git commit.
