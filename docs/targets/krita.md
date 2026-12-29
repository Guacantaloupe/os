# Krita on the glibc Wayland GPU stack

## Status

**Headless GPU context, Krita PNG export and 94 MB gmic plugin mapping PASS;
GUI not yet.**  The official Krita 6.0.5 AppImage starts under the OS Wayland
compositor, and its kritarunner probe reports `virgl (D3D12 (NVIDIA GeForce RTX
4060 Laptop GPU))`, desktop GL 4.2 Compatibility, GLSL 4.20, and a successful
Krita PNG export.  The launcher returns `linux-krita: krita-probe PASS` with a
2326-byte PNG.  A GUI window, canvas/input acceptance and app-catalog
integration remain open.  The latest record is
[the 6.0.5 OS validation](../evidence/krita/20261229-krita-605-os-gpu.md).

Krita 6.0.5 is the current Wayland-capable baseline.  Krita 6.0.4 was only a
bring-up step; see [the earlier record](../evidence/krita/20261228-krita-host-probe.md).

## Pinned package

- Krita 6.0.5 (git `b765073`) Linux x86-64 AppImage, 385 MB.
- Official source: <https://download.kde.org/stable/krita/6.0.5/>.
- Staging file: `/root/krita-6.0.5/krita-6.0.5-x86_64.AppImage` (WSL host, not
  a tracked repository artifact).
- SHA-256:
  `e269c691f1968878f647d8e5f9a9289953a33a7652cc8b972c81867582618cbb`.
- Extracted tree: `/root/krita-6.0.5/squashfs-root`, 1.2 GB; staged on the OS
  data image at `/data/krita`.

The package bundles Qt 6, Krita libraries and plugins, the Qt Wayland platform
and EGL integration plugins, Krita's Python 3.13 runtime and kritarunner.  It
does not bundle glibc, Mesa/EGL, libGLES/GLX dispatch, fonts or locale data.

## Host probe

On the WSL host (no `/dev/dri`, llvmpipe), the unmodified package passes:

```text
KRITA_PROBE_VERSION 6.0.5 (git b765073)
KRITA_GL_CREATE True
KRITA_GL_SURFACE True
KRITA_GL_RENDERER llvmpipe (LLVM 20.1.2, 256 bits)
KRITA_GL_VERSION 4.5 (Compatibility Profile) Mesa 25.2.8-0ubuntu0.24.04.5
KRITA_UID 0 0
KRITA_WRITE_FILE True
KRITA_QIMAGE_SAVE True
KRITA_EXPORT True
KRITA_PROBE_DONE
KRITA_PROBE_RESULT True
```

The host-side GPU is llvmpipe; this is not a GPU claim.  The probe uses
`kritarunner`'s embedded Python and PyQt6.  PyQt6 does not expose
`QOpenGLFunctions`, so GL strings come from `eglGetProcAddress("glGetString")`
via ctypes.  `document.setBatchmode(True)` is needed for `exportImage` under
kritarunner.

Files:

- `tests/krita_probe.py`
- `tests/linux_krita_launcher.c`
- `scripts/build-linux-krita-launcher.ps1`

## OS staging

The shared data image (`/root/blender-data-gpt.img` on the WSL host) contains
the Blender runtime plus Krita 6.0.5:

- `/data/krita` — extracted official AppImage tree, including
  `/data/krita/probes/krita_probe.py` and `README.integration`;
- `/data/blender/lib` — the self-built Mesa 26.3.1 / GLVND / Wayland runtime
  plus non-baseline DSOs: `libasound`, `libbrotlicommon`, `libbrotlidec`,
  `libbz2`, `libcom_err`, `libfreetype`, `libglib-2.0`, `libgmp`,
  `libgpg-error`, `libgraphite2`, `libharfbuzz`, `libpcre2-8`, `libpng16`,
  `libGLESv1_CM`, `libGLESv2`, plus baseline `libresolv`/`libgcc_s`;
- `/data/fonts` — fontconfig and DejaVu fonts, with `fontconfig` pointed at
  `/data/fonts/fonts.conf`;
- `/data/locale/C.utf8` — UTF-8 locale data for Qt;
- `/data/krita/usr/share/mime` — shared-mime-info database copied into the
  AppImage tree.  This is required for Krita's `exportImage`-style export
  filters; without it the OS exported PNG/JPEG both failed while Qt
  `QImage.save()` still worked;
- the kernel VFS shared-file mapping cap (`VFS_MEMFD_MAX_SIZE`) was raised from
  64 MiB to 256 MiB so Krita's 94 MiB gmic plugin can be mapped; the Krita
  launcher now preflights that mapping and prints
  `linux-krita: plugin-mmap PASS bytes=98191744`;
- `/data/users/krita` — home/config/cache/share/run/tmp, preseeded on the host
  with the 6.0.5 `kritarunner` resource cache (about 81 MB).  The config
  directory contains `kritarc`, `kritarunnerrc`, and `kritadisplayrc` with
  `OpenGLRenderer=desktop`, `canvasState=OPENGL_SUCCESS`, and
  `canvasSurfaceBitDepthMode=8bit`.

The image is 85% used, about 600 MB free.

## OS runner configuration

The `wayland-only` profile uses 4096 MiB RAM, 8 TCG vCPUs, virtio-gpu-gl-pci,
QEMU 8.2, `-cpu Westmere`, and
`-accel tcg,thread=multi,tb-size=1024`.  The static x86-64 Krita launcher runs:

```text
kritarunner -s krita_probe -f __main__ -- --gl --export /data/users/krita/krita_probe.png
```

Environment highlights:

- `QT_QPA_PLATFORM=wayland`, `EGL_PLATFORM=wayland`,
  `WAYLAND_DISPLAY=/os-wayland-0`, `QT_OPENGL=desktop`;
- `LD_LIBRARY_PATH=/data/krita/usr/lib:/data/krita/usr/lib/x86_64-linux-gnu:/data/blender/lib`;
- `PYTHONHOME=/data/krita/usr`, `PYTHONPATH=/data/krita/probes`;
- `MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu`, `LIBGL_DRIVERS_PATH`,
  `GBM_BACKENDS_PATH` and the Mesa EGL vendor JSON;
- `XKB_CONFIG_ROOT=/data/blender/share/xkb`, fontconfig, locale;
- three Krita probe workaround variables are set, but strings show they are
  not present in the 6.0.4/6.0.5 binaries (they are newer-source variables) and
  currently have no effect; `KRITA_OPENGL_DEBUG` is removed from normal runs.

No Blender GL 4.3-version override is applied to Krita.

## OS results

Krita 6.0.5 reaches the kritarunner script, creates a virgl context, exports PNG
and the launcher reports PASS.  The launcher's 94 MB gmic mapping preflight is
also checked; the gmic plugin no longer reports mmap/JSON errors:

```text
linux-krita: plugin-mmap PASS bytes=98191744
KRITA_PROBE_VERSION 6.0.5 (git b765073)
KRITA_GL_CREATE True
KRITA_GL_SURFACE True
KRITA_GL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
KRITA_GL_VERSION 4.2 (Compatibility Profile) Mesa 26.3.1
KRITA_GL_GLSL 4.20
KRITA_UID 0 0
KRITA_WRITE_FILE True
KRITA_QIMAGE_SAVE True
KRITA_EXPORT True /data/users/krita/krita_probe.png
KRITA_PROBE_DONE
KRITA_PROBE_RESULT True
linux-krita: kritarunner exit status 0
linux-krita: probe PNG bytes=2326
linux-krita: krita-probe PASS
```

`QEGLPlatformContext: Failed to create context: 3009` appears during a 10-bit
format probe and is followed by a successful 8-bit desktop virgl context.  The
GPU stack is therefore reachable from Krita.  The earlier failed-export run was
caused by the missing shared-mime-info database; staging
`/data/krita/usr/share/mime` fixed Krita's export filters while Qt
`QImage.save()` had already worked.

The remaining OS blockers are:

- **GUI**: no accepted Krita window, canvas rendering, input, KRA save path, or
  app-catalog integration.  The headless probe is not a GUI acceptance.
- **Startup time**: the complete headless probe needed about 11 minutes in the
  latest run under TCG; the host completes the same probe in about one minute
  cold / a few seconds with a preseeded cache.

## Next work

1. Add a Krita GUI launcher and verify window creation, canvas rendering,
   document export from the GUI, and input in the OS.
2. Integrate Krita with the Desktop Session app catalog and a data-disk launcher.
3. Improve startup/progress reporting under TCG and consider a KVM-capable host
   if one becomes available.

Krita completion, VLC, OBS, Chrome, VS Code, Windows Blender, complete Fluent 2,
GPU resource reclamation and clean GL 4.3 remain open.
