# Validation: Linux Blender 5.2.6 headless GPU probe without Wayland provider

- Phase: B3 headless provider bring-up
- Result: **PASS, diagnostic configuration only**
- Architecture: x86_64
- Code baseline: `849326f2` (headless render-provider startup), including the
  earlier Blender bring-up commit `10eeaaae` and pass documentation `249a74cc`.
- Retained serial log: `build/round55-blender-headless-provider-pass.log`
- Retained QEMU stderr: `build/round55-blender-headless-provider-pass.err`

## What changed

The kernel previously started the GPU 2D provider process only inside the
Wayland output path. A headless profile could register the driver manifest but
had no process servicing `/dev/dri/renderD128`, so a GPU client could block in
GET_CAPS.

`kernel/src/main.c` now has a no-Wayland branch that enumerates the registered
`DRIVER_ENDPOINT_PRIVATE_GPU_RENDER` manifest and starts it. The enumeration
uses the new `driver_manager_gpu_render_provider_at()` helper. This branch is
used only when neither a Wayland session nor a Wayland demo module is present;
the existing Wayland provider path is unchanged.

## Command path

Staging used the MesaOnly profile with no Wayland compositor module:

```text
scripts/run-wayland-qemu.ps1 -MesaOnly -VirtioGpu -VirtioGpu3D \
  -SkipGpu3DClient \
  -LinuxSmokeImage build/x86-blender-launcher/blender-launcher.elf \
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime \
  -DataDisk build/blender-data-gpt.img \
  -KernelImage build/isolated-x86_64-kernel/kernel.elf \
  -MemoryMiB 4096 -WaitSeconds 1
```

The WSL QEMU run used the staged `build/mesa-only-esp` boot root, a WSL-local
copy of the Blender data image, `-cpu Westmere`, four TCG vCPUs and the same
host Mesa D3D12 EGL environment as the Wayland pass. The launcher is the
diagnostic build (`BLENDER_FORCE_GL43`, `--debug --debug-gpu`,
`PYTHONUNBUFFERED=1`).

## Required markers observed

```text
driver-manager: started manifest 12 (virtio-gpu-2d-x86_64)
gpu-render: started headless provider manifest=12 slot=2
[user:virtio-gpu-2d-x86_64] virtio-gpu: 3D capset blob selftest = 1
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
BLENDER_GPU_VENDOR Mesa
BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
BLENDER_GPU_DEVICES [<GPUDevice index=0 identifier="OPENGL" name="virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))">]
linux-blender: Blender exit status 0
linux-blender: blender-headless PASS
```

The 2D driver also logged capset 1 (308 bytes) and capset 2 (1384 bytes)
retention and its 3D query/capset-blob self-tests. No Wayland session or
compositor module was staged or started.

## Scope and limitations

- This confirms a headless MesaOnly profile can start the GPU provider and run
  the official Blender 5.2.6 headless GPU probe without requiring a Wayland
  compositor.
- The GPU chain still includes the Ubuntu 24.04 host glibc Mesa 25.2.8 bridge,
  its `virtio_gpu_dri` DRI driver and QEMU's host virglrenderer/D3D12. The OS's
  own Mesa build remains mlibc-linked.
- `MESA_GL_VERSION_OVERRIDE=4.3FC` remains active and `EGL_BAD_MATCH` warnings
  remain. This is not clean GL 4.3 conformance.
- No Blender window, Wayland presentation, Eevee/Workbench viewport render,
  Cycles GPU backend or Windows Blender result is implied.
