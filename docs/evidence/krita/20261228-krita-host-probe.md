# Validation: Krita 6.0.4 host probe and first OS bring-up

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
`build/round63-krita-probe-attempt3-preseed.log`.  The preseed therefore did not
resolve the initialization stall.  The remaining open issue is whether the
guest stalls in Qt/Krita initialization after the EGL failure (for example a
blocked error path or a context-retry loop) rather than in Krita's first-run
resource handling under TCG.

The host equivalent (fresh home, full probe) takes about 43 seconds; the same
AppImage version returns from `kritarunner --version` in about one second with
a fresh home, so the 25 minute guest delay is not explained by the basic
process loader.

## Current limitations

- Krita is not yet a supported desktop application in the OS.
- The guest Qt Wayland EGL context failure (`3009` = EGL_BAD_MATCH) is unresolved.
- No Krita GUI window, GPU renderer, document save/export, or input flow has
  been accepted in the OS.
- Krita has not been added to the app catalog or data-disk launcher set.
- Blender's `RESOURCE_UNREF` retirement and the 1024-resource bound are still
  unchanged; Krita's resource demand has not been measured.

## Next actions

1. Isolate the OS Qt Wayland EGL failure with `QT_LOGGING_RULES` and a minimal
   Qt/kritarunner startup; distinguish desktop-GL/EGL config mismatch from
   Krita initialization.
2. Add bounded serial markers around Krita startup/resource cache to locate the
   delay and prevent indefinite QEMU runs.
3. Re-run the `--gl` probe after the EGL fix and require a virgl renderer report.
4. Build the Krita GUI launcher and verify the window and input path.
5. Integrate with the app catalog and a persistent launcher entry.
