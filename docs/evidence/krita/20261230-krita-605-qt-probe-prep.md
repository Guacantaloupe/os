# Krita 6.0.5 hardware-GL isolation: host-prepared minimal Qt probe (2026-12-30)

- Status: **host build + StageOnly + host-side API validation only.  No QEMU
  was started for this harness and there is no guest result or GPU claim.**
- Follows the [hardware-GL next plan](20261230-krita-605-hardware-gl-next-plan.md).
- A2 default software launcher/ESP remains unchanged.  The shared data image
  was not mounted or modified; its Krita config remains staged to
  `OpenGLRenderer=none`.
- The existing B diagnostic ESP and the committed `-HardwareGl` launcher are
  unchanged.

## Minimal Qt probe

A PyQt6 probe runs through the staged Krita 6.0.5 runtime's `kritarunner`
(Qt 6.11.3, PyQt6, same guest EGL/Wayland/virgl stack).  There is no standalone
Python interpreter in the Krita tree, and the host has no Qt 6.11 headers, so the
probe deliberately uses the embedded runtime rather than a host-linked client.
It creates three sequential top-level windows, each held 60 seconds, with
unique titles so the enhanced compositor can attribute raw dmabuf diagnostics:

| Mode | Window title | What it exercises |
| --- | --- | --- |
| `widget` | `KRITA_QT_TEST_WIDGET` | Plain QWidget/raster backingstore |
| `quick` | `KRITA_QT_TEST_QUICK` | QQuickView / Qt Quick / QRhi |
| `glwidget` | `KRITA_QT_TEST_GLWIDGET` | QOpenGLWidget (shows its GL content in that window) |

The independent launcher embeds
[`tests/krita_qt_surface_probe.py`](../../../tests/krita_qt_surface_probe.py),
writes it to `/tmp/krita_qt_probe/`, and starts:

```text
kritarunner -s krita_qt_surface_probe -f __main__ -- --mode all --hold-ms 60000
```

It does **not** read/write Krita's renderer config or call the A2 config
ensure.  Hardware Qt is a separate opt-in:

```text
QSG_RHI_BACKEND=opengl
QT_QUICK_BACKEND unset
QT_OPENGL=desktop
QML_IMPORT_PATH=/data/krita/usr/qml
QML2_IMPORT_PATH=/data/krita/usr/qml
QT_LOGGING_RULES=qt.rhi.*=true;qt.qpa.wayland=true
```

Other runtime environment: `/data/krita/usr/lib` plus `/data/blender/lib` in
`LD_LIBRARY_PATH`; `MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu`;
`EGL_PLATFORM=wayland`; `QPA=wayland`; the same `/data/blender/egl_vendor.json`
and launch/env workarounds as the Krita launcher.  The probe's Python path
contains only `/tmp/krita_qt_probe`, so the Krita sitecustomize GUI probe is not
loaded for these windows.

The probe prints `KRITA_QT_PROBE_*` markers, including requested versus actual
`QOpenGLWidget` formats and Qt-side client grabs.  Those grabs are offscreen
snapshots, not screen acceptance; the compositor raw/dmabuf records and QMP
frames remain authoritative.  The probe does not yet call
`glFinish`/`glReadPixels` explicitly.

Host-side validation of the script (WSLg Wayland, Krita runtime host Mesa with
`LIBGL_ALWAYS_SOFTWARE=1`, `QSG_RHI_BACKEND=opengl`) passed all three window
modes with client grabs `256/256`; `glwidget` reported a requested
`3.3/CompatibilityProfile` and an actual `4.5/CoreProfile`.  This is only a
host code/API check, not the guest virgl/D3D12 result.  Log:
[`build/round74-krita-qt-probe-host-validation.log`](../../../build/round74-krita-qt-probe-host-validation.log).

### Artifacts and hashes

```text
probe source: tests/krita_qt_surface_probe.py
  SHA-256 C6E69B919726A8047841CA0EE592E369C79FDEB236DAEC94EA42DB2D0F15A3F7
launcher: build/round74-krita-qt-probe-launcher/krita-qt-probe-launcher.elf
  SHA-256 18381415046631CC8A75224B878C13953279B413197090DC63C94C043D2D29FA
  static x86-64 ET_EXEC; embedded probe length 7678 bytes
ESP: build/wayland-file-manager-krita-esp5-qt-probe-esp
  Stage label: krita-esp5-qt-probe
  root files 70 / recursive 71
  root digest (sorted root files): C8B5B7E9A23551A1A2E9CB9653028D9A5CEEF803B35658E34BB761019D12A916
  full tree digest: B9911C9B26E0D7A946B01892835608D73578074BF57EFD6016DD8DADE850F9D8
  kernel.elf: E3AC32DC5587D27A6FC19B8FC7B4A7F47F5926A6C86C18D28D5D1DBFE0CD00A7
  linux-smoke.elf: 18381415046631CC8A75224B878C13953279B413197090DC63C94C043D2D29FA
  enhanced compositor (both alias names):
    7AB357BC4C6B6EFC5717D4A22619BDCCE581B0F6910CFBF2A6AF00AB53B60689
  welcome.elf: 2CE0BD3F6BAF9A72B78B237EEF43E0CD43CF7EC49973101C8A4905D8BA275122
  input-method.elf: FD6984B911B39384A6ED3B3978290BDAD876CECCB61BAC9302ED17D8615F1A82
  limine.conf SHA-256: 5DB42F80EDE629A855DBC6752C715BF29A61257E99975156BB80B21DE3E57DC0
  Limine kernel digest: 6416578a8cbc68c901581fbab221d2b7e5b4e53e313322cd024c06213b9b14d4d886a02edf2746920a3d58d1d3bf5ac799790f1ef59622f4b650dc7d8b50ffc5
  Limine launcher digest: fd7863e8e0e38e02d4fb75f646d4fb17e2336257723665ebb47676edfeac1133548452d51cda196f22fc8e0ef23564e2d76886962e0230ff59299d4715d031ff
```

Relative to the A2 software ESP, only `linux-smoke.elf`, both enhanced
compositor alias files, and `limine.conf` changed.  The enhanced compositor is
needed for the raw-dmabuf fields.  StageOnly inputs: base
`build/wayland-only-vlc-esp`; kernel/compositor/welcome/input as listed above;
`-StageLabel krita-esp5-qt-probe`; the StageOnly data-image placeholder was
unchanged (`080ACF35A507AC9849CFCBA47DC2AD83E01B75663A516279C8B9D243B719643E`).
See [`build/round74-krita-qt-probe-acceptance.txt`](../../../build/round74-krita-qt-probe-acceptance.txt)
and [`build/round74-krita-esp5-qt-probe-stageonly.log`](../../../build/round74-krita-esp5-qt-probe-stageonly.log).

## Run commands (not executed)

```text
# QEMU, from the repository root
bash build/round74-krita-qt-probe-run-qemu.sh

# marker-aware QMP watcher in parallel
KRITA_RUN_LABEL=esp5-qt-probe \
KRITA_MAX_TOTAL_SECONDS=7200 KRITA_MAX_WINDOW_SECONDS=1500 \
bash build/round74-krita-qt-probe-qmp-watch.sh
```

- QMP socket: `/tmp/os-krita-qmp-esp5-qt-probe.sock`
- Serial: `build/round74-krita-esp5-qt-probe-gui-trace.log`
- Watcher log/markers: `build/round74-krita-esp5-qt-probe-qmp-watch.log`,
  `build/round74-krita-esp5-qt-probe-gui-markers.log`
- The QEMU args are the standard Krita runner profile (q35, TCG, 4 GiB,
  8 vCPU, virtio-gpu-gl-pci, `-display gtk,gl=on`); no additional QEMU
  argument is required.  The embedded probe uses only `/tmp`, not the data
  image config.
- Stop QEMU after the probe/watcher evidence; the probe prints
  `KRITA_QT_PROBE_DONE` and the watcher exits after it.

Expected probe markers:

```text
linux-krita-qt-probe: env QSG_RHI_BACKEND=opengl
KRITA_QT_PROBE_APP QApplication wayland
KRITA_QT_PROBE_OPT QSG_RHI_BACKEND=opengl QT_QUICK_BACKEND= QT_OPENGL=desktop
KRITA_QT_PROBE_MODE_START widget title=KRITA_QT_TEST_WIDGET
KRITA_QT_PROBE_MODE_START quick title=KRITA_QT_TEST_QUICK
KRITA_QT_PROBE_MODE_START glwidget title=KRITA_QT_TEST_GLWIDGET
KRITA_QT_PROBE_GL_INIT requested=3.3/CompatibilityProfile actual=<...>
KRITA_QT_PROBE_GL_PAINT
KRITA_QT_PROBE_GRAB <mode> nonblack=<n>/256
KRITA_QT_PROBE_DONE
```

The enhanced compositor should emit `Wayland diag commit` records with those
three titles and raw-format fields.  QMP should show the red WIDGET window, the
green QUICK window and the blue GLWIDGET window in sequence.  Interpret raw
zero versus nonblack per title; all windows run in one `kritarunner` process,
so this is a first Qt-path split, not a full separate-process isolation.

## Krita hardware-GL opt-in (OpenGLRenderer=desktop)

Separate ESP for the Krita canvas/client-content side, not used by the minimal
Qt probe:

```text
ESP: build/wayland-file-manager-krita-esp5-a2-hardware-gl-esp
Stage label: krita-esp5-a2-hardware-gl
launcher: build/round74-krita-a2-hardware-launcher/krita-gui-trace-diag-hardware-launcher.elf
  SHA-256 F8EE4EF90EA42F617EA5EE7C7BDFD695881176E5AC7484603178D87A0E2601FA
  manifest: Hardware GL variant True; launcher raster-config ensure skipped
root digest: EF2637042757877582171686C4C4ED46A143218FEEC56F1CBB6B39BEE77D0C26
full digest: 8C82F327EBEB5E397DEE6ED1CF8EC532808019CC7635B75DCA86B9F462C34F27
limine.conf SHA-256: FC9BE3292F2F037015B9B4BCE2FA3E8B6F9EBABFB976519748FF141A9B628614
Limine launcher digest: 22e43978d7abb5867f8fef859be9e1956fc3558f3a67952d0fe51424ab56edaf04290aa31649ef29001c15ee3ae58103325b1be6537445748ff80f7a86e420c8
```

It keeps the A2 kernel/welcome/input method and uses the enhanced compositor.
The shared image currently has `OpenGLRenderer=none`; this ESP must only be
used after restoring the original config, while no QEMU owns the image:

```text
scripts/stage-linux-krita-raster-config.sh restore \
  build/round74-krita-raster-config-backup-20261230-065528
```

That restore was validated on a temporary fixture, not the real image; all
three restored files matched the A2 backup SHA-256 values.  Its log is
[`build/round74-krita-hardware-restore-fixture-test.log`](../../../build/round74-krita-hardware-restore-fixture-test.log).
If the hardware run is not performed, leave the image alone.  After the test,
return to A2 with `scripts/stage-linux-krita-raster-config.sh apply` (or let
the A2 default launcher auto-ensure the config on the next GUI launch).

```text
# Only after the config restore and only when QEMU is free:
bash build/round74-krita-a2-hardware-gl-run-qemu.sh

KRITA_RUN_LABEL=esp5-a2-hardware-gl \
KRITA_MAX_TOTAL_SECONDS=7200 KRITA_MAX_WINDOW_SECONDS=1500 \
bash build/round74-krita-long4-qmp-watch.sh
```

- QMP socket: `/tmp/os-krita-qmp-esp5-a2-hardware-gl.sock`
- Serial: `build/round74-krita-esp5-a2-hardware-gl-gui-trace.log`
- Use the existing Krita GUI watcher markers (`KRITA_GUI_*`) and enhanced
  compositor raw fields.  This run is the separate Krita client/canvas test,
  not the minimal Qt probe.

## Rollback

- Minimal Qt probe: no Krita config or data-image change; `/tmp` files are
  guest-ephemeral.  Stop QEMU; remove the new ESP/launcher if not needed.
- Krita hardware-GL: restore A2 software config with the staging tool's `apply`
  (or the A2 launcher's auto-ensure) and verify both config files return to
  `OpenGLRenderer=none`.
- No git commit was made by this host preparation.

## Open items

- QEMU/guest run and QMP evidence for all three minimal Qt windows; no result
  is claimed here.
- Explicit `glFinish`/`glReadPixels` comparison (currently Qt-side grabs only)
  and separate Compatibility/Core `QOpenGLWidget` variants.
- A standalone C++ Qt client was not built (no matching Qt headers); this
  PyQt6/kritarunner harness may share Krita's QApplication/global Qt state and
  should not be treated as fully independent process isolation.
- Minimal-client software-Qt control and Krita I5 (software window with GL
  canvas) remain unimplemented.
- Hardware-GL Krita run still requires the config restore above; the B
  diagnostic ESP remains unchanged.
