# Krita 6.0.5 OS GUI: A2 software-Qt/SHM display pass; hardware GL blocked

- Date: 2026-12-30
- Package: Krita 6.0.5 (git `b765073`) Linux x86-64 AppImage
- OS stack: Wayland compositor, virtio-gpu-gl-pci, QEMU 8.2, TCG
- OS GUI display: **PASS via A2 workaround** (full Krita UI, SHM window,
  client non-black)
- Hardware-GL GUI/canvas: **BLOCKED** — real GL context creation succeeds, but
  the client dmabuf and the compositor snapshot are both zero
- Headless GPU/Krita PNG export: still **PASS** (see the
  [2026-12-29 headless record](20261229-krita-605-os-gpu.md))

## Record provenance

- Repository HEAD at record preparation:
  `872acaf02e454e266d2604073c953472dd2b4fae`; working tree dirty (the Krita
  launcher/compositor work was uncommitted).  A2/B are ad-hoc QEMU diagnostics,
  not a named validation gate; identify exact binaries by the retained
  `build/round74-*` logs/ESPs.
- Date/time: 2026-12-30 (America/Toronto).  Host: WSL `os-w6-driver-stage`,
  QEMU 8.2, TCG; 4 GiB RAM, 8 vCPUs.  Guest QEMU arguments included
  `-device virtio-gpu-gl-pci`, `-display gtk,gl=on`, `-machine q35`, and the
  shared `/root/blender-data-gpt.img` data image.
- A2 commands: `bash build/round74-krita-raster-config.sh stage` then
  `bash build/round74-krita-esp5-raster-sw-run-qemu.sh`; extended watcher with
  `KRITA_RUN_LABEL=esp5-raster-sw`.  B used
  `bash build/round74-krita-esp5-egl-diag-run-qemu.sh` and the corresponding
  extended watcher.  The A2 QEMU was stopped after the evidence capture.
- A2 logs: `build/round74-krita-esp5-raster-sw-gui-trace.log`,
  `build/round74-krita-esp5-raster-sw-qmp-watch.log`, and the copied evidence
  under `build/round74-krita-esp5-raster-sw-final-evidence/`.  B logs:
  `build/round74-krita-esp5-egl-diag-gui-trace.log` and
  `build/round74-krita-esp5-egl-diag-final-evidence/`.
- The persistence/default changes in this record were prepared without starting
  a QEMU or mounting the data image.

This record is a display workaround, not a GPU/hardware-GL pass.  It does not
claim that Krita's accelerated canvas, input, KRA save path or desktop catalog
integration has passed.

## Configuration matrix

| Run | Krita renderer | Qt Quick/RHI | Krita window buffer | QMP result |
| --- | --- | --- | --- | --- |
| A1 | `OpenGLRenderer=none` | hardware default | dmabuf; `client_nonblack=0/256` | black client area |
| Earlier software-Qt-only variant | `OpenGLRenderer=desktop` | `QSG_RHI_BACKEND=software`, `QT_QUICK_BACKEND=software` | dmabuf; black | black |
| B | `OpenGLRenderer=desktop` | hardware default | dmabuf; raw/client both `0/256` | black |
| **A2** | **`OpenGLRenderer=none`** | **`QSG_RHI_BACKEND=software`, `QT_QUICK_BACKEND=software`** | **SHM; client `252/256`, scene/present `256/256`** | **full Krita UI visible** |

Both halves are required.  Krita's raster renderer alone (A1) still uses the
Qt/EGL dmabuf window path, and software Qt alone still committed black dmabuf;
the combination (`A2`) makes the QWidget window use SHM and shows the complete
Krita UI.

## A2 result

The successful run used the existing software-Qt ESP5 and the A2 staged config:

```text
linux-krita: env QSG_RHI_BACKEND=software
linux-krita: env QT_QUICK_BACKEND=software
...
Wayland diag commit title="Krita" ... commit=2  kind=shm format=0x00000001 width=852 height=739 client_nonblack=256/256 scene_nonblack=256/256 present_nonblack=256/256
Wayland diag commit title="Krita" ... commit=10 kind=shm format=0x00000001 width=852 height=739 client_nonblack=252/256 scene_nonblack=256/256 present_nonblack=256/256
Wayland diag commit title="Krita" ... commit=11 kind=shm format=0x00000001 width=852 height=739 client_nonblack=252/256 scene_nonblack=256/256 present_nonblack=256/256
```

The compositor produced 11 Krita per-surface records: commit 1 `kind=none`, then
commits 2–11 all `kind=shm`; there were no Krita dmabuf commits.  Frame
callbacks and damage requests advanced normally.  The Qt window geometry was
852x739.

![Krita 6.0.5 OS GUI via A2 software-Qt/SHM](20261230-krita-605-a2-software-shm.png)

The QMP screenshot shows the full Krita UI: menu/tool bars, canvas, layers,
Advanced Color Selector and Brush Presets.  QMP evidence and the run logs are
under `build/round74-krita-esp5-raster-sw-final-evidence/`.

## Hardware-GL block (B run, 2026-12-30)

The B run used the real-GL B diagnostic launcher and the real-GL Krita config.
Startup Qt logging was enabled with the correct env syntax (semicolons for
`QT_LOGGING_RULES`; the probe's programmatic `setFilterRules` keeps newlines).

Valid dmabufs were imported:

```text
Wayland dmabuf params raw_format=0x34325241 raw_modifier=0x0000000000000000 width=852 height=739 stride=3408 offset=0 plane_count=1 plane_mask=0x1 flags=0x0
Wayland dmabuf import accepted ... normalized=0x00000000 swap_rb=0 inverted=0 sync=DMA_BUF_IOCTL_SYNC_READ+END map=mmap egl_image=no
```

The raw format is DRM ARGB8888, the modifier is 0, there is one plane, offsets
are zero, and strides are 2560 (640x480) / 3408 (852x739).  In every Krita
dmabuf commit, **`raw_nonblack=0/256` and `client_nonblack=0/256`**; scene and
present were `16/256` (from other surfaces/decorations).  Because the raw
producer bytes and the post-import snapshot are both zero, the compositor's
import/copy is not the cause.

Qt reported a successfully created context:

```text
qt.rhi.general: Created OpenGL context QSurfaceFormat(version 4.2, ..., profile QSurfaceFormat::CoreProfile)
qt.rhi.general: OpenGL VENDOR: Mesa RENDERER: virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)) VERSION: 4.2 (Core Profile) Mesa 26.3.1
```

There were no `EGLConfig`/`EGL_BAD`/QRhi-creation failures in the B log.  The
basic EGL/OpenGL 4.2 context therefore works, while the pixels in the client
dmabuf are empty.  The remaining possibilities are Krita/Qt client rendering
and client/GPU synchronization/export; they are not yet isolated.

![Hardware-GL Krita window remains black](20261230-krita-605-hardware-gl-black.png)

The B QMP image is the black hardware-GL window.  A 2026-12-30 B-llvmpipe
attempt also failed to create any OpenGL context: after Mesa opened
`libEGL_mesa.so.0` and `libgallium-26.3.1.so` directly, it reported
`egl: failed to create dri2 screen` and never attempted to open a
`swrast_dri.so`/`kms_swrast_dri.so` file.  The temporary DRI symlinks were
rolled back; adding those links is not a viable software-GL path for this
Mesa/EGL build.  The DRI backup is at
`build/round74-krita-dri-backup-20261230-064226/`; the guest again contains only
`virtio_gpu_dri.so` (sha256 `7adf1314…`), and probe/VLC hashes are unchanged.

## Persistence and opt-in behavior

The accepted default is now built into the GUI launcher:

- `OpenGLRenderer=none` in both `kritarc` and `kritadisplayrc`;
- `QSG_RHI_BACKEND=software` and `QT_QUICK_BACKEND=software`;
- the launcher auto-applies the config on every GUI launch, preserving all
  other lines and writing a one-time `<file>.os-raster-backup` before its first
  rewrite.  This covers a newly created or restarted data image without a
  manual host mount;
- `scripts/stage-linux-krita-raster-config.sh` is the repeatable host-side
  image-build/restart path and keeps a full host backup with exact metadata.

Hardware GL is an explicit opt-in for follow-up isolation: build the launcher
with `-HardwareGl` (which also skips the automatic software-Qt/config policy) or
set `KRITA_HARDWARE_GL=1` in the launcher environment.  Because the current
shared data image is staged with `OpenGLRenderer=none`, a true
hardware-canvas test must restore the original Krita config first; the host
script provides `restore`.  A1/B hardware-GL results remain BLOCKED and no GPU
pass is claimed.

The A2 host backup is at
`build/round74-krita-raster-config-backup-20261230-065528/`; the shared image
config remains staged and has not been restored.

The persistence change itself was prepared host-only; no QEMU was started for
that preparation.  The follow-up default-launcher run below confirmed the
automatic path in the guest.  The earlier A2 result above was obtained with the
explicit software-Qt ESP5 plus the manually staged config.

### Default-launcher runtime acceptance (follow-up, 2026-12-30)

The committed default GUI launcher was staged into
`build/wayland-file-manager-krita-esp5-a2-default-esp` (label
`esp5-a2-default`), holding the A2 baseline kernel/compositor/welcome/input
constant so only the launcher and Limine config changed.  The run used
`round74-krita-esp5-a2-default-run-qemu.sh` plus the extended QMP watcher.
QEMU was stopped after sufficient evidence.

```text
linux-krita: raster-config ensured
linux-krita: raster-config kritadisplayrc unchanged
linux-krita: raster-config kritarc unchanged
linux-krita: env QSG_RHI_BACKEND=software
linux-krita: env QT_QUICK_BACKEND=software
```

No `raster-config FAIL`, no backup was needed, and no config anomaly was
logged.  The Krita window produced 12 per-surface records: commit 1 `kind=none`,
commits 2–12 **`kind=shm`** (11 SHM, 0 dmabuf), with
`client_nonblack=252/256`, `scene_nonblack=256/256`,
`present_nonblack=256/256`, and advancing frame callbacks.  QMP showed the full
Krita UI; there was no SHM black screen.

![Default GUI launcher runtime acceptance: Krita via A2 software-Qt/SHM](20261230-krita-605-a2-default-launcher.png)

The TCG window appeared about 92 minutes after QEMU start (slower than the
earlier ~50-minute A2 run, with no launcher/config failure).  Full acceptance
logs and QMP frames are under
`build/round74-krita-esp5-a2-default-final-evidence/`; the prepared
ESP/hash/command record is at
`build/round74-krita-esp5-a2-default-acceptance.txt`.  The hardware-GL opt-in
launcher was built and manifest-verified on the host but not run in this
acceptance; the existing B diagnostic ESP remains unchanged.

Host-only verification (no image/QEMU) performed for this record:

```text
gcc -Wall -Wextra -Werror -std=gnu11 \
  tests/test_linux_krita_raster_config.c tests/linux_krita_raster_config.c \
  -o build/round74-krita-raster-config-selftest
build/round74-krita-raster-config-selftest
# -> RASTER_CONFIG_TEST_PASS (rewrite, one-time backup, idempotence,
#    missing-file creation, [General]-key insertion, legacy useOpenGL=false)
```

The host staging tool was also exercised on a temporary fixture with
`apply`/`apply`/`restore`: the second apply did not create another backup, and
restore returned the original three config hashes.  Prepared host launcher
builds (the default GUI build was subsequently exercised by the
default-launcher acceptance above; the hardware-GL build remains host-only):

- default GUI: `build/round74-krita-default-launcher/krita-gui-trace-launcher.elf`
  (SHA-256
  `033EFE0F49680FB6E206EB53E9B742B24FB286EC2346907EFC6D733D49AA08A4`),
  software-Qt/config-ensure default;
- hardware-GL diagnostics:
  `build/round74-krita-hardware-gl-launcher/krita-gui-trace-diag-hardware-launcher.elf`
  (SHA-256
  `F8EE4EF90EA42F617EA5EE7C7BDFD695881176E5AC7484603178D87A0E2601FA`),
  built with `-HardwareGl`.

Host selftest log: `build/round74-krita-raster-config-selftest.log`; the
fixture tool log is `build/round74-krita-raster-config-fixture-test.log`
(the temporary fixture directories were removed after verification).

## Related records

- [Hardware-GL next minimal-isolation design](20261230-krita-605-hardware-gl-next-plan.md)
- [Krita target](../../targets/krita.md)
- Existing B evidence and full logs:
  `build/round74-krita-esp5-egl-diag-final-evidence/`
- A2 evidence and config/driver inspection logs:
  `build/round74-krita-esp5-raster-sw-final-evidence/`
