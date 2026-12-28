# B3: Linux Blender 5.2.6 dependency closure

Status: **official archive pinned and host-verified; not runnable on this OS
yet.** This report is a prerequisite for staging Blender into the OS, not an
OS acceptance result.

## Pinned archive

- Release: **Blender 5.2.6 LTS** (`blender-v5.2-release`)
- Build hash: `7ff2de0bb2c1`, built 2026-12-15 01:35:40 UTC
- File: `blender-5.2.6-linux-x64.tar.xz`
- Size: 384,196,244 bytes
- SHA-256:
  `cb46b4a3f2cb033e4a1813d024ca5b184bd8738194e5aca8e6d313cd8a4cde4e`
- Source: https://ftp.blender.org/release/Blender5.2/
- Extracted tree: 1.2 GiB. The executable is 174 MB with
  `RUNPATH=$ORIGIN/lib`.

## Host baseline

The archive was extracted and verified on WSL2 Ubuntu 24.04 (glibc 2.39),
using the host D3D12 OpenGL 4.6 environment. This establishes that the official
package is intact and that its GPU path works on a supported host; it is not a
guest result.

```text
$ blender --version
Blender 5.2.6 LTS
	build date: 2026-12-15
	build time: 01:35:40
	build hash: 7ff2de0bb2c1
	build branch: blender-v5.2-release
	build platform: Linux
```

Headless GPU probe:

```text
$ GALLIUM_DRIVER=d3d12 blender --background --factory-startup \
    --gpu-backend opengl --python blender_gpu_probe.py
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)
BLENDER_GPU_VENDOR Microsoft Corporation
BLENDER_GPU_VERSION 4.6 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
BLENDER_GPU_DEVICES [<GPUDevice index=0 identifier="OPENGL" name="D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)">]
```

The host initially lacked `libSM.so.6` and `libICE.so.6` (installed from
`libsm6`/`libice6` for the baseline). The archive itself bundles most of its
large libraries.

Evidence:

- `build/blender-5.2.6-linux-x64.tar.xz` (hash command matched the published
  SHA-256)
- `build/blender-5.2.6-linux-x64/`
- `build/blender-5.2.6-linux-x64.ldd.txt`
- `build/blender-host-version.log`
- `build/blender-host-gpu-probe.log`
- `build/blender_gpu_probe.py`

## Closure

- Total extracted size: **1.2 GiB**.
- Bundled `lib/`: **444 MiB**, 53 regular `*.so*` files and 79 symlinks.
- Bundled `5.2/`: **588 MiB**, 5,177 files (Python, datafiles, UI assets).
- `ldd` resolves almost all technical libraries inside `lib/`.

System DSOs resolved outside the archive:

```text
ld-linux-x86-64.so.2
libbsd.so.0
libc.so.6
libdl.so.2
libgcc_s.so.1
libGL.so.1
libGLdispatch.so.0
libGLX.so.0
libICE.so.6
libm.so.6
libmd.so.0
libpthread.so.0
librt.so.1
libSM.so.6
libstdc++.so.6
libutil.so.1
libuuid.so.1
libX11.so.6
libXau.so.6
libxcb.so.1
libXdmcp.so.6
libXext.so.6
libXfixes.so.3
libXi.so.6
libxkbcommon.so.0
libXrender.so.1
```

The executable's `DT_NEEDED` list also includes the bundled `libvulkan.so.1`;
Blender 5.2 has a Vulkan backend alternative. No `libEGL.so.1` or
`libwayland-client.so.0` is in the direct `DT_NEEDED` list, so the OpenGL
window-system/EGL and Wayland selections are runtime-loaded paths and need
separate verification on the OS. The host probe used OpenGL, not Vulkan.

## Gaps before the OS can run Blender

1. **Flat `/lib` cannot represent this archive.** Blender needs
   `$ORIGIN/lib` plus the `5.2/` Python/data tree; 5,177 files cannot be mapped
   into the current flat boot-module namespace. A real filesystem image (for
   example a ~1.5 GiB ext2 `/data` disk) or directory/symlink support is
   required.
2. **glibc runtime closure is incomplete for Blender.** The OS currently
   stages loader/libc/libm/libdl/libpthread/librt/libresolv/libgcc_s. Blender
   additionally needs `libstdc++.so.6`, `libutil`, `libbsd`, `libmd`,
   `libuuid`, the X11/xcb/xkbcommon set, and the libGL/GLX DSOs above.
3. **No `libGL.so.1` in the current Mesa build.** `scripts/build-mesa.ps1`
   uses `-Dglx=disabled`, so EGL/GLES/gallium exist but GLX and `libGL` do not.
   Blender's executable has a direct `libGL.so.1` dependency even when the
   headless path ultimately uses EGL. A GLX-enabled Mesa build, or an
   EGL-backed `libGL` compatibility artifact, is needed.
4. **No OS launcher for Blender.** The current boot path explicitly launches
   the Mesa EGL demo and Wine probes. App Manager's Linux ABI launch scope is
   read-only `/lib`; a Blender launcher must run from the data image with
   access to its own `$ORIGIN/lib` and datafiles.
5. **GUI presentation is unverified.** X11/Xwayland is absent; the custom
   Wayland compositor and Mesa Wayland/EGL/GBM path are still incomplete.
   The first B3 target is therefore the background/headless GPU probe.

## Next steps

1. Build the Blender data image from the pinned archive (the Wine staging
   scripts already use ext2 data disks; adapt that materializer).
2. Add the missing glibc/C++/X11/libGL closure and a static Linux launcher for
   the Blender executable.
3. Run the headless GPU probe in QEMU and require a `virgl` renderer, not
   llvmpipe/softpipe. Use a host GL stack that exposes at least 14 vertex
   uniform blocks, or the tested GL version override for bring-up.
4. After the headless gate, add Blender Wayland window creation and an
   Eevee/Workbench render.

The official archive is pinned and host-verified only; no Blender process has
yet run inside the OS.
