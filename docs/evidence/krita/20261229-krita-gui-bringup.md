# Krita 6.0.5 GUI bring-up (Wayland fractional-scale fix)

> **Display status superseded (2026-12-30):** the OS now shows Krita's full UI
> through the A2 software-Qt/SHM workaround
> ([record](20261230-krita-605-a2-software-shm.md)).  This 2026-12-29 record
> remains for the fractional-scale fix and the earlier startup bring-up;
> hardware-GL rendering remains blocked.

- Date: 2026-12-29
- Headless Krita status: **PASS** (GPU context and PNG export; see
  [the headless record](20261229-krita-605-os-gpu.md))
- GUI status: **not accepted**; host window probe passes, OS GUI does not yet
  reach the main event loop within the TCG time budget.

## Package and host GUI probe

The pinned Krita 6.0.5 AppImage tree is unchanged.  The GUI process is started
through the new `-Gui` static launcher mode:

```text
krita --nosplash --new-image RGBA,U8,800,600
```

The launcher exports `KRITA_GUI_PROBE=1` and keeps
`PYTHONPATH=/data/krita/probes`.  `tests/krita_gui_sitecustomize.py` is staged
as `/data/krita/probes/sitecustomize.py`; when the embedded Python interpreter
starts, it schedules a Qt timer that reports the visible top-level windows,
the active view/document and the Krita main window, then quits.  It is guarded
by `KRITA_GUI_PROBE=1`, so headless kritarunner runs are unaffected.

On the host the GUI probe passes:

```text
KRITA_GUI_SITECUSTOMIZE armed
KRITA_GUI_QAPP True
KRITA_GUI_VISIBLE_COUNT 1
KRITA_GUI_VISIBLE MainWindow#1 '' 1280 800
KRITA_GUI_VERSION 6.0.5 (git b765073)
KRITA_GUI_ACTIVE True
KRITA_GUI_VIEW True
KRITA_GUI_DOCUMENT 'Unnamed' 640 480
KRITA_GUI_MAINWINDOW QMainWindow '' 1280 800 True
```

Host log: `build/round70-krita-gui-sitecustomize-host.log`.  This is a host
window test only; it is not an OS/GPU acceptance.

The earlier `--new-image ... --export --export-filename` CLI variant segfaulted
on the host and is not used.

## OS GUI failure and Wayland fix

The first OS GUI attempt exited with status 255 after the Qt Wayland
connection reported:

```text
wl_display#1: error 0: invalid object 36
The Wayland connection experienced a fatal error: Invalid argument
```

`WAYLAND_DEBUG=client` showed the sequence:

```text
wl_surface#35.destroy()
wp_viewport#37.destroy()
wp_fractional_scale_v1#36.destroy()
...
wp_fractional_scale_v1#36 destroy accepted, then invalid object
```

The OS compositor destroyed the `wp_fractional_scale_v1` resource inside the
`wl_surface` destructor.  Qt/Krita instead destroys the surface first and then
sends the fractional-scale `destroy` request as normal cleanup; the object was
already gone on the server, causing the protocol error and disconnecting
Krita.  The compositor now detaches the fractional-scale object on surface
destroy (as it already did for viewport) and leaves the resource alive for the
client's destroy request.

The fix is in `kernel/user/wayland_framebuffer_demo.c`.  After rebuilding the
compositor, the subsequent GUI run no longer produced `invalid object 36`;
Wayland protocol logs are at `build/round70-krita-gui-wayland-debug.log` (the
pre-fix failure) and `build/round70-krita-gui-wayland-fail.log`.

## OS GUI startup status

The GUI process now stays connected, but under TCG it does not reach the main
event loop/window report within the observed time budget:

- The fixed run reached `KRITA_GUI_SITECUSTOMIZE armed` after about 25–35
  minutes; the Qt timer did not fire and the launcher did not receive a window
  report by about 45–51 minutes.
- CPU usage was high (about 60–100% of one core, sometimes more), so the guest
  was busy rather than idle.
- The headless Krita probe on the same image passes in about 11 minutes, but
  the GUI path does substantially more initialization.
- The host's Krita GUI resource tree (`/data/users/krita/share/krita`, about
  81 MB, including a 34 MB `resourcecache.sqlite`) was pre-staged into the data
  image; this did not make the OS GUI reach the event loop within the same
  budget.
- A process->lock spin stall was observed in one earlier long OS run, with
  multiple CPUs in Linux poll/eventfd/signal paths.  Temporary spinlock owner
  diagnostics (`owner_task`/`owner_pc`) were added and the kernel rebuilt; the
  latest 45-minute run did not reproduce that stall, so its holder was not yet
  captured.  The debug fields remain in the kernel for now.

Logs:

- `build/round71-krita-gui-owner-diag.log`
- `build/round71-krita-gui-slow-init.log`
- The spin-stall log from the earlier run was not archived separately.

## QMP screen-capture verification

Because the embedded-Python Qt timer did not fire while Krita was still
initializing, a QMP monitor was added to the WSL runner
(`-qmp unix:/tmp/os-krita-qmp.sock,server=on,wait=off`).  The helpers
`tests/qmp-screendump.py` and `tests/qmp-sendkey.py` capture the guest display
and inject keyboard input.

The screendump mechanism was validated against the compositor desktop/Welcome
window (`build/qmp-test.png`, 1280x800; also `qmp-krita-05m.png` through
`qmp-krita-47m.png`).  During the Krita GUI runs, screenshots at 5, 10, 15, 20,
25, 31, 37, 42 and 47 minutes all showed only the OS desktop and Welcome
window; no Krita window had been mapped.  A `--canvasonly` run was followed to
57 minutes with the same result (`qmp-canvasonly-05m.png` through
`qmp-canvasonly-57m.png`).

QMP HMP `sendkey alt-f4` did not close the Welcome window; the OS compositor
did not act on that key combination, so this was not used as a window-list
probe.

## Startup-reduction experiments

The following were tried to make the GUI reach its event loop inside the TCG
budget:

- `--canvasonly` (skips the normal docker/QML layout): still only reached the
  QML initialization stage and had no window at 57 minutes.
- `QT_QUICK_BACKEND=software` (validated on the host; the host Krita window
  still reports `MainWindow#1`, active view and `Unnamed` 640x480): no OS
  window appeared within the observed 21–23 minute runs; the QML stage was not
  demonstrated to be faster.
- `QML_DISABLE_DISK_CACHE=1` plus removing the host-generated `qmlcache`: no
  window within 28 minutes in the no-Python run.  The host qmlcache (42 files)
  did not appear to gain new guest entries during the runs.
- Temporarily renaming `kritapykrita.so` to disable the GUI Python plugin
  manager: no window within 28 minutes.  The plugin and qmlcache were restored
  after the experiment; the headless kritarunner Python path was never
  affected.

A recurring QML message pair (`SliderSpinBoxManipulator`,
`SliderSpinBoxContentItem`) appeared after the Python interpreter started, but
the host shows those same warnings and proceeds to a window immediately.
No conclusive QML error was found.

## Current status

- Krita headless GPU/PNG probe: **PASS**.
- Krita GUI host probe: **PASS**.
- Krita GUI OS Wayland connection: no longer disconnects after the
  fractional-scale fix.
- Krita GUI OS window/input acceptance: **not yet**; initialization is too
  slow/blocked under the current TCG configuration.
- QMP screen capture works and proves no Krita window is mapped through the
  observed 28–57 minute runs under all tried startup variants.
- A long run beyond the tool job budget has not been achieved; `/dev/kvm` is
  absent and simple detached WSL/scheduled-task starts did not survive.

## Next work

1. Diagnose the GUI initialization stall directly: add periodic user-RIP /
   task-state sampling for Krita threads (or use a kernel diagnostic) and
   symbolize the hot addresses in the Krita/Qt libraries.
2. Determine whether the GUI is hit by the Linux process-lock stall; if it
   recurs, use the owner diagnostics to identify and fix the holder.
3. Make a GUI run survive beyond one hour (scheduled/background launch with a
   valid display path) and let QML/Qt initialization finish; this is needed to
   distinguish extreme slowness from a permanent stall.
4. Consider a faster virtualisation path (WHPX/KVM where available) for GUI
   acceptance; TCG startup time is currently the dominant obstacle.
5. Add Krita to the app catalog once a real GUI window/input path is accepted.
