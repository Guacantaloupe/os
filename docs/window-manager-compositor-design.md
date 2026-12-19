# Window Manager and Compositor Design

## Scope

The desktop shell owns user-facing actions: focus, activation, move, resize,
minimize, maximize, tile, workspace changes, task switching, and Dock actions.
Applications submit surfaces, titles, icons, constraints, and permissions. A
client-provided title or Wayland `app_id` is display metadata; it is not an
identity or authorization token. Built-in application identity comes from the
OS application manager.

This design uses upstream window managers as architecture references. It does
not copy their implementation code. Any future code import must be reviewed
file by file for its license and notices.

## What the repository has today

The x86-64 user-mode Wayland server and desktop shell live together in
[`kernel/user/wayland_framebuffer_demo.c`](../kernel/user/wayland_framebuffer_demo.c).
The current implementation already handles `xdg_toplevel` lifecycle, focus,
server-side titlebar controls, client-requested and pointer-driven move/resize,
maximize/fullscreen/minimize, an actions menu, Alt+Tab, keyboard move/resize,
four workspaces, and a task Dock. The Dock now groups windows only when their
identity resolves to an OS catalog entry, shows a count badge, minimizes the
focused representative when clicked again, restores it on the next click, and
switches workspaces before activating a task from another workspace. Unknown
apps remain separate entries. Releasing a moved ordinary window at the top
edge maximizes it; releasing near a left or right screen edge applies that
tile. Meta/Windows+Left/Right also applies xdg-shell v2 left/right tiling.
Both paths preserve normal geometry, respect min/max size and Dock work area,
and restore or change sides when repeated.

The major gaps are structural and behavioral:

- Tiling is currently one focused window at a time. There is no coordinated
  two-window split tree, corner tiling, snapping to sibling windows, or snap
  preview/resistance tuning.
- Tile/maximize policy currently changes compositor state before the client
  acknowledges and commits the matching configure. A full pending-versus-
  committed geometry transaction is still needed for slow or unresponsive
  clients.
- Dock grouping covers trusted built-in catalog identities only. There are no
  pinned launchers, installed third-party app identity grouping, or grouped
  window chooser.
- The compositor currently has a fixed 16-surface limit and redraws a full
  scene for every commit.
- The shell, window policy, protocol implementation, input handling, rendering,
  and built-in smoke clients are concentrated in one large source file.
- The current OS desktop is Wayland-first. X11 window managers are references
  for policy and interaction; the repository does not provide an X server or
  an X11 window-manager ABI today.

## Useful upstream patterns

| Reference | Pattern to study | Project use |
| --- | --- | --- |
| Mutter + GNOME Shell | Mutter owns window lifecycle/state while GNOME Shell builds the app Dash from application and window models. | Keep window policy separate from Dock presentation; group by trusted OS application identity. |
| KWin + Plasma TaskManager | KWin has explicit window actions and quick-tile states; Plasma presents launchers and running tasks through a task model. | Make tiled state explicit and model app groups separately from individual windows. |
| Sway / wlroots | Sway's container tree and transactions coordinate requested geometry with client configure/ack/commit; seat logic handles focus fallback and validates interactive move serials. | Keep one authoritative window tree and do not expose geometry before the client configure transaction is ready. |
| Weston | Desktop-shell policy lives in a separate shell module around the compositor's surface/protocol core. | Keep protocol correctness separate from shell preferences and task UI. |
| niri / River | niri explicitly maps workspaces to outputs and tracks mapped/unmapped windows; River provides a tag-oriented policy model. | Model workspace and output as independent objects, and make visibility transitions explicit. |
| COSMIC Comp / Hyprland / Wayfire | Modern compositors expose configurable tiling, animation, effects, and shell integration through different policy choices. | Make layout and effects policy replaceable; avoid baking one desktop's behavior into protocol handlers. |
| XFWM4 | Snapping considers edge distance, overlap, resistance, and neighboring windows rather than one hard-coded threshold. | Extend current screen-edge maximize/tiling with tunable thresholds and sibling snapping. |
| i3 / dwm | i3 uses a tree of containers and workspaces; dwm keeps a compact event-driven client, focus, monitor, and tag model. | Use an explicit window tree/model before adding many layout modes; keep input dispatch predictable. |
| Openbox / Labwc | Floating-window stacking, decorations, and menus are central; Labwc brings that model to Wayland. | Preserve a complete floating mode alongside tiling. |
| Cage / Gamescope | Single-purpose and game compositors constrain policy around kiosk or fullscreen workloads. | Support session profiles without making them the desktop's only window model. |

The user-provided inventory spans several different product types: full desktop
compositors, standalone floating window managers, tiling managers, kiosk and
game compositors, libraries/toolkits, and shells. They should not be treated
as one interchangeable implementation target. For this OS, compare their
window lifecycle, focus rules, workspace/output model, tiling policy, task
presentation, and protocol boundaries. X11-only projects are behavioral
references; they do not provide Wayland server support or automatic X11
application compatibility.

## Proposed component boundaries

The desktop session is privileged OS policy. Applications publish surfaces,
metadata, constraints, and permission requests; they do not control the Dock,
global focus policy, window placement, or system settings. System settings and
other built-in shell applications use the same OS action interfaces as other
applications, with permissions granted by the OS.

Keep the implementation divided into these layers, even if the first version
continues to build as one executable:

1. **Protocol core:** Wayland objects, client lifetime, xdg-shell configure /
   ack / commit, input seats, data-device and popup rules.
2. **Window registry:** stable internal window IDs, parent/transient links,
   app identity, title/icon metadata, lifecycle, geometry, constraints,
   workspace, output, stacking, and focus history.
3. **Policy and layout:** state transitions, focus/activation policy, floating
   placement, tiling tree, snapping, workspace assignment, and output work
   areas.
4. **Shell applications:** Dock/task switcher, desktop, notifications, lock
   screen, and system settings. These consume OS models and call OS actions;
   they do not inspect compositor-private surface arrays.
5. **Renderer/output backend:** scene composition, damage, frame scheduling,
   output transforms, GPU/scanout selection, and software fallback.

Route pointer, touch, keyboard, accessibility, and future remote-control
actions through the same policy transition functions. This avoids separate
behavior for the titlebar, Dock, keyboard shortcuts, and settings UI.

## Target window model

Each top-level window should have an explicit state:

`floating`, `maximized`, `tiled-left`, `tiled-right`, `tiled-corner`,
`fullscreen`, or `minimized`.

The model owns the current workspace/output, restore geometry, minimum and
maximum constraints, transient parent, focus history, activation timestamp,
and task identity. Keep normal geometry separate from the currently displayed
geometry so maximize, tile, and fullscreen can restore the user's placement.
The transition sequence is: validate the action and its authority; update the
pending policy state; send the required configure/state events; wait for the
matching client ack and commit; then publish the new geometry and repaint.
Interactive move/resize must validate the initiating input serial. Popups and
transient children follow their parent unless the protocol requires otherwise.

For tiling, begin with a two-child split tree per workspace and explicit
left/right tile states. Compute the usable rectangle after reserved shell
surfaces, clamp each result to the client's min/max size, and retain each
window's previous floating rectangle. Dragging a tiled window out detaches it
to floating. Later, the same tree can support nested splits and configurable
layouts without changing the protocol core.

The Dock consumes a task model rather than enumerating raw surfaces. An app
task is keyed by trusted OS application identity and may contain several
windows. Unknown or sideloaded windows remain separate tasks until the OS has a
trusted identity for them. The model supports pinned launchers, startup,
running, active, minimized, and workspace-filtered states. A task action can
activate, minimize, launch, or show a window chooser.

This is similar to the separation visible in GNOME Shell's Dash and Plasma's
task model: a launcher/app group is not the same object as one top-level
window. Switching workspaces, restoring a minimized window, cycling grouped
windows, and closing a task therefore operate on the registry and task model,
not on Dock button indices.

## Implementation order

1. Boot-check titlebar controls, Dock activation/grouping, cross-workspace
   activation, top-edge maximize, and keyboard/pointer left/right tiling.
2. Separate pending window policy/geometry from committed scene geometry and
   apply state after the matching xdg configure/ack/commit transaction.
3. Add sibling snapping with configurable distance and resistance, then
   coordinated two-window splits, corner tiling, and a visible snap preview.
4. Extend the task model to installed applications, pinned launchers, and a
   grouped-window chooser while preserving OS-verified app identity.
5. Replace the 16-surface ceiling with bounded, separately accounted top-level
   and auxiliary surface registries.
6. Split policy/model, protocol handlers, shell/Dock, and renderer into
   separately maintained modules. Keep application actions behind the desktop
   session interface.
7. Add damage tracking before increasing window count substantially.
8. Add output objects and per-output work areas before enabling real
   multi-monitor geometry or GPU scanout.

## Acceptance criteria for window work

- A window's normal geometry survives maximize, tile, fullscreen, minimize,
  workspace changes, and output changes.
- A client cannot steal focus without a valid compositor-issued activation
  context.
- Configure sizes obey client minimum/maximum constraints and the reserved
  Dock/work area.
- Closing a parent handles transient children and popups consistently.
- Dock activation uses trusted OS identity, while untrusted titles and app IDs
  remain presentation-only.
- Pointer, touch, keyboard shortcuts, and accessibility actions invoke the
  same window-state transition functions.
- Protocol faults or dead clients release their surfaces, task entries, focus,
  and input grabs without leaving stale state.

## Upstream source links

- [Mutter window model](https://github.com/GNOME/mutter/blob/main/src/core/window.c)
- [GNOME Shell Dash](https://github.com/GNOME/gnome-shell/blob/main/js/ui/dash.js)
- [KWin window policy](https://github.com/KDE/kwin/blob/master/src/window.cpp)
- [KWin user actions and quick tiling](https://github.com/KDE/kwin/blob/master/src/useractions.cpp)
- [Plasma task model](https://github.com/KDE/plasma-workspace/blob/master/libtaskmanager/tasksmodel.cpp)
- [Sway xdg-shell handling](https://github.com/swaywm/sway/blob/master/sway/desktop/xdg_shell.c)
- [Sway transactions](https://github.com/swaywm/sway/blob/master/sway/desktop/transaction.c)
- [Sway seat focus and interactive move validation](https://github.com/swaywm/sway/blob/master/sway/input/seat.c)
- [Weston desktop-shell](https://github.com/wayland-mirror/weston/blob/main/desktop-shell/shell.c)
- [niri workspace/output mapping](https://github.com/YaLTeR/niri/blob/main/src/niri.rs)
- [River tag-oriented compositor](https://codeberg.org/river/river)
- [XFWM4 move and resize](https://github.com/xfce-mirror/xfwm4/blob/master/src/moveresize.c)
- [i3 container model](https://github.com/i3/i3/blob/next/src/con.c)
- [dwm event-driven manager](https://git.suckless.org/dwm/file/dwm.c.html)
- [Labwc floating Wayland compositor](https://github.com/labwc/labwc)
- [Gamescope](https://github.com/ValveSoftware/gamescope)
- [COSMIC compositor](https://github.com/pop-os/cosmic-comp)
