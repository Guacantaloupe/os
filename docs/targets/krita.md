# Krita on the glibc Wayland GPU stack

## Status

**OS GUI display: PASS via A2 software-Qt/SHM workaround.
Hardware-GL GUI/canvas: BLOCKED (real GL 4.2 Core context succeeds; raw/client
dmabuf bytes are zero).  Headless GPU context, PNG export and 94 MB gmic
mapping PASS; host GUI probe PASS.**

Krita 6.0.5's OS GUI displays its full window through SHM when
`OpenGLRenderer=none` is combined with `QSG_RHI_BACKEND=software` and
`QT_QUICK_BACKEND=software` (A2).  This is a display workaround, not a
GPU/hardware-GL pass.  In the real-GL B run, Qt creates an OpenGL 4.2 Core
context on Mesa virgl/D3D12, but Krita's dmabuf raw producer bytes and the
compositor snapshot are both black; compositor import/copy is ruled out.
Input, KRA save, catalog integration and hardware-GL rendering remain open.
The 2026-12-29 GUI bring-up below is historical; its no-window result is
superseded for display by A2.  Latest records:
[A2 software-SHM](../evidence/krita/20261230-krita-605-a2-software-shm.md),
[hardware-GL next plan](../evidence/krita/20261230-krita-605-hardware-gl-next-plan.md),
[headless validation](../evidence/krita/20261229-krita-605-os-gpu.md), and
[earlier GUI bring-up](../evidence/krita/20261229-krita-gui-bringup.md).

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
- `tests/linux_krita_raster_config.c`, `tests/linux_krita_raster_config.h`
- `tests/test_linux_krita_raster_config.c`
- `scripts/build-linux-krita-launcher.ps1`
- `scripts/stage-linux-krita-raster-config.sh`,
  `scripts/stage-linux-krita-raster-config.py`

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
  `kritarc`, `kritarunnerrc`, and `kritadisplayrc`.  The original display
  configuration was `OpenGLRenderer=desktop`, `canvasState=OPENGL_SUCCESS`,
  and `canvasSurfaceBitDepthMode=8bit`.  The accepted A2 workaround sets
  `OpenGLRenderer=none` in `kritarc` and `kritadisplayrc` (other lines remain
  unchanged; `kritarunnerrc` is not used by the GUI).  The shared image has
  this staged, and both the GUI launcher and
  `scripts/stage-linux-krita-raster-config.sh` ensure it with backups.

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
- GUI default: `QSG_RHI_BACKEND=software` and `QT_QUICK_BACKEND=software`;
  `OpenGLRenderer=none` is auto-ensured with a one-time
  `<file>.os-raster-backup`.  Non-GUI headless probes remain hardware-GL by
  default; `-SoftwareBackend` explicitly forces software for them.
- Hardware-GL opt-in: `-HardwareGl` at build time or `KRITA_HARDWARE_GL=1` at
  runtime (skips software Qt and the config-ensure policy).  The B diagnostic
  ESP remains a hardware-GL variant; restore the original Krita config before a
  full hardware-canvas test.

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

## OS GUI display: A2 workaround and hardware-GL block

The 2026-12-30 A2 run combined `OpenGLRenderer=none` with the software Qt
Quick/RHI window path.  The result is an SHM Krita window, not a dmabuf window:

| Run | Krita renderer | Qt Quick/RHI | Window buffer / result |
| --- | --- | --- | --- |
| A1 | `none` | hardware | dmabuf, client `0/256`, QMP black |
| earlier software-Qt-only | `desktop` | software | dmabuf, QMP black |
| B | `desktop` | hardware | dmabuf, raw/client `0/256`, QMP black |
| **A2** | **`none`** | **software** | **SHM, client `252/256`, full Krita UI** |

![Krita 6.0.5 OS GUI via A2 software-Qt/SHM](../evidence/krita/20261230-krita-605-a2-software-shm.png)

The compositor recorded 10 SHM Krita commits (`client_nonblack` 252–256/256,
scene/present 256/256) and no Krita dmabuf commits.  QMP showed the complete
Krita UI, including toolbars, canvas and dockers.  Details and logs:
[A2 record](../evidence/krita/20261230-krita-605-a2-software-shm.md).

**Hardware GL remains BLOCKED.**  In B, Mesa/Qt created an OpenGL 4.2 Core
context on `virgl (D3D12, RTX 4060)`, and the compositor accepted valid
ARGB8888/modifier-0/single-plane linear dmabufs, yet every raw and client sample
was zero.  The import/copy path is therefore not the cause; the issue is in
Krita/Qt's client rendering or GPU/export synchronization.  A temporary
swrast/kms_swrast DRI-symlink attempt did not create any more GL: this EGL
loads `libgallium` directly and failed at `egl: failed to create dri2 screen`
without opening a driver file.  It was rolled back.  See the
[hardware-GL isolation plan](../evidence/krita/20261230-krita-605-hardware-gl-next-plan.md).

## Persistence and opt-in behavior

The accepted default is implemented in the GUI launcher and is host-tested:

- the GUI launcher sets the software Qt environment and ensures
  `OpenGLRenderer=none` in both config files before Krita starts; existing
  files are backed up once to `<file>.os-raster-backup`; this happens on every
  GUI launch, including a newly created or restarted data image;
- `scripts/stage-linux-krita-raster-config.sh` provides the repeatable
  host-side image-build/restart path (`apply`, `inspect`, `restore`) with a
  full host backup; its `apply` is idempotent;
- hardware GL is explicit: build with `-HardwareGl` or set
  `KRITA_HARDWARE_GL=1`; both skip software Qt and the config-ensure policy.
  Because the shared image is staged to `none`, restore the original config
  before a full hardware-canvas test.

```text
scripts/stage-linux-krita-raster-config.sh apply
scripts/stage-linux-krita-raster-config.sh inspect
scripts/stage-linux-krita-raster-config.sh restore [BACKUP_DIR]
powershell -File scripts/build-linux-krita-launcher.ps1 -OutputDirectory <dir> -Gui -Trace
powershell -File scripts/build-linux-krita-launcher.ps1 -OutputDirectory <dir> -Gui -Trace -Diagnostics -HardwareGl
```

A2 was originally obtained with the explicit software-Qt ESP5 plus manually
staged config.  The committed default launcher was later staged with the A2
baseline components and runtime-validated (label `esp5-a2-default`):
`linux-krita: raster-config ensured` (both config files `unchanged`), software
Qt environment, 11 SHM Krita commits with no dmabuf, `client_nonblack=252/256`,
and the full UI in QMP.  The TCG window appeared about 92 minutes after launch;
no SHM black screen, config anomaly, or launcher failure occurred.  See the
[A2 default-launcher section](../evidence/krita/20261230-krita-605-a2-software-shm.md#default-launcher-runtime-acceptance-follow-up-2026-12-30).

## GUI bring-up

> **Historical (2026-12-29):** this section records the earlier bring-up and
> fractional-scale fix.  The no-window status below is superseded for display
> by the A2 result above; hardware GL remains blocked.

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

- **Hardware-GL GUI/canvas**: no accepted GPU-rendered Krita window or canvas.
  A2 provides a visible software workaround; the real-GL path still commits zero
  dmabuf content.  The software window is not a GPU acceptance.  See the
  [hardware-GL isolation plan](../evidence/krita/20261230-krita-605-hardware-gl-next-plan.md).
- **Software GUI completeness**: A2 display is accepted, but keyboard/pointer
  input, canvas/brush correctness, KRA save and Desktop Session app-catalog
  integration remain unverified.
- **Startup time**: the A2 window mapped after roughly 50 minutes under TCG;
  the host completes the full GUI probe in seconds.  Faster virtualization and
  startup profiling remain open.

## Next work

1. Execute the minimal hardware-GL isolation ladder in the
   [hardware-GL isolation plan](../evidence/krita/20261230-krita-605-hardware-gl-next-plan.md).
   The minimal-probe and hardware-Krita opt-in ESPs are host-prepared; run them
   only when the data image is free.  See the
   [Qt probe host preparation record](../evidence/krita/20261230-krita-605-qt-probe-prep.md)
   for commands, hashes, expected markers and rollback.
2. For the Krita canvas/client-content split, restore the original
   `OpenGLRenderer=desktop` config and use the staged hardware-GL ESP; the A2
   default GUI launcher auto-ensure path is already validated.  Return the
   image to A2 software config after the test.
3. Verify input, canvas drawing, KRA save and Desktop Session app-catalog
   integration with the A2 window.
4. Consider a faster virtualisation path (WHPX/KVM where available) for GUI
   acceptance; TCG startup is the current dominant obstacle.

Krita hardware-GL completion, VLC, OBS, Chrome, VS Code, Windows Blender,
complete Fluent 2, GPU resource reclamation and clean GL 4.3 remain open.
