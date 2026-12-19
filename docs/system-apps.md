# System application inventory

This inventory tracks the system programs requested for the OS desktop. A
component inside the compositor counts as a partial implementation until it
has its own complete user-facing workflow.

| Program | Current state | Remaining work |
| --- | --- | --- |
| File Manager | Read-only browser for volatile `/ext` and persistent `/data` when its system directory is available; starts at `/data` when mounted and has a volume switch. It enters directories, pages through up to 256 entries, previews up to 2 KiB, and can send a selected `.txt`, `.md`, `.log`, `.ini`, `.conf`, `.c`, or `.h` file up to 4 KiB through Desktop Session to its catalog-declared `text/plain` handler. A selected `.bmp` can be passed as a bounded read-only MemoryObject to the trusted wallpaper service; the app does not receive filesystem write authority. x86-64/AArch64 build evidence only; no runtime acceptance yet. | Additional MIME handlers and user defaults, larger documents, formats beyond bounded 24-bit BMP wallpaper import, and write/rename/delete workflows. |
| System Settings | Partial Settings mode in the shared Wayland system-app ELF; its 47-category directory covers the requested settings areas and marks each as partial or unimplemented. Existing controls cover selected keyboard, pointer, desktop, app-permission, driver, built-in wallpaper, and Dock visibility settings, `/data` and `/ext` capacity, and kernel ABI, architecture, online CPU count, RAM, and framebuffer resolution. The Dock can still open its app menu through Meta+Space while hidden. | Implement category-specific services and controls, add product version and CPU/firmware identity sources, storage usage/cleanup, and complete runtime acceptance. |
| Desktop Manager / Window Manager | Partial Wayland compositor and Desktop Session service. Provides titlebar move/resize/minimize/maximize/close, fullscreen, four workspaces, Alt+Tab, keyboard move/resize, Meta/Windows+Left/Right tiling, pointer edge tiling, and top-edge maximize. The compositor target builds; interactive QEMU acceptance for these recent changes is pending. | Configure/ack/commit transaction model, coordinated multi-window split tree, corner and sibling snapping, preview/resistance, multi-output work areas, and configuration UI. |
| Taskbar / Dock | Partial compositor-owned Dock and app menu. It groups top-level windows only for built-in apps verified by the App Manager, shows a group count, and activates/restores or minimizes the representative window. Unknown app windows remain separate. The app menu reads boot-catalog and persisted OS-native app rows through Desktop Session; Settings can persist visibility, and Meta+Space opens the app menu while hidden. | Pinned launchers, grouping installed third-party apps through trusted identity, grouped-window chooser, position, auto-hide, and accessibility coverage. |
| Task Manager | Separate catalogued system app. It lists compositor-visible windows grouped by App Manager instance, activates the selected window, and can force-quit another tracked app after a second confirmation. The Desktop Session broker authenticates the immutable Task Manager catalog identity, rejects attempts to terminate the caller itself, checks the snapshot generation, and keeps the App Manager endpoint private to the compositor. This is a GUI application list, not a complete process/resource monitor. | Headless processes, CPU and memory reporting, suspend/resume, per-process controls, and runtime acceptance. |
| Terminal | Partial Wayland OS command console. It lists the Desktop Session application directory, including persisted OS-native installs, launches an app by current catalog index, reports visible windows, activates or requests close for a selected window, shows UTC time using the shared 12/24 hour preference, and supports `help`, `echo`, `clear`, and `exit`. It receives only the Desktop Session endpoint; actions are brokered by the compositor. | PTY and terminal `ioctl` ABI, general shell/process execution, filesystem commands, line editing/history, and runtime acceptance. |
| Notification Center | Partial, catalogued system app. The catalog entry launches `/system/apps/notification-center` from the shared system-app ELF. Its window reads a compositor-owned notification snapshot, resolves each immutable app entry ID to its catalog display name, and can select a record with the pointer or arrow keys, dismiss one record, clear the bounded history, or refresh the snapshot. The trusted compositor accepts posts only from a catalogued Linux app with an explicit Settings `notifications.send` grant; requests are copied from a one-page read-only MemoryObject, title/body are bounded printable ASCII, history is capped at eight records, and each app is rate-limited to one post per second. Its shared Desktop Session endpoint is write-only for notification senders, and the compositor rejects their non-post operations after checking the App Manager process-group identity. A newly accepted post shows one passive banner for approximately five seconds; a newer post replaces it. The APPS Dock button shows a numeric unread badge capped at eight. Successfully fetching the Notification Center snapshot clears the badge and active banner; clearing history does the same. The badge is visible only while the Dock is shown on displays at least 120 by 120 pixels; the banner needs at least 96 by 112 pixels and is kept above the Dock. Banner text is limited by the compositor's small ASCII glyph set; unsupported printable characters render as periods and long text is clipped. History and unread state are in memory and lost at compositor/OS restart. No runtime acceptance has been run for this slice. | Persistence, actionable banner controls, richer text/glyph coverage, and runtime acceptance. |
| Login and Lock Screen | Missing. | User/account model, authentication, session startup, and secure lock flow. |
| Screenshot Tool | Partial: PrintScreen enters a compositor-owned region selection; drag and release saves a cropped BMP, Enter saves the full screen, and Escape/right-click cancels. Ctrl+PrintScreen captures the full screen directly. The compositor shows an on-screen save/error status and writes `/data/system/last-screenshot.bmp` when persistent storage is usable, otherwise `/ext/system/last-screenshot.bmp`. Build evidence only; no runtime acceptance. | Capture preview, save-location chooser, multiple screenshot files, and runtime acceptance. |
| Archive Manager | Partial read-only ZIP browser inside File Manager. It reads a bounded single-disk ZIP central directory and lists up to 256 stored/deflate members; member paths with traversal, absolute paths, backslashes, control bytes, or Unix special-file types are rejected. Build evidence only; runtime acceptance has not been run. | Nested-directory browsing, entry preview, extraction, ZIP64, multi-disk archives, encrypted entries, additional formats, and runtime acceptance. |
| Clock | Catalogued Wayland app displays the kernel realtime clock in UTC, follows the shared Settings 12/24-hour preference, and refreshes once per second. | Timezone selection, network time synchronization, alarms, and runtime acceptance. |
| Recorder | Missing. | Audio capture/playback services, permissions, and recorder UI. |
| Camera | Missing. | Camera device stack, capture service, permissions, and UI. |
| Image Viewer | Missing. Text Viewer is a separate text-only handler. | Image decoding, zoom/navigation, and generic open-handler routing. |
| VLC Media Player | Missing. VLC is not integrated. | VLC build/runtime integration, media device and codec support, and player UI. |
| Wallpaper | Settings selects four built-in compositor gradient presets. File Manager can import a user-selected uncompressed 24-bit BMP up to 8 MiB; Desktop Session checks and decodes it, persists the bytes in the inactive wallpaper slot, then writes the next two-slot settings record. The compositor renders the image with centered cover scaling. x86-64/AArch64 source evidence only; no runtime acceptance. | PNG/JPEG and other formats, user-selected crop position or fit mode, thumbnail preview, and runtime acceptance. |

The File Manager is a read-only browser over `/ext` and, when mounted, `/data`.
`/ext` is copied into RAM at boot; `/data` is the dedicated GPT volume described
in [system settings](system-settings.md). It shows seven entries per page and
retains at most 256 directory entries. It does not write, delete, rename, or
install files. The File Manager has read-only VFS rights, and neither extra
root authorizes `execve`; executable images still need the primary `/lib` root.

Selecting a `.zip` file opens a bounded read-only archive listing. The current
viewer accepts single-disk, non-ZIP64 archives smaller than 4 GiB, with at most
256 members and a central directory no larger than 1 MiB; it lists `store`
and `deflate` entries without decompressing their payloads. It rejects unsafe
member paths, encrypted or unsupported entries, and Unix special-file records.
It does not extract, preview, or open archive members, so uncompressed-size
metadata is display-only and is not checked against payload length or CRC.
This is an initial Archive Manager slice, not a general archive utility; code
has not yet been built or runtime-accepted on either ISA.

Persisted OS-native installs now enter the Desktop Session app directory through
a read-only App Manager snapshot. Only the kernel-designated compositor group
can request that snapshot. It contains stable entry IDs, app IDs, and display
names, and the compositor launches an installed row through App Manager with no
optional capabilities. Settings retains its separate user-confirmed install
and double-confirmed uninstall flow. This code path has not had runtime
acceptance yet.

The global scheduler thread table has a fixed capacity of 64 entries total,
including kernel and user threads. User-created threads are capped at 48
entries, so at least 16 table slots remain unavailable to user threads for
kernel work; global pressure, memory, and guarded-stack allocation can reduce
the available user slots further. Kernel threads still share the same 64-entry
global ceiling.
Each user process group is capped at 48 active threads, while the global user
quota remains authoritative across all applications. The per-CPU idle contexts
are embedded in CPU state and are not entries in this scheduler table. The App
Manager live instance table uses the same 48-entry ceiling; completed
exit-status history remains a separate bounded 64-entry ring. When the table
is full, thread creation fails until the reaper removes a dead thread entry.
These limits describe table capacity, not a promise that a machine can run
that many threads or applications.

The complete Settings category requirements and their implementation status
are tracked in [system-settings.md](system-settings.md).
Window manager, compositor, Dock/task model, and upstream reference design are
tracked in [window-manager-compositor-design.md](window-manager-compositor-design.md).
