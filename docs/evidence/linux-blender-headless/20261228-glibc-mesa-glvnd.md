# Validation: OS-source glibc Mesa 26.3.1 GLVND vendor with Blender

- Phase: B3 Linux Blender headless bring-up
- Result: **PASS, diagnostic configuration only**
- Architecture: x86_64
- Code baseline: `849326f2` plus the glibc Mesa build/stage scripts and probe in
  the following commits.
- Retained serial logs:
  - `build/round56-blender-glibc-mesa-glvnd-pass.log`
  - `build/round56-glibc-mesa-glvnd-egl-probe-pass.log`
  - `build/round56-glibc-mesa-egl-probe-pass.log` (direct non-GLVND diagnostic)
  - `build/round56-glibc-mesa-libgl-mismatch.log`
  - `build/round56-blender-glibc-mesa-fail.log`

## What was built

`third_party/mesa-26.3.1` was compiled with the WSL Ubuntu 24.04 gcc 13.3 /
glibc 2.39 toolchain and Meson 1.13.1 as a glibc headless virgl stack:

```text
-Dbuildtype=release -Dstrip=true -Dplatforms=
-Dgallium-drivers=virgl -Dvulkan-drivers=
-Dglx=disabled -Degl=enabled -Dgbm=enabled
-Dllvm=disabled -Dglvnd=enabled
-Dbuild-tests=false -Dtools=
-Dgallium-va=disabled -Dvideo-codecs=
```

The runtime replaces the Ubuntu host Mesa 25.2.8 vendor in the Blender data
image under `/blender/lib`:

- `libEGL_mesa.so.0`, `libgallium-26.3.1.so`, `libgbm.so.1`, `gbm/dri_gbm.so`;
- the RUNPATH of `libEGL_mesa.so.0` is patched to `$ORIGIN` for the flat
  `/data/blender/lib` layout;
- the host GLVND `libEGL.so.1`, `libGL.so.1`, `libGLX.so.0` and
  `libGLdispatch.so.0` remain around the vendor library;
- the EGL vendor JSON points at `/data/blender/lib/libEGL_mesa.so.0`.

The build recipe is `scripts/build-mesa-glibc.sh`; the image overlay recipe is
`scripts/stage-linux-blender-image-glibc-mesa.sh`.

## GLVND finding

A direct (non-GLVND) `libEGL.so.1` build produced a valid EGL 4.3 core context
and `GLIBC_GL_RENDERER virgl ...`, but the host GLVND `libGL` returned null for
`glGetString`:

```text
GLIBC_GL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_GL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_LIBGL_RENDERER (null)
GLIBC_LIBGL_VERSION (null)
```

Blender then terminated with
`std::logic_error: basic_string: construction from null`.  Rebuilding Mesa with
`-Dglvnd=enabled` and using the host GLVND `libEGL.so.1` fixed both GL paths.

## Required markers observed

GLVND EGL/libGL probe:

```text
GLIBC_EGL_VERSION 1.5
GLIBC_EGL_VENDOR Mesa Project
GLIBC_EGL_CONTEXT 4.3-core
GLIBC_GL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_GL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_LIBGL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_LIBGL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_EGL_PROBE PASS
```

Full Blender 5.2.6 headless probe:

```text
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
BLENDER_GPU_VENDOR Mesa
BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 26.3.1
BLENDER_GPU_DEVICES [<GPUDevice index=0 identifier="OPENGL" name="virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))">]
linux-blender: Blender exit status 0
linux-blender: blender-headless PASS
```

The Blender run used the headless MesaOnly profile (no Wayland compositor),
the headless render-provider startup
(`gpu-render: started headless provider manifest=12 slot=2`), `-cpu Westmere`,
and the diagnostic launcher with `MESA_GL_VERSION_OVERRIDE=4.3FC` and
`--debug --debug-gpu`.

## Limitations

- The compiler/glibc toolchain, GLVND runtime, libstdc++, X11, libdrm, libexpat
  and libzstd are host Ubuntu 24.04 artifacts; this is OS-source Mesa, not a
  self-hosted glibc Mesa/GLVND build.
- The GL 4.3 override is still required; default guest virgl is GL 4.2 with 13
  vertex uniform blocks.
- `EGL_BAD_MATCH` warnings remain.
- The standalone EGL probe saw a failed file-backed `MAP_SHARED|MAP_FIXED`
  mapping (`fd=6`, 513 pages, `EINVAL`); the final Blender log did not show it.
  Follow-up (round 57) traced this to Mesa's shader cache being placed on the
  root filesystem when the probe had no HOME/XDG cache directory.  With
  `HOME=/data/users/blender` and `XDG_CACHE_HOME=/data/users/blender/cache` on
  the ext4 data image the mapping succeeds and the probe passes without the
  message (`build/round57-glibc-mesa-probe-ext4-cache.log`).  Shared writable
  file mapping on the root filesystem remains an OS capability gap.
- No Blender GUI, Wayland window, Eevee/Workbench render, Cycles GPU backend or
  Windows Blender result is implied.
