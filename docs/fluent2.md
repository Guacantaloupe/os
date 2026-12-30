# Fluent 2 design foundation

The OS is moving its shell and built-in apps to a small Fluent 2 token set.
This is a foundation, not a complete WinUI/Fluent 2 control toolkit yet.

## Implemented

- `kernel/user/fluent2_tokens.h`
  - light and dark neutral palettes
  - brand, danger, selected, disabled, warning and success surface roles
    with matching foreground `on_*` colors
  - radius tokens: 4, 8 and 12 px
  - spacing tokens
  - type scale tokens: 12, 14, 20, 28 and 40 px
  - alpha composition helper
- `OS_DESKTOP_DWM_FLUENT2` window theme in `kernel/user/desktop_dwm.h`
  - 8 px window corners
  - neutral Mica-like caption
  - accent frame around the active window
  - light and dark variants
  - real Mica caption backdrop: a 3x3 blur sampled from the cached
    wallpaper, written under the translucent caption tint
- Settings theme page now exposes `FLUENT 2` alongside Win11, Win10 and Win7.
- Built-in app surfaces use the Fluent 2 dark neutral palette: canvas, layer,
  control, brand, selected, disabled, danger and text colors.
- Fluent 2 desktop context and window menus use a rounded Acrylic material:
  a snapshot of the composited scene is blurred, then an alpha-blended tint
  and Fluent 2 stroke are drawn over it. Both menus resolve their surface,
  border, text and accent-aware hover colours from
  `kernel/user/fluent2_shell.h`, so light mode uses the light Acrylic tint,
  stroke and text roles instead of the legacy dark shell colours.
- The Fluent 2 window/task switcher and keyboard move/resize hint use the
  shared `fluent2_shell.h` overlay style. Light mode selects the light
  layer/stroke/text roles, dark mode keeps the legacy slate roles, and the
  active switcher row follows the desktop accent. Non-Fluent themes and the
  existing square panel geometry are unchanged.
- The Fluent 2 Dock and Dock launcher use scene-sampled Acrylic surfaces
  with translucent tints.
- Host-tested control drawing library in `kernel/user/fluent2_controls.h`:
  rounded fill/stroke, button, toggle, slider, checkbox, radio, progress bar,
  progress ring, TextBox, ComboBox, ListItem, Tooltip, InfoBar, MenuFlyout,
  NavigationView
  and focus ring. Settings now uses it for the THEME window-style/Light-Dark
  buttons, the COLOR accent buttons, the settings directory's navigation pane,
  selected row and PREV/NEXT buttons, the Sideload warning bar and the Dock
  visibility/auto-hide actions; selected buttons, the navigation selection and
  Dock actions follow the desktop accent. The
  Dock hover tooltip uses the Tooltip control under the Fluent 2 theme, the
  File Manager path/search field uses the TextBox chrome when not editing
  (the existing selection highlight is preserved while editing), and the
  Settings Clock Format control uses the ComboBox chrome, the System Hardware
  Info page uses the ProgressRing for RAM usage. File Manager's right-click
  actions menu and Settings' right-click menu (BACK, REFRESH, OPEN SELECTED and
  LIGHT/DARK) use pointer-anchored MenuFlyouts with hover rows. The Fluent 2
  Dock, Dock launcher, status area and tooltip select light or dark Dock tokens
  from the current DWM mode. Other pages and apps are still pending.
- Host tests: `scripts/test-fluent2-theme-host.ps1`,
  `scripts/test-fluent2-controls-host.ps1` and
  `scripts/test-fluent2-shell-host.ps1` (shell flyout and overlay tokens,
  accent rows and contrast). Shell menu light-mode evidence:
  [fluent2-shell-flyout-light.md](evidence/fluent2-shell-flyout-light.md);
  shell overlay evidence:
  [fluent2-shell-overlays-light.md](evidence/fluent2-shell-overlays-light.md).
- Built-in apps with a Desktop Session endpoint can read `GET_DWM_DARK`; SET
  remains Settings-only. Settings, File Manager, Task Manager, Terminal,
  Notification Center, Clock, Text/Image Viewer and Clipboard Example remap
  their palette/backgrounds to the light tokens when Light is selected and
  choose light or dark text per label from its current background. Clock
  reaches the same Desktop Session endpoint through its time-format handle;
  Text/Image Viewer and Clipboard Example receive a narrow
  `OS_APP_CAPABILITY_APPEARANCE_READ` handle (`--appearance-endpoint=`) and
  catalog generation 15. For data handlers, the data capability stays at
  handle 0 and the appearance endpoint is installed at handle 1. The Dock,
  launcher, status area, tooltip, desktop context menu, window actions menu,
  window switcher and keyboard move/resize hint now follow light/dark; the
  notification banner, Dock group selector and window snap picker still use
  legacy dark shell colours.
- QEMU Settings acceptance selects the Fluent 2 window theme and Light mode,
  requires `Settings: DWM window theme changed to fluent2`, and verifies
  `Wayland app: light palette active (Settings)`, `(File Manager)`, `(Clock)`
  and `(Clipboard Example)`. The Image Viewer handoff acceptance also observes
  `(Image Viewer)`. The File Manager and Settings acceptances verify
  `<app>: context menu opened` / `closed` for a right-click. The pointer
  acceptance also verifies `Fluent 2 Dock light palette applied` and
  `Fluent 2 Dock launcher light palette applied`.

## Not yet implemented

- light mode for the notification banner, Dock group selector and window snap
  picker; the Dock, launcher, status area, tooltip, two shell menu flyouts,
  window switcher and keyboard interaction hint now follow the selected
  light/dark mode
- QEMU pixel or screenshot acceptance for the light-mode shell menus and
  overlays; the current evidence is the host style tests plus the x86-64
  compositor build
- integration of the control library beyond the current Settings and File Manager controls
- full ListView behavior and the remaining Fluent 2 control families;
  TextBox/ComboBox/ListItem/Tooltip/InfoBar/MenuFlyout/NavigationView currently
  provide chrome only
- focus rings and keyboard focus styling across every control
- elevation/shadow tokens for cards, flyouts and dialogs
- Acrylic currently covers desktop context/window menus, the Dock and the dock
  launcher; the default Windows 11-style Start menu applies the same scene-blur
  Acrylic under the default Windows 11 theme and under Fluent 2. Other flyouts
  and third-party surfaces still need it
- Mica/Acrylic use a coarse 3x3 wallpaper sample, not a cached low-resolution
  blur or full-window material
- Fluent icon font and the full Segoe/Fluent icon set
- connected animations, page transitions and motion tokens
- complete DWM/theme integration across third-party app surfaces

The current work establishes the token and palette layer that the later
control implementations should consume.

## Planning documents

- [Fluent 2 app theme propagation](fluent2-app-theme-plan.md)
- [Fluent 2 materials and Dock](fluent2-materials-plan.md)
- [Complete user-facing 3D stack](3d-stack-plan.md)
- [VirtIO-GPU 2D completeness gaps](virtio-gpu-2d-gaps.md)
