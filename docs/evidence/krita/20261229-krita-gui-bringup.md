# Krita 6.0.5 GUI bring-up (Wayland fractional-scale fix)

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

## Current status

- Krita headless GPU/PNG probe: **PASS**.
- Krita GUI host probe: **PASS**.
- Krita GUI OS Wayland connection: no longer disconnects after the
  fractional-scale fix.
- Krita GUI OS window/input acceptance: **not yet**; initialization is too
  slow/blocked under the current TCG configuration.
- Krita GUI resource preload and `--canvasonly`/`offscreen` variants, plus
  QMP screenshot detection, remain next options.

## Next work

1. Make the OS GUI probe reachable in a practical time: try
   `--canvasonly`, disable heavy python/plugin startup during the probe, and
   add a watchdog thread in sitecustomize that reports/terminates.
2. Determine whether the GUI is hit by the Linux process-lock stall; if it
   recurs, use the new owner diagnostics to identify and fix the holder.
3. Use QMP screen capture or the compositor's window catalog to verify a Krita
   window even while the Python timer is blocked.
4. Consider a faster virtualisation path (WHPX/KVM where available) for GUI
   acceptance; TCG startup time is currently the dominant obstacle.
5. Add Krita to the app catalog once a real GUI window/input path is accepted.
