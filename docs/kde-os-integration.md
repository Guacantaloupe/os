# KDE session integration (pinned 6.8.4)

## XKB keymap data mapping and validation (2026-12-20)

- `scripts/build-kwin-runtime.ps1` now maps the xkbcommon host test data
  (`build/xkbcommon-host-src/test/data`) to `/usr/share/X11/xkb`. The mapped
  233 files/2.98 MiB include `rules/evdev`, `keycodes/evdev`, `types`, `compat`,
  and `symbols` including `us`, `pc`, and `inet`. The runtime image now has 181
  closure libraries plus the two libdbus aliases, 14,522 files, 933 directories,
  and 780.7 MiB of data.
- A WHPX/two-vCPU KWin + Plasma Shell run passes with this image. After KWin
  connects, it no longer logs the missing `/usr/share/X11/xkb`/`rules/evdev`
  keymap errors for the default PC/US configuration. The only remaining XKB
  warning is the pre-connection Compose-file lookup for locale `"C"`. Evidence:
  `build/qemu-x86-kwin-nested-plasma-whpx-ext64-xkb-pass.log`,
  `build/kwin-nested-plasma-whpx-ext64-xkb-pass-run.log`; the KWin version smoke
  with this image also passes: `build/qemu-x86-kwin-version-xkb-pass.log`,
  `build/kwin-version-xkb-pass-run.log`.
- The xkbcommon test data is a subset of the full xkeyboard-config layout set;
  non-US layouts may need the complete data. The Compose warning remains because
  the test data's `locale` directory is mapped under `share/X11/xkb/locale`,
  while xkbcommon's Compose search path is `/usr/share/X11/locale`.
- The KWin compositor remains unsupported; see the next section for the other
  current blockers.

## KWin readdir-state fix, 64 MiB /ext home, fonts/cursor data, and KConfig write path (2026-12-20)

- **Root cause of the intermittent KWin readdir assertion:** `vfs_opendir()`
  allocated `vfs_dir_t` with `kmalloc` but left `has_pending` and the `pending`
  dirent uninitialized. A stale nonzero byte made `vfs_readdir()` return an
  uninitialized pending entry; getdents64 then saw a 256-byte unterminated name
  and mlibc aborted in `readdir()`. The fix initializes both fields in
  `vfs_opendir()`. Pre-fix evidence:
  `build/qemu-x86-kwin-nested-plasma-whpx-ext64-fonts-fault.log` logged `entry
  name length 256 ... path=/usr/lib/fonts` and then the mlibc assertion
  `sys_read_entries() failed`. After the fix a WHPX/two-vCPU Plasma Shell run
  passes and KWin advances past the font/plugin scans:
  `build/qemu-x86-kwin-nested-plasma-whpx-ext64-vfspending-pass.log`,
  `build/kwin-nested-plasma-whpx-ext64-vfspending-pass-run.log`.
- **Home volume and boot disk:** `scripts/build-kwin-ext-volume.ps1` builds a
  64 MiB ext4 `/ext` home volume with the demo files, and the nested runner
  stages it as `boot-ext2.img`. The kernel boot disk now backs module images
  with contiguous PMM frames instead of a 64 MiB-capped kernel-heap copy, and
  logs module registration/allocation failures. Boot evidence includes
  `bootdisk: module fs:ext-demo registered (size=67108864 ...)` and
  `storage: lwext4 ext volume mounted read-write on RAM at /ext`. The old 2 MiB
  `/ext` was too small for Qt/KConfig caches, but KWin's KConfig error persisted
  with the 64 MiB volume, so that error had a different cause.
- **Fonts and cursor data:** the runtime image maps the KDE stage's
  `usr/lib/fonts` to `/usr/lib/fonts` and `breeze_cursors` to
  `/usr/share/icons/default`. The image is now 181 closure libraries plus the
  two libdbus aliases, 14,522 files, 933 directories, and 780.7 MiB of file data.
  The `QFontDatabase: Cannot find font directory /usr/lib/fonts` warning is gone.
  `XCURSOR_THEME=breeze_cursors` alone did not change KWin's `"default"` cursor
  theme; the `/usr/share/icons/default` alias removed the cursor-theme failures
  in the new runs.
- **KConfig write path:** KConfig's `Couldn't write "/ext/.config/kwinrc" .
  Disk full?` was not an ENOSPC. Qt's `QSaveFile::commit()` requires `fchmod` on
  its temporary file before the rename, and mlibc's `chmod()` uses the legacy
  three-argument `fchmodat` syscall. The Linux ABI had no chmod/fchmod/fchmodat
  handlers. The OS now has a VFS path-chmod backend (lwext4 `ext4_mode_set`),
  real Linux path-based `chmod`/`fchmodat`, and a `fchmod` success shim (mode
  bits are informational in this capability-based write model). The legacy
  `fchmodat` argument layout was corrected; flags-aware callers use `fchmodat2`,
  which is not implemented yet. In addition, `ext4_frename()` rejects an
  existing target, so QSaveFile's rename-overwrite still failed after chmod
  support; the VFS now removes an existing non-directory target before the
  lwext4 rename. The replacement is serialized by the Linux VFS lock but is not
  crash-atomic yet.
  - With chmod/fchmod but before rename-overwrite, KConfig still failed:
    `build/qemu-x86-kwin-nested-plasma-whpx-ext64-chmod-configfault.log`. The
    final run's traces show successful `fchmod`, rename, and `fchmodat` calls for
    `/ext/.config/kwinrc` and no KConfig error:
    `build/qemu-x86-kwin-nested-plasma-whpx-ext64-rename-trace-pass.log`,
    `build/kwin-nested-plasma-whpx-ext64-rename-trace-pass-run.log`. The KWin
    version smoke with the same kernel passes:
    `build/qemu-x86-kwin-version-chmod-rename-pass.log`.
  - `vfs_backend_t` gained a field, so every VFS backend object must be rebuilt.
    A build that missed the FAT/module/null backends broke the base Win32
    GetStdHandle/WriteFile smoke; the final kernel recompiles all of them.
- **Remaining blockers:** KWin still reaches `Configured compositor not supported
  by Platform`; it has no supported Wayland compositor renderer (no
  linux-dmabuf, no render device, no QPainter fallback). XKB data is now mapped
  and validated (see the newer section above). KSharedDataCache's 5.5 MiB file-backed
  cache mapping still falls back to anonymous memory because writes to
  `MAP_SHARED` regular files remain unsupported; `/proc/self/maps` returns
  ENOSYS; the 64 KiB RWX mapping is still rejected. The 4-vCPU WHPX
  `linux-clone` spinlock stall remains, so two vCPUs are used. AArch64 runtime
  is untested; arbitrary `.ko/.sys` compatibility remains open.

## MAP_ANONYMOUS guard-page compatibility and clean Plasma Shell socket pass (2026-12-20)

- The nested runner no longer treats the D-Bus daemon's printed address as a hard
  marker. Serial interleaving can hide that line; the daemon-launch marker, the
  `dbus-send` ListNames probe exit 0, and KWin's connection markers verify the
  bus. With `-WithPlasmaShell -PostMarkerSeconds 120`, a WHPX/two-vCPU run now
  passes: `build/qemu-x86-kwin-nested-plasma-whpx-mmapfix-pass.log`,
  `build/kwin-nested-plasma-whpx-mmapfix-pass-run.log`. The KWin version smoke
  was rerun with the final kernel/image under WHPX/two vCPU and passes:
  `build/qemu-x86-kwin-version-whpx-mmapfix-pass.log`,
  `build/kwin-version-whpx-mmapfix-pass-run.log`.
- KWin previously logged four EINVAL failures of anonymous fixed mappings with a
  nonzero fd, for example `mmap(0x10fc3e000, 0x1000, PROT_NONE,
  MAP_PRIVATE|MAP_FIXED|MAP_ANONYMOUS, fd=21, offset=0)`
  (`build/qemu-x86-kwin-nested-plasma-whpx-readdir-connect-marker-missing.log`).
  Linux ignores fd and offset for MAP_ANONYMOUS; the OS handlers required
  fd=-1/offset=0 and rejected Qt/KWin guard-page reservations. Both the x86-64
  and AArch64 mmap handlers now ignore those fields for anonymous mappings. The
  AArch64 syscall path compiles; the clean Plasma Shell socket pass did not log
  those guard-page failures, though KWin's later startup steps were not all
  reached in its 120 s post-marker window.
- The x86 getdents64 handler now logs
  `linux getdents64 failed: thread=... fd=... errno=... size=... total=...
  path=...` on its failure paths. This is for the intermittent KWin `readdir`
  assertion (`In function readdir ... __ensure(!"mlibc::sys_read_entries()
  failed") failed`, then `after linux-kwin-nested`) recorded in
  `build/qemu-x86-kwin-nested-plasma-whpx-long-fault.log`. The newer section
  above captures the failure at `/usr/lib/fonts` (overlong unterminated name) and
  identifies the root cause in `vfs_opendir()`.
- Other KWin startup data gaps visible in the earlier runs included missing
  `/usr/lib/fonts`, missing `/usr/share/X11/xkb` data (xkbcommon cannot load
  `rules/evdev`), the missing cursor theme, `mlibc pthreads: /proc/self/maps does
  not exist! Returning ENOSYS`, KConfig write failure for
  `/ext/.config/kwinrc` ("Disk full?"), and decoration-plugin lookup gaps. The
  newer section above records the fonts/cursor mappings, the 64 MiB `/ext` home,
  and the chmod/rename fixes; XKB data and the file-backed shared cache mapping
  remain open.
- The KWin compositor still has no supported backend (no linux-dmabuf, no
  render device, no QPainter fallback), and KWin still attempts its 64 KiB RWX
  mmap from `linux-kwin-nested`; the clean Plasma Shell socket pass does not
  establish a rendered Plasma session. The 4-vCPU WHPX `linux-clone` spinlock
  stall also remains; use two vCPUs.

## Plasma Shell staging, KWin startup/compositor blockers, and lwext4 lock fix (2026-12-20)

The runtime image now carries Plasma Shell's library and QML/plugin closure, and
a `linux:plasmashell-smoke` boot module launches Plasma Shell against KWin's
`wayland-kde` socket. Plasma Shell has reached that socket after dynamic linking
in a two-vCPU WHPX run, but this is not yet a usable Plasma session: KWin's
Wayland backend cannot create a compositor on the OS outer compositor, and a
longer run showed KWin faulting in mlibc `readdir` before the connection. The
kernel also exposed a VFS lock recursion and a concurrency stall along the way.

### Runtime image, launcher, and accelerator

- `scripts/resolve-linux-closure.py` now accepts `--root-list`.
  `scripts/build-kwin-runtime.ps1` resolves the union closure of `kwin_wayland`,
  `plasmashell`, and every ELF in the mapped plugin/QML directories, and maps the
  KF6 Plasma stage's `usr/lib/plugins`, `usr/lib/qml`, and `usr/share` into the
  runtime tree. The current image has 181 closure libraries plus the two libdbus
  aliases, 14,522 files, 933 directories, and 780.7 MiB of file data (built into
  the 1 GiB, 16 KiB-block ext4 seed).
- The kernel's new Plasma Shell block reads `linux:plasmashell-smoke`, sets up
  the Linux x86-64 ABI, and launches it with `WAYLAND_DISPLAY=wayland-kde`,
  `DBUS_SESSION_BUS_ADDRESS=unix:path=/ext/dbus-smoke.sock`,
  `XDG_RUNTIME_DIR=/ext`, `HOME=/ext`, `QT_QPA_PLATFORM=wayland`,
  `QT_QPA_PLATFORMTHEME=KDE`, `QV4_FORCE_INTERPRETER=1`, and the `/usr` plugin and
  QML paths. KWin's nested block also uses `HOME=/ext` (so KConfig can create
  `/ext/.config`) and `QV4_FORCE_INTERPRETER=1`.
- The boot block waits for a kernel flag set when KWin connects to
  `/os-wayland-0`, rather than a long tick sleep. Under TCG the measured tick
  rate was far below the nominal 100 Hz, so wall-clock sleeps in the guest were
  unusable for a startup handshake.
- `scripts/run-kwin-nested-qemu.ps1` supports `-WithPlasmaShell`,
  `-Accel tcg|whpx`, `-CpuCount`, and `-PostMarkerSeconds`; the wait limit was
  raised to 1800 s. The Plasma run stages KWin, the D-Bus daemon/client, and
  Plasma Shell together and requires the Plasma launch and
  `wayland client: connected to KWin private socket` markers as well as the
  earlier KWin/D-Bus markers.
- QEMU on this host supports WHPX. `-Accel whpx -CpuCount 2` is far faster than
  TCG and is the current reliable setting for KDE tests. With four WHPX vCPUs,
  a `linux-clone` thread intermittently tripped the kernel spinlock watchdog
  (`SPIN-STUCK ... cur=linux-clone`), which halts a CPU; two vCPUs avoided that
  in the observed runs, but the underlying concurrency problem is unresolved.
  The KWin version smoke runner also gained `-Accel`/`-CpuCount`; it passes under
  WHPX/2 vCPU with the extended image
  (`build/qemu-x86-kwin-version-whpx-pass.log`,
  `build/kwin-version-whpx-pass-run.log`).

### lwext4 statfs recursion fix

Plasma Shell's first libc-loader failure reported
`Could not satisfy dependency libKF6StatusNotifierItem.so.6`, although the
library is present in the image (confirmed with 7z and the runtime manifest).
With `MLIBC_RTLD_DEBUG=1`/`MLIBC_RTLD_DEBUG_VERBOSE=1` and two WHPX vCPUs, the
loader found and loaded that library, then hit:
`PANIC at kernel/src/storage/lwext4_vfs.c:68: lwext4: recursive filesystem lock`.

`lwext4_statfs()` manually took `lwext4_lock()` and then called
`ext4_mount_point_stats()`, which itself uses `EXT4_MP_LOCK`/`EXT4_MP_UNLOCK`;
the same-thread recursion panicked. The manual lock/unlock were removed from
`lwext4_statfs()`, and `scripts/build-lwext4.ps1 -Arch x86_64` rebuilt
`build/x86_64/lwext4.a`. After the fix, KWin and Plasma Shell progressed through
Plasma Shell's dynamic loader and Plasma Shell connected to `/ext/wayland-kde`
from the `linux-plasmashell-smoke` thread (serial evidence in
`build/qemu-x86-kwin-nested-plasma-whpx-statfsfix2-connect.log`). The loader's
earlier "could not satisfy" error was not reproduced after the fix, but the
concurrency/timing sensitivity still needs testing.

### KWin compositor blocker and remaining startup gaps

- KWin 6.8's `WaylandBackend::supportedCompositors()` returns
  `OpenGLCompositing` only when `m_display->linuxDmabuf()` and a compatible
  `m_renderDevice` exist; the render device is obtained from
  `GpuManager::compatibleRenderDevice(dmabuf->mainDevice())`. The OS native
  compositor (`kernel/user/wayland_framebuffer_demo.c`) implements `wl_shm` and
  input protocols but has no `zwp_linux_dmabuf` or `wl_drm` support (zero
  references). KWin logs
  `kwin_core: Configured compositor not supported by Platform. Falling back to
  defaults`; no OpenGL compositing backend is available.
- KWin 6.8's `Compositor::createRenderer()` does not implement a QPainter
  compositing backend (`case QPainterCompositing: stop = true`), and
  `Compositor::start()` logs that the windowing system requires compositing and
  quits when no backend exists. The nested KWin markers in earlier rounds only
  verified the early `wayland-kde` socket bind and outer backend connection, not
  `waylandServer()->start()` or a working compositor.
- KWin's full startup is not stable yet. A longer 1800 s WHPX/two-vCPU run
  logged `In function readdir, file .../dirent.cpp:77
  __ensure(!"mlibc::sys_read_entries() failed") failed` from the KWin process and
  then `USER FAULT invalid opcode ... after linux-kwin-nested`; the failing
  directory and the getdents64 error (`-EIO`/`-EBADF`/other) are not yet
  identified. mlibc aborts on any `sys_read_entries` failure.
- KWin logs a missing `/usr/lib/fonts` (QFontDatabase), missing decoration
  plugins `org.kde.breeze` and `org.kde.kwin.aurorae`, and KService/sycoca cache
  messages. `HOME=/ext` fixes the config-directory writes; the font and
  decoration assets still need to be staged.
- KWin's main thread attempts a 64 KiB anonymous
  `PROT_READ|PROT_WRITE|PROT_EXEC` mapping even with
  `QV4_FORCE_INTERPRETER=1`; the kernel's W^X policy rejects it with EINVAL
  (`linux mmap suspicious result: tid=28 name=linux-kwin-nested ...`). The
  consumer of that executable mapping is not yet identified.

**Evidence.** The pre-fix recursive lock panic is preserved in
`build/qemu-x86-kwin-nested-plasma-whpx-lwext4-panic.log`; the post-fix Plasma
Shell socket connection is in
`build/qemu-x86-kwin-nested-plasma-whpx-statfsfix2-connect.log` (the runner's
600 s marker window expired just as the connection appeared). A longer 1800 s
WHPX/two-vCPU run is recorded in
`build/qemu-x86-kwin-nested-plasma-whpx-long-fault.log`: Plasma Shell launched,
but KWin faulted before the socket-connection marker on the mlibc `readdir`
assertion. The KWin version smoke pass is in the WHPX log above. The KWin
compositor warning, missing-font/decoration lines, and KService/sycoca messages
are recorded in `build/qemu-x86-kwin-nested-plasma-whpx-fault.log`; the 4-vCPU
WHPX `linux-clone` spinlock stall is in
`build/qemu-x86-kwin-nested-whpx-compositor-diagnostic.log`.

**Limits.** Plasma Shell reaching `wayland-kde` proves its loader, platform
plugins, and Wayland client startup reached the socket; it does not prove KWin's
compositor, workspace, or Wayland-server event loop is functional, and no
Plasma Shell UI, portal, or real session has rendered. KWin's compositor needs
a software/shm rendering path or a linux-dmabuf plus compatible render-device
stack in the OS; the current OS outer compositor and graphics stack provide
neither. KWin's own full startup is also unstable because mlibc aborts when
getdents64/`sys_read_entries` fails during `readdir`. KWin's own D-Bus service
registration is still not independently verified. The 4-vCPU WHPX
`linux-clone` spinlock stall, missing fonts/decorations, the RWX mapping,
QProcess/fork/vfork, `/run`, the `C` locale, AArch64 runtime, and arbitrary
`.ko/.sys` compatibility remain open.

## Session D-Bus, shared libdbus, and Qt filesystem compatibility for nested KWin (2026-12-20)

The nested KWin test now runs with a live session D-Bus and a shared libdbus-1
runtime. The kernel launches the D-Bus smoke daemon before the KWin nested block
and sets `DBUS_SESSION_BUS_ADDRESS=unix:path=/ext/dbus-smoke.sock` for KWin. The
nested runner stages `dbus-daemon`, `dbus-send`, and
`config/dbus-session-smoke.conf`, and requires the daemon launch marker and a
`dbus-send` ListNames probe exit 0 in addition to the KWin markers. The daemon's
printed address is not a hard marker because serial interleaving can hide that
line; the successful client probe verifies the bus. The run passes with 2 GiB of
QEMU memory. The ListNames reply contains only
`org.freedesktop.DBus` and the probe's own unique name because the probe runs
before KWin's private socket is bound; KWin's own D-Bus service registration is
not yet verified.

The D-Bus and compatibility path is:

- The D-Bus target stage had only `libdbus-1.a`. Qt6DBus is built to
  `QLibrary`-load `libdbus-1.so.3` at runtime, so its D-Bus calls failed without
  a shared library. `scripts/build-dbus-shared-x86_64.ps1` cross-builds the
  shared target (`libdbus-1.so.3.38.3`, 872,824 bytes) with static expat and
  stages `libdbus-1.so.3`/`libdbus-1.so`. `scripts/build-kwin-runtime.ps1`
  includes both aliases as extra libraries. At the time of this section the KWin
  binary closure was 52 libraries and the image had 12,278 files, 798
  directories, and 489.6 MiB of file data; the later Plasma Shell section above
  expands the union closure to 181 libraries; the current image has 14,522 files
  (780.7 MiB).
- Qt's `QFile` opens request `O_LARGEFILE` because the target Qt reports
  `QT_LARGEFILE_SUPPORT=64`; the Linux ABI returned EINVAL for that flag. Linux
  `openat`/`open` and `fcntl(F_SETFL)` now accept and ignore O_LARGEFILE
  (x86-64 0x8000, AArch64 0x20000). This removed the QPluginLoader "cannot open:
  Invalid argument (EINVAL)" file-open failures.
- Qt's `QFile::map` uses read-only `MAP_SHARED` for plugin metadata. The kernel
  supports MAP_SHARED only for memfd-backed pages and returned EINVAL for
  regular files. Read-only MAP_SHARED regular-file mappings now fall back to
  the private snapshot path; writable MAP_SHARED regular files remain
  unsupported, and memfd shared mappings keep their shared pages. This removed
  the plugin "failed to map to memory" EINVAL errors.
- Dynamic ELF loading maps `/lib/ld.so` (1,168,912 bytes) into a kernel buffer.
  The kernel heap grew in 64 KiB spans with an 8 MiB cap, so under KWin load the
  D-Bus client failed with `ELF load failed`. Heap growth spans are now 2 MiB,
  the initial heap is 2 MiB, and the cap is 64 MiB. A 4 GiB QEMU run did not fix
  the failure before this change.

**Evidence.** The passing run is recorded in
`build/qemu-x86-kwin-nested-dbus-heapfix-pass.log` and
`build/kwin-nested-dbus-heapfix-pass-run.log`. The serial log shows the D-Bus
daemon launch and address, the ListNames probe exit 0, the early `wayland-kde`
socket bind, `kwin-nested: connected to outer Wayland compositor`, and the
outer compositor's `Wayland server: seat bound v5`. The intermediate failures
are preserved in `build/qemu-x86-kwin-nested-largefile-run.log`,
`build/qemu-x86-kwin-nested-mmapfix-run.log`, and
`build/qemu-x86-kwin-nested-4g-elfloadfail.log`. The KWin version smoke and the
standalone D-Bus ListNames smoke still pass with the same kernel
(`build/kwin-version-postdbus-run.log`, `build/qemu-x86-kwin-version.log`,
`build/dbus-smoke-postdbus-run.log`, `build/qemu-x86-dbus-smoke.log`).

**Limits.** This section records the earlier nested test before Plasma Shell
staging. It verifies the backend connection and early socket bind, not KWin's
compositor or `waylandServer()->start()`. The D-Bus probe runs before KWin
finishes, and KWin's own D-Bus service registration is not verified. KF6CoreAddons
still reports a mapped-cache/file-mapping fallback and mlibc reports shared
semaphores unsupported. The D-Bus daemon logs socket-mode and fd-limit warnings
that it tolerates. W^X/JIT behavior and the current Plasma Shell/client evidence
are covered by the section above. QProcess/fork/vfork remain missing, the session
uses `XDG_RUNTIME_DIR=/ext` rather than `/run`, the `C` locale produces an XKB
Compose warning, and AArch64 runtime, physical storage, and `.ko/.sys`
compatibility are not verified here.

## Nested KWin 6.8.4 backend on the OS Wayland compositor (2026-12-20)

KWin can now run as a nested Wayland compositor on the OS desktop. The new
`linux:kwin-nested` boot module launches:

```text
kwin_wayland --wayland-display /os-wayland-0 --socket wayland-kde --width 1024 --height 768 --no-lockscreen --no-global-shortcuts
```

The process binds its private `wayland-kde` socket, opens its parent Wayland
connection to the outer `/os-wayland-0` compositor, and stays alive through the
runner's 10 s post-marker observation window. The outer compositor logs
`Wayland server: seat bound v5` for the KWin client. This is a
nested-backend milestone, not a Plasma session: Plasma Shell, a session D-Bus
daemon, and portal clients are not started.

The reproducible path is:

- `scripts/run-kwin-nested-qemu.ps1` stages the KWin boot module as
  `linux:kwin-nested` and the `runtime:usr` marker, attaches the KWin runtime
  GPT disk, and requires the markers
  `storage: KDE runtime root mounted read-only at /usr`,
  `kwin-nested: launched Linux KWin nested compositor`,
  `kwin-nested: private Wayland socket bound`, and
  `kwin-nested: connected to outer Wayland compositor`. It then observes KWin
  for 10 s and fails on a KWin exit or fault.
- `kernel/src/main.c` sets the Wayland socket rights to CONNECT and BIND for
  this process and gives it the KWin runtime environment. The private socket
  is bound early in KWin's `main`, before `a.start()`; the outer connection is
  a later backend-initialization marker. A per-process
  `wayland_socket_trace` flag makes the kernel log socket binds and
  `/os-wayland-0` connects from any KWin thread, because the outer connection
  can occur on a helper thread.
- Linux `flock` was missing from the ABI source. KWin/libwayland's lockfile for
  `wayland-kde` failed with `unable to lock lockfile ... /ext/wayland-kde.lock`,
  so KWin could not add the socket. `kernel/src/syscall/syscall.c` now handles
  x86-64 syscall 73 and AArch64 syscall 32 and validates the descriptor and
  operation. The shim does not yet track cross-process lock ownership; it is
  sufficient for the single compositor instance in this test.
- KWin's `GpuManager` constructs `UdevMonitor` and unconditionally calls
  `m_udevMonitor->fd()`. libudev-zero's
  `udev_monitor_new_from_netlink()` returned null because the Linux ABI has no
  AF_NETLINK, so the constructor faulted at a null `this`. The patch
  `patches/kde/libudev-zero-netlink-monitor-fallback.patch` falls back to an
  idle eventfd monitor when the netlink socket cannot be created, marks it
  dummy, and makes receive/enable no-ops. `scripts/build-kwin-graphics-deps.ps1`
  applies this patch; the rebuilt `libudev.so.1` is in
  `build/mesa-egl-x86_64-stage` and in the KWin runtime image. No hotplug events
  are delivered until AF_NETLINK exists.

**Evidence.** The clean run is recorded in
`build/qemu-x86-kwin-nested-clean-pass.log` and
`build/kwin-nested-clean-pass-run.log`; it shows the outer compositor's
`Wayland server: seat bound v5` and no KWin exit or fault. The earlier
diagnostic run is preserved in `build/qemu-x86-kwin-nested-debug-pass.log`.
Before the fixes, `build/qemu-x86-kwin-nested-lockfail.log` shows the lockfile
failure and `build/qemu-x86-kwin-nested-gpucrash.log` shows KWin's crash after
the Wayland socket was already bound. With the same kernel and runtime image,
the KWin `--version` smoke still passes (`build/qemu-x86-kwin-version.log`,
`build/kwin-version-postnested-run.log`), and the D-Bus ListNames smoke passes
with the same kernel (`build/qemu-x86-dbus-smoke.log`,
`build/dbus-smoke-postnested-run.log`).
The early socket-bind marker is not enough on its own; the required outer
connection marker is the stronger evidence for the nested backend.

**Limits.** This subsection records the first nested-backend test before the
session-D-Bus and Qt filesystem compatibility work above. It verifies the nested
backend connection and early socket bind, not KWin's full compositor/workspace/
QML startup or a Plasma client. The private socket is bound before the backend is
initialized; no client has yet connected to `wayland-kde`. KWin's QProcess paths
(Xwayland and positional applications) still need fork/vfork. KF6CoreAddons
reports a file-backed mmap fallback and mlibc reports shared semaphores
unsupported. The `C` locale produces an XKB Compose-file warning. The nested
KWin test is x86-64 only; AArch64, physical storage, and target Mesa rendering
remain unverified. The early `flock` shim's lack of cross-process conflict
tracking is a compatibility gap.

## KWin 6.8.4 runtime closure and version smoke (2026-12-20)

`kwin_wayland --version` now runs from the storage-backed `/usr` runtime root:
the KDE stage's KWin executable remains a boot module, but its Qt/KF6/KDE/Mesa
dependency closure, plugins, QML modules, and shared data are served from
`/usr`. The process prints `kwin 6.8.4` and exits 0. This version smoke itself
is a startup and library-closure check; the nested-backend and Plasma Shell
sections above record later tests that start the backend and connect Plasma Shell
to KWin's `wayland-kde` socket.

The reproducible path is:

- `scripts/resolve-linux-closure.py` recursively resolves the `DT_NEEDED`
  closure of `kwin_wayland` across the KDE, KF6, Qt, Mesa EGL/GBM, and mlibc
  stages. The KWin binary closure is 52 libraries: 71.1 MiB Qt, 21.4 MiB KF6 KWin,
  14.7 MiB KDE (`libkwin.so.6`), 27.4 MiB Mesa EGL/GLES/GBM plus display/input
  and other dependency libraries, and mlibc `libresolv.so`. The merged runtime
  tree also adds Qt plugins/QML, KF6 KWin plugins/QML/share, KDE
  plugins/QML/share, Mesa GBM/share, and the later KF6 Plasma
  plugins/QML/share. The current image, including the shared libdbus aliases and
  the Plasma Shell/plugin/QML union closure, has 181 closure libraries and 14,522
  files/933 directories/780.7 MiB of file data (see the sections above).
- `scripts/build-kwin-runtime.ps1` writes that tree into a cleanly unmounted
  1024 MiB, 16 KiB-block ext4 seed and wraps it with
  `scripts/make-os-data-gpt-image.py` into `build/kwin-runtime-gpt.img`. The
  runner mounts it read-only at `/usr` through the existing `runtime:usr` marker
  and AHCI GPT path. The tree does not fit a 1 GiB image with 32 KiB blocks (the
  host image copy failed with ENOSPC), and the host lwext4 `ext4_mkfs` rejects
  64 KiB blocks with EIO; 16 KiB blocks are the working setting. A 4 KiB-block
  image with the earlier 4 KiB AHCI bounce did not complete the 300 s version
  smoke (`build/qemu-x86-kwin-version-4k-slow.log`).
- `kernel/src/main.c` adds a `linux:kwin-smoke` launch block for
  `kwin_wayland --version`. It sets `LD_LIBRARY_PATH=/usr/lib` so the target Mesa
  EGL/GLES and gallium in `/usr/lib` take precedence over the base `/lib`
  `lib:libEGL.so.1` and `lib:libgallium-26.3.1.so` modules, plus the Qt
  plugin/QML and XDG paths, `KWIN_FORCE_OWN_QPA=1`, `XDG_RUNTIME_DIR=/ext`, and
  `WAYLAND_DISPLAY=/os-wayland-0`, and grants Linux network connect/listen
  rights. `kernel/src/syscall/syscall.c` logs the `kwin-smoke` thread exit
  status.
- `kernel/user/ahci_dma_test.c` now maps a 64 KiB data range in its existing
  64-page DMA pool and uses up to 64 KiB per block-service bounce. This reduces
  ATA-command overhead enough for the 16 KiB-block image to finish the version
  smoke.

**Evidence.** `scripts/run-kwin-version-qemu.ps1` stages the KWin boot module
and the `runtime:usr` marker, attaches the KWin runtime GPT disk, and waits for
the read-only `/usr` mount, the `kwin-smoke: launched Linux KWin runtime` log,
`kwin 6.8.4`, and `kwin-smoke: exited with status 0` (serial log
`build/qemu-x86-kwin-version.log`; the current WHPX/2-vCPU regression pass is
`build/qemu-x86-kwin-version-whpx-pass.log` with runner output
`build/kwin-version-whpx-pass-run.log`, while earlier TCG runs are preserved in
`build/kwin-version-run.log` and `build/kwin-version-postdbus-run.log` and the
first pass in `build/qemu-x86-kwin-version-first-pass.log`). The runner asserts
that base
`/lib` does not provide representative Qt/KF6/KWin modules, so those libraries
must come from `/usr`. The version run logs these nonfatal startup messages:

- `Failed to gain real time thread priority ... Operation not implemented (ENOSYS)`
- `Failed to bump RLIMIT_NOFILE limit, setrlimit() failed: Operation not permitted (EPERM)`
- `Qt depends on a UTF-8 locale, but has failed to switch to one.`

The version smoke therefore completes with the `C` locale. After the 64 KiB
AHCI bounce and the KWin launch block landed, the five-library `/usr` runtime
runner, the standard KDE/Qt smoke with libraries in `/lib`, and the D-Bus
client `ListNames` round-trip all still passed
(`build/kde-usr-runtime-run.log`, `build/kde-smoke-post-kwin-run.log`, and
`build/dbus-smoke-regression-run.log`). Their serial logs are
`build/qemu-x86-kde-usr-runtime.log`, `build/qemu-x86-kde-smoke.log`, and
`build/qemu-x86-dbus-smoke.log`.

**Limits.** This subsection covers only the version smoke. `kwin_wayland
--version` initializes `QGuiApplication` with KWin's static QPA plugin and loads
the library closure, but it exits before selecting or starting the nested
Wayland backend. The later nested-backend, session-D-Bus, and Plasma Shell
sections above record tests that start the backend, a session bus, and Plasma
Shell's client connection; none starts a working KWin compositor or renders a
Plasma session. KWin's QProcess start paths (Xwayland and positional
applications) and
the session manager's D-Bus/portal startup remain pending; the Linux ABI still
has no fork/vfork. The version smoke loads the target Mesa/EGL/GLES/GBM runtime
but does not render a KWin backend; nested-backend rendering remains unverified.
The UTF-8 locale warning remains a gap for a real session, and
`XDG_RUNTIME_DIR=/ext` is a temporary smoke setting rather than the planned
`/run` session directory. The runtime-root code and the KWin boot blocks are
x86-64 only; AArch64 and physical storage are not verified.

## Read-only ext4 `/usr` runtime root and KDE/Qt library loading (2026-12-20)

KDE/Qt target programs can now load their shared-library closure from a
storage-backed `/usr` instead of requiring every library as a `/lib` boot
module. A boot module tagged `runtime:usr` makes the x86-64 kernel mount the
AHCI GPT OS_DATA partition read-only at `/usr`; normal boots without the marker
leave the existing layout unchanged. The QEMU disk is a writable scratch copy
because the `ide-hd` device rejects a read-only block node; the kernel still
mounts the partition read-only.

The reproducible path is:

- `scripts/lwext4-journal-image` now supports `--manifest FILE`, `--clean`,
  `--skip-readme`, and `--block-size N`. `scripts/build-kde-usr-runtime.ps1`
  creates a cleanly unmounted 64 MiB ext4 image with 4096-byte blocks containing
  the five-library closure at `/lib` in the image (appearing as `/usr/lib` at
  runtime): Qt6Core, Qt6DBus, KF6CoreAddons, KF6I18n, and libresolv.
  `scripts/make-os-data-gpt-image.py` then wraps the seed in an OS_DATA GPT
  disk.
- `scripts/run-kde-usr-runtime-qemu.ps1` copies that GPT disk, supplies the
  `runtime:usr` marker, and launches the same `kmimetypefinder5` boot module.
  The boot configuration asserts that `/lib` does not provide the
  libQt6Core/libQt6DBus/libKF6CoreAddons/libKF6I18n/libresolv module tags, so
  the application must load them from `/usr/lib`; base libc/libm/libpthread/
  libdl/librt remain boot modules.

Corrected kernel/driver behavior:

- `kernel/src/storage/lwext4_blockdev.c` had rejected every block read on a
  read-only mount. Reads are now allowed in read-only mode and writes are
  rejected; this is what allowed the read-only ext4 mount to reach
  `ext4_mount`.
- The x86-64 Linux file-backed `mmap` path now reads through a 64 KiB heap
  buffer instead of 256-byte stack chunks. The runtime image also uses
  4096-byte ext4 blocks. The previous 1024-byte-block / 256-byte-loop path did
  not complete within the 240 s smoke window
  (`build/qemu-x86-kde-usr-runtime-1k-slow.log`).
- `kernel/user/ahci_dma_test.c` now verifies the GPT header when its ext2
  superblock probe does not match, and its block RPC service copies request
  data through the driver's own DMA page instead of DMA-mapping the received
  MemoryObject. The AHCI self-test and kernel GPT scanner now complete on the
  runtime disk.
- `kernel/src/main.c` adds the marker-controlled `/usr` mount. The GPT scanner
  and lwext4 read path are existing kernel services.

Evidence:

- `scripts/run-kde-usr-runtime-qemu.ps1` passed with
  `[user:ahci-dma-test] AHCI DMA read verified GPT header = 0`,
  `AHCI endpoint block service registered = 133153`,
  `storage: KDE runtime root mounted read-only at /usr`,
  `kde-smoke: launched Linux KDE/Qt application`, `text/plain`, and
  `kde-smoke: exited with status 0`
  (`build/qemu-x86-kde-usr-runtime.log`,
  `build/kde-usr-runtime-run.log`).
- The existing KDE/Qt smoke with its libraries in `/lib` boot modules still
  passed (`build/qemu-x86-kde-smoke.log`,
  `build/kde-smoke-regression-run.log`), and the D-Bus client EXTERNAL
  authentication plus `ListNames` round-trip still passed
  (`build/qemu-x86-dbus-smoke.log`,
  `build/dbus-smoke-regression-run.log`).

This section records the first read-only `/usr` mount and the five-library
KDE/Qt smoke; the KWin runtime-closure, nested-backend, session-D-Bus, and Plasma
Shell sections above extend the same mount with KWin libraries, plugins, QML, and
shared data and record the `kwin_wayland --version`, nested-backend, and Plasma
Shell socket-connection tests. None of these sections establishes a working KWin
compositor or renders a Plasma session. KWin's QProcess start paths remain blocked by the missing
fork/vfork process-creation route. The runtime-root image scripts and KWin boot
blocks are x86-64 only; the AArch64 mmap loop and boot marker are not changed.
Physical storage and GPT media beyond these QEMU fixtures remain unverified.

## D-Bus client authentication and ListNames round-trip, with Linux poll/sendto fixes (2026-12-20)

- The D-Bus smoke now runs a registered client probe after the daemon is up: `scripts/run-dbus-smoke-qemu.ps1` stages `dbus-daemon` (`linux:dbus-smoke`), `dbus-send` (`linux:dbus-send-smoke`), and `config/dbus-session-smoke.conf` (`lib:dbus-session-smoke.conf`). The client command is `dbus-send --bus=unix:path=/ext/dbus-smoke.sock --type=method_call --print-reply --dest=org.freedesktop.DBus / org.freedesktop.DBus.ListNames`, launched by `kernel/src/main.c` after the long boot sequence at thread name `linux-dbus-send-smoke`. `kernel/src/syscall/syscall.c` logs the client thread exit status.
- `dbus-send --address=` is D-Bus peer mode (the tool sets `is_bus = false`), so it does not send `Hello`; the bus then does not reply and the probe looks like a NoReply. The test command and the generated `os-session-service.json` ready probe in `scripts/build-dbus-x86_64.ps1` were changed to `--bus=...`; the staged descriptor under `build/dbus-x86_64-stage/usr/share/dbus-1/os-session-service.json` was also updated.
- Four Linux ABI/runtime gaps surfaced on the way to the client round-trip, all fixed:
  - `linux_epoll_pwait` rejected `maxevents > 32` (`THREAD_LINUX_EPOLL_EVENT_LIMIT`). D-Bus asks for 64, so the daemon repeatedly received `EINVAL` and eventually crashed in `socket_set_epoll_poll`. The syscall now accepts larger `maxevents`; returned events remain bounded by the internal 32-watch capacity. The daemon then stayed alive and progressed into authentication.
  - The kernel's lwIP `POLL*` values (`POLLIN=1`, `POLLOUT=2`, `POLLERR=4`, `POLLPRI=0x40`, `POLLHUP=0x200`, `POLLNVAL=8`) differ from Linux's poll ABI (`POLLIN=1`, `POLLPRI=2`, `POLLOUT=4`, `POLLERR=8`, `POLLHUP=0x10`, `POLLNVAL=0x20`). Without translation the D-Bus client's `ppoll` waiting for Linux `POLLOUT=4` never became ready. Shared conversion helpers and saved/restored user masks were added to the `poll`/`ppoll` paths for x86-64 and AArch64; RDNORM/RDBAND/WRNORM/WRBAND and RDHUP are mapped.
  - `sendto`/`recvfrom` rejected every nonzero flags argument, while D-Bus uses `send(MSG_NOSIGNAL)`. Both now accept `MSG_NOSIGNAL` (ignored; this OS does not deliver SIGPIPE) on x86-64 and AArch64. Before this, the client's credential-byte send failed and authentication never progressed.
  - The D-Bus daemon calls `getpwuid(0)` for bus policy. With no `/etc/passwd` it logged `Could not get password database information for UID of current process: Looking up user ID 0: I/O error (EIO)` and dropped the connection. `scripts/make-fat12-image.js` now creates `/etc`, `/etc/passwd` (`root:x:0:0:root:/:/bin/sh`), and `/etc/group` (`root:x:0:`) in the FAT12 root image alongside `README.TXT`. `build/fat12-demo.img` and `esp/boot-fat12.img` were regenerated and `esp/limine.conf` was rehashed; future x86-64/AArch64 builds use the same builder.
- Final clean success (`build/qemu-x86-dbus-smoke-client-final-pass.log`, `build/dbus-smoke-client-final-pass-run.log`) contains the daemon launch/address, the client launch, a `method return ... sender=org.freedesktop.DBus ... destination=:1.0 ...`, `string "org.freedesktop.DBus"`, `dbus-send-smoke: exited with status 0`, and the runner's `PASS D-Bus session daemon served dbus-send ListNames under the OS Linux ABI`. The daemon did not exit during the run. The earlier `Could not set mode 0777` and `Failed to set fd limit ... EPERM` warnings remain non-fatal. The AArch64 `syscall.c` compile check passes; runtime evidence is x86-64.
- The KDE/Qt filename-query smoke still passes with the final kernel and root image (`build/qemu-x86-kde-smoke.log`, `build/kde-smoke-post-dbus-client-run.log`).
- Limits: D-Bus is still launched from boot modules, not the OS app manager/session manager, and still uses the custom configuration and `/ext` socket instead of `/run/dbus` and `/usr/share/dbus-1/session.conf`. The probe is a one-shot registered `dbus-send` ListNames call; it is not a long-lived KDE session, service activation, name-ownership, portal, KWin, Plasma Shell, KScreenLocker, or fork/exec-based `QProcess` test. The `/etc` image contains only passwd/group (`/etc/machine-id` and other runtime files are absent); the poll translation does not cover every Linux poll flag, and the epoll watcher capacity remains 32. KWin and Plasma components remain unlaunched.

## D-Bus session daemon bring-up and Linux AF_UNIX/fcntl fixes (2026-12-20)

- Added a minimal session configuration `config/dbus-session-smoke.conf` that listens on `unix:path=/ext/dbus-smoke.sock` with EXTERNAL auth and a permissive default policy. The staged `dbus-x86_64-stage` configuration still targets `/usr/share/dbus-1/session.conf` and `/run/dbus`; this smoke uses the flat `/lib` module VFS and `/ext` so it can run without a KDE runtime root yet.
- `kernel/src/main.c` now recognizes an optional `linux:dbus-smoke` boot module and launches `dbus-daemon` with `--nofork`, `--config-file=/lib/dbus-session-smoke.conf`, and `--print-address=2` at thread name `linux-dbus-smoke`, with `HOME=/`, `LANG=C`, `LC_ALL=C`, and `PATH=/bin`. `kernel/src/syscall/syscall.c` logs `dbus-smoke: exited with status` for that thread.
- Added `scripts/run-dbus-smoke-qemu.ps1`, which stages the daemon and configuration into a scratch ESP, rehashes the Limine configuration, waits for the launch and listening-address markers, then verifies that the daemon has not exited.
- D-Bus exposed two general Linux ABI gaps, both fixed:
  - `linux_local_socket_parse_name` now accepts a pathname `AF_UNIX` sockaddr without the trailing NUL inside `addrlen`. D-Bus's `bind` uses `offsetof(sun_path) + strlen(path)` and previously received `EINVAL`.
  - `fcntl(F_SETFL)` on sockets and eventfds now ignores the access-mode bits returned by `F_GETFL` instead of rejecting them with `EINVAL`; `_dbus_set_fd_nonblocking` uses the get-flags/OR/`F_SETFL` pattern. The mask changes cover both x86-64 and AArch64 code paths.
  - Compile-only evidence for the shared AArch64 syscall path passed; runtime D-Bus evidence is x86-64.
- The successful run (`build/qemu-x86-dbus-smoke.log`, `build/dbus-smoke-run.log`) contains `dbus-smoke: launched session bus daemon`, `unix:path=/ext/dbus-smoke.sock,guid=...`, and the runner's `PASS D-Bus session daemon printed its listening address and stayed running under the OS Linux ABI`. The daemon did not emit `dbus-smoke: exited with status` during the post-address grace period. The earlier bind and nonblocking failures are preserved in `build/qemu-x86-dbus-smoke-bind-fail.log` and `build/qemu-x86-dbus-smoke-fcntl-fail.log`.
- Non-fatal warnings: D-Bus logs `Could not set mode 0777 on socket /ext/dbus-smoke.sock` because the OS local-socket namespace has no filesystem socket inode, and `Failed to set fd limit to 65536: Operation not permitted (EPERM)` because mlibc's fixed limits are not writable. The daemon continues running.
- Limits: the daemon is launched from a boot module, not the OS app manager/session manager; it uses a custom configuration and `/ext` socket, not `/run/dbus`. At this checkpoint no D-Bus client connection had been probed; the later checkpoint above records EXTERNAL authentication and a registered ListNames round-trip. Name-ownership/service-activation probes, KWin, Plasma Shell, KScreenLocker, portals, and fork/exec-based `QProcess` remain unlaunched. The earlier KDE/Qt filename-query smoke still passes with the updated kernel (`build/qemu-x86-kde-smoke.log`, `build/kde-smoke-post-dbus-run.log`).

## KDE/Qt runtime: arguments, environment, and filename query (2026-12-20)

- `kernel/src/main.c` now recognizes an optional `linux:kde-smoke` boot module and starts it with `load_elf64_user_image_args`: `argv = {"kmimetypefinder", "-f", "/README.TXT"}` and `envp = {"HOME=/", "LANG=C", "LC_ALL=C", "PATH=/bin"}`, thread name `linux-kde-smoke`, Linux ABI and read/write VFS rights. The module is optional and is not present in the normal ESP. `kernel/src/syscall/syscall.c` logs `kde-smoke: exited with status` for that thread so the test can assert a clean exit.
- `scripts/run-kde-smoke-qemu.ps1` now stages `kmimetypefinder5` as a separate `linux:kde-smoke` module instead of replacing `linux:mlibc-app`, adds the same Qt/KF6 and mlibc libresolv boot modules, rehashes the scratch ESP, and waits for three serial markers. The base x86-64 kernel was rebuilt and `esp/kernel.elf`/`esp/limine.conf` were updated.
- The successful run (`build/qemu-x86-kde-smoke.log`, `build/kde-smoke-positive-run.log`) contains:
  - `kde-smoke: launched Linux KDE/Qt application`
  - the Qt locale warning
  - `text/plain`
  - `kde-smoke: exited with status 0`
  - `PASS KDE/Qt target app queried /README.TXT and exited 0 under the OS Linux ABI`
- This verifies argv/envp delivery, target Qt/KF6 shared-library loading, `QCoreApplication`, `QCommandLineParser`, a filename/extension `QMimeDatabase` lookup, and a clean exit 0. The `-f` option uses filename/extension matching.
- A prior run with `-c` (content-only matching) reached `-c` handling, launched the same libraries, and exited with status 1 without emitting a MIME type (`build/qemu-x86-kde-smoke-argv1.log`, `build/kde-smoke-argv1-run.log`). Qt's bundled MIME database is enabled, so this points at the content-query/file-read path not yet being validated in this environment; that remains an open runtime issue.
- Limits: the component is still launched directly from a boot module, not through the app catalog/session manager; it runs no Qt platform plugin, Wayland connection, D-Bus session, KDE plugin/data load, or Plasma component. The Qt UTF-8 locale warning remains because the target has no usable UTF-8 locale environment. `QProcess`/fork/vfork remains unimplemented, and KWin/Plasmashell/KScreenLocker/portals/Plasma session remain unlaunched.

## First KDE/Qt target process runtime smoke (no-argument, 2026-12-20)

- At this checkpoint, `scripts/run-kde-smoke-qemu.ps1` copied the built `esp`, replaced the existing `linux:mlibc-app` payload with KDE CLI Tools `kmimetypefinder5`, and staged its dependency closure as `lib:` boot modules: target `libQt6Core.so.6`, `libQt6DBus.so.6`, `libKF6CoreAddons.so.6`, and `libKF6I18n.so.6` from the Qt/KF6 stages, plus mlibc `libresolv.so`. The ESP's existing `/lib/ld.so`, libc, libm, libpthread, libdl, and librt modules remained in place. The script rehashed the resulting Limine configuration, booted the standard q35 x86-64 test VM, and waited for the application's no-argument output.
- The successful run (serial log `build/qemu-x86-kde-smoke-noarg.log`, runner output `build/kde-smoke-noarg-run.log`) contains the target Qt warning `Detected locale "C" with character encoding "ANSI_X3.4-1968", which is not UTF-8`, the application's `No filename specified`, the kernel's `mlibc: dynamic sample exited with status 1`, and the runner's `PASS KDE/Qt target app loaded and executed under the OS Linux ABI: No filename specified`. The nonzero exit is expected because no filename argument was passed. The process received `argc=1` and no `envp` through the existing `linux:mlibc-app` loader path.
- This is the first KDE target binary that loads its target Qt/KF6 shared libraries under the OS Linux ABI and reaches `main`; `QCoreApplication` construction and `QCommandLineParser` argument handling ran. The process was launched from a boot module, not the app catalog or session manager, and used no Qt platform plugin, Wayland connection, D-Bus session, or filesystem data. The no-argument path does not exercise `QMimeDatabase`, KDE service/plugin discovery, or KDE configuration data.
- This supersedes the blanket earlier notes that no KDE target code had run in an OS session for this CLI stack. KWin, Plasma Shell, KScreenLocker, portals, and a full Plasma session remain unlaunched. `QProcess`/fork/vfork is still unimplemented, and the UTF-8 locale warning shows that a session environment will be needed. The newer checkpoint above supersedes this launch arrangement by staging a separate `linux:kde-smoke` module with argv/env; the no-argument evidence is preserved in `build/qemu-x86-kde-smoke-noarg.log` and `build/kde-smoke-noarg-run.log`.

## Target-stage ELF RPATH cleanup (2026-12-20)

- Added `scripts/clean-elf-rpaths.py` and the `CleanTargetElfRpaths` action in `scripts/build-kde-plasma.ps1`. The action scans every `build/*-stage` tree, parses ELF64 `PT_DYNAMIC`/`DT_STRTAB` entries, and rewrites Windows-host RPATH/RUNPATH values. Host search segments are removed; target-relative segments such as `$ORIGIN` are preserved; `/lib` and `/usr/lib` are added when missing. Only the existing dynamic string is overwritten in place, and a rewrite is refused if the replacement would be longer. Relocatable ELF objects and symlinks are skipped. The action is idempotent.
- `-Action CleanTargetElfRpaths` scanned 970 ELF files and 913 RPATH/RUNPATH entries, patched 675 host-tainted files (675 entries), and reported 0 errors. A second pass reported 0 host-tainted files/entries and made no changes. Evidence is in `build/elf-rpath-dryrun.log`, `build/elf-rpath-clean.log`, and `build/elf-rpath-verify.log`. `tests/test_clean_elf_rpaths.py` covers drive-letter colon splitting, Windows-backslash removal, `/lib:/usr/lib` idempotence, `$ORIGIN` preservation, and the non-host `$ORIGIN\` case; it passes.
- Post-clean samples: `plasmashell`, `kioclient5`, and `libKF6KCMUtils.so.6` now carry RUNPATH `/lib:/usr/lib`; `libQt6Core.so.6` keeps `$ORIGIN`. `build/mlibc-x86_64-shared-stage/lib/libc.so` keeps its non-host `$ORIGIN\` segment, which is intentionally not treated as a Windows host path.
- This removes the build-host RUNPATH packaging blocker from the staged Qt/KF6/KWin/Plasma trees. The KDE session still has not been launched and OS image/VFS integration remains pending. The cleanup action must be rerun after future installs that regenerate host RPATHs. Arbitrary `.ko`/`.sys` compatibility is unchanged.
- Earlier component checkpoints below that list target RPATH cleanup as outstanding describe the state at those checkpoints; this section supersedes those RPATH notes.

## KWin build checkpoint (2026-12-20)

KWin 6.8.4 now configures, builds, links, and installs into `build/kde-x86_64-stage/usr` (`kwin_wayland`, `libkwin.so.6.8.4`, KWin plugins, and package data). It has not been run on the OS yet. This checkpoint supersedes the older KWin/Qt/KWindowSystem limitations below.

- Target Qt 6.12.1 QtBase is now built with OpenGL ES 2/3 and EGL (`INPUT_opengl=es2`); Mesa 26.3.1 was rebuilt/staged with GLES2 and GBM; target `Qt6OpenGL` and an OpenGL-enabled QtDeclarative/QtQuick were built and installed, making `QQuickOpenGLUtils` and the QtQuick OpenGL backend available. Target QtDeclarative uses `FEATURE_quick_vectorimage=OFF` because the native host QtSvg package (and thus host `svgtoqml`) is absent; QtQuick VectorImage/svgtoqml remains disabled. The host QML tool package now includes `qmltestrunner`.
- Incomplete optional QtBase packages whose targets were not built (`Qt6OpenGLWidgets`, `Qt6Sql`, `Qt6TestInternalsPrivate`) are removed from the target stage; they remain unbuilt and are not required by KWin.
- QtBase WaylandClient now exposes `Qt6WaylandClientMacros.cmake`, and the missing QtBase Wayland graphics-integration plugins are built. KF6WindowSystem was rebuilt with `KWINDOWSYSTEM_WAYLAND=ON`; its local patch adds `find_package(WaylandScanner REQUIRED)`, and `KWaylandExtras` plus the KWayland platform plugin are installed. KGuiAddons remains Wayland-disabled.
- KWin's X11-only effect/workspace includes are guarded for `KWIN_BUILD_X11=OFF`; KWin links the compiler-rt builtins and target libffi archives; and its effect metadata stripping runs through the host Python interpreter with UTF-8.
- Still pending for Plasma: the additional KF6 frameworks (Declarative, KCMUtils, KDED, KIO, NewStuff, Notifications, Parts, Prison, Runner, StatusNotifierItem, TextEditor, TextWidgets, Wallet, IconThemes, KF6Screen, LayerShellQt, QCoro6, Plasma/PlasmaQuick/Activities/Stats), Plasma Workspace, portals, session manager, runtime stage/OS image integration, and a process-launch route (fork/exec) for KWin/QProcess and Plasma. KWin's systembell effect remains skipped (Canberra absent), Libcap absent, and Vulkan loader WSI disabled.
- At this checkpoint the installed `kwin_wayland` ELF had `/lib` plus host-stage absolute paths in its RUNPATH; the target-stage ELF RPATH cleanup section above now rewrites those entries to target library paths.

## Qt ShaderTools, Qt5Compat, and Qt6Sql checkpoint (2026-12-20)

- Target QtShaderTools 6.12.1 now builds and installs. The bundled glslang used iostreams that target libc++ removes when localization is disabled. `Patch-QtShaderToolsIostream` in `scripts/build-qt6-os.ps1` installs a small string-builder header from `patches/qt/QtShaderToolsIostreamCompat.h`, converts glslang's SPIR-V file output to C stdio, removes the unused glslang disassembler source from the built target, and drops the unused hex-float stream operators. `libQt6ShaderTools.so`, its headers, `Qt6ShaderToolsConfig.cmake`, and the CMake package files are staged; the target qsb tool is not built.
- Qt5Compat now receives the host `Qt6QmlTools`, `Qt6QuickTools`, and `Qt6ShaderToolsTools` package directories. With both the target `Qt::ShaderTools` and `Qt::Quick` targets present, the `Qt5Compat.GraphicalEffects` QML module builds again; all 105 build steps completed and the QML files plus `libqtgraphicaleffectsplugin.so` are staged under `usr/qml/Qt5Compat/GraphicalEffects`. This removes the earlier QtShaderTools/GraphicalEffects limitation.
- Qt6Sql is now built and installed from the QtBase build through `Build-AdditionalBase`/`Install-AdditionalBase`. `libQt6Sql.so`, public and private headers, and the `Qt6Sql`/`Qt6SqlPrivate` CMake packages are staged. The optional-module cleanup in `Install-CoreGui` no longer removes Qt6Sql once its target file exists.
- Still unbuilt Qt dependencies include Qt6Location; the additional KF6 frameworks required by plasma-workspace; the Plasma libraries; and the portal/session components. The target QtShaderTools qsb tool is intentionally absent and consumers use the host `Qt6ShaderToolsTools` package.
- A `-Action ConfigurePlasma` probe now reaches Qt6's `find_package` and reports only `Qt6Location` missing among the required Qt components; Qt6ShaderTools and Qt6Sql are accepted. The configure stops at Qt6Location before the later KF6 and Plasma checks.

## QtLocation and QCoro checkpoint (2026-12-20)

- QtLocation 6.12.1 is now fetched from the pinned source archive (SHA-256 `2bf9c9f48550412b2d4d18f3fa7bacd9af9a236a88a1376dc5741be2f6f9eb7b`), configured, built, and installed with the Qt target toolchain. `ConfigureLocation`, `BuildLocation`, and `InstallLocation` plus the archive fetch entries were added to `scripts/build-qt6-os.ps1`. `libQt6Location.so.6.12.1`, the `Qt6Location` CMake package, its QML modules, and geoservices plugins (including OSM) are staged. Its required Qt components (Qml, Quick, Test, QuickTest, Positioning, PositioningQuick, QuickShapes) were already present.
- QCoro 0.13.0 is pinned in `config/kde-plasma-6.8.4.json` at commit `98f23d8d8d67e9e24217d268927faec97c713fb0` and checked out at `build/kde-src/qcoro`. `scripts/build-kde-plasma.ps1` now has `ConfigureQCoro`/`BuildQCoro`, adds QCoro to `Fetch`, and installs it into `build/kf6-plasma-x86_64-stage/usr`. QCoro Core, DBus, and Network are built; QtWebSockets, QtQuick, QML, QtTest, tests, and examples are disabled because target QtWebSockets is not staged and `plasma-workspace` requires only the Core component.
- The `ConfigurePlasma` probe now passes Qt6 and QCoro. It stopped at `find_package(KF6 ... REQUIRED COMPONENTS ...)` because the following required KF6 components were not yet built and staged at this checkpoint: Declarative, IconThemes, ItemModels, KCMUtils, KDED, KIO, NewStuff, Notifications, Parts, Prison, Runner, StatusNotifierItem, TextEditor, TextWidgets, and Wallet. Their transitive KF6 dependencies also needed to be built. After KF6, `plasma-workspace` still requires the Plasma/PlasmaQuick/PlasmaActivities/PlasmaActivitiesStats libraries, KF6Screen, LayerShellQt, and the KWin/ScreenSaver D-Bus interface packages.

## Plasma KF6 framework checkpoint (2026-12-20)

- `config/kde-plasma-6.8.4.json` now defines `plasmaFrameworkModules` with 27 pinned KF6 modules, and the `BuildPlasmaFrameworks` action in `scripts/build-kde-plasma.ps1` completes them, fetching from the KDE GitHub mirrors and installing into `build/kf6-plasma-x86_64-stage/usr`. The staged set exposes 28 KF6 CMake packages (KNewStuff and KNewStuffCore are separate): KF6Attica, Bookmarks, BreezeIcons, Codecs, Completion, ConfigWidgets, Declarative, IconThemes, ItemModels, ItemViews, JobWidgets, KCMUtils, KDED, KIO, NewStuff, NewStuffCore, Notifications, Parts, Prison, Runner, Solid, Sonnet, StatusNotifierItem, SyntaxHighlighting, TextEditor, TextWidgets, Wallet, and XmlGui. QCoro remains staged in the same prefix.
- Link/build fixes: compiler-rt builtins are appended through `CMAKE_CXX_STANDARD_LIBRARIES`/`CMAKE_C_STANDARD_LIBRARIES`; extra modules build with `WITH_X11=OFF`, `BUILD_PYTHON_BINDINGS=OFF`, and `BUILD_TESTING=OFF`; Qt6PrintSupport is installed for KXmlGui and later modules. `CMAKE_FIND_ROOT_PATH` now also contains each stage parent, so absolute target paths such as `/usr/lib/qml/...` resolve; this fixed KDeclarative's KI18n QML module lookup and the subsequent KRunner/KDED provisioning.
- Host tools: native BreezeIcons `generate-symbolic-dark`/`qrcAlias` via `KF6_HOST_TOOLING` (24px icon generation disabled), native SyntaxHighlighting `katehighlightingindexer` via `KATEHIGHLIGHTINGINDEXER_EXECUTABLE`, host Perl, and a `--no-zstd` patch for the manual rcc call because target QtCore has zstd disabled while host rcc has it. KCodecs probers now include `<cstdlib>`.
- New compatibility work: libqrencode 4.1.1 is built into `PlasmaFrameworksStage` and pinned in the manifest; Prison uses `WITH_MULTIMEDIA=OFF`, `WITH_DMTX=OFF`, and `WITH_ZXING=OFF`. The minimal libmount now provides fstab parsing, iterators, filesystem source/target/root/options getters, and netfs/pseudofs classification; KIO is forced to use libmount instead of `getmntinfo`, uses `fstatat` instead of glibc `fstatat64`, and fdreceiver diagnostics use stdio. KParts uses the corrected pinned commit `bab06760c06836d5b16e7ba52b1725146534b578` (the earlier SHA was wrong, not a fetch-service failure). KTextWidgets builds with `WITH_TEXT_TO_SPEECH=OFF`; KTextEditor's Qt6TextToSpeech dependency is optional (speech actions compile only when the target exists), and its script stderr plus KCMUtils `kcmshell` output use stdio instead of unsupported libc++ iostream formatting.
- Deliberate restrictions: KNotifications has no Canberra audio; Solid's fstab/udisks2 backends and the `solid-hardware` diagnostic tool are disabled; Sonnet is built with `SONNET_NO_BACKENDS=ON`; KWallet builds without `ksecretd`, `kwalletd`, and `kwallet-query` (no libgcrypt/Gpgmepp); BreezeIcons 24px icon generation is off. QtNetwork is built without TLS (`QT_FEATURE_ssl=OFF`, OpenSSL disabled), so KIO's SSL-dependent sources, widgets, `kssld`, and HTTP/FTP workers are disabled and KIO HTTP/HTTPS support is unavailable.
- At this KF6 checkpoint, `ConfigurePlasma` found all required KF6 components (KF6DocTools remained optional and missing) and stopped at `find_package(Plasma 6.8.0 REQUIRED)` at `plasma-workspace/CMakeLists.txt:75`; libplasma was not yet pinned or built. Later requirements included KF6Screen, LayerShellQt, and the KWin/ScreenSaver D-Bus interface packages; the Plasma runtime also needs fork/exec. Configure warnings reported missing flatpak and AccountsService.

## Plasma libraries checkpoint (2026-12-20)

- `config/kde-plasma-6.8.4.json` now defines `plasmaLibraryModules` with these pinned 6.8.4 libraries: plasma-activities, plasma-activities-stats, libplasma, libkscreen, layer-shell-qt, and libksysguard. The new `BuildPlasmaLibraries` action in `scripts/build-kde-plasma.ps1` fetches them and installs into `build/kde-x86_64-stage/usr`. All six configure, build, and install; the staged CMake packages are Plasma, PlasmaQuick, PlasmaActivities, PlasmaActivitiesStats, KF6Screen, LayerShellQt, and KSysGuard.
- A minimal `ScreenSaverDBusInterface` CMake package and its D-Bus XML files (from the pinned kscreenlocker v6.8.4 source) are staged into `build/kde-x86_64-stage/usr`; the kscreenlocker daemon/greeter itself is not built.
- Fetch/setup fixes: `Invoke-PinnedCheckout` accepts optional sparse-checkout excludes. Plasma library fetches exclude `/.vim-template:*` (invalid Windows filenames) and disable NTFS/HFS path protection for those checkouts. The staged ECM `ECMQueryQt` now returns the target QML staging directory via `OS_QT_TARGET_QMLDIR`, allowing packages such as `Qt5Compat.GraphicalEffects` to be found. `CMAKE_PROJECT_INCLUDE` loads `qt6-global-wayland-scanner.cmake` to define `Wayland::Scanner`, and the host `gzip` executable is passed explicitly.
- Compatibility fixes: libplasma's unused `<KWindowInfo>` include (X11-only) is removed. libksysguard builds with NL and Sensors marked optional (libnl and libsensors are absent), no libpcap network plugin, and its `ksysguard-identify` output uses QTextStream instead of the target libc++ iostream formatting.
- Verification: `BuildPlasmaLibraries` exits 0. `ConfigurePlasma` now finds all required KF6 components, Plasma/PlasmaQuick, PlasmaActivities/Stats, KF6Screen, LayerShellQt, KSysGuard, KWinDBusInterface, and ScreenSaverDBusInterface. It stops at `find_package(Union 6.8.0 CONFIG REQUIRED)` (`plasma-workspace/CMakeLists.txt:362`).
- Remaining blockers for plasma-workspace configuration: Union (not built; depends on cxx-rust-cssparser and ryml), libqalculate (QALCULATE), libcanberra (Canberra; used in notification/sound components), and ICU. PolkitQt6-1 is requested only when the locale helper is generated (the default `GLIBC_LOCALE_GEN=ON`); configuring with `GLIBC_LOCALE_GEN=OFF` avoids that helper. X11/XCB are skipped because `WITH_X11=OFF`, and KF6NetworkManagerQt is not requested because `BUILD_GEOTIMEZONED=OFF`. Warnings also report missing optional/runtime packages: KF6KirigamiAddons, KF6QuickCharts, KF6UserFeedback, KF6Baloo, KF6DocTools, flatpak, AccountsService, Freetype, Fontconfig, PackageKitQt6, AppStreamQt, KExiv2Qt6, systemd, libxcrypt, and PipeWire.

## Plasma Workspace build checkpoint (2026-12-20)

- `plasma-workspace` 6.8.4 now configures, builds, and installs. `BuildPlasma` exits 0; the full build log is `build/kde-build-plasma-workspace.log`. Staged executables include `usr/bin/plasmashell`, `startplasma-wayland`, `krunner`, `ksplashqml`, `plasma_session`, `plasma-apply-lookandfeel`, `lookandfeeltool`, and other Plasma helpers. Staged CMake packages include LibKWorkspace, LibTaskManager, LibNotificationManager, LibKLookAndFeel, and KRunnerAppDBusInterface.
- `plasma-workspace` installation uses `DESTDIR=<build/kde-x86_64-stage>` with `--prefix /usr`, so absolute install destinations are captured under the stage root: `etc/xdg/plasmanotifyrc`, `etc/xdg/autostart/*`, `etc/xdg/menus/plasma-applications.menu`, and `usr/lib/libexec/plasma-startup-sound`/`plasma-fallback-session-*`. The `lookandfeeltool` alias is installed as a binary copy of `plasma-apply-lookandfeel` because the Windows build host cannot create the target symlink.
- The configuration uses the Wayland-only reduced-dependency profile: `WITH_X11=OFF`, `BUILD_GEOTIMEZONED=OFF`, `GLIBC_LOCALE_GEN=OFF`, and `UBUNTU_PACKAGEKIT=OFF`. Union, QALCULATE, and ICU are optional; the style KCM is skipped without Union, the calculator runner and ICU-backed timezone/transliteration features are disabled, and the Users KCM is skipped because libxcrypt is absent. X11-only components are skipped or compiled out (`xembed-sni-proxy` is skipped and `ksmserver` is not added); `KX11Extras`, `KWindowInfo`, `KStartupInfo`, `KUserTimestamp`, and `netwm.h` uses are guarded or removed, and X11 link dependencies are removed from the logout greeter and color-scheme tools. The appmenu plugin still builds with its X11 code disabled.
- Added build plumbing: a host-runnable `kcmdesktopfilegenerator` is built with the host Qt and the staged KCMUtils tooling target is pointed at it; the target libffi archive is linked into KDE runtime targets for Wayland closure support; and a no-op `libcanberra-mini` compatibility stub (vendored public header plus separate stub implementation) supplies the Canberra API used by plasma-workspace. Audio playback is intentionally unavailable. Because the target libc++ lacks localization, iostream-based diagnostics in libkworkspace, krunner's CLI, lnftool, kconf_update helpers, and the bookmarks runner were converted to QDebug/stdio/Qt output; the nightlight KCM's generated module data now uses the `ColorCorrect` namespace.
- Current limits: this stage has not yet been launched in the OS image. The kscreenlocker daemon/greeter and the xdg-desktop-portal KDE backend are still unbuilt, and `QProcess`/`fork`/`vfork` process creation remains a runtime blocker. At this checkpoint the installed KF6/KWin/Plasma binaries still carried build-host RUNPATH entries from CMake install-time RPATH rewriting; the target-stage ELF RPATH cleanup section above now addresses them (mlibc also searches `/lib` and `/usr/lib` by default). Arbitrary `.ko`/`.sys` compatibility is unchanged.

## Plasma Integration checkpoint (2026-12-20)

- Added a pinned `plasma-integration` repository (`invent.kde.org/plasma/plasma-integration.git`, commit `0414b9fec1cf06729a70618b10c3f723fb19047a`) to the manifest, the Fetch action, and new `ConfigurePlasmaIntegration`/`BuildPlasmaIntegration` actions. It is configured for Qt6 only with `BUILD_QT5=OFF`, `BUILD_TESTING=OFF`, `WITH_X11=OFF`, and the optional `XDGDesktopPortalKDE` runtime search disabled.
- `BuildPlasmaIntegration` exits 0. The KDE Qt platform theme plugin installs as `build/kde-x86_64-stage/usr/lib/plugins/platformthemes/KDEPlasmaPlatformTheme6.so`; `plasmaintegration5` translations are staged as well. Build evidence is in `build/kde-build-plasma-integration.log`.
- Compatibility patch: guard the `x11integration.h` include in `kdeplatformtheme.cpp` with `WITH_X11`; include the generated `config-platformtheme.h` in `kdeplatformtheme.h` and guard both the `X11Integration` forward declaration and its scoped pointer member. The X11 integration source remains built only when `WITH_X11` is enabled.
- Runtime limits: at the Plasma Integration checkpoint the Noto Sans, Noto Color Emoji, and Hack fonts were absent runtime suggestions; the later KDE runtime fonts checkpoint below stages those font files. The plugin has not been loaded in a running OS session. KScreenLocker remains blocked on a real PAM implementation, the KDE portal backend on KPipeWire/PipeWire, and the portal frontend on its GLib/portal dependencies.

## Breeze checkpoint (2026-12-20)

- Added a pinned `breeze` repository (`invent.kde.org/plasma/breeze.git`, commit `82a80257d6b756844bcd103827ba253652d172c5`) to the manifest, the Fetch action, and new `ConfigureBreeze`/`BuildBreeze` actions. It is built for Qt6 only with `BUILD_TESTING=OFF`, `BUILD_QT5=OFF`, `BUILD_QT6=ON`, `BUILD_CURSOR=ON`, `BUILD_WITH_QTQUICK=ON`, `WITH_DECORATIONS=ON`, and `WITH_WALLPAPERS=ON`. Breeze uses `__has_include` for `KX11Extras`, so it builds without X11 headers.
- `BuildBreeze` exits 0; build evidence is `build/kde-build-breeze.log`. Staged artifacts include the Breeze Qt style plugin (`usr/lib/plugins/styles/breeze6.so`), the KDecoration3 window decoration (`usr/lib/plugins/org.kde.kdecoration3/org.kde.breeze.so`), the style and decoration KCMs (`breezestyleconfig.so` and `kcm_breezedecoration.so`), `breeze-settings6`, `BreezeConfig.cmake`, Breeze color schemes, the default `Next` wallpapers, the Breeze/Breeze_Light cursor assets, and `kcursorgen`. The host `kcmdesktopfilegenerator` path is used for the generated KCM desktop files.
- Runtime limits: Breeze has not been loaded in a running OS session. It was initially built without `KF6FrameworkIntegration`; the later FrameworkIntegration checkpoint below adds it and relinks Breeze with `KF6::Style`. The KDE session still lacks the KScreenLocker runtime (PAM), the portal backend (KPipeWire/PipeWire), the portal frontend (GLib and related dependencies), OS-image integration, and fork/exec-based `QProcess` launch support. Installed KDE binaries still need target RPATH cleanup.

## KF6 FrameworkIntegration checkpoint (2026-12-20)

- Added a pinned `frameworkintegration` repository (`github.com/KDE/frameworkintegration.git`, commit `e5ae5dd3b6eddafe72ffd4b7d4dcb27fce7e5201`) to the manifest, the Fetch action, and new `ConfigureFrameworkIntegration`/`BuildFrameworkIntegration` actions. It is built with `BUILD_TESTING=OFF` and the KPackage install handlers enabled, and installs into `build/kf6-plasma-x86_64-stage/usr`.
- `BuildFrameworkIntegration` exits 0; build evidence is `build/kde-build-frameworkintegration.log`. The staged artifacts include `KF6::Style` (`libKF6Style.so.6`), the KStyle headers, the `FrameworkIntegrationPlugin` for kf6, the KNS KPackage install handler (`libexec/kf6/kpackagehandlers/knshandler`), and the `KF6FrameworkIntegration` CMake package. The KF6 target `KF6::Style` is exported by that package (there is no separate `KF6StyleConfig.cmake`).
- Breeze was reconfigured and rebuilt after FrameworkIntegration became available; `BuildBreeze` exits 0 and the staged Breeze style plugin now records `libKF6Style.so.6` in its NEEDED list. The optional AppStream/PackageKit install handler was not built because `packagekitqt6` and `AppStreamQt` are absent.
- Runtime limits: FrameworkIntegration and Breeze have not been loaded in a running OS session. The KDE session still lacks KScreenLocker (PAM), the portal backend (KPipeWire/PipeWire), the portal frontend (GLib and related dependencies), OS-image integration, fork/exec-based `QProcess` launch support, and target RPATH cleanup.

## KF6 UnitConversion and Plasma5Support checkpoint (2026-12-20)

- Added a pinned `unitconversion` repository (`github.com/KDE/kunitconversion.git`, commit `9763116523144f4c0aea2f0672295d1d34e13cb9`) to the manifest, the Fetch action, and new `ConfigureUnitConversion`/`BuildUnitConversion` actions. It is built with `BUILD_TESTING=OFF` and `BUILD_PYTHON_BINDINGS=OFF` (the Shiboken6/PySide6 Python bindings are not built). `BuildUnitConversion` exits 0; the `KF6UnitConversion` CMake package, headers, and `libKF6UnitConversion.so.6` are staged in `build/kf6-plasma-x86_64-stage/usr`. Build evidence is `build/kde-build-unitconversion.log`.
- Added a pinned `plasma5support` repository (`invent.kde.org/plasma/plasma5support.git`, commit `7bbdf85fa45ffb23e146f0bed82bb66e86c1639e`) to the manifest, the Fetch action, and new `ConfigurePlasma5Support`/`BuildPlasma5Support` actions. It is built with `BUILD_TESTING=OFF` after UnitConversion is staged. `BuildPlasma5Support` exits 0; `libPlasma5Support.so.6`, `Plasma5SupportConfig.cmake`, the `org.kde.plasma.plasma5support` QML module, and the Plasma5Support data-engine plugins are staged in `build/kde-x86_64-stage/usr`. `KF6NetworkManagerQt` is not staged, so the optional geolocation integration is not claimed. Build evidence is `build/kde-build-plasma5support.log`.
- Both components have not been loaded in a running OS session.

## KScreen checkpoint (2026-12-20)

- Added a pinned `kscreen` repository (`invent.kde.org/plasma/kscreen.git`, commit `f8ad887742b8e4b07c48ae5308de405758d7dbad`) to the manifest, the Fetch action, and new `ConfigureKScreen`/`BuildKScreen` actions. KScreen depends on the staged UnitConversion, Plasma5Support, libkscreen/KF6Screen, Plasma, PlasmaQuick, KCMUtilsQuick, LayerShellQt, and Qt6WaylandClient; all are available.
- Compatibility patch: `Apply-KScreenNoCliPatch` comments out the `add_subdirectory(kscreenctl)` entry. The `kscreenctl` target's `HelpStream` and `std::println(std::ostream&)` paths require iostream/localization support that target libc++ does not provide; skipping the CLI avoids changing the core KScreen targets. After the skip, `BuildKScreen` exits 0. Build evidence is `build/kde-build-kscreen.log`.
- Staged artifacts include the display configuration KCM `kcm_kscreen.so`, the `org.kde.kscreen` panel applet, `kscreen_osd_service`, `kscreen-console`, `kscreen-doctor`, `hdrcalibrator`, the KCM desktop file, and the associated QML/plasmoid data and translations. `kscreenctl` is not installed. Optional `KF6ImageFormats` is not staged, so the HDR test-image support is not enabled.
- Runtime limits: KScreen has not been loaded in a running OS session. The KScreenLocker runtime (PAM), portal backend (KPipeWire/PipeWire), portal frontend (GLib and related dependencies), OS-image integration, fork/exec-based `QProcess` launch support, and target RPATH cleanup remain outstanding.

## KDE CLI Tools checkpoint (2026-12-20)

- Added a pinned `kde-cli-tools` repository (`github.com/KDE/kde-cli-tools.git`, commit `edad9b66fd10a1a751bf56850c982e6ac805fbaf`) to the manifest, the Fetch action, and new `ConfigureKdeCliTools`/`BuildKdeCliTools` actions. It is built with `BUILD_TESTING=OFF`, `BUILD_DOC=OFF`, and `WITH_X11=OFF`; the host `kcmdesktopfilegenerator` is used for `kcm_filetypes.desktop`.
- Added `patches/kde/kde-cli-tools-target-compat.patch`, applied by `Apply-KdeCliToolsCompatibilityPatch`. The patch replaces the compatibility-symlink target with executable copies installed through `install(PROGRAMS ... DESTINATION ${KDE_INSTALL_BINDIR})`; the Windows build host cannot create the original target symlinks, and installing the copies as `FILES` would lose executable permissions. It also converts the `kioclient.cpp` and `ksvgtopng.cpp` stdout/error iostream paths to C stdio because target libc++ is built without localization/iostream formatting.
- `BuildKdeCliTools` exits 0; build evidence is `build/kde-build-kde-cli-tools.log`. Staged utilities include `kioclient`/`kioclient5`, `kde-open`/`kde-open5`, `kmimetypefinder`/`kmimetypefinder5`, `keditfiletype`/`keditfiletype5`, `ksvgtopng`/`ksvgtopng5`, `kstart`/`kstart5`, `kde-inhibit`, `kbroadcastnotification`, `plasma-open-settings`, `kinfo`, and `libexec/kf6/kdeeject`. The file-type KCM installs as `usr/lib/plugins/plasma/kcms/systemsettings_qwidgets/kcm_filetypes.so` with `kcm_filetypes.desktop`.
- Deliberate limits: the `kdesu` binary is not built because `KF6Su` is not staged (its translations are still installed); X11 support and documentation are disabled. The utilities have not been run in an OS session. The KDE session still lacks KScreenLocker (PAM), the portal backend (KPipeWire/PipeWire), the portal frontend (GLib and related dependencies), OS-image integration, fork/exec-based `QProcess` launch support, and target RPATH cleanup.

## KDE runtime fonts checkpoint (2026-12-20)

- Added `config/kde-runtime-fonts.json`, which pins Noto Sans, Hack, and Noto Color Emoji source URLs at exact commits and records SHA-256 checksums. Added the `StageKdeFonts` action to `scripts/build-kde-plasma.ps1`; it downloads into a build cache, verifies every checksum, and stages nine TTF files into `build/kde-x86_64-stage/usr/lib/fonts`.
- Staged fonts: Noto Sans Regular/Bold/Italic/BoldItalic, Hack Regular/Bold/Italic/BoldItalic, and Noto Color Emoji. Three upstream license files and a copy of the font manifest are staged under `build/kde-x86_64-stage/usr/share/licenses/kde-fonts`. fontTools 4.59.2 reports the expected families and styles (`Noto Sans` with Regular/Bold/Italic/Bold Italic, `Hack` with the same styles, and `Noto Color Emoji` Regular).
- Target Qt features are `QT_FEATURE_freetype=1`, `QT_FEATURE_harfbuzz=1`, and `QT_FEATURE_fontconfig=-1`. `QGenericUnixFontDatabase` therefore resolves to `QFreeTypeFontDatabase`, and `QPlatformFontDatabase::fontDir()` uses `QT_QPA_FONTDIR` when set or the first Qt libraries path plus `/fonts` otherwise. The session environment should set `QT_QPA_FONTDIR=/usr/lib/fonts` explicitly. Fontconfig remains absent, so non-Qt consumers that rely on fontconfig are not covered.
- `StageKdeFonts` exits 0 and reports 9 font files and 3 license files staged; the font database has not yet been exercised in a running OS session. In particular, Noto Color Emoji color-glyph rendering and fallback are not validated, and the font files still need to be included in the OS-image VFS.

## Build staging status (2026-12-19)

At the 2026-12-19 checkpoint no KWin or Plasma binary had been built or run on the OS; see the 2026-12-20 checkpoints above for the current KWin and Qt build state. The 17 KF6/Kirigami framework modules listed below plus KF6Holidays 6.30.0, KWayland 6.8.0, KDecoration3 6.8.4, KGlobalAccelD 6.8.4, the target Vulkan loader 1.4.372, libepoxy 1.5.10, xkbcommon 1.13.2 (XKB), libxcvt 0.1.3, lcms2 2.17, libdisplay-info 0.2.0, libdrm 2.4.134, libudev-zero 1.0.5, libevdev 1.13.7, mtdev 1.1.7, libinput 1.28.1, Mesa gbm 26.3.1, target Qt6WaylandClient/Private, Qt6Positioning, Qt6Core5Compat, Qt6UiTools, wayland-protocols 1.49, PlasmaWaylandProtocols 1.23.0, the KNightTime 6.8.4 library, and its `knighttimed` daemon now build/stage. The framework loop now builds the host KConfig compiler, no longer skips the daemon, and links target KDE executables with the mlibc Linux ABI startup (`_start`, `/lib/ld.so`). The remaining framework limitations are the stubbed KF6Holidays plan2 holiday-file parser, the unbuilt `Qt5Compat.GraphicalEffects` QML module (target QtShaderTools is absent), and the qttools UiTools-only build (other Qt tools disabled). KWin now configures successfully and its first build compiles Wayland protocol generation and many sources, but the build stops because target Qt was built with OpenGL/EGL disabled; its systembell effect is currently omitted because Canberra is not staged.

- ECM staging now uses a relative install layout. A relative `SHARE_INSTALL_DIR=share` passed on the CMake command line is normalized by CMake against the host workspace, which installed ECM under the repository root and produced an `ECMConfig.cmake` with a doubled prefix. `scripts/build-kde-plasma.ps1` now omits that argument; the staged config computes `PACKAGE_PREFIX_DIR` from its own location and resolves `ECM_MODULE_DIR` to the staged `share/ECM/modules`.
- The staged Qt 6.12.1 tree supplies QtCore, QtGui, QtNetwork, and QtDBus from QtBase, plus QtQml, QtQuick, and their QML import modules from QtDeclarative. QtXml, QtWidgets, QtTest, QtConcurrent, QtSvg, QtSvgWidgets, Qt5Compat/Core5Compat, and QtTools/UiTools were subsequently built and installed, including their module Dependencies files. The staged mkspec tree was also incomplete (`mkspecs/common/posix/qplatformdefs.h` was missing, blocking Qml compilation); `Install-CoreGui` now copies the source `common` and `features` mkspec directories into the stage.
- The host QML tools required to cross-build QtDeclarative (`qmlcachegen`, `qmltyperegistrar`, `qmlimportscanner`, `qmltc`, `qmlaotstats`, `qmldom`, `qmlformat`, `qmllint`, `qmltime`, `qmljsrootgen`, `qmlprofiler`, `qmlpreview`, `qmlplugindump`, `qmlscene`, `qmlcontextpropertydump`) were built as individual targets and staged into `build/qt6-host-tools/usr/bin`; `Qt6QmlToolsConfig.cmake` and a minimal `Qt6QuickToolsConfig.cmake` were created in that prefix. The full native QtDeclarative build/install is not needed solely to obtain these host tools. `scripts/build-qt6-os.ps1` now exposes `BuildHostDeclarativeTools` and `InstallHostDeclarativeTools` for this targeted path; the list omits `svgtoqml` until a native QtSvg package is available. The targeted build was exercised and the install action was verified against a temporary stage.
- The MSYS2 host `qtpaths.exe` aborts with `0xC0000139`. The QtDeclarative `.qmlls.build.ini` macro now omits its optional `qtpaths --query QT_INSTALL_DOCS` invocation (`Patch-QtDeclarativeQmllsDocDir` in `scripts/build-qt6-os.ps1`). This affects only the QML language-server documentation path, not the Qt libraries.
- Target QtShaderTools does not build yet: bundled glslang requires `std::fstream`/`<iomanip>`/iostreams, while the target libc++ is configured with `LIBCXX_ENABLE_LOCALIZATION=OFF` because mlibc is still missing the locale C API that libc++ expects. Target Qt Declarative treats ShaderTools as optional and configures without it. Full Qt Quick shader/KDE coverage will need either the missing mlibc locale API or a deliberate iostream-free patch for the bundled shader compilers. Kirigami currently avoids this by using the host `Qt6ShaderTools` package/qsb override for its shader resources.
- Target QtDeclarative's optional QML debug console similarly used `std::cerr`. `Patch-QtDeclarativeIostream` in `scripts/build-qt6-os.ps1` converts those stderr diagnostics to C stdio, so the target QtQml/QtQuick build can finish without enabling libc++ localization.
- Target Qt Declarative (QtQml/QtQuick) now builds and installs into the stage with install exit status 0; `libQt6Qml`, `libQt6Quick`, their QML import modules, and CMake packages are present. The target build required plugin auto-inclusion disabled (`QT_SKIP_AUTO_PLUGIN_INCLUSION=ON`), `CMAKE_MODULE_LINKER_FLAGS` added for QML module plugins, `Patch-QtDeclarativeIostream` for the qmldebug console, and `QT_GENERATE_SBOM=OFF` to bypass an unresolved QtBase SBOM external reference. Host helper tools come from the staged `Qt6QmlTools` prefix.
- Qt5Compat 6.12.1 now builds and installs Core5Compat into the target Qt stage; `ConfigureQt5Compat`, `BuildQt5Compat`, and `InstallQt5Compat` in `scripts/build-qt6-os.ps1` manage the source-archive fetch, build, and staging. The target configure disables iconv (`-DFEATURE_iconv=OFF`) because mlibc has no `iconv.h`, and `Patch-Qt5CompatQmlImports` guards `src/imports` on `TARGET Qt::ShaderTools`, so the `Qt5Compat.GraphicalEffects` QML module is not built until target QtShaderTools exists.
- QtTools 6.12.1 is configured as a UiTools-only build; `ConfigureQtTools`, `BuildQtTools`, and `InstallQtTools` in `scripts/build-qt6-os.ps1` build and install `libQt6UiTools.so.6.12.1` and `Qt6UiToolsConfig.cmake`. Assistant, Designer, Linguist, QDoc, QDbus, Qtdiag, QtPluginInfo, fullqthelp, and the other optional qttools features are disabled, so the Qt Assistant/Designer/Linguist/QDoc binaries are not built; only UiTools and its header-only helper modules are available.
- KDecoration3 6.8.4 is pinned at commit `0f8517ca9e86a4cfadb712ef1b0ce59d82b26c50` in `config/kde-plasma-6.8.4.json` (repository `plasma/kdecoration`), and the `Fetch` action now includes it. `ConfigureKDecoration` and `BuildKDecoration` in `scripts/build-kde-plasma.ps1` build and install `libkdecorations3.so.6.8.4`, `KDecoration3Config.cmake`, and translations into the KWin frameworks stage. KWin's KDecoration3 requirement is satisfied.
- KWin now configures successfully: its Qt6 components (including Core5Compat and UiTools), required KF6 6.30 frameworks, KDecoration3 6.8.4, KGlobalAccelD 6.8.4, libepoxy 1.5.10, the Vulkan loader 1.4.372, XKB (xkbcommon 1.13.2), libxcvt 0.1.3, lcms2 2.17, libdisplay-info 0.2.0, libdrm 2.4.134, libudev-zero 1.0.5, libevdev 1.13.7, mtdev 1.1.7, libinput 1.28.1, and Mesa gbm 26.3.1 are found. No required packages are missing; Libcap is optional and absent, and Canberra remains skipped. Plasma Workspace, the XDG portals, and the session manager have not been configured or built. KWin's first build compiles Wayland protocol generation and many sources, then stops at `QOpenGLContext` because the target Qt stage is configured with `INPUT_opengl=no`; the target Qt stage needs an OpenGL/EGL (likely GLES2) rebuild, and the Vulkan loader still needs WSI support.

### KF6 framework and host-tool checkpoint (2026-12-19)

- KCoreAddons, KI18n, KConfig, KArchive, KService, KDBusAddons, KGuiAddons, KWidgetsAddons, KWindowSystem, KColorScheme, Kirigami, KSvg, KCrash, KAuth, KIdleTime, KGlobalAccel, and KPackage 6.30.0 now build and install into `build/kf6-kwin-x86_64-stage/usr`. KI18n and KConfig use host gettext tools for their locale catalogs. KConfig's iostream diagnostics were converted to QTextStream to avoid the localization-less target libc++. KPackage's `kpackagetool6` console table output was converted from iostream formatting to QTextStream/QChar. QtSvg and QtSvgWidgets are built and installed. The loop now completes KWayland, KF6Holidays, and KNightTime (see the Wayland checkpoint below for the remaining compatibility caveat).
- KDE Kirigami 6.30.0 was added to the pinned framework set and ordered after KColorScheme and before KSvg. KColorScheme and KSvg now build; Kirigami and KSvg use the host `Qt6ShaderTools` package override so the host `qsb` tool compiles shader resources. qsb requires TEMP/TMP/TMPDIR to point at a writable `build/qt6-host-temp`, and Kirigami's OpenMP support is disabled.
- KAuth builds its Fake backend because PolkitQt6-1 is missing (privileged authorization is not functional). KCrash, KIdleTime, and KGlobalAccel build with X11 disabled (KIdleTime also with Wayland disabled); KArchive still has BZip2/LibLZMA/OpenSSL/libzstd disabled, and KGuiAddons/KWindowSystem remain X11/Wayland-disabled.
- KWayland, KF6Holidays, and KNightTime now build (with the parser caveat described below). The Plasma Workspace dependency list is substantially larger than the KWin framework set and includes additional frameworks/modules such as KF6Declarative, KCMUtils, KDED, KIO, Notifications, Parts, Runner, TextEditor, Wallet, and IconThemes, which still need to be added to the framework build script.
- KArchive builds with BZip2, LibLZMA, OpenSSL, and libzstd disabled (zlib enabled) to keep the initial dependency set small. KDBusAddons builds with X11 disabled; KGuiAddons builds with X11 and Wayland disabled; KWindowSystem builds with both X11 and Wayland backends disabled. Full Wayland support for those frameworks, and therefore KWin/Plasma, will require Qt6WaylandClient, WaylandProtocols, and PlasmaWaylandProtocols.
- Standard target zlib (`libz.a`, headers, zlib.pc) was built from QtBase's bundled zlib sources with the Qt-specific `Z_PREFIX`/Qt visibility hooks removed and staged in FrameworksStage for KArchive. Target QtWidgets needed a small `Patch-QtBaseWidgetsIostream` conversion of qwidget.cpp's debug stringstream to QByteArray; `BuildAdditionalBase` and `InstallAdditionalBase` in `scripts/build-qt6-os.ps1` now build/install QtXml, QtWidgets, QtTest, and QtConcurrent and copy their module Dependencies files. QtSvg 6.12.1 is now pinned in the same script with `ConfigureSvg`, `BuildSvg`, and `InstallSvg` actions after building and installing QtSvg/QtSvgWidgets into the target stage.
- Host Qt 6.12.1 dynamic libraries require libc++ 23.x, while the MSYS2 installation can still carry libc++ 22.1.1; `build/qt6-host-runtime/bin` supplies libc++/libunwind 23.1.6-2. Without that runtime, dynamic host Qt tools such as `qtpaths.exe` fail with 0xC0000139. `scripts/build-kde-plasma.ps1` now prepends the host runtime and host Qt `bin` directory to PATH at script start, so configure, build-only, and host KConfig compiler actions all share the working runtime. A rebuilt host qtpaths is staged under `build/qt6-host-tools/usr/bin` and exposed through `Qt6CoreToolsHostOverride`; `Get-KdeConfigureArguments` also puts those two paths first, ahead of the mingw64 gettext bin (`C:\msys64\mingw64\bin`, which contains a different `libc++.dll`), so host tools cannot accidentally load the wrong C++ runtime. Host `qdbuscpp2xml`/`qdbusxml2cpp` were rebuilt from QtBase sources and exposed through `Qt6DBusToolsHostOverride`; the staged Qt6DBus package was also completed with its `Qt6DBusDependencies.cmake`.
- The staged QtCore `qconfig.h` was stale and still had `QT_NO_DBUS`, even though the target QtBase build cache had D-Bus enabled. Reinstalling QtCore's `Unspecified` component installed the `QT_FEATURE_dbus 1` configuration. Existing KDE build directories must be removed and reconfigured after a Qt feature change because their precompiled headers capture the old configuration.
- A minimal libmount subset (`third_party/libmount-mini`, a mountinfo/mounts parser implementing the API KCoreAddons uses) is staged in the FrameworksStage so KCoreAddons links without a full util-linux build. A minimal libintl subset (`third_party/libintl-mini`) is staged for KI18n. `Stage-TargetMiniLibraries` in `scripts/build-kde-plasma.ps1` now builds and stages both libraries. ECM's generic `.po` processing is skipped through the staged ECM patch and `KDE_OS_SKIP_TRANSLATIONS=ON`; KI18n's own locale build uses host gettext tools. Python bindings are disabled. The target C/C++ compiler flags use an 8.3 short path for the Clang resource include directory to avoid a quoting failure with `C:\Program Files`.
- The host qtpaths/qdbus tool rebuilds, host runtime provisioning, standard target zlib staging, and the QtCore/QtDBus stage repairs were performed as workspace staging steps. The host KConfig compiler build and target redirect are now automated by `Build-HostKConfigCompiler`/`BuildHostKConfigCompiler`, but the other host-tool/runtime steps are not yet driven by the build scripts; a clean rebuild will need them folded into scripted provisioning. The libmount/libintl staging is automated by `Stage-TargetMiniLibraries`.

### Wayland, Qt Positioning, and KWayland checkpoint (2026-12-19)

- Target `Qt6WaylandClient`, `Qt6WaylandClientPrivate`, and `Qt6WaylandGlobalPrivate` now build and install from QtBase's `src/plugins/platforms/wayland` (the QtWayland source tree's `src/client` only carries feature glue). The Wayland QPA plugin and its bradient, fullscreen-shell, wl-shell, and xdg-shell integration plugins are also installed. `BuildBaseWaylandClient` and `InstallBaseWaylandClient` in `scripts/build-qt6-os.ps1` drive this; the QtBase configure now sets `CMAKE_MODULE_LINKER_FLAGS`, which was required to link the QPA plugin and its shell plugins.
- The generated install rules omitted `Qt6WaylandClientDependencies.cmake`, `Qt6WaylandClientPlugins.cmake`, and `Qt6WaylandClientPrivateDependencies.cmake`; `Install-BaseWaylandClient` copies missing package metadata from the QtBase build tree. Without them KWayland fails because `Qt6::WaylandGlobalPrivate` is not loaded.
- Target Qt6Positioning (plus PositioningQuick and its plugins) is built and installed. `scripts/build-qt6-os.ps1` now fetches and verifies the Qt 6.12.1 Positioning archive, exposes `ConfigurePositioning`/`BuildPositioning`/`InstallPositioning`, patches the bundled poly2tri/clipper debug ostream code, and passes the rebuilt host `Qt6CoreTools`/`Qt6DBusTools` override packages so `qdbusxml2cpp` does not fail with `0xC0000139`.
- wayland-protocols 1.49 (freedesktop, commit `ee78491a237eaff9389a0ccf8680521d074407d3`) and PlasmaWaylandProtocols 1.23.0 (commit `c5ac4db818f4a575a6ccfe0065b73ecfaba6e93e`) are pinned in `config/kde-plasma-6.8.4.json`, fetched by the KDE scripts, and staged. `Stage-WaylandProtocols` writes an absolute-prefix `wayland-protocols.pc`; `Build-PlasmaWaylandProtocols` builds and installs the Plasma protocol XMLs/CMake package, and `BuildKWinFrameworks` runs both after ECM.
- The KDE configure now includes the target Wayland, wayland-protocols, PlasmaWaylandProtocols, and a minimal Mesa EGL prefix, and passes the host `wayland-scanner` as `WaylandScanner_EXECUTABLE`. KWayland 6.8.0 configures against Wayland 1.26, Qt6WaylandClientPrivate, PlasmaWaylandProtocols 1.23.0, and its own generated protocol code. `ConfigureKWayland` and `BuildKWayland` actions exist; the built library is `build/kf6-kwin-x86_64-stage/usr/lib/libKWaylandClient.so.6.8.0`.
- The EGL prefix (`build/mesa-egl-x86_64-stage/usr`) contains Mesa 26.3.1 EGL/KHR headers, `libEGL`, `libgallium`, `libgbm`, the `dri_gbm` backend, GBM headers, and `egl`/`gbm` pkg-config files. `scripts/build-mesa.ps1 -EnableEgl -EnableGbm` builds the EGL+GBM profile with `gbm-backends-path=/usr/lib/gbm`; `scripts/stage-mesa-egl-gbm.ps1` refreshes `libEGL`, `libgallium`, `libgbm`, `dri_gbm`, the GBM headers, and `gbm.pc` into the prefix. The EGL/KHR headers and `egl.pc` were originally assembled manually. The EGL/GBM runtime itself has not been exercised yet.
- `scripts/build-wayland-libraries.ps1` also stages `protocol/wayland.xml` into `build/wayland-x86_64-stage/usr/share/wayland/` and writes a `wayland-scanner.pc` whose `pkgdatadir` points at the staged XML and whose `wayland_scanner` points at the host scanner. KWin's `Wayland_DATADIR` now resolves correctly, and its generated Wayland protocol commands succeed.
- `Apply-KWinOptionalCanberraPatch` in `scripts/build-kde-plasma.ps1` makes KWin's `find_package(Canberra)` non-required and builds `src/plugins/systembell` only when `Canberra_FOUND`. The patch is idempotent and re-applied on each KWin configure. With libcanberra absent, the systembell effect is deliberately skipped; building libcanberra later (along with its libltdl and Vorbis prerequisites) re-enables it.
- KGlobalAccelD 6.8.4 is pinned at commit `51250d65fa68722545333ab7257a3411aa423969` in `config/kde-plasma-6.8.4.json`, fetched by the `Fetch` action, and built by `ConfigureKGlobalAccelD`/`BuildKGlobalAccelD`. A local `Apply-KGlobalAccelDNoKioPatch` removes its KF6KIO/KF6JobWidgets build requirements and replaces the KServiceActionComponent launch path with a warning, because KIO is not staged. The KGlobalAccelD package is installed; launching application KService actions from global shortcuts remains disabled, while KWin's own global-shortcut registry component is available.
- KWin graphics and input dependencies are now scripted: `scripts/build-kwin-graphics-deps.ps1 -Action Fetch` and `-Action Build` clone/check out the pinned `vulkan-headers`, `vulkan-loader`, `libepoxy`, `xkbcommon`, `libxcvt`, `lcms2`, `libdisplay-info`, `libdrm`, `libudev-zero`, `libevdev`, `mtdev`, `libinput`, and `hwdata` repositories from `config/kde-plasma-6.8.4.json`, then install Vulkan-Headers 1.4.372, Vulkan-Loader 1.4.372, libepoxy 1.5.10, xkbcommon 1.13.2, libxcvt 0.1.3, lcms2 2.17, libdisplay-info 0.2.0, libdrm 2.4.134, libudev-zero 1.0.5, libevdev 1.13.7, mtdev 1.1.7, and libinput 1.28.1 into the EGL prefix. The Vulkan loader is built with XCB, Xlib, XRandR, and Wayland WSI support disabled; libepoxy is built EGL-only (no GLX/X11); xkbcommon is built without X11/Wayland tools or xkbregistry; libxcvt is built library-only (no `cvt` executable or man page); lcms2 is built with tests, utils, JPEG/TIFF support, and plugins disabled; libdrm is built core-library-only with all vendor drivers, tests, man pages, udev, and valgrind support disabled. libdisplay-info uses the pinned hwdata `pnp.ids` copied into its source tree (`Apply-LibDisplayInfoLocalPnpPatch`), and `PYTHONUTF8=1` is set for the Windows Python table generator. The Meson cross file now includes `build/linux-uapi-clean/usr/include` so libdrm can find `linux/types.h` and `asm/ioctls.h`. KWin configure now completes successfully.
- GBM is built from the pinned Mesa source: `scripts/build-mesa.ps1 -EnableEgl -EnableGbm` enables the Mesa GBM library and its `dri_gbm` backend, sets `gbm-backends-path=/usr/lib/gbm`, and produces Mesa 26.3.1 `libgbm`. `scripts/stage-mesa-egl-gbm.ps1` stages the shared libraries, backend, headers, and `gbm.pc`. KWin configure finds gbm 26.3.1.
- The input stack is now built and staged: libudev-zero 1.0.5 (libudev pkg-config version 251), libevdev 1.13.7, mtdev 1.1.7, and libinput 1.28.1. libudev-zero and libevdev use Meson; mtdev is compiled directly because upstream is autotools-only; libinput is built with tests, documentation, debug-gui, and libwacom disabled. `Apply-LibinputMesonPatch` replaces the `tools-builddir-lookup-installed` test workdir `/tmp` with `meson.current_build_dir()`, because Meson 1.11 rejects the drive-less absolute path on Windows; tests are not run. KWin now finds UDev and Libinput 1.28.1.
- `Apply-KWinOptionalLibcapPatch` in `scripts/build-kde-plasma.ps1` changes KWin's Linux-only Libcap package from required to optional and guards the `setcap CAP_SYS_NICE=+ep kwin_wayland` install step with `Libcap_FOUND`. No libcap library or `setcap` executable is staged, so KWin will not mark `kwin_wayland` with `CAP_SYS_NICE`; this disables automatic real-time scheduling capability setup but does not remove a compile-time dependency.
- KWin's Wayland tooling now uses a host-built `qtwaylandscanner_kde`: `Build-HostQtWaylandScannerKde` in `scripts/build-kde-plasma.ps1` builds it with host Qt and the MSYS2 clang64 compiler, KWin is configured with `QTWAYLANDSCANNER_KDE_EXECUTABLE`, and `KF6_HOST_TOOLING` is removed with `-U` on each configure. This clears the KF6Config/KF6Package host-tooling `-NOTFOUND` include errors while satisfying KWin's cross-build requirement.
- `Apply-KWinNoIostreamPatch` in `scripts/build-kde-plasma.ps1` replaces KWin's `std::cerr`/`std::cout`/`std::endl` usage in `kwindowprop/main.cpp` and `main_wayland.cpp` with C `fprintf`, and replaces the renderloop debug CSV's `std::optional<std::fstream>` with a `FILE*` plus a destructor. The target libc++ was built with `_LIBCPP_HAS_LOCALIZATION=0`, which removes the char-pointer `std::ostream` inserters, `std::endl`, and `std::fstream`; these local patches let KWin compile past those files. The KWin build now proceeds to its Qt OpenGL integration and stops at `QOpenGLContext` because the target Qt stage has `INPUT_opengl=no`, `QT_FEATURE_opengl=OFF`, `QT_FEATURE_egl=OFF`, and `QT_FEATURE_opengles2=OFF`.
- KF6Holidays 6.30.0 (commit `b9682cab50477cc90e90f727ab1ebb5065191d8f`) is pinned, and the build applies `patches/kf6/kholidays-disable-plan2-parser.patch` via `Apply-KF6HolidaysPlanParserPatch`. The patch removes the flex/bison plan2 holiday-file parser and stubs its driver because the parser uses C++ iostreams unavailable under target libc++ with localization disabled. The library, `KHolidays::SunEvents`, and the QML plugin install, but plan2 holiday-file parsing returns no generated events; this is a documented compatibility gap to be replaced by a non-iostream parser or a libc++ localization upgrade.
- The target KF6Config `KF6::kconfig_compiler` is a target ELF and cannot run on Windows. A native host compiler is now built from the pinned KConfig 6.30.0 sources with host MSYS2 Clang and host Qt 6.12.1 at `build/kf6-host-kconfig-compiler/kconfig_compiler_kf6.exe`. `scripts/build-kde-plasma.ps1` builds it after the KConfig module install and rewrites the staged `KF6ConfigCompilerTargets*.cmake` files so `KF6::kconfig_compiler` points to the host executable. `-Action BuildHostKConfigCompiler` performs the same build and redirect on demand.
- Target KDE executables now use the mlibc Linux ABI startup. `scripts/build-kde-plasma.ps1` gives executable link flags `-pie -Wl,-e,_start -Wl,--dynamic-linker,/lib/ld.so -Wl,-z,now -Wl,-rpath,/lib` plus `build/mlibc-x86_64-shared/sysdeps/linux/Scrt1.o` and `crti.o`. `crtn.o` is attached only to executable targets by `scripts/kde-executable-crtn.cmake`, injected through `CMAKE_PROJECT_TOP_LEVEL_INCLUDES`; shared and module libraries do not link any of these startup objects. Existing build directories had the earlier global `CMAKE_CXX_STANDARD_LIBRARIES`/`CMAKE_C_STANDARD_LIBRARIES` values removed with `-U` during reconfiguration. After reconfiguring KNightTime, `knighttimed` links with entry point `0x304f0` in `_start`, interpreter `/lib/ld.so`, and RUNPATH containing `/lib`; the previous `cannot find entry symbol _start` warning is gone. The target Qt toolchain's own target executables still use `-Wl,-e,main` and were not changed.
- KNightTime 6.8.4's library and CMake package and its `knighttimed` daemon now build and install; the daemon's `kdarklightsettings` and `kdarklightstate` classes are generated by the pinned host KConfig compiler. The build script no longer applies `patches/kde/knighttime-skip-daemon.patch` and no longer sets `KDE_OS_SKIP_KNIGHTTIMED`. The daemon is installed at `build/kf6-kwin-x86_64-stage/usr/lib/libexec/knighttimed` (build artifact 814,712 bytes). It has not been executed on the OS; its target ELF now has the normal `_start` entry and `/lib/ld.so` interpreter, but its runtime library and D-Bus packaging remain untested.
- KWin now configures successfully but has not been fully built or run. Its Qt6 components, required KF6 6.30 frameworks, KDecoration3 6.8.4, KGlobalAccelD 6.8.4, libepoxy 1.5.10, Vulkan loader 1.4.372, XKB 1.13.2, libxcvt 0.1.3, lcms2 2.17, libdisplay-info 0.2.0, libdrm 2.4.134, libudev-zero 1.0.5, libevdev 1.13.7, mtdev 1.1.7, libinput 1.28.1, and Mesa gbm 26.3.1 are found. No required packages are missing; Libcap is optional and absent. The first build compiles Wayland protocol generation and many sources, then fails at `QOpenGLContext` because target Qt has `INPUT_opengl=no`, with `QT_FEATURE_opengl`, `QT_FEATURE_egl`, and `QT_FEATURE_opengles2` all OFF. The target Qt needs an OpenGL/EGL-enabled rebuild (likely OpenGL ES 2), along with target Mesa GLES2. The Vulkan loader still has all WSI support disabled, and the staged EGL/GBM runtime has not been exercised yet.
- The target QtBase reconfigure re-ran feature auto-reset and rebuilt QtGui. The actual QtCore feature config hash still matches the staged `qconfig.h`, so the public feature set did not change; the staged Qt libraries were not resynced. A full QtBase/QtDeclarative rebuild with OpenGL/EGL enabled remains a prerequisite for KWin runtime support.

## Planned process and display shape

The OS keeps its current Wayland desktop as the outer compositor. KWin runs as
a nested Wayland client on `/os-wayland-0`; Plasma Shell is a separate managed Linux
ABI application connected to KWin's private Wayland socket. A session manager
sets KWin's `WAYLAND_DISPLAY=/os-wayland-0`, starts the session D-Bus daemon with
`--nofork --config-file=/usr/share/dbus-1/session.conf` after creating
`/run/dbus`, then starts KWin, `plasmashell`, `xdg-desktop-portal`, and
`xdg-desktop-portal-kde` as independent OS-managed modules. Service activation
must route through the OS app manager or these services must be prestarted;
`dbus-daemon` must not fork children to activate them; do not use
`dbus-run-session` on this ABI.

The proposed nested KWin command is:

```text
kwin_wayland --wayland-display /os-wayland-0 --socket wayland-kde --width 1024 --height 768 --no-lockscreen --no-global-shortcuts
```

The session manager sets Plasma and portal clients to
`WAYLAND_DISPLAY=wayland-kde` and
`DBUS_SESSION_BUS_ADDRESS=unix:path=/run/dbus/session.sock`. The OS compositor
currently binds its outer Wayland socket at `/os-wayland-0`; KWin uses the
explicit private name `wayland-kde` so its client socket cannot collide with it.

Do not pass `--exit-with-session` or positional applications: KWin starts those
with `QProcess`. `--xwayland` is opt-in, but enabling it also starts Xwayland
with `QProcess` and `UseVFork`. The current x86_64 Linux ABI only accepts
thread-form `clone` flags and has no `fork`/`vfork`; these process-start paths
remain runtime blockers until process creation is supported or replaced by OS
app-manager launches. Thread support alone does not satisfy `QProcess`.

## Outer Wayland protocol requirements

KWin's nested backend requires `wl_compositor` v4+, `wl_subcompositor`,
`wl_shm`, `xdg_wm_base`, `wp_single_pixel_buffer_manager_v1`, `wp_viewporter`,
`wl_seat`, `zwp_pointer_constraints_v1`, and `wp_presentation`. KWin 6.8.4
returns failure from its nested backend initializer if any of those globals is
missing. The OS compositor now implements the single-pixel buffer and
presentation-time protocols; presentation feedback is emitted after software
scene composition with a monotonic timestamp and without claiming hardware
vsync. Its XML is pinned to wayland-protocols 1.41 commit
`71da8bd7f9fd3ea7c5d87ad19ca087eeca137673` (SHA-256
`1c3eb4022ee390e1eecb96e15171e263dba80c5da022fd59c42dc0f15284385`). The KWin
source also probes fractional-scale, tearing-control, color-management, and
DMA-BUF globals; it can operate without those optional globals. Xwayland
additionally needs X11/XCB/X.Org protocol libraries and a process-launch route.

## Build dependency chain

The exact source pins and first-stage build actions are in
`config/kde-plasma-6.8.4.json` and `scripts/build-kde-plasma.ps1`. Run
`-Action FetchKWinFrameworks` to fetch the exact ECM/KF6 6.30.0 commits plus
KWayland 6.8.0 and KNightTime 6.8.4. `-Action BuildKWinFrameworks` builds them
in dependency order into `build/kf6-kwin-x86_64-stage/usr`, with an 8 GiB
free-space reserve. KWin 6.8.4
requires Qt >=6.11 and KF6 >=6.30. Its direct Frameworks modules are Auth,
ColorScheme, Config, CoreAddons, Crash, DBusAddons, GlobalAccel, GuiAddons,
I18n, IdleTime, Package, Service, Svg, WidgetsAddons, and WindowSystem, plus
ECM, KWayland, KNightTime, and Libcap. Plasma Workspace adds Archive,
Declarative, Holidays, IconThemes, ItemModels, KCMUtils, KDED, KIO, NewStuff,
Notifications, Parts, Prison, Runner, StatusNotifierItem, TextEditor,
TextWidgets, Wallet, Plasma/PlasmaQuick/Activities, KF6Screen, LayerShellQt,
QCoro6, PlasmaWaylandProtocols, D-Bus, Canberra, Zlib, and UDev. The KDE portal
backend additionally requires KIO, KPipeWire, PipeWire, XKB, Qt Wayland private
packages, Wayland protocols, and the same KF6 release line. These are staged
inputs, not implied to be installed by this source checkout. Additional Plasma
Workspace Frameworks are tracked separately in the manifest and use
`build/kf6-plasma-x86_64-stage/usr`; the KWin-minimum stage does not claim to
satisfy them.

## OS portal and permission-service mapping

Portal backends must call OS-owned services. They must not treat D-Bus method
access as permission to perform the operation directly.

| Portal request | OS-owned service and policy |
| --- | --- |
| FileChooser / OpenURI | File manager and application broker; issue scoped VFS capabilities for selected files and approved URI handlers only. |
| Screenshot / ScreenCast | Display capture service; show consent, restrict outputs/regions, and expire capture capabilities when the portal session closes. |
| RemoteDesktop | Input and display services; separate pointer/keyboard grants, show persistent user consent, and revoke on session end. |
| Settings | Central settings service; expose only documented per-user values and notifications. |
| Inhibit | Power manager; allow bounded sleep/shutdown inhibitors with owner and timeout tracking. |
| Background | Startup policy service; register an application identity and requested activities, never execute arbitrary shell strings. |
| Account / Notification | User-account and notification-center services, scoped to the requesting user. |

The initial implementation should prestart the portal processes from the OS
session manager. A later D-Bus activation adapter can map service names to
registered app-manager modules after it can launch and supervise processes.

## VM and DMA-BUF compatibility checkpoint (2026-12-20)

KWin's softpipe contexts allocated texture caches for every sampler slot at
creation. Allocate those caches on binding instead. Linux VM operations now
serialize changes to the same address space, preserve syscall return values,
support RWX mappings for Linux, and expose mapped permissions in
`/proc/self/maps`. The mlibc smoke covers concurrent mapping and KSharedDataCache
style file reservation.

The outer compositor imports linear, single plane XRGB8888, ARGB8888,
XBGR8888 and ABGR8888 DMA-BUFs and copies them into its framebuffer snapshot.
It converts red and blue channels for the BGR formats. It publishes v4
feedback when a DRM or software udmabuf device is present.

The x86 QEMU smoke verified buffer import and feedback.
The AArch64 four CPU smoke verified concurrent mappings, cache allocation and
`execve` argument and environment handling. KWin connected to the outer
compositor and Plasma Shell launched, but the guest had no DRM render node:
KWin did not establish a rendered Plasma session. Rendering and presentation
still require validation through the software or hardware path.

## KWin memory and filesystem checkpoint (2026-12-20)

The original `build/qemu-x86-kwin-nested.log` recorded an ENOMEM for a
532480-byte anonymous mapping with 937 regions. The baseline had a 1024-region
limit and 512 MiB process and global page limits. The old trace did not record
page totals, so it cannot establish which page allocation limit was reached.
The current failure trace includes process, break and global page counts.

Adjacent private anonymous mappings now share interval metadata. Partial
`munmap`, `mprotect`, and `mremap` split or join intervals as needed. The
mlibc smoke covers 1152 adjacent mappings and concurrent syscall returns.
The process memory budget is 1536 MiB and the global user-page budget is
2048 MiB on x86_64 and AArch64. Pages are still committed eagerly.

Directory reads retain the directory before releasing the process spinlock.
The blocking VFS lock serializes cursor updates. The smoke exercises directory
enumeration and relative access while a sibling polls. KWin runtime packaging
can select a newer built `libkwin.so.6` and resolves its dependencies with its
SONAME checked. This avoids stale installed Qt shader resources on Windows.

The four-CPU x86_64 QEMU smoke connected KWin to the outer compositor and
launched Plasma Shell. A rendered Plasma frame and its private socket connection
remain to be verified.
The outer DMA-BUF implementation currently imports linear single-plane
32-bit RGB and BGR formats. Version 4 feedback can identify the software
udmabuf device. A real DRM render node,
accelerated rendering and a verified displayed Plasma frame remain open.


## Concurrent filesystem and presentation verification

The x86 Linux syscall path now retains file, directory and socket references
while holding the process descriptor lock. Blocking VFS work happens after
that lock is released. Descriptor installation and removal use the same
process lock. The mlibc smoke exercises duplicate descriptors, positional
I/O, truncation, synchronization and polling across sibling threads.

KWin runtime packaging also prefers a newer built Mesa Gallium library when
its SONAME matches. The nested QEMU runner uses a separate ESP per run and a
QEMU disk snapshot. Its optional `-BaseEsp` parameter accepts a clean boot
tree for isolated testing.

Four-CPU x86 QEMU runs connected KWin to the outer compositor and launched
Plasma with a session D-Bus. The four-CPU AArch64 smoke passed the VM, filesystem and
threading checks. A separate x86 run initialized and stopped Linux
libcurve25519 and read an AHCI sector through Windows StorAHCI. Host DBT,
Windows compatibility and Linux module audit tests also passed.

The DMA-BUF smoke checks v4 feedback with the device identity,
imports linear XRGB and vertically inverted ABGR buffers, and verifies
converted pixels in the scene and packed presentation buffer after display
submission. The x86_64 four-CPU QEMU run passed and the AArch64 compositor
compiled. Physical scanout, accelerated Plasma
rendering, broad driver coverage and arbitrary `.ko` and `.sys` compatibility
remain unverified. The standalone Wayland input smoke requires input injection
from the QEMU runner.

The compositor now identifies its software device through the actual
`/dev/udmabuf` character node when no DRM node is available. It advertises
v4 feedback for that device and imports CPU-coherent linear buffers. KWin's
software render device uses the same node identity. The smoke checks both
feedback objects against the actual device identity. A DRM node remains the
preferred identity when available. This path does not provide hardware
acceleration or arbitrary DMA-BUF modifiers.

The nested QEMU runner accepts `-PreferBuiltKWinLibrary` and
`-PreferBuiltMesaLibraries` to load the current KWin library and the staged
Mesa EGL and Gallium libraries from the boot-module library filesystem.
These options are useful when testing against an older runtime image.
The normal runtime build resolves its own library closure.
Use `-RequireDmaBufFrame` to require a composed DMA-BUF frame in the nested
smoke. The marker records a frame from the outer compositor's clients.

## Pending Wayland buffer lifetime

The compositor now listens for destruction of an attached buffer until the
surface commit consumes it. Destroying a pending buffer clears the pending
reference and removes the surface content on the next commit. Replacing the
buffer or destroying the surface removes the old listener.

The DMA-BUF smoke exercises destruction before commit and replacement followed
by destruction of the old buffer. Four-CPU x86-64 and AArch64 QEMU runs passed
the import, presentation, KSharedDataCache allocation and concurrent mmap
checks. The x86-64 cache check requires the larger KDE `/ext` image, as used
by the nested KWin runner.

## Software output and startup checks

The KWin build applies `patches/kde/kwin-os-wayland-shm.patch` to support a
bounded shared-memory output path when software EGL has no import formats.
`-RequireKWinShmFrame` requires a KWin subsurface to reach the outer display.
The single-layer fallback composes the scene and cursor together. In the
four-CPU x86-64 QEMU smoke, KWin presented a 1024×768 shared-memory subsurface
and Plasma Shell connected to its Wayland socket. The outer compositor checks
the presented pixel against the imported buffer before reporting the frame.

Use `scripts/run-kwin-nested-qemu.ps1 -WithPlasmaShell -PreferBuiltKWinLibrary
-PreferBuiltMesaLibraries -RequireKWinShmFrame` to repeat the check. This
exercises software EGL output. DMA-BUF import has a separate smoke test.
For an isolated build, pass `-KernelImage` and `-CompositorImage` to the
nested runner so it uses the current artifacts. The ESP may contain an older
compositor. `scripts/build-wayland-framebuffer-demo.ps1 -OutputDirectory
<directory>` places the Wayland binaries in a separate directory.
The DMA-BUF runner accepts `-MemoryMiB` for hosts with limited available memory.
The latest isolated x86-64 and AArch64 runs passed DMA-BUF v4 import and
presentation. The x86-64 nested run presented KWin via shared memory and
connected Plasma Shell to the private Wayland socket.
`scripts/run-wayland-qemu.ps1` accepts `-BaseEsp` and `-StageLabel` to test
against an isolated boot image and a separate staging directory.

The compositor starts its ping timeout after a client maps a window. The
standalone smoke checks a responsive client and an unresponsive mapped client.
Shared file mappings read backing files in bounded batches. The VM smoke
checks a mapping beyond the first batch, including a partial final page.

## Display handoff and console output

On x86-64 and AArch64, a kernel worker waits for the standalone Wayland
process group to leave the framebuffer before launching the Mesa or SDL demo.
Persistent desktop sessions retain the framebuffer. The wait leaves the rest
of the boot sequence free to make progress.

Console writes from Linux processes share the kernel log lock so a single
write of up to 256 bytes stays intact among concurrent kernel messages. The
Wayland input smoke waits for pointer arrival before clicking and uses elapsed
time for its transfer deadlines. Both architectures run the four-CPU migration
and Wayland/Mesa checks with the QEMU scripts above.

## x86-64 QEMU verification, 2026-12-21

The nested KWin and Plasma Shell run passed four-CPU progress, concurrent mmap,
KSharedDataCache, Linux VM and futex checks. KWin connected to the outer
compositor and Plasma Shell connected to KWin. A 1024×768 shared-memory
subsurface reached the display. Linux and Windows console writes now share the
kernel log lock to keep these records intact.

A separate direct Wayland run passed linux-dmabuf v4 feedback, linear buffer
import and display. The import smoke also checks asynchronous creation and
the nonfatal failure of a regular memfd. This covers CPU-coherent linear
buffers. Hardware GPU modifiers and arbitrary DMA-BUF exporters remain outside
this test.

DMA-BUF CPU access now retries interrupted or temporarily unavailable sync
ioctls. A permanent failure aborts the import or buffer access, and a failed
access completion prevents the snapshot from being presented. The host test
`tests/linux_dmabuf_sync_host_test.c` covers retry and permanent-error paths.
The updated compositor passed v4 feedback, linear import and presentation in
four-CPU QEMU runs on x86-64 and AArch64.

The opt-in AArch64 VirtIO-GPU 2D path also passed a four-CPU QEMU boot with
SMMUv3 translation enabled. The compositor receives a restricted GPU endpoint
and frame broker, activates the output, and presents the first frame. A separate
boot verifies the firmware framebuffer fallback. The test is
`scripts/test-virtio-gpu-aarch64-qemu.ps1`. Physical GPU acceleration and a full
Plasma session on AArch64 remain unverified.

`scripts/test-wayland-dmabuf-qemu.ps1` accepts a base ESP and rebuilt compositor
image, with an optional kernel image. It stages a private read-only boot tree
using hard links. The x86-64 test can use `-Accel whpx`; AArch64 uses TCG.

## Mapping capacity and recovery

The x86-64 and AArch64 mlibc smokes alternate page protections to exercise
separate mapping records, check `ENOMEM` on exhaustion, release the mappings,
and retry. AArch64 now returns `ENOMEM` when its mapping table is full.
Both architectures passed the capacity test in isolated four-CPU QEMU boots.
The AArch64 test also failed against the previous kernel as expected.

`scripts/test-linux-mmap-capacity-qemu.ps1` accepts a base ESP, kernel image,
and the corresponding rebuilt mlibc smoke image. It stages a private boot tree
with hard links and uses read-only virtual FAT. The existing concurrent syscall
return and 1152 adjacent mapping checks remain part of the x86-64 nested run.
The x86-64 capacity runner also requires KSharedDataCache allocation, Linux VM
compatibility and the concurrent return test to pass. The latter synchronizes
two threads while differently sized mappings are simultaneously live and
checks that their ranges and contents remain independent.

## Isolated nested KWin verification

The nested runner accepts `-KernelImage`, `-CompositorImage`,
`-LinuxSmokeImage` and `-MlibcAppImage` to test current builds without
overwriting the base ESP. Its private boot tree uses hard links and is exposed
to QEMU as read-only. The AHCI runtime disk uses a private snapshot.

The four-CPU x86-64 WHPX run with 1024 MiB passed the KWin 6.8.4 shared-memory
presentation check, Plasma Shell connection, D-Bus probe, concurrent mmap
returns, KSharedDataCache allocation and Linux VM compatibility tests.
KWin used the shared-memory output path in this run. The separate
`scripts/test-wayland-dmabuf-qemu.ps1` test exercises v4 default and surface
feedback, DMA-BUF import and display with its own client.

With 768 MiB, a nested run reached 145429 of 149637 managed physical pages
in use. The 4096-page kernel reserve left 112 pages available to userspace.
KWin thread-stack mappings then failed at the backing allocation stage.
The x86-64 mmap failure log now includes the stage and physical page counts.
The nested runner treats thread creation and anonymous allocation failures
as test failures.

The mmap capacity runner accepts `-LinuxSmokeImage` and `-ExtVolumeImage`
overrides. On x86-64 its default ext volume is `build/kwin-ext-volume.img`.
The larger volume is needed for the KSharedDataCache allocation smoke.

The current isolated x86-64 kernel and rebuilt mlibc smoke passed the
four-CPU nested KWin test with 800 MiB under TCG. The run displayed the
1024×768 shared-memory subsurface and connected Plasma Shell to the private
Wayland socket. The separate DMA-BUF v4 test also passed. A later repeat
terminated in the host QEMU process after a host allocation failure, so
repeatability on a host with limited commit space remains unverified.

The nested runner checks the selected mlibc image for required smoke markers
before starting QEMU. Rebuild a stale image with
`scripts/build-mlibc-linux-app.ps1`. TCG uses a bounded 64 MiB translation
cache. Use `-PreferBuiltKWinLibrary -PreferBuiltMesaLibraries` when testing
against the older runtime image.

## 4K Wayland buffers

The outer compositor and DMA-BUF importer accept buffers up to 4096 pixels
per edge. Retained snapshots share a 16-megapixel budget. The DMA-BUF smoke
imports a 3840×2160 buffer with a padded stride and nonzero offset, checks its
full snapshot checksum, and verifies a visible pixel in the presentation
buffer. Four-CPU x86-64 and AArch64 QEMU runs passed.

This extends buffer dimensions. The active output resolution still depends on
the framebuffer or GPU output provider, and DMA-BUF import remains limited to
linear, single-plane 32-bit formats.
