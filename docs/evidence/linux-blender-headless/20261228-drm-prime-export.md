# Validation: render-node PRIME export and dmabuf mapping

- Result: **PASS**
- Architecture: x86_64
- Code baseline: kernel ABI 1.60 / `ef9f59db` plus this round's PRIME work.
- Retained logs: `build/round61-drm-prime-smoke.log` (initial PRIME pass) and
  `build/round61-final-abi60-prime-smoke.log` (final ABI 1.60 recheck)

The Linux DRM VirtGPU smoke now creates a 4 KiB GPU resource and calls
`DRM_IOCTL_PRIME_HANDLE_TO_FD` (with `DRM_RDWR | DRM_CLOEXEC`).  The render node
creates a MemoryObject-backed dmabuf VFS file and installs it in the Linux
client fd table.  The smoke checks that:

- `fstat` reports the 4096-byte dmabuf;
- `mmap` of the dmabuf shares pages with the resource mmap: a value written
  through the resource mapping is read through the dmabuf, and a value written
  through the dmabuf is read through the resource mapping;
- the exported fd installs and closes cleanly.

Observed markers:

```text
DRM virtgpu smoke: resource mmap PASS
DRM virtgpu smoke: PRIME export PASS
DRM virtgpu smoke: transfer PASS
DRM virtgpu smoke: execbuffer PASS
DRM virtgpu smoke: wait PASS
DRM virtgpu smoke: PASS
```

The Linux client then runs through the full smoke.  Blender's Wayland EGL
window path uses this PRIME export to present a linear dmabuf through
`zwp_linux_dmabuf_v1`; see
[the Blender GUI PASS record](20261228-blender-wayland-gui-pass.md).

Limitations: this validates one MemoryObject-backed export and shared CPU
mapping, not PRIME import (`FD_TO_HANDLE`), tiled/compressed modifiers, or GPU
reclamation.  Resources remain retired rather than unrefed, and the provider
table is a raised bound.
