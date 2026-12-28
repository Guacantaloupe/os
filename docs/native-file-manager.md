# Native File Manager

The system File Manager opens the persistent `/data/home` directory when an OS data volume is available. The fallback `/ext/home` resides on the volatile boot volume and is lost at reboot. The supervisor creates these directories when the volumes mount.

## Using the file manager

- File Manager opens at 800 × 480 pixels. The icon grid uses four columns at
  widths of 800 pixels or more and three in smaller icon-view windows.
- In a window at least 480 × 270 pixels, the default icon view selects an item
  with one click and opens it with a double click or Enter. Arrow keys move
  through the grid. The toolbar view control and Ctrl+1 / Ctrl+2 switch between
  list and icon views. Narrow windows and archive previews use the list layout.
- In list view, click an item to open it. Use the arrow keys to select an item
  and Enter to open it.
- A BMP preview offers **Open Viewer (O)** and **Set as Wallpaper**. Text
  previews offer **Open with Text Viewer**. Desktop Session selects the handler
  configured in Settings under Default Apps or File Associations.
- Wide windows show a Places sidebar with Home and the available volumes. Click a
  place to navigate there, or use Alt+Home to return to Home. Alt+Left and
  Alt+Right traverse the directory history. Narrow windows retain the compact
  layout.
- Select **ACT**, press **M**, or right-click an item or empty file area to
  open the actions menu. The menu is a Fluent 2 flyout anchored at the pointer,
  with hover rows and a separator before Properties; Escape or a click outside
  closes it.
- Create a folder or an empty file, rename the selected item, or move it to Trash. Enter confirms and Escape cancels. F2 renames and Delete opens the confirmation.
- The actions menu accepts keys 1 through 9. Name editing supports typing and Backspace.
- Select **P PROPERTIES** on the actions menu's bottom row or press **P** to open a
  read-only Properties panel for the single selected item. It shows Name, Location,
  Type, Size (human-readable; folder size is not calculated), Modified in UTC, and
  the Hidden/Read-only attributes where a mode is available. Properties works in
  read-only locations and Trash; Enter, Escape, or a mouse click closes it and keeps
  the selection. Multi-item properties and recursive folder sizes are not supported.
- Copy, cut and paste the selected item with the actions menu or Ctrl+C, Ctrl+X
  and Ctrl+V. Copies include directory contents and run in a worker thread.
  Click Cancel or press Escape during a copy to cancel it. The destination is published only
  after copying finishes. A destination that already exists is left unchanged.
  Cutting across volumes copies and verifies the tree before removing the source.
  Cancel is available until publication. If source cleanup encounters a change
  or error, the destination is retained and the manager reports a partial move.
- Open Trash from Places or action 8. Open an item to restore it to its original location. Delete in Trash permanently removes the selected item and its contents after confirmation. Restoring and renaming refuse to replace an existing destination.
- Open a ZIP to browse its entries. Select **Extract all** or press E, then
  confirm to create a sibling folder named `<archive>.extracted`. Extraction
  runs in a worker thread. Press Escape or select Cancel while it is running.
  An existing destination is left unchanged.
- Select a file or folder and choose **Compress to ZIP** or press 9 in the
  actions menu to create `<name>.zip` in the same folder. Compression runs in
  a worker and can be cancelled with Escape or Cancel. Existing archives are
  never replaced.

The kernel grants the built-in File Manager write access to `/data/home` and `/ext/home`. Other locations remain browse-only. The current home directories are shared; per-user ownership and permissions are still pending. Each home has a private `.os-trash` directory. Trash supports regular files and directories, and recursive permanent deletion does not follow symbolic links. Deletion has a depth limit of 32. The `/ext` volume is volatile. File selections use the standard Wayland clipboard with `text/uri-list` and `x-special/gnome-copied-files`. Select items with Ctrl+click, extend a range with Shift+click or Shift+arrow,
and select the current directory with Ctrl+A. Selection spans pages and is
bounded by the 256 entries loaded by File Manager. Copy, cut, paste, move to
Trash, restore and permanent deletion operate on the selected items. Rename
and ZIP creation require one item. A batch reports successful and failed
counts and never replaces an existing destination. A cut selection is
cleared after any successful move, including a partial batch.

The URI-list format represents a copy. The GNOME format also carries the
cut operation. Both formats support up to 256 normalized local paths. Copying symbolic links or special files reports an error. Copies do not preserve metadata. Cross-volume moves preserve ordinary permission bits and reject special mode bits. Ownership and timestamps are not preserved.

The built-in handlers receive a bounded, read-only MemoryObject containing
the selected file. Text handoff accepts up to 4 KiB. BMP handoff accepts up to
8 MiB and the viewer supports uncompressed 24-bit images up to two million
pixels. The viewers receive no file-browsing authority. Other formats and
installed-app file associations remain unavailable.

In Image Viewer, use the zoom buttons or mouse wheel to change magnification.
The `=` and `-` keys zoom in and out, `0` restores fit, and the arrow keys pan
the magnified image. Zoom is relative to the fitted view.

## Verification

`scripts/test-desktop-image-viewer-qemu.ps1` opens a multi-page BMP and a text
file in their respective viewers, checks the BMP framebuffer colors during zoom
and pan, and verifies focus returns to File Manager. `scripts/test-desktop-default-handlers-qemu.ps1`
checks selection, reboot recovery and reset for both supported types.

`scripts/test-desktop-file-history-qemu.ps1` also clicks the Places entries and
checks navigation to the data volume, local volume, and Home.

`scripts/test-desktop-file-trash-qemu.ps1` creates an isolated data volume and
checks moving, restoring, and permanently deleting files and directories through
the desktop. Pass `-KernelImage` to use an existing compatible kernel.

`scripts/test-desktop-file-transfer-qemu.ps1` checks recursive copying, destination
collision handling, staging cleanup and moving an item in an isolated data volume.
Pass `-CrossWindow` to verify copy and cut between two File Manager windows using
the Wayland clipboard. `scripts/test-desktop-file-clipboard-host.ps1` checks URI
encoding and rejection of malformed or unsafe selections.

The transfer QEMU test also cancels a copy after its first read and checks that
the source remains intact, the destination is absent and staging files are
removed. It exercises moves between `/ext` and `/data` and checks source
changes before and after publication. Same-volume moves use an atomic rename.
Cross-volume moves compare file contents before publication and again before
source removal. A failure after publication can leave some source entries in
place. The manager reports this as a partial move. Concurrent filesystem changes
can still race with path-based removal. Directory durability across power loss
has not been verified.

The Linux `SCM_RIGHTS` implementation supports regular files and pipe endpoints.
Other descriptor types remain unsupported. Pipe references remain alive while
queued and are released when the message is discarded.

ZIP extraction accepts stored and deflated entries in single-disk, non-ZIP64
archives. It checks local headers, entry names, lengths and CRC32, rejects
special files and unsafe paths, and publishes a completed staging directory
with a no-replace rename. Failed or cancelled operations remove their staging
directory when possible and report cleanup failures. Limits are 256 entries,
64 MiB per file, 128 MiB total expanded data, 512 MiB archive size and 32 path
components. Archive permissions, timestamps and symbolic links are not restored.
The extracted files are synced before publication. Directory durability across
power loss is not yet guaranteed.

ZIP creation recursively includes regular files and directories using deflate
and CRC32. It requires valid UTF-8 names and applies the same entry, file-size,
total-size and depth limits as extraction. Symbolic links and special files are
rejected. The output is synced in a temporary sibling file and published with
a no-replace rename. Failed or cancelled operations remove the temporary file
when possible. Original timestamps and permissions are not preserved.

Run `scripts/test-desktop-zip-qemu.ps1` for x86-64 QEMU coverage of creation,
extraction, cancellation, destination collisions, corrupt payloads and nested
navigation.

Build the kernel and the Wayland desktop for the target architecture, then run the x86-64 QEMU interaction test with the corresponding images.

```powershell
scripts/run-wayland-qemu.ps1 -FileManagerOnly -StageLabel file-manager-test `
  -KernelImage build/native-home-kernel-x86/kernel.elf `
  -CompositorImage build/native-home-x86/os-wayland-framebuffer-demo.elf `
  -WelcomeImage build/native-home-x86/os-wayland-welcome.elf
```

PowerShell uses backticks for line continuation. The test opens the File Manager through the launcher and exercises file creation, renaming, deletion, folder creation, and deletion. It requires an empty volatile home directory before sending edits. The Linux mlibc smoke tests also exercise `renameat2` with an existing target, invalid flags, and a successful rename on both architectures.

## Multi-selection verification

Run `scripts/test-desktop-file-selection-host.ps1` for selection ranges and
toggles. Run `scripts/test-desktop-file-multiselect-qemu.ps1` for pointer and
keyboard selection, batch transfer, trash and restore, and cross-window paste.

The address field can be clicked or focused with Ctrl+L or Alt+D. Enter an
absolute path under `/data` or `/ext` and press Enter to navigate. Escape
cancels editing. The field supports cursor movement, Home, End, Delete,
Backspace and Ctrl+A. Paths with traversal or empty components are rejected.
