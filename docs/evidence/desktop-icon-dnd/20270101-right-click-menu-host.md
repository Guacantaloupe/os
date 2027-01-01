# Desktop, File Manager and Dock right-click menu closure — 2027-01-01

## Scope

The desktop icon free layout and Wayland drag/drop code from 2026-12-31 is
unchanged by this pass.  This pass adds a shared, host-testable menu model
(`kernel/user/desktop_context_menu.h`) and wires the real actions behind the
menus.  Existing menu row order is preserved so accepted QMP pointer/keyboard
paths keep working.

## Menu contents and backends

- **Desktop background**: Refresh desktop, System Settings, File Manager, Add
  app shortcut, Open desktop folder, New folder, Arrange desktop icons, Paste,
  New text document, Open Terminal.
  - Paste reads a real selection (`text/uri-list` or
    `x-special/gnome-copied-files`) through `wl_data_source.send` and moves or
    copies the entries into `/data/home/Desktop` (or the destination folder for
    a folder icon).  Cut clears the source selection only after a complete
    move.
  - New text document opens File Manager at Desktop with its existing real New
    File editor.  Open Terminal launches the catalog Terminal application.
  - View/sort and per-page Display/Personalization deep links are omitted:
    desktop has no view/sort backend, and Settings has no app-launch page
    argument.  The existing System Settings entry remains.
- **Desktop application icon**: Open, Remove shortcut, Pin to Dock/Unpin from
  Dock.  Pin state comes from the real dock-pin record.
- **Desktop file/folder icon**: Open, Show in File Manager, Move to Trash, Cut,
  Copy, Paste, Rename, Properties.  Cut/Copy/Rename/Properties open File
  Manager with the entry selected and the real action active; Paste uses the
  same real selection reader.  A folder icon pastes into that folder.
  There is no separate desktop "Open with" chooser; Open uses the existing
  File Manager default-handler path.
- **File Manager item (modern UI)**: the legacy rows New folder, New file,
  Rename, Move to Trash, Copy, Cut, Paste, Open Trash, Compress to ZIP stay in
  positions 0-8.  Rows appended after them are Open, Open with default app,
  Refresh, Sort, View and Properties.  Open with default is enabled only for
  a single supported text/BMP file.  Disabled rows are drawn dimmed and are
  not dispatched.
- **File Manager empty area**: New folder, New file, Refresh, Sort, View,
  Paste (when the clipboard has files and the target is writable).  Item-only
  actions are not shown.  **File Manager sidebar**: Open, Refresh, Paste,
  New folder for the clicked place; actions that do not apply are dimmed.
- **Dock/taskbar window item**: Activate/restore window, Minimize (disabled
  when minimized), Close window, Show window group (when multiple windows),
  Pin/Unpin app.  **Dock app item**: Launch, Show window group, Pin/Unpin.
  The Start menu's existing right-click pin/unpin behavior is preserved; the
  model also records its Open and Pin/Unpin actions.
- **File Manager trash**: Restore, Delete permanently, Properties.
- The modern 15-row File Manager menu uses 10 design-unit rows to fit the
  320x180 scaled canvas; the compact/legacy menu keeps its accepted 12-unit
  geometry and row order.

## Host coverage (PASS)

- `scripts/test-desktop-context-menu-host.ps1` — menu action, order,
  enabled state, dynamic Pin/Unpin labels, omitted desktop actions, File
  Manager empty/sidebar/trash menus, and Dock/Start menu models.
- `scripts/test-file-manager-modern-ui-host.ps1` — added right-click sidebar
  command assertions; existing pointer/layout/render tests still pass.
- `scripts/test-desktop-file-drag-host.ps1` — added Cut/Copy/Rename/
  Properties/New File pending-action validation coverage.
- `scripts/verify-gates.ps1 -Gate host-desktop` — 16 steps PASS; summary
  `build/validation/host-desktop/20270101-003653/summary.json`.
  `desktop-context-menu` is registered in `config/validation-gates.json`.

## Builds

- x86-64 and AArch64 `scripts/build-wayland-framebuffer-demo.ps1` builds of
  `os-wayland-framebuffer-demo.elf`, `os-wayland-welcome.elf` and
  `os-wayland-input-method.elf` pass after the menu changes.
- `scripts/build-wayland-framebuffer-demo.ps1` now builds the Desktop menu
  actions into the compositor; no other subsystem was modified.

## QMP preparation

`scripts/run-wayland-qemu.ps1` now adds right-click verification to the
`DesktopFileDndResumeTest` phase after the persisted drag state check:

1. desktop empty-area menu and screenshot;
2. desktop application-icon menu at the saved Settings position and
   screenshot;
3. File Manager item menu (first card / Desktop), Refresh via the modern
   menu key, screenshot;
4. File Manager empty-area menu, Refresh, screenshot;
5. File Manager sidebar menu, screenshot;
6. Dock window-item menu, then Activate window through the new keyboard
   navigation, and screenshot.

Screenshots are written beside the serial log as
`*.desktop-background-menu.ppm`, `*.desktop-icon-menu.ppm`,
`*.file-item-menu.ppm`, `*.file-empty-menu.ppm`, `*.file-sidebar-menu.ppm`
and `*.dock-window-menu.ppm`.

The QMP run was not started in this pass because the single QEMU slot was in
use by the Windows app-install smoke.  The menu checks use the same disk after
the drag phase; there is no fake action in the menu: every enabled entry maps
to the real compositor/File Manager path described above.

`scripts/test-desktop-file-dnd-qemu.ps1 -StageOnly -KernelImage
build/desktop-icons-dnd-kernel-x86/kernel.elf -DesktopBuild
build/desktop-icons-dnd-x86_64` staged all four phases with the new checks:
run `20270101-003543-254`, fresh disk
`build/desktop-file-dnd-qemu/20270101-003543-254/data-gpt.img`, state file
`.../desktop-free-state.txt`.  No QEMU was started.

## Prior QMP run status from this task

The 2026-12-31 23:51 QMP run passed `DesktopIconFreeTest` and
`DesktopIconFreeResumeTest`, and the 2027-01-01 00:20 rerun again passed both
free-position phases.  In the 00:20 run the File Manager selected the correct
third card (`notes.txt`), started the drag and logged a real
`text/uri-list` source, but the desktop drop did not receive the gesture:
the QMP relative pointer batch lagged behind the File Manager's drag repaint
and the drop landed at local `802,52` still inside the File Manager window.
That run therefore does not prove the desktop URI-list read succeeded.  The
QMP drag now uses 40-pixel steps with a 180 ms gap and a 900 ms settle
(plus 500 ms before release), and the desktop drop target is the empty strip
just above the File Manager window at the same x as the notes card.  The
four-phase run still needs a free QEMU slot.

## Remaining limits

- No desktop view/sort action and no per-page Settings deep link (no backend).
- No desktop `Open with` application chooser; Open uses the existing default
  handler path.
- Desktop Cut/Copy/Rename/Properties deliberately open File Manager to perform
  the operation with its existing real UI; they are not in-place desktop
  dialogs.
- No application Save As/open file chooser, undo/redo, transfer progress UI or
  interactive conflict dialog.
- AArch64 runtime/QMP remains unverified.
