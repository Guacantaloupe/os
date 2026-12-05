# System application inventory

This inventory tracks the system programs requested for the OS desktop. A
component inside the compositor counts as a partial implementation until it
has its own complete user-facing workflow.

| Program | Current state | Remaining work |
| --- | --- | --- |
| File Manager | Read-only browser for volatile `/ext` and persistent `/data` when its system directory is available; starts at `/data` when mounted and has a volume switch. It enters directories, pages through up to 256 entries, previews up to 2 KiB, and can send a selected `.txt`, `.md`, `.log`, `.ini`, `.conf`, `.c`, or `.h` file up to 4 KiB through Desktop Session to its catalog-declared `text/plain` handler. The handoff uses a one-page, read-only MemoryObject; the viewer receives no VFS path authority. x86-64/AArch64 build evidence only; no runtime acceptance yet. | Additional MIME handlers and user defaults, larger documents, files outside the text MIME set, and write/rename/delete workflows. |
| System Settings | Partial Settings mode in the shared Wayland system-app ELF; its 47-category directory covers the requested settings areas and marks each as partial or unimplemented. Existing controls cover selected keyboard, pointer, desktop, app-permission, driver, built-in wallpaper, and Dock visibility settings, `/data` and `/ext` capacity, and kernel ABI, architecture, online CPU count, RAM, and framebuffer resolution. The Dock can still open its app menu through Meta+Space while hidden. | Implement category-specific services and controls, add product version and CPU/firmware identity sources, storage usage/cleanup, and complete runtime acceptance. |
| Desktop Manager / Window Manager | Partial compositor and Desktop Session service; manages windows and workspaces. | More complete session lifecycle and configuration UI. |
| Taskbar / Dock | Partial compositor-owned dock, app menu, and window controls; Settings can persist visibility, and Meta+Space opens the app menu while hidden. | Position, auto-hide, pinned apps, and accessibility coverage. |
| Task Manager | Window menu can force-quit app groups; Settings shows the last app result. | Process/resource table, CPU and memory reporting, suspend/resume, and priority controls. |
| Terminal | Missing. | Terminal emulator, PTY/device-control ABI, and OS-managed shell. |
| Notification Center | Missing. | Notification service, per-app permission, and desktop history/actions. |
| Login and Lock Screen | Missing. | User/account model, authentication, session startup, and secure lock flow. |
| Screenshot Tool | Partial: PrintScreen writes to `/data/system/last-screenshot.bmp` when a usable persistent data root exists, otherwise to volatile `/ext/system/last-screenshot.bmp`. Build evidence only; no persistent-volume runtime acceptance. | User-facing capture window, region selection, preview, and save workflow. |
| Archive Manager | Missing as a desktop app. Host `.osapp.zip` tooling is packaging infrastructure, not an in-OS archive manager. | Browse and extract common archive formats with safe path handling. |
| Clock | Catalogued Wayland app displays the kernel realtime clock in UTC and refreshes once per second. | Timezone selection, 12/24-hour preference, alarms, and runtime acceptance. |
| Recorder | Missing. | Audio capture/playback services, permissions, and recorder UI. |
| Camera | Missing. | Camera device stack, capture service, permissions, and UI. |
| Image Viewer | Missing. Text Viewer is a separate text-only handler. | Image decoding, zoom/navigation, and generic open-handler routing. |
| VLC Media Player | Missing. VLC is not integrated. | VLC build/runtime integration, media device and codec support, and player UI. |
| Wallpaper | Settings can preview and select four built-in compositor gradient presets, persisted in a checksummed two-slot record. x86-64/AArch64 build evidence only; no runtime acceptance. | User image import, safe image decoding, crop/fit modes, and thumbnail preview. |

The File Manager is a read-only browser over `/ext` and, when mounted, `/data`.
`/ext` is copied into RAM at boot; `/data` is the dedicated GPT volume described
in [system settings](system-settings.md). It shows seven entries per page and
retains at most 256 directory entries. It does not write, delete, rename, or
install files. The File Manager has read-only VFS rights, and neither extra
root authorizes `execve`; executable images still need the primary `/lib` root.

The scheduler's thread table grows from 64 entries on demand up to 1024 total
threads. User threads remain capped at 1016 to reserve capacity for kernel
threads, subject to memory and guarded-stack allocation. This is a bounded
kernel resource limit, not a promise that a machine can run that many threads.

The complete Settings category requirements and their implementation status
are tracked in [system-settings.md](system-settings.md).
