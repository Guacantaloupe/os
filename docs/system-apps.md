# System application inventory

This inventory tracks the system programs requested for the OS desktop. A
component inside the compositor counts as a partial implementation until it
has its own complete user-facing workflow.

| Program | Current state | Remaining work |
| --- | --- | --- |
| File Manager | Browses volatile `/ext` and persistent `/data` when available, with Places, directory history, bounded text and 24-bit BMP previews, viewer handoff and wallpaper import. Create, rename, delete, recursive copy, and same-filesystem move passed x86-64 QEMU tests. A read-only Properties panel for one selected item shows name, location, type, human-readable size, UTC mtime and available visibility/write attributes; it works in read-only locations and Trash and closes on Enter, Escape or click. The Wayland clipboard supports one local item across windows. See [Native File Manager](native-file-manager.md). | Additional MIME handlers, larger documents, broader formats, metadata preservation, editable attributes, multi-item properties and cross-filesystem moves. |
| System Settings | Partial Settings mode in the shared Wayland system-app ELF; its 47-category directory covers the requested settings areas and marks each as partial or unimplemented. Existing controls cover selected keyboard, pointer, desktop, app-permission, driver, built-in wallpaper, and Dock visibility settings, `/data` and `/ext` capacity, and kernel ABI, architecture, online CPU count, RAM, and framebuffer resolution. The Dock can still open its app menu through Meta+Space while hidden. | Implement category-specific services and controls, add product version and CPU/firmware identity sources, storage usage/cleanup, and complete runtime acceptance. |
| Desktop Manager / Window Manager | Partial Wayland compositor and Desktop Session service. Provides titlebar move/resize/minimize/maximize/close, fullscreen, four workspaces, Alt+Tab, keyboard move/resize, Meta/Windows+Left/Right tiling, pointer edge tiling, and top-edge maximize. The compositor target builds; interactive QEMU acceptance for these recent changes is pending. | Configure/ack/commit transaction model, coordinated multi-window split tree, corner and sibling snapping, preview/resistance, multi-output work areas, and configuration UI. |
| Taskbar / Dock | Partial compositor-owned Dock and app menu. It groups top-level windows using App Manager identity, shows a group count, and activates/restores or minimizes the representative window. Unknown app windows remain separate. The app menu reads built-in and installed OS-native apps. Click PIN/PINNED, right-click a row, or press F2 on the selected result to toggle a pinned launcher. Pinned apps remain available after their windows close. Two checksummed records under `/data/system` preserve pin order across restarts when the data volume is available. Settings can persist Dock visibility, Meta+Space opens the app menu while hidden, and a bare Windows/Meta key tap toggles the launcher. | Grouped-window chooser, position, auto-hide, and accessibility coverage. |
| Task Manager | Separate catalogued system app. It lists all App Manager-tracked application and system-service instances, including instances with no compositor window, and attaches window title/active state from the window catalog by instance ID. List rows show the catalog name (installed names resolved through the Desktop Session app catalog); a selected-row detail line shows the opaque instance ID, process-group ID and RUN/EXIT state, CPU time, thread count and mapped memory. The header shows used/total kernel RAM and the online CPU count. CPU time is real scheduler tick accounting at 100 Hz: every thread accumulates its own ticks, and the process total is the shared group counter charged on every timer tick while the group runs on any CPU (including kernel time executed on behalf of the process). Thread count is the number of live user threads in the group. Memory is the number of present user pages in a live member's address space found by a page-table walk (ELF image, stack, heap, mmap and shared MemoryObject mappings; shared pages count in each process and this is not a unique RSS). The walk runs under the scheduler lock so the group and its page tables stay alive. Boot self-tests on x86-64 and AArch64 verify the single-thread CPU total, per-thread/group sums for a Linux clone peer, live thread count and exact mapped page counts. The selected window can be activated; termination requires a second confirmation, rejects the caller's own instance, and uses the Desktop Session broker for windowed instances and a Task Manager-only App Manager process-metrics endpoint for headless instances. Kernel-launched system services are listed but protected from termination. Host tests cover snapshot decoding, malformed snapshots and the unavailable-metric labels; the `task-manager-metrics` x86-64 gate runs the boot selftest and drives Task Manager over QMP, requiring real metrics markers for Task Manager, Input Method and Settings plus self/service protection and windowed termination. | A per-thread Task Manager view; resident/private versus shared memory split; suspend/resume; per-process controls beyond terminate; AArch64 QEMU Task Manager interaction coverage. |
| Terminal | Partial Wayland OS command console. It lists the Desktop Session application directory, including persisted OS-native installs, launches an app by current catalog index, reports visible windows, activates or requests close for a selected window, shows UTC time using the shared 12/24 hour preference, and supports `help`, `echo`, `clear`, and `exit`. It receives only the Desktop Session endpoint; actions are brokered by the compositor. | PTY and terminal `ioctl` ABI, general shell/process execution, filesystem commands, line editing/history, and runtime acceptance. |
| Notification Center | Partial, catalogued system app. Its window reads a compositor-owned notification snapshot, resolves immutable app entry IDs to catalog display names, and supports selection, dismissal, clearing and refresh. The compositor accepts posts from catalogued Linux apps with an explicit Settings `notifications.send` grant. Requests use a one-page read-only MemoryObject, title and body are bounded printable ASCII, history holds eight records, and each app is limited to one post per second. A post shows a passive banner for about five seconds and increments the Dock unread badge. Fetching the snapshot or clearing history resets the badge and banner. History is stored in two checksummed copies under `/data/system` when the data volume is available. The newest valid copy is restored at startup without replaying banners or unread badges. Without the volume, history is kept for the current session. Deletion updates both copies where possible, and filesystem journals or media may retain old blocks. The badge and banner require sufficient display space. | Actionable banners, richer text and glyph coverage, and secure deletion on storage media remain open. |
| Login and Lock Screen | Partial. The compositor supports Super+L, password setup and change, rate-limited verification, and startup locking with a persisted verifier on `/data`. x86-64 password change/reboot and AArch64 locked startup passed QEMU tests. See [Session lock](session-lock.md). | Account model, recovery, encryption, and protection against offline disk modification. |
| Screenshot Tool | Partial: PrintScreen enters a compositor-owned region selection; drag and release saves a cropped BMP, Enter saves the full screen, and Escape/right-click cancels. Ctrl+PrintScreen captures the full screen directly. The compositor shows an on-screen save/error status and writes `/data/system/last-screenshot.bmp` when persistent storage is usable, otherwise `/ext/system/last-screenshot.bmp`. Build evidence only; no runtime acceptance. | Capture preview, save-location chooser, multiple screenshot files, and runtime acceptance. |
| Archive Manager | Partial ZIP browser, extractor and creator inside File Manager. It supports bounded single-disk stored/deflate archives, rejects unsafe paths and special files, and stages writes before publishing without replacement. | Entry preview, ZIP64, multi-disk archives, encryption and additional formats. |
| Clock | Catalogued Wayland app displays the kernel realtime clock in UTC, follows the shared Settings 12/24-hour preference, and refreshes once per second. | Timezone selection, network time synchronization, alarms, and runtime acceptance. |
| Recorder | Missing. | Audio capture/playback services, permissions, and recorder UI. |
| Camera | Missing. | Camera device stack, capture service, permissions, and UI. |
| Image Viewer | Partial. A separate catalogued Wayland app opens a read-only BMP handoff from File Manager. It displays uncompressed 24-bit images up to 8 MiB and 2 million pixels with fit, zoom and pan. Settings can select the registered BMP handler. | Image navigation, PNG/JPEG decoding, and file associations for installed apps. |
| Krita | Partial. Official Krita 6.0.5 x86-64 AppImage is staged. Headless OS QEMU reaches Krita, creates a `virgl ... 4.2 (Compatibility Profile)` GL context, exports a 2326-byte PNG and returns `linux-krita: krita-probe PASS`; the 94 MB gmic plugin maps after raising the VFS shared-map limit. Host GUI probe passes (visible `MainWindow#1`, active view, `Unnamed` 640x480). OS GUI no longer fails with the Wayland fractional-scale lifetime error, but under TCG it has no window within 28–57 minutes across `--canvasonly`, software Qt Quick, disabled Python plugin manager and QML-cache experiments. QMP screen capture is verified for independent window checks. See [Krita target](targets/krita.md) and [GUI bring-up](evidence/krita/20261229-krita-gui-bringup.md). | Diagnose the GUI initialization stall (thread RIP sampling), get a window/input/canvas acceptance, fix the observed process-lock stall if it recurs, integrate the app catalog. |
| VLC Media Player | Partial (OS staged; version passes; `sigtimedwait` verified; playback hangs in untimed futex waits). Official Ubuntu 24.04 `vlc 3.0.20-3build6` closure is staged at `/data/vlc`; host probes pass. The sigwaitfix OS run passed `sigtimedwait PASS`, probe-wav, version and probe-wav-child. VLC's log reached filesystem open, wav/araw decode, EOF and audio output, then stuck at `waiting decoder fifos to empty`. QMP showed the VLC main thread in the rt_sigtimedwait polling sleep while three playback threads blocked in untimed futex waits; the playlist exit handler never ran, so no `pthread_kill` was sent. The QEMU was released; the remaining blocker is the playback futex/lock wait, not file VFS or the new syscall. See [VLC target](targets/vlc.md). | Resolve the playback futex/lock wait via the futex/Krita diagnostic, then rerun VLC and complete playback, Wayland GUI (add `qtwayland5`), real audio devices, codec acceptance, app-catalog integration and AArch64 packaging. |
| Wallpaper | Settings selects four built-in compositor gradient presets. File Manager can import a user-selected uncompressed 24-bit BMP up to 8 MiB; Desktop Session checks and decodes it, persists the bytes in the inactive wallpaper slot, then writes the next two-slot settings record. The compositor renders the image with centered cover scaling. x86-64/AArch64 source evidence only; no runtime acceptance. | PNG/JPEG and other formats, user-selected crop position or fit mode, thumbnail preview, and runtime acceptance. |

The File Manager browses `/ext` and, when mounted, `/data`.
`/ext` is copied into RAM at boot; `/data` is the dedicated GPT volume described
in [system settings](system-settings.md). It shows seven entries per page and
retains at most 256 directory entries. It can create files and folders, rename
items and delete entries within the two home directories. Other locations are
read-only. The data roots do not authorize `execve`.

Selecting a `.zip` file opens a bounded read-only archive listing. The current
viewer accepts single-disk, non-ZIP64 archives smaller than 4 GiB, with at most
256 members and a central directory no larger than 1 MiB; it lists `store`
and `deflate` entries without decompressing their payloads. It rejects unsafe
member paths, encrypted or unsupported entries, and Unix special-file records.
File Manager can extract all members with length and CRC checks, or create a
deflated ZIP from a selected file or directory. Both operations support
cancellation and refuse to replace existing destinations. See
[Native File Manager](native-file-manager.md) for limits and controls.

Persisted OS-native installs now enter the Desktop Session app directory through
a read-only App Manager snapshot. Only the kernel-designated compositor group
can request that snapshot. It contains stable entry IDs, app IDs, and display
names, and the compositor launches an installed row through App Manager with no
optional capabilities. Settings retains its separate user-confirmed install
and double-confirmed uninstall flow. The x86-64 QEMU three-boot test verifies
installation, launcher activation, restoration after reboot, removal, and
absence after another reboot. Run `scripts/test-desktop-installed-catalog-qemu.ps1`
with the x86-64 build prerequisites and a prepared base ESP. The host decoder
tests run through `scripts/test-desktop-installed-catalog-host.ps1`.
AArch64 desktop compilation passed; the three-boot flow remains unverified there.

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
