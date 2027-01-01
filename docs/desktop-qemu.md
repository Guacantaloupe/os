# Desktop session in QEMU

From the repository root, run the following command to build and open the
x86-64 desktop in QEMU.

```powershell
.\scripts\run-desktop.ps1
```

The desktop starts without a test window. Use the taskbar or Meta+Space to
launch applications; a bare Windows/Meta key tap also toggles the launcher.
Meta+E opens File Manager, Meta+D toggles Show Desktop, Meta+I opens Settings,
Meta+A opens Notification Center, Meta+Up toggles maximize/restore, Meta+Down
restores a maximized window or minimizes it, and Meta+Tab cycles windows in the
task switcher overlay (Meta+Shift+Tab reverses). The task switcher stays visible
while Meta is held and is dismissed when the last Meta key is released without
Alt held; Alt+Tab keeps its own Alt-release dismissal. Double-clicking a window
title bar toggles maximize/restore.
Closing the QEMU window ends the
session. The script builds the kernel and desktop from the current source tree
and uses the available base ESP and build prerequisites.

The Meta+I Settings shortcut has a focused QEMU acceptance profile:
`scripts/run-wayland-qemu.ps1 -FileManagerOnly -SettingsShortcutTest` with a
data disk, or the wrapper
`scripts/test-desktop-window-controls-qemu.ps1 -SettingsShortcut`. The test
injects Meta+I after File Manager focus and waits for the app-manager Settings
launch, the Settings window, and Settings keyboard focus. The base ESP must
contain Win32 smoke modules that match the current kernel.

The modern Settings application has its own QMP acceptance profile:
`scripts/test-settings-modern-qemu.ps1` (or
`scripts/run-wayland-qemu.ps1 -FileManagerOnly -DesktopShellBootTest
-SettingsModernTest` with a fresh data disk). It confirms the first-run
Settings desktop shortcut, opens Settings with Meta+I, checks the 960x620
two-pane window, the initial `Settings modern first frame: nav_scroll=600
selected=0` marker, wheel/navigation/search behavior (using runtime
`Settings modern nav scroll=...` markers), Display and Theme pages, Alt+F4
close plus desktop-shortcut reopen, and saves cropped client-window QMP
captures next to the serial log. Use `-StageOnly` on the wrapper to build and
verify the ESP and print the exact QEMU command without starting QEMU. The
compact acceptance path is unchanged; `-SettingsCompactUi` forces the compact
marker for an explicit regression such as
`-FileManagerOnly -SettingsShortcutTest -SettingsCompactUi`.

The Meta+A Notification Center shortcut also has a focused QEMU acceptance
profile:
`scripts/run-wayland-qemu.ps1 -FileManagerOnly -NotificationShortcutTest` with
a data disk, or the wrapper
`scripts/test-desktop-window-controls-qemu.ps1 -NotificationShortcut`. It injects
Meta+A after File Manager focus and waits for the app-manager Notification
Center launch, the Notification Center window, and its keyboard focus. The same
base-ESP requirement applies.

File Manager search and name sorting have a focused QEMU acceptance profile:
`scripts/run-wayland-qemu.ps1 -FileManagerOnly -FileManagerSearchTest` with a
data disk, or the wrapper
`scripts/test-desktop-window-controls-qemu.ps1 -FileManagerSearch`. The test
creates `alpha` and `beta` through the File Manager menu, opens search with
Ctrl+F, types `alpha`, presses Enter, and waits for
`File Manager: search query=alpha path=/data/home matches=1`; it then uses
Ctrl+L and Enter to re-enter the same directory and waits for
`File Manager: search cleared path=/data/home`. Ctrl+F opens the
address-row search editor; Enter applies an ASCII case-insensitive substring
filter to the current directory's loaded entries, Escape cancels editing, and
successful navigation clears the query. The address row shows `Search: <query>`
and the status bar shows the match count. Search is not recursive and is applied
after the 512-entry load bound. The same base-ESP requirement applies.

The same acceptance profile now also checks name sorting. File Manager displays
a top-bar `Sort` / `Name A-Z` / `Name Z-A` control (click to cycle); from the
keyboard, Ctrl+Shift+S cycles the same modes. After clearing the search, the
QMP test injects Ctrl+Shift+S twice and waits for
`File Manager: sort mode=name_asc path=/data/home entries=2 first=alpha last=beta`
and `File Manager: sort mode=name_desc path=/data/home entries=2 first=beta last=alpha`.
Sorting is applied after search filtering and places directories first. The
nine modes are directory order, Name A-Z, Name Z-A, Size 0-9, Size 9-0,
Ext A-Z, Ext Z-A, Date 0-1 and Date 1-0; name and extension comparisons use
ASCII case folding with the original name as a stable tie-breaker, size modes
compare each entry's `st_size`, and date modes compare `st_mtime` (both fall
back to name order for ties). Extension modes compare the text after the last
`.` (dotfiles and names without a dot use an empty extension) and fall back to
name order when extensions match. The date labels are `Date 0-1` (oldest
first) and `Date 1-0` (newest first). The default
mode preserves directory enumeration order; the mode is per File Manager
instance and is not persisted. Width/height below 480x270 hides the top-bar
control, but the keyboard shortcut remains available. The QMP path covers the
shortcut; the top-bar click shares the same toggle function but is not
separately mouse-tested.

The size/extension/date-sort acceptance data disk is seeded with a hidden
`/data/.fixtures` directory containing 10-, 20- and 30-byte files
(`small-10.txt`, `medium-20.log`, `large-30.bin`) with mtimes 1000000000,
1000000100 and 1000000200 respectively. The seed tool's manifest accepts an
optional fifth decimal Unix-seconds mtime field on `F` lines and applies it to
atime/mtime/ctime. After the name-sort and hidden-file checks, the search
profile navigates there with Ctrl+L and two Ctrl+Shift+S presses, requiring
`File Manager: sort mode=size_asc path=/data/.fixtures entries=3 first=small-10.txt last=large-30.bin`
and
`File Manager: sort mode=size_desc path=/data/.fixtures entries=3 first=large-30.bin last=small-10.txt`.
Two further presses require
`File Manager: sort mode=ext_asc path=/data/.fixtures entries=3 first=large-30.bin last=small-10.txt`
and
`File Manager: sort mode=ext_desc path=/data/.fixtures entries=3 first=small-10.txt last=large-30.bin`.
Two more presses require
`File Manager: sort mode=date_asc path=/data/.fixtures entries=3 first=small-10.txt last=large-30.bin`
and
`File Manager: sort mode=date_desc path=/data/.fixtures entries=3 first=large-30.bin last=small-10.txt`.
Directory refresh now performs a `stat()` per entry to populate size and mtime,
which adds cost for large directories; sorting still has no file-type-category
modes, date sorting uses one-second `st_mtime` values (no subsecond/timezone
display), and extension sorting is based only on the suffix. The desktop base
ESP used for this run had its `kernel32.dll` and Win32 smoke refreshed to the
current ABI before running, because the current kernel's Win32 enumeration and
time record layouts are newer than the older base modules.

The same File Manager search profile ends by selecting the first date-sorted
fixture with Home, opening the actions menu with M and P, and waiting for
`File Manager: properties name=large-30.bin type=File size=30 B modified=2001-09-09 01:50 UTC attributes=Visible, Writable`
and its `/data/.fixtures/large-30.bin` path marker. It saves a
`<serial>.file-properties.ppm` screenshot, closes with Enter, reopens and closes
with Escape, then opens the menu again and clicks the bottom-row P PROPERTIES
target before closing the panel with a pointer click. This verifies Properties
from a read-only location and both Enter/Escape and pointer closure. The test is
run twice by the `file-manager-properties` gate.

File Manager also displays a top-bar `Hidden` / `Hidden*` control (click to
toggle); Ctrl+H cycles the same state. By default, names beginning with `.`
(including `.os-trash`) are hidden, while `.` and `..` are always skipped.
Showing them includes the dotfiles in the current directory and applies the
current name sort, if any. Toggling clears the selection, returns to the first
page and logs
`File Manager: hidden mode=shown|hidden path=... entries=... first=... last=...`.
The search acceptance test now creates `.hidden` through the File Manager menu,
checks that search still reports one match and sorting still sees two entries,
then injects Ctrl+H after the descending-name sort and waits for
`File Manager: hidden mode=shown path=/data/home entries=3 first=beta last=.hidden`
and, after a second Ctrl+H,
`File Manager: hidden mode=hidden path=/data/home entries=2 first=beta last=alpha`.
This is dotfile-based visibility rather than the Windows hidden attribute; the
top-bar click shares the toggle function but is not separately mouse-tested.

The task switcher has a focused QEMU acceptance profile:
`scripts/run-wayland-qemu.ps1 -AltTabOnly` or the wrapper
`scripts/test-desktop-window-controls-qemu.ps1 -AltTab`. The test starts two
isolated Welcome clients, sends three Alt+Tab cycles and releases Alt, then
sends one Meta+Tab cycle and releases Meta. It requires four focus-cycle
markers, focus-entry callbacks from both clients, both dismissal markers
(`Wayland task switcher dismissed on Alt release` and
`Wayland task switcher dismissed on Meta release`), and
`Wayland Meta+Tab task switcher cycle`. Meta+Tab reuses the window-list
switcher rather than a persistent thumbnail Task View; mouse/Enter selection,
previews, pinning, reverse Shift+Meta+Tab and user-configured Meta+Tab
precedence are not separately runtime-tested. The same base-ESP requirement
applies.

The default writable data image is `build/desktop-session/data-gpt.img`.
It is created once and reused across sessions. To use a different existing
image, pass `-DataDisk <path>`. QEMU writes to that image, so do not attach it
to two running sessions at the same time.

Use `-ReuseBuild` to skip rebuilding after a successful run. Use `-Headless`
to check that the desktop starts without opening a QEMU window. Serial logs
are written under `build/qemu-x86-desktop-session-*.log`.

## Desktop shortcuts

The desktop starts with a File Manager shortcut. Right-click an empty area and
choose **Add app shortcut** to select a built-in or installed OS application.
Click an icon to select it, double-click or press Enter to open it, or drag it
to a free position. Dragging follows the pointer, shows the selected icon and a
snapped target outline, snaps to an 8-pixel lattice, stays above the dock, and
moves to the nearest free position when the drop would overlap another icon.
A drop on the legacy grid cell of an empty slot maps to that slot and keeps the
old `Desktop shortcut moved A to B` behaviour. Right-click an application icon
for Open, Remove shortcut and Pin/Unpin from Dock. Right-click a file/folder for
Open, Show in File Manager, Move to Trash, Cut, Copy, Paste, Rename and
Properties; Cut/Copy/Rename/Properties open File Manager with the real item
action active, and Paste reads the real file clipboard. Arrow keys move the
selection, Delete removes the shortcut, and Escape clears selection. Removing a
shortcut leaves the application installed. The empty-area menu adds Paste, New
text document and Open Terminal to the existing Refresh, System Settings, File
Manager, Add app shortcut, Open desktop folder, New folder and **Arrange desktop
icons** entries.

The layout is saved in two checksummed records under `/data/system` when the
data volume is available, with `/ext/system` as the fallback when `/data` is
absent; without either directory changes last for the current session.
The record version is 2 and includes each icon's free x/y beside its identity;
version 1 records migrate with entries intact and grid-default positions. The
compositor logs `Desktop icon position slot=... x=... y=...` for every restored
icon and clamps/re-resolves positions after an output-size change. Files and
folders in `/data/home/Desktop` appear as desktop icons. If the data home is
unavailable, the desktop uses `/ext/home/Desktop`. Right-click an empty area to
open the desktop folder, create a folder/file, or paste the file clipboard.
Right-click a file or folder to open it, reveal it in File Manager, move it to
Trash, or start Cut/Copy/Rename/Properties in File Manager. Hidden entries and
symbolic links are not displayed. There are 64 shared slots
for files and shortcuts. Opening a regular file uses the available native
handlers, and unsupported files are selected in File Manager.

Desktop files can be dragged onto a File Manager window: the compositor starts
a real data-device drag offering `text/uri-list`; the File Manager lights the
folder card under the pointer and moves the file there. Dragging File Manager
items onto the desktop background (or a desktop folder icon) moves them into
`/data/home/Desktop` (or that folder). Same-directory drops are no-ops and an
existing destination name is never overwritten.

Run `.\scripts\test-desktop-icon-layout-host.ps1`,
`.\scripts\test-desktop-icon-positions-host.ps1` and
`.\scripts\test-desktop-file-drag-host.ps1` for free-position/policy logic.
Run `.\scripts\test-desktop-icons-qemu.ps1` for creation, legacy drag,
double-click, removal and recovery across three boots, and
`.\scripts\test-desktop-files-qemu.ps1` for file opening, movement, trash and
recovery. `.\scripts\test-desktop-file-dnd-qemu.ps1 -StageOnly` prepares the
fresh-`/data` QMP wrapper for free-position persistence, both drag directions
and right-click checks. The resume phase additionally opens the desktop
empty-area and icon menus, File Manager item/empty/sidebar menus and the Dock
window menu, saves screenshots, and exercises Refresh and Activate window
through the real menu key path. The menu model is covered by
`.\scripts\test-desktop-context-menu-host.ps1`. The final four-phase QMP run
`20270101-013923-917` passed, including the new right-click checks; the
File Manager -> desktop drop read the real URI list and moved notes.txt into
Desktop, and outbox.txt moved into Archive. The menu screenshots were
re-captured with a 600 ms settle and are available next to
`build/qemu-x86-wayland-file-manager-desktop-menu-shots.log` (PPM and PNG).
