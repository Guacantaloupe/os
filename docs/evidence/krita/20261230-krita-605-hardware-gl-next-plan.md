# Krita 6.0.5 hardware-GL next minimal-isolation plan (offline design)

- Date: 2026-12-30
- Status: **host-prepared minimal Qt probe and hardware-Krita opt-in ESP;
  no QEMU was started for this isolation round.**  Hardware GL remains
  **BLOCKED**.
- Accepted default: the A2 software-Qt/SHM workaround
  ([A2 evidence](20261230-krita-605-a2-software-shm.md)).  Hardware GL remains
  **BLOCKED**.
- Current shared-image Krita config is staged to `OpenGLRenderer=none`; it must
  be restored to the original renderer config before any full hardware-canvas
  Krita test.  Do not change the image while another QEMU (e.g. VLC) owns it.

## What is already known

- **B (hardware GL):** Krita creates a real OpenGL 4.2 Core context through Qt
  RHI on Mesa `virgl (D3D12, NVIDIA RTX 4060)`.  The real-GL compositor accepts
  ARGB8888, modifier 0, single-plane, linear dmabufs, but both the raw producer
  bytes and the compositor snapshot are `0/256`; the compositor import/copy is
  not the cause.
- **A1:** `OpenGLRenderer=none` alone still produced a dmabuf Krita window with
  `client_nonblack=0/256` and a black QMP image.
- An earlier **software-Qt-only** run also produced dmabuf/black.
- **A2:** `OpenGLRenderer=none` plus `QSG_RHI_BACKEND=software` and
  `QT_QUICK_BACKEND=software` produced an SHM window with a full visible Krita
  UI (`client_nonblack=252/256`, scene/present `256/256`).
- **B-llvmpipe DRI-symlink attempt:** the guest Mesa `virtio_gpu_dri.so` is a
  unified `libgallium-26.3.1.so` containing softpipe/virgl symbols, but this
  EGL build uses `libgallium` directly.  It never attempted to open
  `swrast_dri.so`/`kms_swrast_dri.so`; `LIBGL_ALWAYS_SOFTWARE=1` only reached
  `egl: failed to create dri2 screen`.  The temporary symlinks were rolled
  back.  Do not repeat that route without a different software Mesa/EGL build.
- The three `KRITA_*` workaround variables are absent from Krita 6.0.4/6.0.5 and
  have no effect; do not spend a round on compatibility-profile env variants.

## Working hypotheses

The compositor import/copy path is ruled out.  The remaining problem is between
Krita/Qt client rendering and the buffer visibility/synchronization boundary:

1. **Qt hardware window path:** A1 shows that even with Krita's accelerated
   canvas disabled, the Qt window still commits a black dmabuf.  A2 changes the
   Qt side to SHM and becomes visible.  A Qt Wayland/QRhi backingstore or
   swapchain problem is therefore the leading window-level hypothesis.
2. **Krita canvas / QOpenGLWidget path:** The canvas may fail to write content
   into its GL target, or the QOpenGLWidget FBO/readback may be zero.  This
   would be a second, possibly independent failure.
3. **Client/GPU synchronization:** The CPU `mmap` raw sample may happen before
   client GPU work is visible; the render may exist but not be flushed/fenced.
   `glReadPixels` versus raw dmabuf comparison will distinguish this.
4. **Compatibility/core profile mismatch:** Krita's GL probing uses a
   Compatibility 3.3 format, while the B Qt RHI context reports 4.2 Core.
   This is unproven and lower priority; do not use the absent `KRITA_*` envs to
   test it.
5. **virgl/D3D12-specific behavior:** All results so far use the stock host
   virgl-to-D3D12 path.  A virgl/D3D12 content/export issue remains possible but
   should be tested only after client-side Qt tests are available.

## Minimal-isolation ladder

Keep A2 as fallback.  Run one QEMU at a time with the extended/QMP watcher and
the enhanced raw-dmabuf compositor.  Each test should have a bright solid clear
color and report both client readback and compositor raw/client samples.

| ID | Isolate | Minimal test | Primary observation |
| --- | --- | --- | --- |
| I0 | Control | Repeat A2 (`none` + software Qt) on the same ESP/config | SHM, full UI (already PASS) |
| I1 | Plain Qt window, no Krita | Minimal Qt Widgets window with a solid color under hardware Qt; repeat with software Qt | Does a plain QWidget window already commit black dmabuf with hardware Qt? If yes, the problem is Qt's window/backingstore path, not Krita's canvas. |
| I2 | Qt Quick/QRhi vs QWidget | Minimal `QQuickWindow` (or `QQuickView` with a solid Rectangle) under hardware Qt and software control | Separates Qt Quick/QRhi swapchain from QWidget backingstore. |
| I3 | QOpenGLWidget / canvas | Minimal `QOpenGLWidget` with a clear color; Compatibility 3.3 and Core 4.2 variants | Tests the QOpenGLWidget/FBO path and profile sensitivity independently of Krita. |
| I4 | GPU sync/export | In I1–I3, call `glFinish`/`glFlush`, then compare client `glReadPixels` with compositor raw dmabuf | Readback nonblack + raw zero implies export/sync; both zero implies the client render target/path. |
| I5 | Krita canvas only | Krita with software Qt but Krita's canvas renderer enabled (`OpenGLRenderer=opengl`) | Does Krita show its window via SHM while the GL canvas renders? This needs an independent launcher/config knob (see below). |
| I6 | virgl/D3D12 | Re-run the smallest failing Qt test with an alternate host virglrenderer/GL backend if available | Distinguishes a D3D12/virgl issue from Qt/client logic.  Defer until I1–I4 identify the failing layer. |

### Required independent controls

The accepted default now couples "software Qt" with "Krita renderer none" to
avoid turning normal launches back into a broken hardware path.  For I5 (and
only for investigation), add an independent knob—for example
`KRITA_KEEP_RASTER_CONFIG=1`—that keeps software Qt on but skips the launcher's
`OpenGLRenderer=none` rewrite.  Hardware-GL tests already have `KRITA_HARDWARE_GL=1`
or the `-HardwareGl` launcher variant, which skip both policies.  Restore the
original Krita config with:

```text
scripts/stage-linux-krita-raster-config.sh restore [BACKUP_DIR]
```

The A2 config/backup must remain the default for normal runs.

### Harness feasibility

The minimal tests should use the same Qt 6, Wayland QPA and EGL stack bundled
with Krita 6.0.5.  Two candidate harnesses were assessed offline before
consuming a QEMU run:

1. A **PyQt6** script using a controlled Python interpreter from the Krita
   runtime, creating a plain QWidget, a QQuickWindow and a QOpenGLWidget; or
2. A small **C++ Qt 6** harness linked against the same Qt libraries if
   matching Qt headers are available.

Do not substitute the host Qt/Mesa for the guest stack; that would not test the
same EGL/QRhi/Wayland path.  The harness should be bootable in place of Krita
as the smoke launcher, with the existing compositor raw diagnostics and QMP
watcher.

### Host preparation completed (2026-12-30)

The PyQt6/kritarunner route was chosen: the Krita tree has no standalone Python
interpreter, and there are no matching Qt 6.11 C++ headers on the host.  The
prepared probe runs through the guest-staged Krita runtime and creates plain
QWidget, QQuickView and QOpenGLWidget windows with distinct titles; the
hardware Qt opt-in is `QSG_RHI_BACKEND=opengl` with `QT_QUICK_BACKEND` unset.
A separate Krita hardware-GL ESP is stage-prepared with the committed
`-HardwareGl` launcher for the `OpenGLRenderer=desktop`/client-content side.
No guest QEMU result exists yet.  Artifacts, hashes, exact commands, expected
markers and rollback are in
[the Qt probe host preparation record](20261230-krita-605-qt-probe-prep.md).

## Suggested execution order and decision tree

1. **I1 (plain QWidget hardware vs software)** — cheapest new test; directly
   checks the window-level hypothesis left by A1/A2.
2. **I2 (QQuickWindow)** and **I3 (QOpenGLWidget + profile)** — identify whether
   Qt Quick/QRhi, QWidget backingstore, or QOpenGLWidget is responsible.
3. **I4 (glFinish/glReadPixels vs raw)** — add before drawing a root-cause
   conclusion from zero raw bytes.
4. **I5 (Krita canvas with software window)** — only after the independent knob
   is available; this protects the A2 window path while testing the canvas.
5. **I6 (alternate virgl/GL backend)** — only if the minimal Qt tests show a
   backend-specific pattern.

Decision rules:

- Plain QWidget hardware commits black dmabuf, software Qt gives SHM/non-black:
  the primary fault is the Qt Wayland/backingstore/RHI window path.  Focus on
  QRhi swapchain/flush/fence and Wayland dmabuf handling.
- Plain QWidget hardware is non-black, but QOpenGLWidget or Krita's canvas is
  black/zero: focus on the QOpenGLWidget/FBO/context path and profile.
- `glReadPixels` is non-black but compositor raw is zero: focus on client
  flush/fence/export visibility, not Qt window construction.
- Both readback and raw are zero: focus on the client GL render target or the
  drawing/paint path feeding it.
- Only the D3D12/virgl host path reproduces it: compare a minimal Qt test with
  another host renderer before changing Krita.

## Instrumentation

- Use `QT_LOGGING_RULES` with **semicolon-separated** rules at startup
  (`qt.qpa.*=true;qt.rhi.*=true;krita.opengl=true`); the probe's programmatic
  `QLoggingCategory.setFilterRules()` uses newlines.  Do not regress to newline
  startup env values.
- For the minimal Qt harness, also enable `QSG_INFO=1`,
  `QSG_RHI_DEBUG_LAYER=1` (if supported), `WAYLAND_DEBUG=client`,
  `EGL_LOG_LEVEL=debug` and `MESA_DEBUG=1` as needed.
- Report requested and created QSurfaceFormat profiles for each window; keep the
  compositor's `raw_format/raw_modifier/raw_planes/raw_stride/raw_offset/raw_flags/raw_nonblack`,
  client snapshot and QMP image for every test.

## Non-goals and guardrails

- This plan does not replace the A2 default; A2 remains the default visible
  workaround until a hardware-GL fix is proven.
- No claim of a GPU pass is made from the real GL context creation alone.
- Do not start a second QEMU, mount the shared data image while VLC/QEMU owns
  it, or modify the VLC runtime.
- The B-llvmpipe DRI-symlink path and the absent `KRITA_*` compatibility envs
  are not retried here.
