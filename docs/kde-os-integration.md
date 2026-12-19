# KDE session integration (pinned 6.8.4)

## Planned process and display shape

The OS keeps its current Wayland desktop as the outer compositor. KWin runs as
a nested Wayland client on `/os-wayland-0`; Plasma Shell is a separate managed Linux
ABI application connected to KWin's private Wayland socket. A session manager
sets KWin's `WAYLAND_DISPLAY=/os-wayland-0`, starts the session D-Bus daemon with
`--nofork --config-file=/usr/share/dbus-1/session.conf` after creating
`/run/dbus`, then starts KWin, `plasmashell`, `xdg-desktop-portal`, and
`xdg-desktop-portal-kde` as independent OS-managed modules. Service activation
must route through the OS app manager or these services must be prestarted;
`dbus-daemon` must not fork children to activate them; do not use
`dbus-run-session` on this ABI.

The proposed nested KWin command is:

```text
kwin_wayland --wayland-display /os-wayland-0 --socket wayland-kde --width 1024 --height 768 --no-lockscreen --no-global-shortcuts
```

The session manager sets Plasma and portal clients to
`WAYLAND_DISPLAY=wayland-kde` and
`DBUS_SESSION_BUS_ADDRESS=unix:path=/run/dbus/session.sock`. The OS compositor
currently binds its outer Wayland socket at `/os-wayland-0`; KWin uses the
explicit private name `wayland-kde` so its client socket cannot collide with it.

Do not pass `--exit-with-session` or positional applications: KWin starts those
with `QProcess`. `--xwayland` is opt-in, but enabling it also starts Xwayland
with `QProcess` and `UseVFork`. The current x86_64 Linux ABI only accepts
thread-form `clone` flags and has no `fork`/`vfork`; these process-start paths
remain runtime blockers until process creation is supported or replaced by OS
app-manager launches. Thread support alone does not satisfy `QProcess`.

## Outer Wayland protocol requirements

KWin's nested backend requires `wl_compositor` v4+, `wl_subcompositor`,
`wl_shm`, `xdg_wm_base`, `wp_single_pixel_buffer_manager_v1`, `wp_viewporter`,
`wl_seat`, `zwp_pointer_constraints_v1`, and `wp_presentation`. KWin 6.8.4
returns failure from its nested backend initializer if any of those globals is
missing. The OS compositor now implements the single-pixel buffer and
presentation-time protocols; presentation feedback is emitted after software
scene composition with a monotonic timestamp and without claiming hardware
vsync. Its XML is pinned to wayland-protocols 1.41 commit
`71da8bd7f9fd3ea7c5d87ad19ca087eeca137673` (SHA-256
`1c3eb4022ee390e1eecb96e15171e263dba80c5da022fd59c42dc0f15284385`). The KWin
source also probes fractional-scale, tearing-control, color-management, and
DMA-BUF globals; it can operate without those optional globals. Xwayland
additionally needs X11/XCB/X.Org protocol libraries and a process-launch route.

## Build dependency chain

The exact source pins and first-stage build actions are in
`config/kde-plasma-6.8.4.json` and `scripts/build-kde-plasma.ps1`. Run
`-Action FetchKWinFrameworks` to fetch the exact ECM/KF6 6.30.0 commits plus
KWayland 6.8.0 and KNightTime 6.8.4. `-Action BuildKWinFrameworks` builds them
in dependency order into `build/kf6-kwin-x86_64-stage/usr`, with an 8 GiB
free-space reserve. KWin 6.8.4
requires Qt >=6.11 and KF6 >=6.30. Its direct Frameworks modules are Auth,
ColorScheme, Config, CoreAddons, Crash, DBusAddons, GlobalAccel, GuiAddons,
I18n, IdleTime, Package, Service, Svg, WidgetsAddons, and WindowSystem, plus
ECM, KWayland, KNightTime, and Libcap. Plasma Workspace adds Archive,
Declarative, Holidays, IconThemes, ItemModels, KCMUtils, KDED, KIO, NewStuff,
Notifications, Parts, Prison, Runner, StatusNotifierItem, TextEditor,
TextWidgets, Wallet, Plasma/PlasmaQuick/Activities, KF6Screen, LayerShellQt,
QCoro6, PlasmaWaylandProtocols, D-Bus, Canberra, Zlib, and UDev. The KDE portal
backend additionally requires KIO, KPipeWire, PipeWire, XKB, Qt Wayland private
packages, Wayland protocols, and the same KF6 release line. These are staged
inputs, not implied to be installed by this source checkout. Additional Plasma
Workspace Frameworks are tracked separately in the manifest and use
`build/kf6-plasma-x86_64-stage/usr`; the KWin-minimum stage does not claim to
satisfy them.

## OS portal and permission-service mapping

Portal backends must call OS-owned services. They must not treat D-Bus method
access as permission to perform the operation directly.

| Portal request | OS-owned service and policy |
| --- | --- |
| FileChooser / OpenURI | File manager and application broker; issue scoped VFS capabilities for selected files and approved URI handlers only. |
| Screenshot / ScreenCast | Display capture service; show consent, restrict outputs/regions, and expire capture capabilities when the portal session closes. |
| RemoteDesktop | Input and display services; separate pointer/keyboard grants, show persistent user consent, and revoke on session end. |
| Settings | Central settings service; expose only documented per-user values and notifications. |
| Inhibit | Power manager; allow bounded sleep/shutdown inhibitors with owner and timeout tracking. |
| Background | Startup policy service; register an application identity and requested activities, never execute arbitrary shell strings. |
| Account / Notification | User-account and notification-center services, scoped to the requesting user. |

The initial implementation should prestart the portal processes from the OS
session manager. A later D-Bus activation adapter can map service names to
registered app-manager modules after it can launch and supervise processes.
