# Validation: self-built libdrm 2.4.133 with glibc Mesa/GLVND Blender

- Phase: B3 Linux Blender headless bring-up
- Result: **PASS, diagnostic configuration only**
- Architecture: x86_64
- Code baseline: `fb15ea0e` plus the vendored libdrm source, build script and
  documentation in the following commit.
- Retained serial logs:
  - `build/round59-blender-libdrm-selfbuild-pass.log`
  - `build/round59-libdrm-egl-probe.log`
  - `build/round59-blender-libdrm-selfbuild-pass.err`

## What was built

The host libdrm runtime was replaced by a glibc x86-64 build of the vendored
`third_party/libdrm-2.4.133` source (the same tree used by Mesa's libdrm
subproject).  Meson options:

```text
-Dbuildtype=release -Dstrip=true -Dtests=false \
-Dman-pages=disabled -Dvalgrind=disabled
```

Outputs installed under `/data/blender/lib`:

- `libdrm.so.2`, `libdrm_amdgpu.so.1`, `libdrm_intel.so.1`,
  `libdrm_nouveau.so.2`, `libdrm_radeon.so.1`;
- RUNPATH patched to `$ORIGIN` for the flat runtime;
- `libdrm_intel.so.1` still depends on the host `libpciaccess.so.0`.

The Mesa 26.3.1 vendor and libglvnd 1.7.0 runtime from earlier rounds were
retained.  `scripts/build-libdrm-glibc.sh` builds this runtime;
`scripts/assemble-linux-blender-glibc-runtime.sh` now merges Mesa, libglvnd
and libdrm; `scripts/stage-linux-blender-image-glibc-mesa.sh` overlays it.

## Validation

The EGL/libGL probe passes:

```text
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
with `MESA_GL_VERSION_OVERRIDE=4.3FC`.  SHA-256 checks confirmed the image's
`libdrm.so.2`, `libdrm_amdgpu.so.1` and `libdrm_intel.so.1` matched the local
build; the earlier Mesa and libglvnd hashes were already verified.

## GL 4.2/4.3 boundary

The guest is still GL 4.2 with 13 vertex uniform blocks.  Mesa's
`st_extensions.c` subtracts one constant buffer for ordinary uniforms, while
the host virgl caps path has a VirglBlock helper reservation; the WSL D3D12
host exposes 14 blocks.  A clean GL 4.3 result needs a host/virglrenderer path
with one more block.  The current GL override remains diagnostic.

## Limitations

- The compiler/glibc toolchain, libstdc++, X11/xcb, libpciaccess/udev,
  libexpat, libzstd and other system DSOs remain host Ubuntu 24.04 artifacts.
- `EGL_BAD_MATCH` warnings remain.
- Shared writable file mapping on the root filesystem remains an OS capability
  gap; on the ext4 data image it works.
- No Blender GUI, Wayland window, Eevee/Workbench render, Cycles GPU backend,
  Windows Blender, or Krita/VLC/OBS/Chrome/VS Code result is implied.
