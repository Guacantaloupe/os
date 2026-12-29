# Wine 11.0 Wayland/EGL OpenGL host smoke (2026-12-29)

Status: **host-only module overlay validation; no QEMU was started, no OS
runtime result, no Windows Blender run.** This is test evidence for the
Wine graphics slice, not a Wine W3/W4, W5/W6, SteamSetup or Blender claim.

## What was built

- Source: pinned `wine-11.0.tar.xz`, SHA-256
  `c07a6857933c1fc60dff5448d79f39c92481c1e9db5aa628db9d0358446e0701`.
- Builder: WSL2 `os-w6-driver-stage`, Ubuntu 24.04, glibc 2.39, clang 20.1.2,
  Weston 13.0.0 headless. No `/dev/dri` was present.
- Configure arguments: `config/wine-configure-wayland-gui-gl.args`
  (`--with-wayland --with-opengl --without-vulkan --without-x` plus the
  wayland-gui font/optional-feature switches).
- Configure result:
  - `#define HAVE_LIBWAYLAND_EGL 1`
  - `#define SONAME_LIBEGL "libEGL.so.1"`
- Targets built from the same source: `dlls/win32u/win32u.so`,
  `dlls/winewayland.drv/winewayland.so`, `dlls/opengl32/opengl32.so`.
  The three modules were stripped with `llvm-strip --strip-unneeded` and
  overlaid onto an extracted copy of
  `build/wine-wow64/wine-11.0-wow64-wayland-gui.tar.gz`.

Overlay module SHA-256:

| Module | SHA-256 |
| --- | --- |
| `win32u.so` | `cbb85e65a715ab0d01fb74812c5b61ecdcecf72caccb91a9abc0cceae8cc794f` |
| `winewayland.so` | `5e658172e6bc29e44d76c50aa75a16b5ee7b05244a902ab89aadc5eb6ab22698` |
| `opengl32.so` | `7163a0789d91bb1befc73b0075ff50d0436cd66e87a9f86475a26191c1b8d2c8` |

`readelf -d winewayland.so` now lists `libwayland-egl.so.1`; `nm -D` shows
`wl_egl_window_create`, `wl_egl_window_destroy` and `wl_egl_window_resize`.
`win32u.so` contains the `libEGL.so.1` dlopen string that `opengl32` uses.
The pinned package's PE `opengl32.dll` was reused unchanged.

## Probe

`build/win32-wine-tests/wine-gl-x86_64.exe` (SHA-256
`60CCC94162495B6F2A925A083BD30115580C494F307422E9BA971720997551C9`) and
`wine-gl-i386.exe` (SHA-256
`4C446FEBBB08C9887471F72A0C481F417142D7C97F573C9C6D344E987BD6919B`) were built
by `scripts/build-win32-wine-tests.ps1`. They create a real window, choose and
set a pixel format, create a legacy WGL context, attempt
`wglCreateContextAttribsARB` for a 4.3 core context, query
`glGetString(GL_VENDOR/GL_RENDERER/GL_VERSION)` and write
`wine-gl-test.marker`.

## Results

Both runs used `WINEDEBUG=-all`, a clean prefix created by `wineboot --init`
(status 0), Weston 13 headless (`--backend=headless --socket=wayland-w4gl
--width=800 --height=600 --no-config`) and the overlay above.

x86-64, exit status 0:

```text
wine opengl test PASS
CONTEXT=core43
GL_VENDOR=Mesa
GL_RENDERER=llvmpipe (LLVM 20.1.2, 256 bits)
GL_VERSION=4.5 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
```

i386 (new WoW64), exit status 0:

```text
wine opengl test PASS
CONTEXT=core43
GL_VENDOR=Mesa
GL_RENDERER=llvmpipe (LLVM 20.1.2, 256 bits)
GL_VERSION=4.5 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
```

Both runs print `libEGL warning: failed to get driver name for fd -1` and
`egl: failed to create dri2 screen`; Mesa then falls back to llvmpipe. This is
a host software-GL result, not virgl and not a GPU-backed Blender result.

The existing non-GL `wine-gui-x86_64.exe` probe was rerun with the same
overlay and prefix: exit 0 and marker `wine wow64 gui test PASS`, so the
OpenGL-enabled `win32u.so`/`winewayland.so` did not regress XWayland-free
Wayland window creation on the host.

**Negative control.** The same host script, same pinned package and same GL
probe but with no overlay (the original `--without-opengl` modules) exited 2
with `wine opengl test FAILED at choose_pixel_format`; no GL marker was
written. This confirms the old package cannot create an OpenGL pixel format
and that the EGL-enabled Unix modules are what changed the result.

Logs:

- `build/wine-wayland-gl-overlay/host-wayland-gl-smoke.log`
- `build/wine-wayland-gl-overlay/host-wayland-gl-smoke-i386.log`
- `build/wine-wayland-gl-overlay/host-script-smoke.log` (the checked-in
  `scripts/test-wine-wayland-gl-host.sh` run end-to-end for x86-64)
- `build/wine-wayland-gl-overlay/host-gui-regression.log`
- `build/wine-wayland-gl-overlay/host-no-overlay-negative-control.log`
- `build/wine-wayland-gl-overlay/configure.log`
- `build/wine-wayland-gl-overlay/make-gl-modules.log`

Artefacts:

- `build/wine-wayland-gl-overlay/x86_64-unix/win32u.so`
- `build/wine-wayland-gl-overlay/x86_64-unix/winewayland.so`
- `build/wine-wayland-gl-overlay/x86_64-unix/opengl32.so`

## Not established

- No OS boot, no QEMU and no compositor `/os-wayland-0` run.
- No clean full `wayland-gui-gl` package build (only the targeted overlay).
- No virgl renderer; the OS virgl host still reports GL 4.2 by default, below
  Blender's GL 4.3 requirement.
- No Windows Blender archive staged or launched.
- The i386 result is a host result; it does not replace the W6 OS evidence or
  the outstanding W6 explorer/loader-lock analysis.
