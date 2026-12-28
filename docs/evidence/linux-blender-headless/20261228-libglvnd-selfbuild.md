# Validation: self-built libglvnd 1.7.0 with glibc Mesa 26.3.1 Blender

- Phase: B3 Linux Blender headless bring-up
- Result: **PASS, diagnostic configuration only**
- Architecture: x86_64
- Code baseline: `ad29bb02` plus the vendored libglvnd source, build scripts
  and documentation in the following commit.
- Retained serial logs:
  - `build/round58-blender-libglvnd-selfbuild-pass.log`
  - `build/round58-libglvnd-egl-probe.log`
  - `build/round58-blender-libglvnd-selfbuild-pass.err`

## What was built

The host GLVND runtime was replaced by a glibc x86-64 build of the vendored
upstream libglvnd 1.7.0 source (`third_party/libglvnd-1.7.0`, upstream tarball
SHA-256 `073e7292788d4d3eeb45ea6c7bdcce9bfdb3b3eef8d7dbd47f2f30dce046ef98`).
The Meson configuration was:

```text
-Dbuildtype=release -Dstrip=true -Dx11=enabled -Dglx=enabled -Degl=true
```

Outputs installed under `/data/blender/lib`:

- `libEGL.so.1`, `libGL.so.1`, `libGLX.so.0`, `libGLdispatch.so.0`;
- `libOpenGL.so.0`, `libGLESv1_CM.so.1`, `libGLESv2.so.2`;
- all selected libraries are patched to RUNPATH `$ORIGIN` for the flat runtime.

The Mesa 26.3.1 vendor (`libEGL_mesa.so.0`, `libgallium-26.3.1.so`,
`libgbm.so.1`, `gbm/dri_gbm.so`) was built in the previous round and retained.
`scripts/build-libglvnd-glibc.sh` builds the GLVND runtime;
`scripts/assemble-linux-blender-glibc-runtime.sh` merges it with the Mesa
runtime; `scripts/stage-linux-blender-image-glibc-mesa.sh` overlays the combined
runtime into the Blender data image.

## Validation

The lightweight EGL/libGL probe passes both paths:

```text
GLIBC_EGL_CONTEXT 4.3-core
GLIBC_GL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_GL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_LIBGL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_LIBGL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_EGL_PROBE PASS
```

The full official Blender 5.2.6 headless probe passes:

```text
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
BLENDER_GPU_VENDOR Mesa
BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 26.3.1
BLENDER_GPU_DEVICES [<GPUDevice index=0 identifier="OPENGL" name="virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))">]
linux-blender: Blender exit status 0
linux-blender: blender-headless PASS
```

The run used the headless MesaOnly profile (no Wayland compositor), the
headless render-provider startup, `-cpu Westmere`, and the diagnostic launcher
with `MESA_GL_VERSION_OVERRIDE=4.3FC`.  SHA-256 checks of the image's
`libEGL`, `libGL`, `libGLX`, `libGLdispatch`, `libEGL_mesa`, `libgallium` and
`libgbm` files matched the locally built runtime, proving the validated run no
longer loads the host Mesa or host GLVND libraries.

## Limitations

- The compiler/glibc toolchain, libstdc++, X11/xcb, libdrm, libexpat and
  libzstd are still host Ubuntu 24.04 artifacts.  This is OS-source Mesa and
  libglvnd, not a self-hosted OS build.
- The GL 4.3 override is still required; default guest virgl is GL 4.2 with 13
  vertex uniform blocks.
- `EGL_BAD_MATCH` warnings remain.
- Shared writable file mapping on the root filesystem remains an OS capability
  gap; on the ext4 data image (the shader-cache location used by both probe and
  Blender) the mapping succeeds.
- No Blender GUI, Wayland window, Eevee/Workbench render, Cycles GPU backend or
  Windows Blender result is implied.
