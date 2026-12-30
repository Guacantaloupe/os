# Wine 11.0 graphics path for Windows Blender (OpenGL over Wayland/EGL)

Status: **the OpenGL path is host-validated and now has an OS WGL/GL 4.3
pass; no Windows Blender window yet** (2026-12-30). The pinned `wayland-gui`
Wine 11.0 package was configured with
`--without-opengl`. In Wine 11.0 that switch removes EGL from the Wayland
driver (`HAVE_LIBWAYLAND_EGL` gates the `wl_egl_window_*` calls in
`dlls/winewayland.drv/opengl.c`) and removes `SONAME_LIBEGL` from `win32u.so`,
so a Win32 OpenGL context cannot be created even though the PE
`opengl32.dll` is present.

A focused rebuild of `win32u.so`, `winewayland.so` and `opengl32.so` from the
pinned Wine 11.0 source with `--with-opengl` now produces a Wayland/EGL WGL
path. Overlaid on the pinned package, the new probe
`wine-gl-x86_64.exe` created a real WGL context through Weston 13 headless in
WSL2, requested a core-profile 4.3 context, reported
`llvmpipe (LLVM 20.1.2, 256 bits)` / `4.5 (Core Profile) Mesa 25.2.8` and
exited 0. This is host-only evidence. The 8 GiB Windows Blender data volume is
now staged and has been booted under QEMU: after fixing the AHCI LBA48
HOB mapping, `/data` mounted and the x86_64 Wine process started, but the GL
probe stalled before any marker and the run timed out. The later
`prewarmed-no-winedevice` profile bypassed the wineserver async spin and got
the probe to run; it initially failed in Wine's WGL EGL init with a missing
`EGL_KHR_client_get_all_proc_addresses` client extension. After the missing
`libzstd.so.1` vendor dependency was supplied, the OS retest **passed** with
`CONTEXT=core43`, `GL_RENDERER=virgl (D3D12 ...)`, `GL_VERSION=4.3 (Core
Profile) Mesa 26.3.1`, `WINE_GL_PROBE PASS` and `GL43=1`. A separate real-Windows-Blender diagnostic launcher/ESP and
marker-aware runner are built for `blender.exe --version`, background and GUI
modes; the OS `--version` and background attempts both loaded 104 modules,
mapped `OpenAL32.dll`, and stalled at `win32u.so` `0x1000effa7` (re-identified
as Wine raw-input `enumerate_devices()`, not DComposition) without a Blender
banner, server spin or WGL init. **A successful Windows Blender window/GPU run
has not yet been performed.** The regular full-profile build is
`scripts/build-wine-wow64.sh --profile wayland-gui-gl`; the artifacts used for
this result are the targeted overlay described below.

## Why this is the next Windows Blender blocker

Windows Blender needs a GPU-backed Win32 OpenGL 4.3 context (or Vulkan 1.3).
The Linux Blender target already has a working glibc Mesa/virgl stack, but a
Wine `opengl32.dll` path cannot reach it without Wine's EGL-enabled Unix
modules. Previously the `wayland-gui` package had no EGL support in
`win32u.so`/`winewayland.so`, so enabling or fixing Wine's window creation
would still leave Blender without a graphics context. The overlay removes that
specific build-level blocker. It does not by itself make Windows Blender run:
the Wine startup (W3/W4 baseline), WoW64 GUI reliability, the OS EGL/vendor
staging, virgl's default GL 4.2 limit and Blender staging remain.

## Profile and build changes

- `config/wine-profile-11.0-wow64.json` has a new `wayland-gui-gl` profile:
  the same Wayland/font profile with `--with-opengl` instead of
  `--without-opengl`; Vulkan stays disabled (`--without-vulkan`) because the OS
  has no host Vulkan stack.
- `config/wine-configure-wayland-gui-gl.args` is the matching configure
  argument file.
- `scripts/build-wine-wow64.sh` accepts `wayland-gui-gl` and verifies that
  `winewayland.so` links `libwayland-egl.so`, that `win32u.so` references
  `libEGL.so` and that `opengl32.dll` is installed.
- `scripts/build-wine-wow64.ps1` accepts the profile for configure-args
  generation.
- `scripts/build-wine-wayland-gl-modules.sh` builds only the three Unix
  modules that change (the checked-in helper mirrors the configure/make/strip
  commands run for the overlay below). It requires the pinned glibc 2.39
  builder and clang >= 19 (the successful build used clang 20.1.2), and
  verifies the EGL markers before writing the overlay.
- `scripts/build-win32-wine-tests.ps1` now also builds
  `wine-gl-x86_64.exe` and `wine-gl-i386.exe`. They create a window, select a
  pixel format, call `wglCreateContext`, try
  `wglCreateContextAttribsARB` for a 4.3 core context, query
  `GL_VENDOR`/`GL_RENDERER`/`GL_VERSION` and write
  `wine-gl-test.marker`. The two existing console and two GUI probe hashes
  are unchanged.
- `scripts/stage-wine-wayland-runtime.sh` records whether `win32u.so`
  contains the `libEGL.so.1` dlopen root. The DSO closure itself still contains
  only DT_NEEDED edges, so the EGL vendor is an explicit launch-time
  requirement, not a Limine `gui-` module.
- `scripts/test-wine-wayland-gl-host.sh` is the host-only reproducer for the
  package-plus-overlay smoke below (Weston headless, fresh prefix, WGL probe,
  marker check). It was run end-to-end for x86-64 on 2026-12-29.

## Host evidence (2026-12-29)

Builder: WSL2 `os-w6-driver-stage` (Ubuntu 24.04, glibc 2.39, clang 20.1.2),
Weston 13.0.0 headless, no `/dev/dri`.

- Source archive: `wine-11.0.tar.xz`, SHA-256
  `c07a6857933c1fc60dff5448d79f39c92481c1e9db5aa628db9d0358446e0701`.
- Configure proved `HAVE_LIBWAYLAND_EGL 1` and
  `#define SONAME_LIBEGL "libEGL.so.1"`.
- `winewayland.so` gained `DT_NEEDED libwayland-egl.so.1` and references
  `wl_egl_window_create`; `win32u.so` carries the `libEGL.so.1` dlopen name.
- Overlay module SHA-256:
  - `win32u.so` `cbb85e65a715ab0d01fb74812c5b61ecdcecf72caccb91a9abc0cceae8cc794f`
  - `winewayland.so` `5e658172e6bc29e44d76c50aa75a16b5ee7b05244a902ab89aadc5eb6ab22698`
  - `opengl32.so` `7163a0789d91bb1befc73b0075ff50d0436cd66e87a9f86475a26191c1b8d2c8`
- The probe output was:

```text
wine opengl test PASS
CONTEXT=core43
GL_VENDOR=Mesa
GL_RENDERER=llvmpipe (LLVM 20.1.2, 256 bits)
GL_VERSION=4.5 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
```

The run emits `libEGL warning: failed to get driver name for fd -1` and
`egl: failed to create dri2 screen` before Mesa falls back to llvmpipe; it is
not a hardware-GPU result. The existing `wine-gui-x86_64.exe` probe also still
passed with the overlay (`wine wow64 gui test PASS`, exit 0). Without the
overlay, the same place and driver report `wine opengl test FAILED at
choose_pixel_format` (exit 2), confirming that the `--without-opengl` package
cannot create an OpenGL pixel format. The marker and full logs are in
[20261229-wayland-gl.md](../evidence/wine-wayland-gui/20261229-wayland-gl.md);
the overlay is under `build/wine-wayland-gl-overlay/`.

## What still has to happen for the OS

1. **OS EGL discovery.** `win32u.so` dlopens `libEGL.so.1`. In the OS the
   glibc loader must find the self-built libglvnd libEGL, and the EGL vendor
   must find `libEGL_mesa.so.0`. The Linux Blender launcher already solves this
   for the same glibc Mesa runtime with `LD_LIBRARY_PATH`, `LIBGL_DRIVERS_PATH`,
   `MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu` and
   `__EGL_VENDOR_LIBRARY_FILENAMES=/data/.../egl_vendor.json`. A Wine launcher
   must set the same environment for the Wine process. The flat `/lib` module
   namespace alone does not set the EGL vendor file.
2. **Wine package.** The host result used the pinned `wayland-gui` package plus
   the three-module overlay. A clean `wayland-gui-gl` package should be built
   with the full `scripts/build-wine-wow64.sh --profile wayland-gui-gl` before
   the profile can be called a baseline package. The i386 GL probe also passed
   on the host; OS i386 GUI remains subject to the W6 explorer/loader-lock
   analysis.
3. **OS run.** Boot the new package/overlay, run `wine-gl-x86_64.exe` and require
   the `wine opengl test PASS` marker plus a `virgl` renderer. No such OS
   marker exists yet. The current QEMU/WSL host virgl default reports GL 4.2;
   Blender needs 4.3, so even a Wine GL pass at 4.2 is not Blender acceptance.
   See [blender-gpu-support.md](../blender-gpu-support.md) for the GL 4.3
   blocker.
4. **Windows Blender itself.** The pinned Windows archive is now staged in a
   separate 8 GiB volume with the wayland-gui Wine package, the GL overlay, the
   OS-source glibc Mesa runtime and a host-prewarmed prefix. Two static Linux
   launchers (`wine-gl-launcher.elf`, `wine-blender-launcher.elf`) were
   host-validated: the WGL probe got a core-4.3 llvmpipe context and the
   official `blender.exe --version` printed `Blender 5.2.6 LTS`. The first OS
   QEMU run exposed a fixed AHCI LBA48 bug that prevented the 8 GiB volume
   from mounting; the second mounted `/data` and started the Wine probe but
   stalled with no marker. A host-GL-fixed GTK retry (the WSL `egl-headless`
   and `none` modes cannot provide DRM/OpenGL) booted with `3D virgl submit
   ready = 1` and the alternate host `libvirglrenderer` mapped, but again had
   no GL marker at 900 s. A WINEDEBUG diagnostic then loaded 51 modules (last
   `imm32.dll`) before serial went quiet; QMP CPU samples found a user-mode
   spin at `0x40023be0`/`0x40023bef`, matching `wineserver`'s
   `cancel_terminating_thread_asyncs` loop. A v2 retest with the candidate
   clock/futex/SYS_EXIT-fixed kernel still hit the same wineserver PC; see
   [the retest evidence](../evidence/wine-wayland-gui/20261229-windows-blender-futexfix-retest.md).
   The `prewarmed-no-winedevice` run then **bypassed the spin** and reached
   the WGL probe; it initially failed in Wine's `egl_init` because
   `EGL_KHR_client_get_all_proc_addresses` was missing and the probe reported
   `WINE_GL_PROBE FAILED status=2` at `choose_pixel_format`. The follow-up
   `+wgl` run printed an **empty** `EGL client extensions` string: libglvnd
   loaded no vendor because its Mesa vendor chain needs `libzstd.so.1`, which
   was missing from `/data/wine-runtime`. That library was staged into
   `/data/wine-runtime/lib`. The post-fix retest then **passed**:
   `wine opengl test PASS`, `CONTEXT=core43`,
   `GL_RENDERER=virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))`,
   `GL_VERSION=4.3 (Core Profile) Mesa 26.3.1`, `WINE_GL_PROBE PASS`,
   `GL43=1`. No Windows Blender window has been started yet. See
   [the no-winedevice run](../evidence/wine-wayland-gui/20261230-windows-blender-no-winedevice.md),
   [the +wgl run](../evidence/wine-wayland-gui/20261230-windows-blender-wgl.md)
   and [the GL pass](../evidence/wine-wayland-gui/20261230-windows-blender-gl-pass.md).
   The known-passing Linux Blender GL 4.3 run has the same GtkGLArea/
   `eglMakeCurrent` warnings, so they are not evidence of guest virgl failure.
   See
   [windows-blender-volume.md](windows-blender-volume.md) for the volume,
   environment, QEMU command, logs and expected serial markers, and
   [windows-blender-wine-diagnostics.md](windows-blender-wine-diagnostics.md)
   for the configurable-WINEDEBUG/500-sampling diagnostic launcher, clean
   prefix control and 501 assessment, and
   [the async-spin analysis](../evidence/wine-wayland-gui/20261229-wineserver-async-analysis.md)
   for the source/OS root-cause analysis and host controls. Vulkan remains
   disabled in this profile.

This is not a Windows Blender, Wine W3/W4, W5/W6 or SteamSetup claim.
