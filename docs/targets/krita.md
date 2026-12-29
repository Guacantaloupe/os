# Krita on the glibc Wayland GPU stack

## Status

**Integration started; OS probe not yet passing.**  The official Krita 6.0.4
Linux x86-64 AppImage is pinned, its host-side version/document-export/OpenGL
probe passes, and the extracted tree plus its system-library/font/locale
closure is staged in the shared `/data` image.  In the OS, Krita's own OpenGL
probe now finds the guest GPU (`virgl ... 4.2 (Core Profile)` and
`virgl ... OpenGL ES 3.1`), but kritarunner has not reached the Python probe
after more than twenty minutes of TCG initialization; see
[the host probe and OS bring-up record](../evidence/krita/20261228-krita-host-probe.md).

## Pinned package

- Krita 6.0.4 (git `57db7cd`) Linux x86-64 AppImage, 368 MB.
- Official source: <https://download.kde.org/stable/krita/6.0.4/>.
- Local file: `/root/krita/krita-6.0.4-x86_64.AppImage` (WSL staging; not a
  tracked repository artifact).
- SHA-256:
  `4ec9a45892308134b0ff5410f30aa9e68ae58d0dae5fb122666cfd27dfd6de9f`.
- Extracted tree: `/root/krita/squashfs-root`, 1.1 GB; staged on the OS data
  image at `/data/krita`.

The package bundles Qt 6, Krita libraries, the Qt Wayland platform and EGL
integration plugins, Krita's Python 3.13 runtime, Python plugin resources and
the kritarunner headless runner.  It does not bundle the host system's glibc,
Mesa/EGL, libGLES/GLX dispatch, fonts or locale data.

## Host probe

On WSL Ubuntu with the host GPU unavailable, the unmodified package passes:

```text
KRITA_PROBE_VERSION 6.0.4 (git 57db7cd)
KRITA_GL_CREATE True
KRITA_GL_SURFACE True
KRITA_GL_VENDOR Mesa
KRITA_GL_RENDERER llvmpipe (LLVM 20.1.2, 256 bits)
KRITA_EXPORT_CREATE
KRITA_EXPORT_START /data/users/krita/krita_probe.png
KRITA_EXPORT True /data/users/krita/krita_probe.png
KRITA_PROBE_DONE
```

The GL result is host software rendering (llvmpipe), not a GPU claim.  The
probe uses `kritarunner`'s embedded Python and PyQt6; PyQt6 does not expose
`QOpenGLFunctions`, so GL strings are read from the current context through
`eglGetProcAddress("glGetString")` with ctypes.  `document.setBatchmode(True)`
is required for `exportImage` to complete under kritarunner.

Files:

- `tests/krita_probe.py`
- `tests/linux_krita_launcher.c`
- `scripts/build-linux-krita-launcher.ps1`

## OS staging

The shared data image (`/root/blender-data-gpt.img` on the WSL host) contains
the Blender runtime plus Krita.  Staging adds:

- `/data/krita` — extracted official AppImage tree;
- `/data/krita/probes/krita_probe.py`.
- `/data/krita/README.integration` with the pinned hash and paths;
- `/data/blender/lib` — the existing self-built Mesa 26.3.1 / GLVND / Wayland
  runtime plus the non-baseline DSOs missing for Krita:
  `libasound`, `libbrotlicommon`, `libbrotlidec`, `libbz2`, `libcom_err`,
  `libfreetype`, `libglib-2.0`, `libgmp`, `libgpg-error`, `libgraphite2`,
  `libharfbuzz`, `libpcre2-8`, `libpng16`, `libGLESv1_CM`, `libGLESv2`, plus
  the baseline `libresolv`/`libgcc_s`;
- `/data/fonts` — host DejaVu/fontconfig tree with a fonts.conf that adds
  `/data/fonts/share`; the launcher sets `FONTCONFIG_FILE` and
  `FONTCONFIG_PATH`;
- `/data/locale/C.utf8` and launcher `LANG`/`LC_ALL`/`LOCPATH`, so Qt finds a
  UTF-8 locale;
- `/data/users/krita` — home/config/cache/share/run/tmp, preseeded on the host
  with the same absolute paths and the Krita `kritarunner` resource cache
  (about 82 MB).  The config directory contains `kritarc`,
  `kritarunnerrc`, and `kritadisplayrc` with
  `OpenGLRenderer=desktop` (the `opengles` variant was also tested),
  `canvasState=OPENGL_SUCCESS`, and `canvasSurfaceBitDepthMode=8bit`.

The `/data` image is at 83% usage after staging (zero host-specific paths were
found in `resourcecache.sqlite`).

## OS runner configuration

`wayland-only` boot profile, 4096 MiB RAM, 4 TCG vCPUs, virtio-gpu-gl-pci,
QEMU 8.2, `-cpu Westmere`.  The launcher is static x86-64 glibc and runs
`kritarunner -s krita_probe -f __main__ -- --gl --export
/data/users/krita/krita_probe.png`.  It sets:

- `QT_QPA_PLATFORM=wayland`, `EGL_PLATFORM=wayland`, `WAYLAND_DISPLAY=/os-wayland-0`;
- `QT_OPENGL=desktop`;
- `LD_LIBRARY_PATH=/data/krita/usr/lib:/data/krita/usr/lib/x86_64-linux-gnu:/data/blender/lib`;
- `PYTHONHOME=/data/krita/usr`, `PYTHONPATH=/data/krita/probes`;
- `MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu`, `LIBGL_DRIVERS_PATH`,
  `GBM_BACKENDS_PATH` and the Mesa EGL vendor JSON;
- `XKB_CONFIG_ROOT=/data/blender/share/xkb`, fontconfig and locale settings;
- Krita mode-prober workarounds:
  `KRITA_DISABLE_DESKTOP_UNAWARE_PROBING_WORKAROUND=1`,
  `KRITA_DISABLE_TEMPORARY_APP_EVENTS_PROCESSING_WORKAROUND=1`, and
  `KRITA_NO_COMPATIBILITY_PROFILE_WORKAROUND=1`.

No Blender GL 4.3-version override is applied to Krita; `KRITA_OPENGL_DEBUG`
has been removed from normal runs.

## Current OS failure

With Qt logging enabled, the guest reaches
`linux-krita: launching /data/krita/usr/bin/kritarunner`, loads the Qt Wayland
plugin and Wayland-EGL integration, and reports:

```text
QEGLPlatformContext: Failed to create context: 3009
krita.opengl: Probe returned "virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))" "4.2 (Core Profile) Mesa 26.3.1" false
krita.opengl: Result: "virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))" "4.2 (Core Profile) Mesa 26.3.1" true
krita.opengl: Probe returned "virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))" "OpenGL ES 3.1 Mesa 26.3.1" true
```

The 3009 error is the 10-bit compatibility format probe; Krita then finds the
8-bit format and both GPU renderers.  The GPU stack is therefore reachable
from Krita's own Qt/EGL code.  The unresolved problem is initialization time:
no `KRITA_PROBE_VERSION` or later marker appears even after the preseeded
resource cache.  A diagnostic run had completed only six of seven format probes
after 25 minutes; the host completes the same seven probes and the full probe
in about three seconds.  The mode prober always enumerates renderer/bit-depth
combinations, so setting `OpenGLRenderer=desktop` and 8-bit in the config does
not eliminate the probe.  With `OpenGLRenderer=opengles` the host probe count
falls from seven to five and still passes in one second, but the guest still
had no script marker after 15 minutes.

Round-66 experiments did not remove the guest stall.  Hiding
`libGLESv1_CM`/`libGLESv2` dispatch libraries and setting
`OpenGLRenderer=desktop` still produced the QEGL fallback after roughly five
minutes with no script marker.  Running QEMU with
`-accel tcg,thread=multi,tb-size=512` did not make a visible difference in the
first five minutes.  The three official Krita probe workaround variables above
reduced the host probe count from seven to five and still passed host probes,
but the guest still showed the QEGL fallback at five minutes with no script
marker.  The guest host has no `/dev/kvm`, so the current QEMU environment
remains TCG-only.

The earlier UTF-8 locale error was fixed by the C.UTF-8 locale staging.
`kritarunner` uses a different application-data directory from `krita`
(`share/kritarunner` vs `share/krita`), so the version-only
`krita --version` preflight did not reuse the kritarunner resource cache.

## Next work

1. Profile Krita's mode-prober/QPA reinitialization and resource/plugin startup
   under TCG, and either reduce the probes or provide a faster guest execution
   path; the 10-bit EGL fallback is not the primary failure now that virgl
   renderers succeed.  The debug-context variable has been removed.
2. Add bounded serial progress markers inside the Krita launcher and prevent
   unbounded QEMU runs; try additional vCPUs and a KVM-capable host only if
   available (the WSL host currently has no `/dev/kvm`).
3. Run the OS `KRITA_GL_RENDERER` / `KRITA_EXPORT` probe and compare the guest
   renderer with Blender's virgl/D3D12 result.
4. Add a pinned Krita GUI launcher and runtime screenshot/window acceptance.
5. Integrate Krita into the Desktop Session app catalog with a data-disk launcher
   and only the resources/permissions it needs.
6. Keep Krita 5.3.5 or another supported build as a fallback if Krita 6.0.4's
   mode prober/QPA startup cannot be made practical under TCG.

Krita completion, VLC, OBS, Chrome, VS Code, Windows Blender and complete Fluent
2 remain open.
