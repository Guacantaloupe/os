# Desktop icon free positioning and file drag-and-drop — 2026-12-31

## Scope delivered

- Desktop icons store free x/y positions beside their identity (application
  catalog entry id or desktop directory entry name) in the existing two-slot
  checksummed records. The record version is 2; version 1 records migrate.
  Storage uses `/data/system`, falls back to `/ext/system` when `/data/system`
  is absent, and remains session-only when neither directory exists.
- Desktop dragging follows the pointer, snaps to an 8-pixel lattice, clamps to
  the work area above the dock and resolves overlap to the nearest free slot.
  The desktop context menu has **Arrange desktop icons** to restore the default
  grid.
- File Manager items drag with the real Wayland data device (`text/uri-list`,
  `x-special/gnome-copied-files`). Drops land on folder cards/rows, enabled
  sidebar places, the current folder/list background or location field.
- File Manager -> desktop moves are handled by the compositor reading the URI
  list and moving into `/data/home/Desktop` (or a desktop folder icon target).
- Desktop file icons -> File Manager use a compositor-owned internal data source
  with the same URI list; the File Manager resolves the folder target and moves
  the file through its normal transfer worker.
- Same-directory drops are no-ops; existing names conflict without overwrite;
  moving a folder into itself, read-only targets and paths outside the two home
  directories are rejected. Escape cancels an in-flight data-device drag and
  notifies the source.
- Existing copy/paste, rename, delete/trash, New folder, New file, Compress,
  Properties, search, sort, hidden-file toggle and multi-selection paths remain
  shared and reachable from the modern view.

## Host tests run (all PASS)

- `scripts/test-desktop-icon-positions-host.ps1`
  - `Desktop icon position tests PASS`
  - `Desktop icon layout tests PASS`
- `scripts/test-desktop-icon-layout-host.ps1`
  - `Desktop icon layout tests PASS`
- `scripts/test-desktop-file-drag-host.ps1`
  - `Desktop file icon tests PASS`
  - `Desktop file drag policy tests PASS`
- `scripts/test-desktop-file-icons-host.ps1`
  - `Desktop file icon tests PASS`
- `scripts/test-file-manager-modern-ui-host.ps1`
  - `File Manager modern UI host test PASS` (includes new drop-target and
    drag-feedback render assertions)
- `scripts/test-desktop-icons-host.ps1`
  - `Desktop icon tests PASS`
- `scripts/test-desktop-file-selection-host.ps1`
  - `Desktop file selection PASS`
- `scripts/verify-gates.ps1 -Gate host-desktop` (14 steps, including the two
  new steps): `GATE host-desktop: PASS`, summary
  `build/validation/host-desktop/20261231-233749/summary.json`.
  `config/validation-gates.json` now registers `desktop-icon-positions` and
  `desktop-file-drag` in that gate.

## Builds run

- x86-64: `scripts/build-wayland-framebuffer-demo.ps1 -Architecture x86_64
  -OutputDirectory build/desktop-icons-dnd-x86_64`
  - Built `os-wayland-framebuffer-demo.elf`, `os-wayland-welcome.elf` and
    `os-wayland-input-method.elf`.
  - The compositor now links `desktop_file_transfer.c` and
    `desktop_file_clipboard.c` (build script updated).
- AArch64: after a concurrent language/IME edit settled, `scripts/
  build-wayland-framebuffer-demo.ps1 -Architecture aarch64 -OutputDirectory
  build/desktop-icons-dnd-aarch64` built the compositor, Welcome/File Manager
  and input-method targets. (An earlier attempt failed inside the concurrently
  edited `desktop_input_engine.h`; no input-method/language file was changed by
  this work.) AArch64 QEMU runtime is not verified.
- x86-64 kernel: `scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory
  build/desktop-icons-dnd-kernel-x86` produced
  `build/desktop-icons-dnd-kernel-x86/kernel.elf`.
- AArch64 kernel: `scripts/build-aarch64-kernel-isolated.ps1` failed to link in
  the concurrently edited power-management path (`arch_system_restart`,
  `arch_system_power_off` undefined from `linux_system_power_syscall`). Those
  symbols are outside this task and no power/system file was changed here.

## StageOnly evidence

`scripts/test-desktop-file-dnd-qemu.ps1 -StageOnly -KernelImage
build/desktop-icons-dnd-kernel-x86/kernel.elf -DesktopBuild
build/desktop-icons-dnd-x86_64` staged all four phases without starting QEMU:

- Data disk: `build/desktop-file-dnd-qemu/20261231-233629-858/data-gpt.img`
- Seeds: `/data/home/notes.txt`, `/data/home/Desktop/outbox.txt`,
  `/data/home/Archive/`
- Four ESPs under
  `build/wayland-file-manager-desktop-file-dnd-20261231-233629-858-*`
- The runner reports `Compact File Manager marker: absent` for all four phases
  (the new phases are explicitly excluded from the legacy marker selection, so
  they launch the modern 960x620 File Manager).
- Host state file for slot/x/y passed from `DesktopIconFreeTest` to
  `DesktopIconFreeResumeTest`:
  `build/desktop-file-dnd-qemu/20261231-233629-858/desktop-free-state.txt`.
- Runner fix: the shell QMP injection condition now also accepts
  `Dock pins restored count=` in addition to `Dock defaults initialized`. On a
  resumed boot the default-pin marker is absent, so resume phases (including
  the existing desktop icon resume phases) previously could not start their
  QMP function; first-run behaviour is unchanged.
- The printed QEMU command for the first phase is a normal `qemu-system-x86_64`
  invocation; no QEMU was started and `/root/blender-data-gpt.img` was not
  mounted.

## QMP first run (2026-12-31, log 235127-505)

The first four-phase QMP run produced:

- `DesktopIconFreeTest` **PASS** — Settings slot 3 was dragged to `1164,264`
  and the position was persisted.
- `DesktopIconFreeResumeTest` **PASS** — after reboot the saved position was
  restored and the context menu opened on the same icon.
- `DesktopFileDndTest` **FAILED**. Two independent problems were found:

1. **QMP selected the wrong File Manager card.** `/data/home` enumerates
   `Desktop/`, `Archive/`, `notes.txt` (directory entries 0, 1, 2). The QMP
   clicked the second card (`bounds.X + 521`) and selected `Archive`
   (`selection index=1 name=Archive`, `drag started ... path=/data/home/Archive`).
   The notes card is the third (`bounds.X + 702`). After `notes.txt` is moved
   out, Home enumerates `Desktop/`, `Archive/`, so the Archive target is the
   second card, not the first. Both coordinates are corrected in
   `run-wayland-qemu.ps1`.
2. **The desktop side read no URI bytes.** The source logged
   `File Manager: drag drop performed` and `clipboard source sent file URI`,
   then the compositor logged
   `Desktop file drop: cannot read uri-list (done=0 failed=1 bytes=0)` and
   `invalid file list`. The old helper treated `POLLERR` as an immediate
   failure, flushed the source connection only once and had no retry. It now
   attempts the read on `POLLERR`, re-flushes the source connection while
   waiting, retries once with a fresh pipe, logs `revents/errno`, and sends
   `wl_data_source.cancelled` instead of `dnd_finished` when the URI list is
   still unavailable.

A subsequent single-phase debug run (`debug-dnd-1`) was interrupted by the
concurrent IME QEMU takeover before it reached the pointer drag; its log ends
after the File Manager sort marker and is not a valid result. The sort step was
removed from the QMP to keep the test to the minimal deterministic sequence
(third card = notes, second card = Archive after refresh).

Rebuilds after these fixes: x86-64 and AArch64 compositor/Welcome/input-method
targets built successfully. The corrected four-phase QMP run followed in the
next session; see the final-run sections below.

## QMP second run (2027-01-01, log 002050-214)

The QMP run with the corrected File Manager card coordinates produced:

- `DesktopIconFreeTest` **PASS**
- `DesktopIconFreeResumeTest` **PASS**
- `DesktopFileDndTest` **FAILED** after the File Manager correctly selected
  `notes.txt`, started a real drag, and logged `drag drop performed`.  The
  drop landed at File Manager-local `802,52`, still inside the 960x620 window,
  so the File Manager rejected it and the compositor desktop target never ran.
  The relative QMP pointer batch lagged behind the File Manager's per-motion
  drag repaint; the desktop was not reached.  This run therefore does not
  prove the URI-list read path produced a successful desktop drop.
- The QMP driver now moves 40 px per 180 ms step with a 900 ms settle plus
  500 ms before release, and targets the empty desktop strip immediately above
  the File Manager window at the notes card's x (a short vertical move).  The
  four-phase run needs a free QEMU slot to validate the URI-read and drop
  path.

## QMP final runs (2027-01-01)

- `20270101-012749-109`: free phases PASS; `DesktopFileDndTest` reached the
  desktop at pointer `1022,100` but the URI-list read still failed with
  `revents=0x11 errno=22`. The read length exceeded the kernel read syscall's
  `LINUX_FILE_IO_MAX` (65536) limit; the compositor now drains the pipe in
  bounded 65536-byte chunks.
- `20270101-013319-928`: free phases and `DesktopFileDndTest` **PASS**; the
  log records `source data bytes=28`, `moved /data/home/notes.txt ->
  /data/home/Desktop/notes.txt`, and the desktop outbox.txt -> Archive move.
  The resume phase failed only at the new sidebar menu check because the QMP
  relative pointer had drifted; `Send-QmpPointerHome` + slow steps now resync
  before every menu click.
- `20270101-013923-917` (final four-phase run): **all four phases PASS**,
  including the new right-click menu checks (desktop background/icon, File
  Manager item/empty/sidebar, Dock window + Activate). Runner message:
  `Desktop free-position persistence, desktop <-> File Manager drag move and
  right-click menu checks PASS.` Artifacts:
  `build/desktop-file-dnd-qemu/20270101-013923-917`.
- Resume/menu screenshot pass against the same disk:
  `build/qemu-x86-wayland-file-manager-desktop-menu-shots.log` **PASS** with
  visible menu frames (a 600 ms settle before each menu screenshot was added
  after the first run captured the File Manager/Dock menus before paint).

The detailed menu evidence, screenshots and the URI-read root-cause note are
in [Right-click menu closure](20270101-right-click-menu-host.md).

## Remaining work / limits

- No interactive conflict dialog; a conflict is refused with a status message.
- No undo/redo, no drag progress UI, no cross-window progress feedback.
- Save As / open file chooser for applications is not implemented; the existing
  File Manager preview/default-handler open path is unchanged.
- Snap is a compile-time default of 8 px; helpers support 16 px and disabled
  snapping, but there is no Settings UI switch.
- Desktop drag does not show a drag icon/ghost for File Manager-originated
  drags; target highlight and the desktop target outline are drawn.
- AArch64 compositor/Welcome/input-method targets built after the concurrent
  IME edit settled; AArch64 runtime and QMP acceptance remain pending.
