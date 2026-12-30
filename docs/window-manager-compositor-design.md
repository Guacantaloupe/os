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
Server-side windows use rounded frames and the selected desktop accent. The
taskbar uses rounded controls and an active-window indicator. On displays at
least 640 by 240, application buttons use centered icons and show a name tooltip
after a short hover. Smaller displays retain labeled buttons. On displays at
least 640 by 240, its right side shows the UTC clock, date and a Notification
Center button. The button launches the trusted system app or focuses its existing
window. Smaller displays retain the compact launcher and notification badge.
Clock text updates when the minute or time format changes. Network, sound,
battery and quick-settings controls remain outside this taskbar implementation.
On displays with at least 320x280 and 300px of usable height, the default
launcher is a Windows 11-style Start menu centered above the Dock: a rounded
Acrylic panel with a search pill, a Pinned icon grid, a Recommended list built
from the real recent-app history, an All apps page, and an All apps/Back plus
Lock footer. Search, launch, pin/unpin (F2, right-click, and the pin glyph),
wheel scrolling and keyboard navigation use the existing App Manager catalog,
Dock-pin and recent-history stores. The Lock button calls the real session-lock
operation; no power or sign-out control is shown because the session
compositor has no real shutdown/sign-out action to bind. The geometry,
hit-testing and keyboard model live in the host-testable
`kernel/user/desktop_start_menu.h` and are covered by
`scripts/test-desktop-start-menu-host.ps1` (part of the `host-desktop` gate).
`scripts/test-windows-start-menu-qemu.ps1` is the StageOnly/QMP acceptance
wrapper; its QEMU runtime run and screenshots are still pending.

The earlier four-column application-grid launcher remains available with
`--legacy-start-menu` and the test-only `test:start-menu-legacy` boot marker.
The kernel appends the flag only when that marker is present. The x86-64
runner auto-attaches it for `-AppLaunchOnly`, `-LauncherGridTest`,
`-LauncherStartMenu(Resume)Test`, and `-DockPins(Resume/Empty)Test`; the
AArch64 runner does so for `-AppLaunchOnly` and `-KeyboardLayoutOnly`.
Keyboard-only flows that do not read old coordinates keep the default menu.
This legacy path retains the Pinned and Recent sections above the application
grid. Recent history is a most-recent-first, eight-entry list of App Manager
catalog entry IDs written to its own two-slot `/data/system` store on successful
launches from the launcher, Dock, desktop shortcuts, file actions and
desktop-session operations. Entries are validated against the live catalog and
already-pinned entries are not repeated. A separate Start-menu-only pin set,
distinct from the Dock pins, remains unimplemented.
Right-clicking an uncovered desktop area opens the desktop menu. It can refresh
the scene or launch System Settings and File Manager. Arrow keys and Enter
activate menu items, and Escape dismisses the menu.
The current implementation already handles `xdg_toplevel` lifecycle, focus,
server-side titlebar controls, client-requested and pointer-driven move/resize,
maximize/fullscreen/minimize, an actions menu, Alt+Tab, keyboard move/resize,
four workspaces, and a task Dock. The Dock now groups windows only when their
identity resolves to an OS catalog entry, shows a count badge, minimizes the
focused representative when clicked again, restores it on the next click, and
switches workspaces before activating a task from another workspace. Unknown
apps remain separate entries. Releasing a moved ordinary window at the top
edge maximizes it; releasing near a left or right screen edge applies that
tile. The four corners apply quarter tiles. A translucent preview shows the
target work area during a pointer drag. Meta/Windows+Left/Right also applies
left/right tiling. xdg-shell v1 clients receive size configures, and v2 or
newer clients also receive the corresponding tiled-edge states.
Both paths preserve normal geometry, respect min/max size and Dock work area,
and restore or change sides when repeated.

The window actions menu also offers **Snap Left + Pick** and **Snap Right +
Pick**. The selected window is tiled first, then a chooser offers eligible
windows from the current workspace for the opposite side. Pointer, touch,
keyboard and wheel input are supported. The chooser revalidates window
identities and size constraints before applying a selection, and closes on
workspace changes, locking or input reset. Escape dismisses it. Adjacent full-height
left/right tiles support dragging their shared divider with a pointer or touch.
Alt+F8 on either window also adjusts the divider with Left/Right. Enter confirms
and Escape restores the starting position.
The divider respects both clients' size limits and the Dock work area. The picker
inherits the divider position when replacing a window. Split configures carry a
shared revision. After the first matching commit, scene presentation waits up to
100 ms for the other window's matching commit. A newer request supersedes the
older revision without extending the hold. Slow clients fall back to normal
presentation, and locking the session bypasses the hold. Other scene updates
can be delayed during the hold. General transactions across arbitrary windows
remain open. The host test runs through
`scripts/test-desktop-split-transaction-host.ps1`.
The QEMU regressions are available through
`scripts/test-desktop-window-controls-qemu.ps1 -SnapPicker`.
Use `-SplitResize` to check dragging, replacement, keyboard adjustment and cancellation.

Input method deactivation keeps the keyboard-grab resource valid until the
client releases it. A grab request already in flight when focus changes is
accepted, and releases for keys delivered before the grab are kept separate
from keys delivered to the input method. The text-input QEMU profile checks
Compose preedit, UTF-8 commit and popup dismissal.

The major gaps are structural and behavioral:

- Tiling is currently one focused window at a time. Pointer and touch drags
  snap decorated window edges to nearby windows. Settings provides a capture
  distance from 0 to 48 pixels, with twice that distance for release. The default
  is 12 pixels and zero disables sibling snapping. Hidden windows and other
  workspaces are excluded. Full-height left/right tiles can share a draggable divider.
  `scripts/test-desktop-window-controls-qemu.ps1 -Snap` exercises sibling
  snapping, four corner previews, and tile applications. The two-boot
  `scripts/test-desktop-window-snap-settings-qemu.ps1` checks persistence.
  Its `-LegacySettings` option also checks recovery from a corrupt newer
  journal slot using a valid v8 slot.
- Pointer and touch resizing from the left or top now keeps the opposite
  edge anchored using the client's committed window geometry. Configure
  records carry the anchor through acknowledgement, and a new buffer commits
  the position. Moving, tiling, or changing window state cancels stale
  anchors. Maximize, fullscreen, tiling and restore also retain the displayed
  mode and position until the client acknowledges a configure and commits
  its buffer. Older acknowledgements can be displayed while a newer request
  remains pending. Interactive moves and resizes invalidate stale placement
  requests. Coordinated transactions across multiple windows remain open.
- Dock grouping uses OS-verified built-in and installed application identities.
  A grouped button opens a window chooser with scaled surface previews,
  workspace and minimized status. The chooser supports pointer, touch, keyboard
  navigation and wheel scrolling. Pinned launchers are persisted separately.
- The compositor currently shares a fixed 64-surface limit across surface
  roles and redraws the full scene for each scene commit. On the direct
  firmware framebuffer path it compares packed pixels and presents the
  bounding rectangle of changes. GPU output, scaled firmware output and
  lock-screen transitions use full-frame presentation. Cursor motion has a
  separate saved-background path. `scripts/test-compositor-damage-host.ps1`
  checks rectangle replay and `scripts/test-desktop-file-history-qemu.ps1`
  verifies a successful firmware rectangle presentation in QEMU.
- The shell, window policy, protocol implementation, input handling, rendering,
  and built-in smoke clients are concentrated in one large source file.
- The current OS desktop is Wayland-first. X11 window managers are references
  for policy and interaction; the repository does not provide an X server or
  an X11 window-manager ABI today.

## Useful upstream patterns

| Reference | Pattern to study | Project use |
| --- | --- | --- |
| Mutter + GNOME Shell | Mutter owns window lifecycle/state while GNOME Shell builds the app Dash from application and window models. | Keep window policy separate from Dock presentation; group by trusted OS application identity. |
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

## Native window decorations

Built-in Wayland clients request server-side decorations through
`xdg-decoration`. Server-drawn windows use Windows-style chrome: a 32-pixel
caption, three 46-by-32 caption buttons at the right, 10-pixel glyphs, and a
compact 13-pixel title using the shell UI font after a 16-pixel catalog or
client icon. Minimize draws a centered bar, maximize a square outline that
switches to two overlapping restore squares while maximized or tiled, and close
a one-pixel diagonal X. The close control hovers to Windows red (`#E81123`) and
presses to `#F1707A`; minimize and maximize lighten the accent caption on hover
and press. Inactive windows use a neutral dark caption and border.
Non-maximized windows draw a one-pixel active/inactive frame and a soft layered
drop shadow; maximized and tiled windows use a full-width square title bar with
no border or shadow. The visible frame sits one pixel inside the existing
four-pixel resize grab border, so pointer and touch edge resizing keep their
previous geometry. The caption reserves 32 pixels of work area (previously
40), so maximized client height grows by eight pixels; x86-64 and AArch64
acceptance expectations use that size.

The compositor renders and handles the title bar buttons, reserves their height
when maximizing or tiling, and preserves the normal window geometry when
restoring. Clients that request client-side decorations retain their own frame
handling. Double-clicking a server-side title bar toggles maximize/restore with
a 500 ms, 4-pixel press match; this also works for an already-maximized window.
A simple title-bar press consumes its matching release, so a client window
beneath the server-drawn caption does not take focus from the title-bar click.
The xdg-decoration protocol smoke additionally verifies hover and pressed
caption pixels, the reset to the accent caption when the pointer leaves, and
the maximize-to-restore glyph switch in addition to its existing close
rendering, hit-test, touch close, touch move/resize and decoration-destruction
checks.

Run `scripts/test-desktop-window-controls-qemu.ps1` to exercise maximize,
restore, minimize, Dock restoration and close using QEMU pointer input.
The test creates an isolated data disk and records a serial log under `build`.
A 2026-12-25 x86-64 run passed with
`build/qemu-x86-wayland-file-manager-chrome-controls-002002.log` (maximize,
restore, Meta+Up/Down, minimize, Dock restore and close); an earlier attempt
after the title-bar release change had timed out at the minimize activation
step. The focused title-bar double-click path is covered by
`scripts/run-wayland-qemu.ps1 -FileManagerOnly -TitlebarDoubleClickTest`; the
2026-12-25 run passed with
`build/qemu-x86-wayland-file-manager-chrome-titlebar-001852.log` and captured
`*.titlebar-normal.ppm`, `*.titlebar-close-hover.ppm` and
`*.titlebar-maximized.ppm` snapshots of the server-drawn chrome for visual
review. The `-WaylandOnly` x86-64 protocol smoke passed with
`build/qemu-x86-wayland-only-chrome-wayland-002551.log`, including the
`Wayland decoration caption hover/pressed rendering PASS` and
`Wayland decoration maximize/restore glyph switch PASS` markers preceding the
existing `Wayland xdg-decoration negotiation/render/hit-test/commit-destroy
PASS`. AArch64 compositor, welcome and input-method ELFs build; interactive
acceptance on AArch64 is still pending.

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

This is similar to the separation visible in GNOME Shell's Dash: a launcher/app group is not the same object as one top-level
window. Switching workspaces, restoring a minimized window, cycling grouped
windows, and closing a task therefore operate on the registry and task model,
not on Dock button indices.

The application menu filters catalog entries by display name or application ID
as the user types. Search currently supports ASCII input. Backspace edits the
query, arrow keys select results, and Enter launches the selected application.
The menu scrolls when results exceed the available screen height. The x86-64
QEMU `-FileManagerOnly -LauncherSearchTest` profile checks search, empty results,
backspace, and activation. Host tests run with
`scripts/test-desktop-launcher-host.ps1`.

The Dock and window chooser use the [shell typography atlas](shell-typography.md).
The chooser is tested by `scripts/test-desktop-dock-group-qemu.ps1` with
keyboard and pointer selection of two windows belonging to one application.

## Implementation order

1. Boot-check titlebar controls, Dock activation/grouping, cross-workspace
   activation, top-edge maximize, and keyboard/pointer left/right tiling.
2. Extend the existing per-window configure/ack/commit placement transaction
   to coordinated multi-window changes.
3. Add coordinated two-window splits.
4. The task model includes installed applications, pinned launchers and a
   grouped-window chooser. Keep OS-verified app identity for future extensions.
5. Replace the shared 64-surface ceiling with bounded, separately accounted top-level
   and auxiliary surface registries.
6. Split policy/model, protocol handlers, shell/Dock, and renderer into
   separately maintained modules. Keep application actions behind the desktop
   session interface.
7. Track damage during scene composition and GPU presentation before increasing
   window count substantially. Firmware presentation currently tracks packed
   pixel changes after full composition.
8. Add output objects and per-output work areas before enabling real
   multi-monitor geometry or GPU scanout.

## Global keyboard shortcuts

The compositor matches physical input key codes and exact modifier combinations
in [the shortcut table](../kernel/user/desktop_shortcuts.h). It retains each
consumed press until release, including when focus or shortcut inhibition
changes. Only window switching repeats while its original chord remains held.
The compositor supports Meta+Space and Alt+Space for the launcher, Meta+E for
File Manager, Meta+I for Settings, Meta+A for Notification Center, Meta+D for
Show Desktop, Alt+Tab and Alt+Shift+Tab for window switching, Alt+F4 for
closing, Alt+F10 for maximizing, Alt+F3 for the window menu, Alt+F7/F8 for
moving and resizing, Meta+Left/Right for tiling, and Ctrl+Alt+Left/Right for
switching workspaces. Meta+Up toggles maximize/restore for the focused window,
while Meta+Down restores a maximized window and otherwise minimizes it. Meta+Tab
and Meta+Shift+Tab enter the same task switcher overlay (forward or reverse) and
dismiss when the last Meta key is released without Alt held; Alt+Tab retains its
Alt-release dismissal. Meta+Up, Meta+Down, Meta+I, Meta+A, Meta+Tab and
Meta+Shift+Tab are reserved fallbacks outside the configurable table: a
user-configured binding for the same chord takes precedence. The
window-management pair acts only on non-fullscreen, focused, non-minimized
windows; Meta+I launches Settings and Meta+A opens Notification Center through
the App Manager catalog/launch path. Adding Shift to the workspace chord
moves the focused window. Pressing and releasing either Meta/Windows key by
itself also toggles the launcher, provided no other key is pressed during that
hold; this is a reserved action rather than a configurable table slot.
Print Screen and Ctrl+Alt+Esc remain compositor-owned screenshot and
input-recovery actions.

Clients can request shortcut inhibition for the focused surface. System Settings
provides a Global Shortcuts page for editing or disabling bindings, checking
conflicts, and restoring defaults. Meta+L remains reserved for locking.
The compositor validates changes and saves them in two checksummed records
under `/data/system`, or `/ext/system` when the data volume is unavailable.
Bindings use physical key codes. Host tests run with
`scripts/test-desktop-shortcuts-host.ps1`.
The x86-64 Alt+Tab, Alt+F4, keyboard move and Dock QEMU acceptance profiles
passed with the updated compositor and an isolated kernel build. The x86-64
shortcut editor and reboot restoration passed using `-FileManagerOnly` with
`-ShortcutEditorTest` and `-ShortcutEditorResumeTest` on the same data disk.
Meta+E invokes App Manager through the same catalog/launch path as the Dock,
and Meta+D is the last default slot: it minimizes the non-minimized windows of
the active workspace, records the prior focus, and restores only those windows
and that focus on the next press. The x86-64 File Manager shortcut acceptance
passes with `-FileManagerOnly -FileManagerShortcutTest`; the combined path in
that test also injects Meta+D with `-ShowDesktopTest` before verifying the
minimize/restore markers and File Manager focus. The x86-64 Windows-key tap
acceptance is `-FileManagerOnly -WindowsKeyTest`; it passed with
`build/qemu-x86-wayland-file-manager-windows-key.log` and checks that Meta+Space
does not act as a tap when Meta is released. The x86-64 `-FileManagerOnly
-NativeWindowControlsTest` profile was extended to inject Meta+Up, Meta+Down and
the native maximize/minimize/close button sequence; it passed with
`build/qemu-x86-wayland-file-manager-controls-20261224-083302-577.log`, including
the shortcut markers, Dock restore and File Manager acceptance. The x86-64
Meta+I Settings acceptance is `-FileManagerOnly -SettingsShortcutTest`; it
passed twice with `build/desktop-settings-shortcut-pass1.log` and
`build/desktop-settings-shortcut-pass2.log`, showing the App Manager Settings
launch, Settings window auto-activation, window-count increase, and
`Settings keyboard focus entered`. The x86-64 Meta+A Notification Center
acceptance is `-FileManagerOnly -NotificationShortcutTest`; it passed twice with
`build/desktop-notification-shortcut-pass1.log` and
`build/desktop-notification-shortcut-pass2.log`, showing the App Manager
Notification Center launch, Notification Center window auto-activation,
window-count increase, and `Notification Center: keyboard focus entered`. The
host shortcut test still passes. The AArch64 compositor and Settings client
build. Interactive AArch64 shortcut acceptance remains unverified.

## Desktop application presentation

The application launcher and Dock use an original, premultiplied ARGB icon atlas
for OS catalog entries. Unknown and installed applications use the generic icon
unless the compositor receives a separate client icon. The launcher provides
search, scrolling, activation and pin controls. Pinned entries are restored
from the desktop session on reboot. The File Manager opens at 640×360 and uses
the same icon renderer for files, folders and the empty state. Long names are
clipped to their row.

Regenerate the atlas with `python scripts/generate-desktop-icons.py` (Pillow is
required). Run `scripts/test-desktop-icons-host.ps1` for the renderer checks,
`scripts/test-desktop-dock-pins-qemu.ps1` for pointer and reboot persistence,
and `scripts/test-desktop-window-controls-qemu.ps1` for window controls. The
x86-64 QEMU tests and AArch64 desktop compilation passed. Interactive AArch64
acceptance remains pending.

File Manager records up to 16 successfully opened directories. Back and
Forward work through the address-row buttons or Alt+Left and Alt+Right.
Opening a new directory after going back discards the forward history.
An unreadable destination leaves the current location in place.

The history model has host tests in
`scripts/test-desktop-file-history-host.ps1`. Run
`scripts/test-desktop-file-history-qemu.ps1` to verify directory navigation
with pointer buttons and keyboard shortcuts on an isolated data disk.

Ctrl+F opens a temporary search editor in the File Manager address row. Enter
applies an ASCII case-insensitive substring filter over the current directory's
loaded `name` and `display_name` values, Escape cancels editing, and successful
navigation clears the filter. The address row displays `Search: <query>` and
the status bar reports the match count. Search is current-directory-only and
bounded by the 512-entry load limit. The focused acceptance mode is
`scripts/run-wayland-qemu.ps1 -FileManagerOnly -FileManagerSearchTest` or
`scripts/test-desktop-window-controls-qemu.ps1 -FileManagerSearch`.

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
## Desktop startup and default taskbar apps

The normal desktop session starts the compositor without opening the Welcome
test window. On a profile without saved taskbar pins, File Manager, System
Settings and Terminal are pinned in that order. Changing the pins saves the
selection in the existing two-slot store when `/data` is available. A saved
empty list remains empty. Without persistent storage, changes last for the
session. The QEMU acceptance profiles retain an explicit Welcome test window
and start with no default pins for existing focus and layout tests.

Run `scripts/test-desktop-launcher-grid-qemu.ps1 -DesktopShellBootTest
-FileManagerIconViewTest -DesktopContextTest` to exercise clean startup,
default taskbar launch, icon selection, launcher controls and desktop menus.
