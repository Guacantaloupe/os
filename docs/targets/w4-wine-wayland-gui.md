# W4: Wine 11.0 Wayland GUI closure for the OS compositor

> Status: **blocked, not passed** (2026-12-25). The GUI-capable Wine 11.0
> `wayland-gui` package, its 17-DSO external closure, DejaVu fonts and
> `fonts.conf`, the static W4 launcher and a compositor acceptance marker are
> built and staged. A **host-only** Wayland (Weston) smoke creates the unmodified
> Win32 GUI probe window and passes, but **no Wine window has been observed under
> the OS**. The first OS attempt (kernel `0A60EB9D…`, no `symlink` support)
> failed at Wine prefix initialization (`could not load kernel32.dll`). On the
> stable symlink kernel `2D02F45F…`, that blocker is gone: `wineboot --init`
> and the unmodified GUI probe both exit 0, but Wine's server protocol then
> fails in the Linux ABI with
> `linux SCM_RIGHTS send: unsupported fd=25 kind=1` and
> `Protocol error: process 0020: sendmsg: Operation not supported`. The
> candidate kernel `00510FD2…` makes the directory-fd `SCM_RIGHTS` probe pass,
> but W3 on it regresses at a high-address mmap
> (`stage=address bytes=4096 hint=7ffffe7f0000 … errno=22`) and again reports
> `could not load kernel32.dll, status c0000135`. `compat32-kernel` is fixing
> the mmap/address layout. No W4 rerun was launched on 00510. No
> `wayland-wine-gui: mapped` line and no `wine-gui-test.marker` appears.
> **SteamSetup is not supported**.

This is the independent GUI/X11/font/graphics closure track. It does not replace
W3 and does not claim installer support. The W3 blockers and history are in
[w3-wine-console.md](w3-wine-console.md) and
[w3-wine-server-socket.md](w3-wine-server-socket.md); the pinned Wine plan is in
[wine-wow64.md](wine-wow64.md). Supporting build/smoke/OS-attempt evidence is in
[20261225-w4-closure.md](../evidence/wine-wayland-gui/20261225-w4-closure.md).

## 1. Existing-stack audit (before this slice)

| Area | Finding |
| --- | --- |
| Native Wayland compositor | `kernel/user/wayland_framebuffer_demo.c` implements the OS Wayland server/client. It advertises `wl_compositor` v7, `xdg_wm_base` v7, `wl_shm`, `wl_subcompositor` v1, `wp_viewporter` v1, `zxdg_output_manager_v1` v3, `wl_output` v4, `wl_seat` v8, `wl_data_device_manager` v3, `wp_presentation`, `wp_fractional_scale_manager_v1`, `xdg_activation`, `zxdg_decoration_manager_v1`, `xdg_wm_dialog`, pointer constraints, relative pointer, text-input v3, xdg-toplevel-icon and cursor-shape. The display socket is the pathname `/os-wayland-0`; client buffers use `wl_shm`/`memfd` with `SCM_RIGHTS`. |
| XWayland/X11 support | Only pins and a build script exist. `config/xwayland-dependencies.json` pins Xwayland 24.1.9 (`65acc54b…`) and Meson 1.6.1; `scripts/build-xwayland-x86_64.ps1` configures against the mlibc sysroot. There was no `build/xwayland-x86_64-stage` runtime, no verified X11 client gate, and the old `xwayland-gui` Wine profile was staged-not-built. There is no X11 socket or XWayland server in the OS. |
| Fonts | Wine was built with no font support in the console profile. FreeType 2.15.0 source is present under `third_party/`, but neither FreeType/fontconfig DSOs nor a font family were staged for the OS. No fontconfig config existed. |
| Wine build/staging | The isolated WSL2 builder built the console-only profile; the Wine source pin and package are in [wine-wow64.md](wine-wow64.md). No `winewayland.so` or `winex11.so` existed in the console package, and no GUI package or GUI launcher existed. |
| W3/W4 docs | W3 documents reach the Wine server directory/socket checks and still have no console marker. The W4 acceptance criterion in `config/wine-profile-11.0-wow64.json` still named only XWayland. |

The raw Wayland global list from an OS serial run is retained in
`build/qemu-x86-wayland-only-w3-socket-scmfix.log` (and in this slice's attempt
log); it matches the protocol set Wine 11.0's Wayland driver requires.

## 2. Minimum viable GUI path

### 2.1 Chosen: Wine's native Wayland driver

Wine 11.0's `dlls/winewayland.drv` requires these protocol globals (source:
`dlls/winewayland.drv/wayland.c`, required-global checks before initialization):

| Required global | OS compositor |
| --- | --- |
| `wl_compositor` | v7 |
| `xdg_wm_base` | v7 (Wine binds v2) |
| `wl_shm` | yes |
| `wl_subcompositor` v1 | yes |
| `wp_viewporter` v1 | yes |

`wl_seat`, `wl_output`, data-device, text-input, pointer constraints, relative
pointer and icon globals are optional/auxiliary; the compositor advertises them
as listed above. Client shared memory, fd passing, `memfd`, `mmap` shared
mappings and a pathname AF_UNIX display socket are already exercised by the OS
Wayland client smoke.

The Wayland driver is therefore the smallest path that can genuinely create a
Wine toplevel in this OS: no X server, no X11 socket, no X11/XCB client closure
and no XWayland process. The driver binds directly to `WAYLAND_DISPLAY=/os-wayland-0`.

Wine's Wayland driver adds these runtime DSOs (not present in the console
profile): `libwayland-client`, `libxkbcommon`, `libxkbregistry` and their
transitive dependencies (`libffi`, `libxml2`, ICU, `libstdc++`, zlib, lzma).
FreeType and fontconfig are loaded with `dlopen()` by `win32u`, so they are not
visible as `DT_NEEDED` entries of Wine ELF files and were seeded explicitly in
the closure script.

### 2.2 Rejected for this slice: XWayland + Wine's X11 driver

A real X11 path would require both XWayland (an X server) and the Wine X11 driver:
the XWayland pin, an X11 Unix socket, X11 client libraries and the X11/XCB
transitive closure. The pinned Xwayland build is configured against mlibc, not
the glibc runtime; no Xwayland build or X11 gate was verified. The `xwayland-gui`
configure profile was never built. This path is larger and unverified, so it was
not selected. It remains a separate option if the Wayland driver path is proven
unusable on the OS; it is not a prerequisite for the first Wine window here.

## 3. Build profile and staged closure

### 3.1 Profile

`config/wine-profile-11.0-wow64.json` now has a `wayland-gui` profile:
`--without-x --with-wayland --with-fontconfig --with-freetype` plus the same
disabled features as the console profile (X11, OpenGL, Vulkan, SDL, GStreamer,
GnuTLS, GSSAPI, Kerberos, SANE, CUPS, audio, CAPI, D-Bus, udev, USB, V4L2,
pcap, OpenCL, unwind, inotify). It builds the 64-bit Unix host plus both PE
architectures and no `i386-unix`. The build script requires `winewayland.so` and
rejects a wayland-gui tree that also built `winex11.so`.

The isolated builder (`os-wine-wayland-builder`) is Ubuntu Base 24.04.5 x86-64,
glibc 2.39, `libc6 2.39-0ubuntu8.14`, clang/lld/llvm 20.1.2. It was provisioned
with `libwayland-dev` 1.22.0, `libxkbcommon-dev`/`libxkbregistry-dev` 1.6.0,
`libfreetype-dev` and `libfontconfig-dev` 2.15.0, and `fonts-dejavu-core`
2.37-8. It is a build host only and is removed after the artifacts are copied.

### 3.2 Wine package

`build/wine-wow64/wine-11.0-wow64-wayland-gui.tar.gz` (extract at `/` to create
`/system/wine/11.0`):

| Item | Value |
| --- | --- |
| Bytes | 132,643,958 |
| SHA-256 | `427805ada3d6086678567dadb2d5f0d7a158e773a7c7c7952986a7361cd1a431` |
| Build manifest | `build/wine-wow64/build-manifest-wayland-gui.txt` |
| Build logs | `build/wine-wow64/logs/wayland-gui/` (configure, build, install, ELF closure) |
| Module directories | `x86_64-unix`, `x86_64-windows`, `i386-windows`; no `i386-unix`, no `winex11.so` |
| `bin/wine` SHA-256 | `713fa997b85cc0a1c6ad0e7d3ce703d962a12d3823776d6034a107e92fbf87ec` |
| `bin/wineserver` SHA-256 | `de2c18410a7b231bd9287d3eef7679d9c61f10ea700f087a36b439ce0db55745` |
| `x86_64-unix/ntdll.so` SHA-256 | `de81fc9f95c2fdefa23366b9f916c91fc3ec2d36f7ca6277e7cb6ae70ba2cd27` |
| `x86_64-unix/win32u.so` SHA-256 | `af700f3eddd2c218e0ab6d063a3edbae0d1bc5c217ee00deb240bdbfdba1c93c` |
| `x86_64-unix/winewayland.so` SHA-256 | `2ce25d0103d50cc49e7eb5a4c0f6aa06f933710d5eaf1cfd5fbbce1830720855` |

`bin/wine` and `bin/wineserver` are byte-identical to the console package; the
Wayland driver is a separate Unix module. This is a package/build result, not
OS acceptance.

### 3.3 External DSO closure

`scripts/stage-wine-wayland-runtime.sh` runs in the builder, walks every Wine
ELF `DT_NEEDED`, seeds the two `dlopen()` roots (`libfontconfig.so.1`,
`libfreetype.so.6`), resolves the transitive closure, excludes Wine-internal
modules and the already-staged glibc baseline, and writes
`gui-<soname>` files plus `wine-gui-runtime.manifest.txt`. It fails if any
requirement is unresolved or if any X11/XCB library appears.

- Output: `build/wine-gui-runtime/` — **17** DSOs, 40,097,816 bytes.
- Baseline glibc modules (already in `build/wine-wow64/os-glibc-runtime`):
  `ld-linux-x86-64.so.2`, `libc.so.6`, `libm.so.6`, `libdl.so.2`,
  `libpthread.so.0`, `librt.so.1`, `libresolv.so.2`, `libgcc_s.so.1`.
- External DSOs: `libffi.so.8`, `libwayland-client.so.0`, `libxkbcommon.so.0`,
  `libxkbregistry.so.0`, `libxml2.so.2`, `libicuuc.so.74`, `libicudata.so.74`,
  `libstdc++.so.6`, `libz.so.1`, `liblzma.so.5`, `libfreetype.so.6`,
  `libbz2.so.1.0`, `libpng16.so.16`, `libbrotlidec.so.1`,
  `libbrotlicommon.so.1`, `libfontconfig.so.1`, `libexpat.so.1`.
- Manifest: `build/wine-gui-runtime/wine-gui-runtime.manifest.txt` (per-soname
  source path, Debian package, SHA-256 and bytes).
- The `xkbregistry` chain pulls `libxml2` and ICU; that is why the closure is
  larger than the console profile. No X11/XCB DSOs are present.

The runner exposes each `gui-<soname>` as Limine module `lib:<soname>` via the
new additive `-WineGuiRuntimeDirectory` option in
`scripts/run-wayland-qemu.ps1`. It does not alter the existing glibc runtime
options.

### 3.4 Fonts

`fonts-dejavu-core` 2.37-8 provides eight TTFs (Sans, Sans Bold, Sans Mono,
Sans Mono Bold/Oblique, Serif, Serif Bold) and the license, copied to
`build/wine-gui-runtime/fonts/` and into the data image. The minimal config
`config/wine-gui-fonts.conf` points fontconfig at
`/data/share/fonts/dejavu` and `/data/users/w3/fontcache`, and maps
`MS Shell Dlg`, `MS Shell Dlg 2`, `MS Sans Serif` and `Tahoma` to `DejaVu Sans`.
The W4 launcher sets `FONTCONFIG_FILE=/data/system/fontconfig/fonts.conf`.
Wine also retains its own built-in fonts. The fontconfig config SHA-256 is
`d0d92f71f1ceeb777c8775834ae23d45160850e9336a7cb6ca2451fb2ec16ed6`.

This is a minimal one-family font set. It does not reproduce the full Windows
font inventory, CJK, symbol or emoji coverage.

### 3.5 Data image, launcher and acceptance marker

- Data image: `build/wine-wow64/w4-gui-data-gpt.img` — 768 MiB ext4 /data
  partition around a 768 MiB ext4 seed, 806,371,840 bytes. Root tree:
  3,644 files, 41 directories, 465.9 MiB, 8 DejaVu fonts. Manifest:
  `build/wine-wow64/w4-gui-data-manifest.txt` (3,685 entries, including the
  Wine tree, both GUI probes, font config/fonts and empty per-user prefix dirs).
  It is generated by `scripts/stage-wine-gui-data.py`. The pristine creation
  SHA-256 was `657d4c94b5d0f7e43a4fb46115bd5c1082f9d7bc64be7319c44886e0389d2a0d`;
  QEMU mounts it read-write, so the on-disk file hash changes after an attempt.
- Launcher: `build/x86-wine-gui-probe/wine-gui-launcher.elf`, static glibc
  2.39 x86-64 ET_EXEC (no `PT_INTERP`), SHA-256
  `df6da63e101fb20ad5e7109baeb352b6cbe7434d8f8305f03de5347ea92d1a7b`. It
  creates `/tmp` and `/data/users/w3` directories, waits briefly for
  `/os-wayland-0`, sets `WINEPREFIX=/data/users/w3/wineprefixes/w4gui`,
  `WAYLAND_DISPLAY=/os-wayland-0`, `FONTCONFIG_FILE`,
  `WINEARCH=wow64`, unsets `DISPLAY`, runs `wineboot --init`, changes to
  `/data/users/w3`, runs the unmodified `wine-gui-x86_64.exe`, checks the
  marker file and then runs `wineserver -k`. It emits
  `linux-wine-gui: W4 GUI probe exit 0` only when the probe exits 0 **and** the
  marker file reads `wine wow64 gui test PASS`.
- Compositor marker: a narrow hook in `kernel/user/wayland_framebuffer_demo.c`
  in `server_xdg_toplevel_set_title` and the mapped-buffer commit path. It
  prints exactly once per surface:
  `wayland-wine-gui: mapped title="Wine WoW64 GUI test" app_id="…" width=…
  height=… x=… y=… configure_serial=…`. It is conditional on the exact title,
  so ordinary desktop logs are unchanged. `start-menu-recent` reviewed and
  approved this hook around its decoration work; the known-good compositor
  binary with the hook is `build/chrome-desktop/os-wayland-framebuffer-demo.elf`,
  SHA-256 `300d7d1c4544d12d1647772d83ae725bedce0d4ee032be49db802b64f414ea5d`.
  Its `-WaylandOnly` self-test log is
  `build/qemu-x86-wayland-only-chrome-wayland-002551.log`.

The first compositor binary built for this slice
(`build/x86-wine-gui-compositor/`, SHA `2e9a6560…`, built 00:19:05 before the
subsequent decoration fix) had an unrelated failure in its standalone
xdg-decoration smoke; it is superseded by the known-good build above.

### 3.6 Reproduction commands

The profile configure arguments are generated on the Windows host by:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-wine-wow64.ps1 -Profile wayland-gui
```

Inside the Ubuntu 24.04.5 / glibc 2.39 builder (which has clang/lld/llvm 20.1.2,
`libwayland-dev`, `libxkbcommon-dev`, `libxkbregistry-dev`, `libfreetype-dev`,
`libfontconfig-dev` and `fonts-dejavu-core`):

```bash
bash scripts/build-wine-wow64.sh \
  --source-archive /mnt/c/Users/scree/Desktop/os/build/wine-wow64-cache/wine-11.0.tar.xz \
  --sha256 c07a6857933c1fc60dff5448d79f39c92481c1e9db5aa628db9d0358446e0701 \
  --configure-args-file /mnt/c/Users/scree/Desktop/os/build/wine-wow64/configure-wayland-gui.args \
  --profile wayland-gui --output /root/wayland-out --jobs 4

bash scripts/stage-wine-wayland-runtime.sh \
  --wine-root /root/wayland-out/work/stage/system/wine/11.0 \
  --output /mnt/c/Users/scree/Desktop/os/build/wine-gui-runtime \
  --fonts-output /mnt/c/Users/scree/Desktop/os/build/wine-gui-runtime/fonts
```

On the Windows host:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-wine-gui-launcher.ps1 `
  -OutputDirectory build/x86-wine-gui-probe
python scripts/stage-wine-gui-data.py `
  --package build/wine-wow64/wine-11.0-wow64-wayland-gui.tar.gz `
  --probes-directory build/win32-wine-tests `
  --fonts-directory build/wine-gui-runtime/fonts `
  --fontconfig config/wine-gui-fonts.conf `
  --staging-directory build/wine-gui-data `
  --manifest build/wine-wow64/w4-gui-data-manifest.txt `
  --seed build/wine-wow64/w4-gui-data-seed.img `
  --output build/wine-wow64/w4-gui-data-gpt.img --size-mib 768
```

The OS attempt command is in section 4.2. The known-good compositor was built
with `scripts/build-wayland-framebuffer-demo.ps1` in the shared tree after the
decoration-smoke fix; this slice did not rebuild it again.

## 4. What has been verified, and where

### 4.1 Host-only validation (not OS evidence)

- Wine package built in the isolated glibc 2.39 builder; `winewayland.so` is
  present, `winex11.so` is absent.
- 17-DSO closure staged with no unresolved `DT_NEEDED` and no X11/XCB DSOs.
- Host-only weston 13.0.0 headless smoke (`--backend=headless`,
  `WAYLAND_DISPLAY=wayland-w4`): `wineboot --init` exits 0; the unmodified
  `wine-gui-x86_64.exe` through the GUI-capable Wine loader exits 0 and writes
  `wine-gui-test.marker` = `wine wow64 gui test PASS`. Log:
  `build/wine-wow64/host-wayland-smoke.log`, SHA-256
  `fe667ce61e6c48e9fdb7607e5921b4a937547256e4733a04a81ba24a64b1f285`.
  This used the builder's system libraries, not the OS `/lib` module set, and
  is **not** an OS ABI, W3, W4 or SteamSetup pass.
- Host-only closure isolation: the same test with `LD_LIBRARY_PATH` pointing at
  a directory containing only the 8 baseline glibc files and the 17
  `gui-<soname>` DSOs still gives `wineboot_rc=0`, `gui64_rc=0` and the PASS
  marker. `LD_DEBUG=libs` initializations show every Wine-external DSO coming
  from that directory; only `/lib64/ld-linux-x86-64.so.2` comes from the host
  loader path. Log: `build/wine-wow64/host-closure-smoke.log`, SHA-256
  `a0cd8337a4c5f988759a497de33aca4ad5466f04833f2e2bc97208b0d9efb4b7`. This
  validates closure completeness on the Linux host, not under the OS loader.

### 4.2 OS attempt 1 — kernel `0A60EB9D…` (prefix/symlink blocker)

Command (kernel used was the last W3-recommended non-symlink build):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 180 -PostPassSeconds 2 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-w3-kernel-scmfix/kernel.elf `
  -CompositorImage build/x86-wine-gui-compositor/os-wayland-framebuffer-demo.elf `
  -LinuxSmokeImage build/x86-wine-gui-probe/wine-gui-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -WineGuiRuntimeDirectory build/wine-gui-runtime `
  -DataDisk build/wine-wow64/w4-gui-data-gpt.img `
  -MemoryMiB 2048 -StageLabel w4-gui-wayland
```

Kernel SHA-256 used:
`0a60eb9d2766b720891661fef060e7ec6ad3689a7926fec9de05e2c312413337` (no
`symlink` support). Raw OS serial:
`build/qemu-x86-wayland-only-w4-gui-wayland.log`, retained as
`build/wine-wow64/w4-gui-os-attempt-kernel-0A60.log`, SHA-256
`a751e73d5dc24ed39ac1d45ff6a58b83ce5a495bdf0553301276da4594320acb`.

Observed markers:

```text
linux-wine-gui: launcher start
linux-wine-gui: wayland-socket ready after 200 ms
linux-wine-gui: wayland-socket /os-wayland-0 mode=140777 is_socket=1
linux-wine-gui: prefix directories ready
linux-wine-gui: running wineboot --init: /data/system/wine/11.0/bin/wineboot
wine: could not open working directory L"C:\\windows\\system32\\", starting in the Windows directory.
wine: could not load kernel32.dll, status c0000135
linux-wine-gui: wineboot --init exit status 53
linux-wine-gui: x86_64 GUI probe exit status 53
linux-wine-gui: marker ... open=-1 errno=2
linux-wine-gui: W4 GUI probe FAILED status=53 marker=0
```

No `wayland-wine-gui: mapped` line appeared; no `wine-gui-test.marker` was
created. The compositor did bind `/os-wayland-0`, accepted the socket, and
advertised the required globals. The first blocker is therefore **before the GUI
path**, in W3's Wine prefix/environment setup: this kernel cannot create the
`symlink` entries Wine needs for `dosdevices`/drive mapping, so Wine cannot load
`kernel32.dll`. (This matches W3's observed state; `w3-socket-node` was fixing a
newer symlink path that had an ext4 mount-lock recursion, so no fixed kernel was
available for this attempt.)

The `-WaylandOnly` runner also exited 1 because the stale compositor build's
unrelated decoration smoke failed late in the run. That is fixed in the
known-good compositor `300d7d1c…` noted above; it is separate from the Wine
blocker.

### 4.3 OS attempt 2 — stable symlink kernel `2D02F45F…`

Kernel: `build/x86-w3-kernel-symlink/kernel.elf`, SHA-256
`2d02f45f09b7c824f8f9361a91fbe8d4481dc88352ddf2f8e6c933dbcbbca887`
(the confirmed stable symlink kernel with the glibc symlink probe passing).
The run used the known-good compositor with the marker hook, the pristine
`w4-gui-data-gpt-run2.img` (SHA-256
`7c41721ee57978874444de6aa4bf6cb8ccb319eb6ece686ba25a970147187103` before
QEMU mounted it), `wine-gui-runtime`, the GUI launcher and `-WaitSeconds 240`.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 240 -PostPassSeconds 2 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-w3-kernel-symlink/kernel.elf `
  -CompositorImage build/chrome-desktop/os-wayland-framebuffer-demo.elf `
  -LinuxSmokeImage build/x86-wine-gui-probe/wine-gui-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -WineGuiRuntimeDirectory build/wine-gui-runtime `
  -DataDisk build/wine-wow64/w4-gui-data-gpt-run2.img `
  -MemoryMiB 2048 -StageLabel w4-gui-wayland2
```

Raw serial: `build/qemu-x86-wayland-only-w4-gui-wayland2.log`, preserved as
`build/wine-wow64/w4-gui-os-attempt-kernel-2D02.log`, SHA-256
`4df11a7f2f5a4f0ae36d713c1c9656d0eb45b885aa5935491de82c3eb2d5ae1c` (51,360
bytes). The runner reported the Wayland QEMU acceptance passed for the
known-good compositor.

Observed markers:

```text
linux-wine-gui: launcher start
linux-wine-gui: wayland-socket ready after 200 ms
linux-wine-gui: wayland-socket /os-wayland-0 mode=140777 is_socket=1
linux-wine-gui: prefix directories ready
linux-wine-gui: running wineboot --init: /data/system/wine/11.0/bin/wineboot
linux SCM_RIGHTS send: unsupported fd=25 kind=1 socket_backend=-1 pipe_end=-1
Protocol error: process 0020: sendmsg: Operation not supported
linux-wine-gui: wineboot --init exit status 0
linux-wine-gui: running x86_64 GUI probe: /data/system/wine/11.0/bin/wine
linux SCM_RIGHTS send: unsupported fd=25 kind=1 socket_backend=-1 pipe_end=-1
Protocol error: process 0020: sendmsg: Operation not supported
linux-wine-gui: x86_64 GUI probe exit status 0
linux-wine-gui: marker /data/users/w3/wine-gui-test.marker open=-1 errno=2
linux-wine-gui: W4 GUI probe FAILED status=0 marker=0
```

The `kernel32.dll`/`dosdevices` failure is resolved on this kernel. The first
remaining blocker is now Wine's use of `SCM_RIGHTS` to pass a **directory file
descriptor** (fd 25, kind=1) to the Wine server during protocol setup. The Linux
ABI returns `EOPNOTSUPP`, so the Wine client/server protocol fails; the launcher
therefore reports FAILED despite both process exit statuses being 0. There is
still **no** `wayland-wine-gui: mapped` line for title `Wine WoW64 GUI test` and
no marker file, so no Wine window reached the compositor.

`w3-socket-node` has implemented directory-fd `SCM_RIGHTS` in
`build/x86-w3-kernel-dirscm/kernel.elf`, SHA-256
`00510fd232aded0f5a73a3009db4ebeb6ac5ba2653bca70e9d582ddb37db4ef9`; its socket
probe reports `SCM_RIGHTS directory fd PASS`. A W3 console run on that kernel
reported high-address `linux mmap failed ... hint=7ffffe7f0000 ... errno=22`
and `wine: could not load kernel32.dll, status c0000135` (manual serial
`build/qemu-x86-wayland-only-w3-dirscm-0051c-manual.log`, SHA-256
`4d5621bc881067fe02e6d09d291d179fff502496be432dadca42967a0be572a1`). That is a
separate mmap/address-layout regression, not the directory-fd SCM issue, and is
being fixed by `compat32-kernel`. This slice therefore did not launch a third
W4 attempt on 00510. The confirmed stable symlink kernel remains a prerequisite;
the 0A60 kernel from attempt 1 must not be used.

A fresh pristine data image for the next attempt remains ready and unmounted:
`build/wine-wow64/w4-gui-data-gpt-run3.img`, 806,371,840 bytes, SHA-256
`34c4f3b173a27bdb626c29a6eec1250f3fc4f8f856de5714b3c0b0bd0618faa5`. Both
earlier images were mounted read-write by attempts 1 and 2.

## 5. Remaining limits

- **No OS Wine window yet.** W3's stable symlink kernel removes the prefix
  blocker. The last W4 attempt (2D02) is blocked by directory-fd `SCM_RIGHTS`
  forwarding in the Linux ABI; the candidate directory-fd kernel (00510) clears
  that probe but currently has an independent high-address mmap/address-layout
  regression that stops W3 before a safe W4 rerun. No `wayland-wine-gui: mapped`
  marker or probe marker file exists. SteamSetup is untouched and unsupported.
- **Graphics:** the profile disables OpenGL/Vulkan/DXVK/Mesa; the window path is
  GDI/software `wl_shm` only. No compositor GPU path is required or tested here.
- **Audio:** disabled in the Wine profile; no audio DSOs are staged.
- **Input:** the launcher points Wine at the compositor's seat and the
  compositor supplies a complete XKB v1 keymap. However, Wine's Wayland keyboard
  init also calls `libxkbregistry` to parse the default XKB ruleset; the builder's
  `/usr/share/X11/xkb` data is not staged in the OS. Without it Wine's keyboard
  listener initialization can fail, so keyboard input is not verified; pointer
  and window creation do not depend on that ruleset. This is a known follow-up
  (stage xkb-data or otherwise validate keyboard input) before interactive
  installer use.
- **XWayland/X11:** not built or verified; this slice deliberately uses the
  Wayland driver. No X11/XCB libraries are staged.
- **Optional integration:** D-Bus, GnuTLS, GStreamer, udev, cups, SANE, USB,
  V4L2, OpenCL, libunwind and inotify are disabled. Clipboard/data-device and
  text-input protocol support exist in the compositor but are not exercised by
  this W4 probe.
- **Fonts:** one DejaVu family only; no full Windows, CJK, symbol or emoji font
  coverage. `MS Shell Dlg`/`Tahoma` aliases are supplied by fontconfig/Wine's
  built-in fonts.
- **Capability scope:** the launcher is a test harness; the OS capability/VFS
  policy for a real per-app Wine prefix and file portals is still G5 work.

## 6. Files added or changed by this slice

- `config/wine-profile-11.0-wow64.json` — `wayland-gui` profile, Wayland/font
  runtime environment notes, W4 display-path criterion.
- `config/wine-gui-fonts.conf` — minimal fontconfig config.
- `scripts/build-wine-wow64.sh` / `.ps1` — `wayland-gui` profile support and
  `winewayland.so`/no-`winex11.so` guards.
- `scripts/stage-wine-wayland-runtime.sh` — exact closure staging.
- `scripts/stage-wine-gui-data.py` — Wine+probe+font data image staging.
- `scripts/build-linux-wine-gui-launcher.ps1` and
  `tests/linux_wine_gui_launcher.c` — W4 static launcher.
- `scripts/run-wayland-qemu.ps1` — additive `-WineGuiRuntimeDirectory`.
- `kernel/user/wayland_framebuffer_demo.c` — narrow conditional W4 marker hook
  (reviewed by `start-menu-recent`; decoration work is theirs and intact).
- `docs/targets/w4-wine-wayland-gui.md` — this document.
- `docs/evidence/wine-wayland-gui/` — supporting evidence record.

No kernel syscall/VFS/FAT files owned by the W3/steam-launch work were changed.
No Wine source patch was applied. W3 remains the prerequisite for an OS Wine
window; this slice does not claim SteamSetup support.
