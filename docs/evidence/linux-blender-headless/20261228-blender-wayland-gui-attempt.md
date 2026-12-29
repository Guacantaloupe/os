# Validation: Blender 5.2.6 Wayland GUI bring-up (partial)

> Superseded by [20261228-blender-wayland-gui-pass.md](20261228-blender-wayland-gui-pass.md):
> PRIME export, the self-built DRI driver, expanded GPU resource/capability
> limits and the persistent-server ping timeout now produce a GUI probe PASS.

- Phase: B3 Wayland GUI bring-up
- Result: **PARTIAL** — Wayland connection, xdg_toplevel window creation and GPU
  platform selection pass; UI rendering and the GUI probe do not complete.
- Architecture: x86_64
- Code baseline: `01799ded` plus the Wayland/Mesa/libglvnd/libdrm and GUI
  launcher infrastructure committed with this record.
- Retained logs:
  - `build/round60-blender-wayland-gui-attempt.log`
  - `build/round60-blender-wayland-gui-attempt.err`

## Achieved

With the Wayland-only profile (persistent compositor + Linux smoke launcher)
and the glibc Mesa 26.3.1 Wayland platform:

```text
Wayland compositor service ready at /os-wayland-0 width=1280 height=800
linux-blender: env WAYLAND_DISPLAY=/os-wayland-0
linux-blender: env EGL_PLATFORM=wayland
...
-> xdg_toplevel#31.set_app_id("blender")
-> xdg_toplevel#31.set_title("(Unsaved) - Blender 5.2.6 LTS")
-> xdg_toplevel#31.configure_bounds(1280, 752)
gpu.platform | Using GPU "Mesa virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)) 4.3 (Core Profile) Mesa 26.3.1"
BLENDER_GUI_PROBE start
```

The client connected over `/os-wayland-0`, negotiated xdg_wm_base,
xdg-decoration, linux-dmabuf and related globals, and created an xdg_toplevel
window with Blender's app id and title.  Blender's Wayland GHOST path selected
the OS-source glibc Mesa virgl GPU.

An earlier GUI attempt crashed before window creation with
`xkbcommon: ERROR: failed to add default include path /usr/share/X11/xkb`;
adding host XKB data under `/data/blender/share/xkb` and setting
`XKB_CONFIG_ROOT` removed that error.  A subsequent startup reported
`Python file "/data/tests/blender_gui_probe.py" could not be opened` because
the GUI probe had been placed at image `/blender/tests` instead of `/tests`;
after correcting the path, the probe executed and printed its start marker.
The remaining UI render failure is separate from both of those setup errors.

## Not achieved

The UI render phase fails repeatedly:

```text
EGL Error (0x3009): EGL_BAD_MATCH: Arguments are inconsistent ...
gpu.debug | ERROR GL_OUT_OF_MEMORY in glBufferData
gpu.debug | ERROR GL_INVALID_VALUE in glBufferSubData(... > buffer size 0)
gpu.debug | ERROR GL_OUT_OF_MEMORY in glTexStorage3D
```

The GUI probe did not print its window/GPU report or `PASS`; Blender did not
produce a clean frame buffer/attach for the main surface.  The host WSL
environment also lost `/dev/dri` during this round and QEMU's host GtkGLArea
reported `lacks DMABUF support` / `eglMakeCurrent failed`, so host GPU/display
state may be contributing to the resource failures.  The guest still reported
the D3D12 virgl renderer.

This is therefore **not a working Blender GUI result** and not a substitute for
a clean GPU UI frame.

## Runtime pieces added

- `third_party/wayland-protocols-1.49` (new vendored dependency).
- Wayland 1.26.0 built as a glibc runtime (`libwayland-client`,
  `libwayland-egl`, `libwayland-cursor`); build recipe
  `scripts/build-wayland-glibc.sh`.
- glibc Mesa 26.3.1 rebuilt with `-Dplatforms=wayland`, adding EGL Wayland
  while retaining surfaceless/drm; recipe `scripts/build-mesa-glibc.sh`.
- GUI launcher mode `-WaylandGui` in
  `scripts/build-linux-blender-launcher.ps1` (sets Wayland env, waits for
  `/os-wayland-0`, runs Blender without `--background`).
- `tests/blender_gui_probe.py`, staged at `/data/tests/blender_gui_probe.py`
  (image `/tests`), and XKB data under `/data/blender/share/xkb`.
- `scripts/stage-linux-blender.py` now accepts `--gui-probe` and requires the
  Mesa DRI driver (`lib/dri/virtio_gpu_dri.so`) from the runtime.
- `scripts/assemble-linux-blender-glibc-runtime.sh` now merges the Wayland
  runtime and requires Mesa, libglvnd, libdrm and Wayland inputs.

## Limitations

- Host compiler/glibc toolchain, libstdc++, X11/xcb, libpciaccess/udev,
  libexpat, libzstd and libxkbcommon remain host artifacts.
- GL 4.3 override is still required; the EGL surface/context and GL resource
  failures above remain unresolved.
- No verified Blender GUI frame, Eevee/Workbench render, Krita/VLC/OBS/Chrome/
  VS Code or Windows Blender result is implied.
