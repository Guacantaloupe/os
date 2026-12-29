# Validation: Blender 5.2.6 Wayland GUI probe passes

- Phase: B3 Wayland GUI
- Result: **PASS** for the Blender Wayland window/GPU probe.
- Architecture: x86_64
- Code baseline: `ef9f59db` plus the PRIME/context-lifetime/ping-timeout and
  resource-limit infrastructure committed with this record.  The GUI pass was
  captured before the native capability-table expansion was labelled kernel ABI
  1.60; the final ABI 1.60 build passed the PRIME/driver smoke
  (`build/round61-final-abi60-prime-smoke.log`).
- Retained log: `build/round61-blender-wayland-gui-pass.log`
  (`build/qemu-wsl-blender-gui.log` at capture).

## Configuration

- Wayland-only profile with the OS Wayland compositor and a Linux smoke
  launcher for the official Blender 5.2.6 archive.
- glibc Mesa 26.3.1 Wayland+surfaceless runtime with the self-built Mesa 26
  `lib/dri/virtio_gpu_dri.so` megadriver, libglvnd 1.7.0, libdrm 2.4.133 and
  Wayland 1.26.0.
- `/dev/dri/renderD128` exposes PRIME `HANDLE_TO_FD` to Linux Mesa; the
  compositor imports the exported linear DMA-BUF through `zwp_linux_dmabuf_v1`.
- GPU resource table 1024, native capability table 2048, per-node MemoryObject
  quota 256 MiB, system MemoryObject budget 512 MiB.
- Persistent compositor ping timeout raised to 30 minutes; demo ping-timeout
  self-tests remain at 60 seconds.

## Observed markers

```text
Wayland linux-dmabuf surface composed
gpu.platform | Using GPU "Mesa virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)) 4.3 (Core Profile) Mesa 26.3.1"
BLENDER_GUI_BACKGROUND False
BLENDER_GUI_WINDOWS 1
BLENDER_GUI_WINDOW_SIZE 1280 720
BLENDER_GUI_WORKSPACE Layout
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
BLENDER_GPU_VENDOR Mesa
BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 26.3.1
BLENDER_GPU_DEVICES [<GPUDevice index=0 identifier="OPENGL" name="virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))">]
BLENDER_GUI_PROBE PASS
Blender quit
linux-blender: Blender exit status 0
```

The compositor log line proves the Blender dmabuf surface was imported and
composed.  No `EGL_BAD_ALLOC`, `GL_OUT_OF_MEMORY` or
`GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT` appears in the passing run.  The saved
log ends at the launcher's exit-status line; the additional launcher
`blender-gui PASS` marker was not captured before the capture boundary, but
the Blender probe PASS and process exit status 0 are present.

## Bugs fixed on the way

1. **PRIME export missing.** The VirtGPU render node had no
   `DRM_IOCTL_PRIME_HANDLE_TO_FD`; Mesa's Wayland EGL window path therefore
   failed with `EGL_BAD_ALLOC`.  The node now creates a MemoryObject-backed
   dmabuf file, installs it into the Linux fd table, and supports the
   corresponding mmap/shared-page path.
2. **Wrong DRI driver in the image.** `/data/blender/lib/dri/virtio_gpu_dri.so`
   was still the old host Mesa driver.  The glibc Mesa build now installs its
   own `libgallium-26.3.1.so` as that megadriver; runtime merge and image
   staging require it.
3. **GPU resource exhaustion.** Blender's UI exceeded the previous 64-resource
   provider table and 128-entry capability table (diagnostic:
   `virtio-gpu: 3D resource table full = 256` after the first increase).
   The passing run uses 1024 resources and 2048 capability slots.
4. **Ping timeout disconnected Blender.** The persistent compositor's 60-second
   unresponsive-client timeout fired during Blender's long TCG UI startup.
   Persistent-server ping timeout is now 30 minutes; demo self-tests keep
   60 seconds.
5. **Wayland/XKB setup.** XKB data and `XKB_CONFIG_ROOT` avoid the earlier
   xkbcommon path error; the GUI probe is staged in the image's `/tests`
   (Linux `/data/tests`).

## Remaining limits

- Blender still requires `MESA_GL_VERSION_OVERRIDE=4.3FC`; the guest
  virgl host capability remains GL 4.2 (13 vertex uniform blocks).
- Provider resources are retired rather than reclaimed to avoid QEMU's
  `RESOURCE_UNREF` stall with a live backing.  The 1024-resource table is a
  raised bound, not complete lifetime reclamation.
- The host/compiler glibc, libstdc++, X11/xcb, libpciaccess/udev, libexpat,
  libzstd and libxkbcommon remain host artifacts.
- The ping-timeout relaxation applies to the persistent server; a hung
  persistent client is not detected within 30 minutes.
- This is a GUI window/GPU probe PASS, not a viewport render, input test,
  Cycles GPU render, clean GL 4.3 result or Windows Blender result.  Krita,
  VLC, OBS, Chrome, VS Code, Fluent 2 and the full OS remain incomplete.
