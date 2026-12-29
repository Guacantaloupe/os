# Krita on the glibc Wayland GPU stack

## Status

**Headless GPU context, Krita PNG export and 94 MB gmic plugin mapping PASS.
GUI host probe PASS; OS GUI Wayland lifetime fixed, OS window/input not yet.**
The official Krita 6.0.5 AppImage starts under the OS Wayland compositor, and
its kritarunner probe reports `virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop
GPU))`, desktop GL 4.2 Compatibility, GLSL 4.20, and a successful Krita PNG
export.  The launcher returns `linux-krita: krita-probe PASS` with a 2326-byte
PNG.  The host GUI probe creates a visible `MainWindow#1` (1280x800), an active
view and an `Unnamed` 640x480 document, then exits.  On the OS, the first GUI
attempt failed with a Wayland fractional-scale lifetime error; that compositor
bug is fixed and the GUI connection now stays up.  Under TCG the GUI has not
yet reached its main event loop within about 45 minutes, so OS window/input
acceptance remains open.  Latest records:
[headless validation](../evidence/krita/20261229-krita-605-os-gpu.md) and
[GUI bring-up](../evidence/krita/20261229-krita-gui-bringup.md).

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
  with the 6.0.5 `kritarunner` cache (about 80 MB).  For GUI bring-up it also
  contains the host-initialized Krita GUI resource tree
  `/data/users/krita/share/krita` (about 81 MB, including a 34 MB
  `resourcecache.sqlite`) and `cache/krita`.  The config directory contains
  `kritarc`, `kritarunnerrc`, and `kritadisplayrc` with
  `OpenGLRenderer=desktop`, `canvasState=OPENGL_SUCCESS`, and
  `canvasSurfaceBitDepthMode=8bit`.

The image is 87% used, about 512 MB free.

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

## GUI bring-up

A `-Gui` launcher mode runs
`krita --nosplash --new-image RGBA,U8,800,600` and uses
`/data/krita/probes/sitecustomize.py` to report the visible windows, active
view/document and Krita main window from the embedded Python interpreter, then
quit.  The host GUI probe passes with `MainWindow#1` 1280x800,
`KRITA_GUI_ACTIVE True` and `Unnamed` 640x480.

The first OS GUI attempt failed with a Wayland fractional-scale lifetime error:
the compositor destroyed the `wp_fractional_scale_v1` resource inside the
`wl_surface` destructor, while Qt/Krita destroys the surface first and sends
the fractional-scale destroy request afterwards.  The compositor now detaches
the fractional-scale object on surface destruction (as for viewport) and keeps
it alive until the client destroy request.  After this fix the GUI connection
no longer reports `invalid object 36`.

The OS GUI still does not reach the main event loop/window report in the
observed TCG budget: sitecustomize armed after about 20–35 minutes, QML
`SliderSpinBoxManipulator` messages appeared around 25 minutes in some runs,
but no Krita window was mapped by 45–57 minutes.  A QMP monitor was added and
validated with `tests/qmp-screendump.py`; screen dumps at 5–57 minutes only
showed the OS desktop/Welcome window.  Pre-staging the host GUI resource tree,
`--canvasonly`, software Qt Quick, disabling the GUI Python plugin manager,
and disabling the host QML cache did not produce a window within the observed
budget.  A process->lock spin stall was observed in one earlier long run;
temporary spinlock owner diagnostics were added, but the latest runs did not
reproduce it.  Details, logs and images are in the
[GUI bring-up record](../evidence/krita/20261229-krita-gui-bringup.md).

The remaining OS blockers are:

- **GUI**: no accepted Krita window, canvas rendering, input, KRA save path, or
  app-catalog integration.  The headless and host GUI probes are not OS GUI
  acceptance.
- **Startup time**: the complete headless probe needed about 11 minutes in the
  latest run under TCG; the GUI has not shown a window within about 57 minutes.
  The host completes the GUI probe in seconds.

## Next work

1. Diagnose the GUI initialization stall directly: sample Krita thread
   user-RIP/task state periodically and symbolize hot addresses in the
   Krita/Qt libraries.
2. Reproduce and fix the Linux process-lock stall if it recurs; use the new
   spinlock owner diagnostics to identify the holder.
3. Make a GUI run survive beyond one hour and let QML/Qt initialization finish
   to distinguish extreme slowness from a permanent stall.
4. Integrate Krita with the Desktop Session app catalog and a data-disk launcher.
5. Consider a faster virtualisation path (WHPX/KVM where available) for GUI
   acceptance; TCG startup is the current dominant obstacle.

Krita completion, VLC, OBS, Chrome, VS Code, Windows Blender, complete Fluent 2,
GPU resource reclamation and clean GL 4.3 remain open.
