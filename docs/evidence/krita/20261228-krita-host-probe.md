# Validation: Krita 6.0.4 host probe and first OS bring-up

- Superseded for the current Krita baseline by
  [the Krita 6.0.5 GPU-context record](20261229-krita-605-os-gpu.md).
- Date: 2026-12-28
- Package: Krita 6.0.4 (git `57db7cd`) Linux x86-64 AppImage
- Official source: <https://download.kde.org/stable/krita/6.0.4/>
- AppImage SHA-256:
  `4ec9a45892308134b0ff5410f30aa9e68ae58d0dae5fb122666cfd27dfd6de9f`
- Host probe result: **PASS**
- OS guest result: **NOT PASSING YET** (Qt initialization reaches an EGL
  context-creation error before the kritarunner script runs).

## Host probe

Executed on the WSL Ubuntu host with `QT_QPA_PLATFORM=wayland`,
`QPA` Wayland available through the host display, and the extracted
`/root/krita/squashfs-root` tree:

```text
KRITA_PROBE_VERSION 6.0.4 (git 57db7cd)
KRITA_GL_CREATE True
KRITA_GL_SURFACE True
KRITA_GL_FUNCTIONS_NONE
KRITA_GL_VENDOR Mesa
KRITA_GL_RENDERER llvmpipe (LLVM 20.1.2, 256 bits)
KRITA_GL_GLSL 4.50
KRITA_EXPORT_CREATE
KRITA_EXPORT_DOCUMENT
KRITA_EXPORT_REFRESHED
KRITA_EXPORT_START /data/users/krita/krita_probe.png
KRITA_EXPORT True /data/users/krita/krita_probe.png
KRITA_PROBE_DONE
```

The renderer is host software rendering (llvmpipe); this is not a GPU claim.
The host has no `/dev/dri` in this session.  PyQt6 in the AppImage does not
expose `QOpenGLFunctions`, so the probe reads GL strings from the current
context by resolving `glGetString` through `libEGL.so.1` and ctypes.  Krita's
`document.exportImage()` only completes when `document.setBatchmode(True)` is
set before the batch export; without it kritarunner hangs in the export call.

Retained logs:

- `build/round63-krita-host-probe.log`
- `build/round63-krita-host-export.log`
- `build/round63-krita-host-gl.log`

The host probe generated about 82 MB under `/data/users/krita` with the exact
guest path, including `share/kritarunner` resources and a 33 MB
`resourcecache.sqlite`; the cache contains no `/root/krita` host-only path.
The seed was written into the shared data image at
`/data/users/krita`.  The shared image was backed up first at
`/root/blender-data-gpt-pre-krita.img`.

## OS staging

The `/root/blender-data-gpt.img` image was extended with:

- the extracted 1.1 GB Krita tree at `/data/krita`;
- `/data/krita/probes/krita_probe.py`;
- non-baseline host DSOs in `/data/blender/lib`: `libasound`, `libbrotlicommon`,
  `libbrotlidec`, `libbz2`, `libcom_err`, `libfreetype`, `libglib-2.0`, `libgmp`,
  `libgpg-error`, `libgraphite2`, `libharfbuzz`, `libpcre2-8`, `libpng16`,
  `libGLESv1_CM`, `libGLESv2`, plus baseline `libresolv`/`libgcc_s`;
- `/data/fonts` with the host fontconfig tree and DejaVu fonts; the launcher sets
  `FONTCONFIG_FILE=/data/fonts/fonts.conf` and `FONTCONFIG_PATH=/data/fonts`;
- `/data/locale/C.utf8`;
- preseeded `/data/users/krita` home with resourcecache and config/cache/run;
- `/data/krita/README.integration` containing the package hash and paths.

The image is 83% used after staging, with about 668 MB free.

## OS QEMU results

Boot profile: Wayland-only compositor, 4096 MiB RAM, 4 TCG vCPUs, QEMU 8.2,
`-cpu Westmere`, virtio-gpu-gl-pci, static x86-64 Krita launcher as
`linux:smoke`, and the glibc runtime modules.

The first attempt reached:

```text
linux-krita: launching /data/krita/usr/bin/kritarunner
Detected locale "C" with character encoding "ANSI_X3.4-1968", which is not UTF-8.
QEGLPlatformContext: Failed to create context: 3009
```

The locale failure was fixed by staging `C.utf8` and setting `LANG`,
`LC_ALL` and `LOCPATH`.  The second attempt removed the Blender-only
`MESA_GL_VERSION_OVERRIDE=4.3FC`, set `QT_OPENGL=desktop`, and added
`libGLESv1_CM`/`libGLESv2` dispatch libraries.  It reached the same
`QEGLPlatformContext` failure without the locale warning.  After about 25
minutes the kritarunner script had not produced `KRITA_PROBE_VERSION`; QEMU
was stopped and its log retained at
`build/round63-krita-probe-attempt2.log`.

A third attempt used the preseeded `/data/users/krita` cache.  It reached the
same `QEGLPlatformContext` failure within about three minutes and still had not
produced a probe marker when QEMU was stopped; its log is retained at
`build/round63-krita-probe-attempt3-preseed.log`.  The preseed did not resolve
the initialization stall.

A round-64 diagnostic run with `QT_LOGGING_RULES=krita.opengl=true` and
`QT_DEBUG_PLUGINS=1` showed that the EGL error is a format-probe fallback, not
the final failure:

```text
QEGLPlatformContext: Failed to create context: 3009
krita.opengl: Probe returned "virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))" "4.2 (Core Profile) Mesa 26.3.1" false
krita.opengl: Result: "virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))" "4.2 (Core Profile) Mesa 26.3.1" true
krita.opengl: Probe returned "virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))" "OpenGL ES 3.1 Mesa 26.3.1" true
```

Krita then loads the Qt Wayland plugin, Wayland-EGL integration and generic
platform theme; the 3009 error is the 10-bit compatibility format probe, after
which an 8-bit format is found.  The full probe still had not entered the
Python script after more than twenty minutes of TCG initialization; its log is
at `build/round64-krita-diag-probe.log`.  The `krita --version` preflight uses
the application-data directory `share/krita` rather than the preseeded
`share/kritarunner`, so it did not reuse the preseeded cache and also remained
in initialization; its log is at `build/round64-krita-version-diag.log`.

The host equivalent (fresh home, full probe) takes about 43 seconds with all
seven format probes; with the preseeded home and same config it takes about
three seconds.  The same AppImage version returns from `kritarunner --version`
in about one second with a fresh home.  The remaining issue is Krita's
mode-prober/QPA reinitialization under TCG, not the basic process loader or
the final GPU context; the host completes all probes in seconds while the guest
had only completed six of seven after 25 minutes.

Round 65 found that Krita's renderer preference lives in `kritarc` (not only
`kritadisplayrc`) and that the display settings use `kritadisplayrc`.  All
three files under `/data/users/krita/config` (`kritarc`, `kritarunnerrc`,
`kritadisplayrc`) were written with:

```text
OpenGLRenderer=opengles
canvasState=OPENGL_SUCCESS
canvasSurfaceBitDepthMode=8bit
```

With `OpenGLRenderer=opengles` the host probe count falls from seven to five
and still passes in one second.  The guest full probe still had no
`KRITA_PROBE_VERSION` marker after 15 minutes; its log is
`build/round65-krita-probe-attempt3-opengles.log`.  The `KRITA_OPENGL_DEBUG`
environment variable was removed from the launcher so Krita no longer requests
debug contexts; the host desktop and GLES GPU probes still complete without it.
The `QEGLPlatformContext` 3009 message remains a single 10-bit fallback in both
desktop and opengles configurations.

Round 66 tried three further routes and did not obtain a guest script marker:

- Hiding the `libGLESv1_CM`/`libGLESv2` dispatch libraries and using
  `OpenGLRenderer=desktop` still showed the QEGL fallback at about five minutes;
  the libraries were restored afterward.
- QEMU with `-accel tcg,thread=multi,tb-size=512` showed no visible first-five-
  minute improvement over the previous TCG runs.
- The official Krita probe workarounds were added to the launcher:
  `KRITA_DISABLE_DESKTOP_UNAWARE_PROBING_WORKAROUND=1`,
  `KRITA_DISABLE_TEMPORARY_APP_EVENTS_PROCESSING_WORKAROUND=1`, and
  `KRITA_NO_COMPATIBILITY_PROFILE_WORKAROUND=1`.  On the host, desktop GL with
  the no-compatibility workaround reduced the probe count to five and completed
  the full probe/export (7 seconds in that run); the guest still showed the QEGL
  fallback at about five minutes without a script marker.  `useOpenGL=false` did
  not remove GL probing on the host.

The WSL host exposes no `/dev/kvm`, so the guest remains TCG-only.  Retained
logs include `build/round66-krita-no-gles-tb512.log`,
`build/round66-krita-workaround-opengles.log`, and
`build/round66-krita-nocompat-desktop.log`; host comparisons are in
`build/round65-krita-host-compare.log`,
`build/round66-krita-host-nocompat.log`, and
`build/round66-krita-host-opengles.log`.

## Current limitations

- Krita is not yet a supported desktop application in the OS.
- Krita's own probe reaches virgl desktop 4.2 and GLES 3.1 in the guest; the
  remaining blocker is the long mode-prober/QPA initialization before the
  Python script (6/7 format probes after 25 minutes with desktop; no marker
  after 15 minutes with opengles).
- The `QEGLPlatformContext` 3009 message is a 10-bit format fallback, not a
  final GPU-context failure.
- No Krita GUI window, Python kritarunner result, document save/export, or
  input flow has been accepted in the OS.
- Krita has not been added to the app catalog or data-disk launcher set.
- Blender's `RESOURCE_UNREF` retirement and the 1024-resource bound are still
  unchanged; Krita's resource demand has been measured only by its GPU probes.

## Next actions

1. Profile/reduce Krita's mode-prober/QPA reinitialization under TCG and add
   bounded progress markers to avoid unbounded QEMU waits; consider a faster
   KVM-capable guest host if available.
2. Keep the `kritarc`/`kritadisplayrc` renderer settings and separate the
   `share/krita` and `share/kritarunner` resource-cache behavior; the debug
   context is disabled and will not be re-enabled for normal runs.
3. Reach the kritarunner script and require the `KRITA_GL_RENDERER` and
   `KRITA_EXPORT` markers.
4. Build the Krita GUI launcher and verify the window and input path.
5. Integrate with the app catalog and a persistent launcher entry.
