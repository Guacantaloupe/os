# VLC Wayland Qt GUI: host plugin/GUI validation

Date: 2026-12-30.  No QEMU was started and the OS data image was not mounted or
modified.  The host runtime is `/root/vlc-3.0.20/runtime` (host `/data/vlc` is
the existing symlink to it); the host WSLg Wayland socket is
`/mnt/wslg/runtime-dir/wayland-0`.

## Why the previous runtime was insufficient

The VLC runtime already contained the Qt5 GUI dependency chain used by VLC
(`libqt_plugin.so`, Qt5Core/Gui/Widgets/DBus/Svg/X11Extras) and the headless
Wayland VLC video-output plugins, but it did **not** contain:

- `libQt5WaylandClient.so.5`;
- Qt QPA `platforms/libqwayland-generic.so` (`wayland` key) and
  `platforms/libqwayland-egl.so` (`wayland-egl` key);
- QtWayland client shell/graphics integration and screen-decoration plugins.

`QT_QPA_PLATFORM=wayland` therefore could not select a Wayland platform plugin.
The Wayland/EGL/XKB/GL system DSOs are already supplied by the shared
`/data/blender/lib` closure (the same libraries used by the Blender/Wine
Wayland GUI paths).

## Staged QtWayland client closure

`qtwayland5 5.15.13-1` and `libqt5waylandclient5 5.15.13-1` were added to
`scripts/linux-vlc-runtime.lock` (197 package entries: 117 base + 80 extra).
The runtime adds:

- `usr/lib/x86_64-linux-gnu/libQt5WaylandClient.so.5` (symlink to
  `...5.15.13`);
- QPA platform plugins `libqwayland-generic.so` and `libqwayland-egl.so`;
- `wayland-decoration-client/libbradient.so`;
- client graphics integrations `libqt-plugin-wayland-egl.so`,
  `libshm-emulation-server.so`, `libdrm-egl-server.so`;
- client shell integrations (`libxdg-shell*.so`, `libwl-shell.so`,
  `libfullscreen-shell-v1.so`, `libivi-shell.so`).

The package's QtWayland **compositor/server** integrations and
`libqt5waylandcompositor5`/QtQml/QtQuick dependencies are not needed by a VLC
client and were pruned.  The optional XComposite/Vulkan client integrations
were also pruned because the VLC-plus-Blender runtime does not carry those
libraries.  This is a client QPA subset, not the Qt compositor stack.

`scripts/fetch-linux-vlc-runtime.sh` now verifies and assembles this subset.
`scripts/stage-linux-vlc-qtwayland-image.sh` is prepared to add the subset to
an existing `/data/vlc` image when the image is not in use; it has **not** been
run.  Its `--dry-run` was exercised while the QEMU/data image was unavailable:
it lists 15 overlay files totaling 4,744,536 bytes (the three
`libQt5WaylandClient` symlink names are materialized as regular files for
lwext4).  The dry-run file/hash list is
[overlay manifest](../../../build/vlc-qtwayland-overlay.manifest.txt).

## Host validation

GUI launcher build:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-vlc-launcher.ps1 -OutputDirectory build\vlc-gui-launcher -Gui
```

The launcher SHA-256 is
`AFC451D41B6B4DBB54424B190F4E7D8C37EF5AFA00B642188094B46E17500ED7` after the
version-before-Qt environment ordering plus explicit `--intf dummy --no-dbus`
version-check fix; the headless launcher was rebuilt
separately from the same source and retained its existing hash
`9782869B007B350A6FA6AD1344CDCB42DB8672B9BCD7863EC7EE52AB984F4FD3`.

Host validation command (host WSLg, no QEMU):

```bash
bash build/vlc-research/host-vlc-gui.sh
```

The wrapper runs VLC directly from `/data/vlc` with:

```text
QT_QPA_PLATFORM=wayland
QT_PLUGIN_PATH=/data/vlc/usr/lib/x86_64-linux-gnu/qt5/plugins
QT_QPA_PLATFORM_PLUGIN_PATH=...
QT_DEBUG_PLUGINS=1
LD_PRELOAD=/data/vlc/libvlc-nonroot.so
VLC_PLUGIN_PATH=...
VLC_DATA_PATH=...
vlc -vv --intf qt --no-dbus --no-video-title-show --no-media-library \
    --no-qt-privacy-ask --no-qt-error-dialogs --loop --aout dummy \
    /data/users/vlc/tmp/vlc-probe.wav
```

It used the real WSLg Wayland socket and a temporary HOME.  The wrapper's
`timeout 15s` returned 124 because VLC's GUI is intentionally persistent; the
host log proves startup before the timeout.

Success markers and loaded plugins from the host log:

- `main interface debug: using interface module "qt"`;
- `loaded library ".../platforms/libqwayland-generic.so"` (selected by
  `QT_QPA_PLATFORM=wayland`);
- `loaded library ".../wayland-shell-integration/libxdg-shell.so"`;
- `loaded library ".../wayland-decoration-client/libbradient.so"`;
- `loaded library ".../wayland-graphics-integration-client/libqt-plugin-wayland-egl.so"`;
- `using demux module "wav"`, `successfully opened`, `using audio output module "adummy"`.

Full host log:
[20261230-vlc-gui-host-wayland.log](20261230-vlc-gui-host-wayland.log);
selected markers:
[20261230-vlc-gui-host-wayland-summary.txt](20261230-vlc-gui-host-wayland-summary.txt).

Host-only warnings (not GUI startup failures): `globalhotkeys` failed because
the host has no session DBus, and EGL emitted host Mesa/Zink warnings for the
WSLg environment.  The Qt Wayland interface still initialized and the WAV was
opened and played through `adummy`.

## Guest status and remaining work

- Guest GUI run: **not run**; the Windows Blender QEMU owns the accelerator
  and the data image must not be mounted while it is busy.
- The static `-Gui` launcher was compiled and its preflight table checked, but
  host validation above invoked the runtime's VLC/Qt directly (the host lacks
  the guest `/data/blender` and `/data/fonts` trees).  The launcher's Wayland
  socket wait, window marker and QMP-close flow remain guest-verified work.
- The QtWayland overlay still has to be applied to
  `/root/blender-data-gpt.img:/vlc` with
  `scripts/stage-linux-vlc-qtwayland-image.sh` once the image is free.
- Then run the new GUI ESP with `build/run-wsl-qemu-vlc-gui.sh`, wait for
  `linux-vlc: GUI window ready`, capture the QMP display, send `spc` through
  QMP to exercise input, and close the focused window with Alt+F4 (the guest
  compositor's `DESKTOP_SHORTCUT_CLOSE`).  Required final marker:
  `linux-vlc: vlc-gui PASS`.
- Host validation does not claim OS GUI, window, screenshot, or GPU
  acceptance.  The `/data/blender/lib` Wayland client/EGL/XKB libraries still
  need confirmation in the guest; if any are absent, the runtime/Blender
  shared closure must be extended and the host test repeated.
