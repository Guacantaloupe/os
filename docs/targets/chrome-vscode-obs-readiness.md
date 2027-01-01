# Chrome, VS Code and OBS Studio integration readiness

> Status: **this file is the 2026-12-29 package/capability audit; the 2026-12-31
> follow-up staged VS Code and osu!lazer in an independent data image and is
> tracked in [vscode.md](vscode.md) and [osu-lazer.md](osu-lazer.md); the
> 2026-12-31 OS version gate also passed for VS Code (GUI still pending).** The
> "nothing is staged" statements below describe the audit date only. No Chrome
> or OBS package has been staged or run, and no Chrome/OBS result is claimed.
>
> The package pins and their upstream evidence are in
> [`config/linux-app-pins.json`](../../config/linux-app-pins.json); the
> verifier is
> [`scripts/check-linux-app-pins.py`](../../scripts/check-linux-app-pins.py)
> (25 metadata checks pass). The 2026-12-31 update changes the order to:
> **VS Code first, osu!lazer second (self-contained SDL/.NET/OpenGL probe),
> Chrome third, OBS Studio last.** Chrome still shares the VS Code
> Electron closure but needs the network/TLS/audio/sandbox work; OBS needs the
> audio, PipeWire/portal and screen-capture services.

## Why this order

VS Code is the first real Chromium/Electron target because its core editing
workflow needs no audio device, no screen capture, no codec stack and no
network. It exercises the same Electron, GTK/NSS, Wayland/Ozone, process,
memory and sandbox seams that Chrome needs, so its bring-up de-risks Chrome.
Chrome adds network/TLS, audio playback, media codecs, Vulkan/GPU pressure and
a browser security baseline on top of that shared work. OBS is a separate
Qt 6/FFmpeg application whose central features (screen/window capture and
audio recording) depend on services the OS does not have at all; it should not
start before the shared Electron path and the media/audio services exist.

Storage is a gate for all three, independent of this order. The shared Linux
data image has **528,240 free 1 KiB blocks (540,917,760 bytes, about 515.9
MiB)**. The pinned packages alone install to roughly 459 MiB (Chrome), 956 MiB
(VS Code) and 326 MiB (OBS) before their missing system DSOs, caches and user
data. None of the three should be staged on the current image.

## Pinned official packages

All three pins are official x86-64 Debian packages. `min glibc` and
`Installed-Size` were read from the package `control` file (the verifier reads
only the first 4 MiB of each `.deb`), and the compressed size and SHA-256 were
cross-checked against the upstream package index or release metadata.

| App | Version | Official artifact | Min glibc | Installed | Compressed | SHA-256 |
| --- | --- | --- | --- | --- | --- | --- |
| VS Code | 1.151.1 (`1.151.1-1797643246`) | `code_1.151.1-1797643246_amd64.deb` | 2.28 | 978,908 KiB | 263,101,974 B | `a640c30d…f7d93` |
| Chrome | 159.0.8154.112-1 | `google-chrome-stable_159.0.8154.112-1_amd64.deb` | 2.25 | 469,732 KiB | 151,773,312 B | `41145cd1…cde84` |
| OBS Studio | 32.2.2 | `OBS-Studio-32.2.2-Ubuntu-24.04-x86_64.deb` | 2.38 | 333,869 KiB | 134,324,516 B | `b6557ca2…8dab0` |

The full hashes and URLs are in the pin file. The verifier reports:

```text
vscode: package version/size/sha256/installed size/min glibc ... PASS
vscode: update product version/commit/tar sha256/tar size ... PASS
vscode: deb control min glibc/installed size ... PASS
chrome: package version/size/sha256/installed size/min glibc ... PASS
chrome: deb control min glibc/installed size ... PASS
obs-studio: release tag/asset size/release checksum ... PASS
obs-studio: deb control min glibc/installed size ... PASS
25 checks, 0 failed
```

The VS Code update API also publishes the official source tarball (364,382,913
bytes, SHA-256 `c1deb877…6e8255`); the `.deb` is pinned here so all three apps
share one Debian-package staging form. OBS 33.x is **not** a usable update
yet: 33.0.3 has Ubuntu 26.04 builds only, and its control file requires
`libc6 (>= 2.43)`; 32.2.2 is the last Ubuntu 24.04 build and requires only
glibc 2.38. Upgrade it only together with a newer glibc runtime.

## What was checked, and where the OS stands

Legend: **yes** = the OS path exists and has the stated evidence; **partial** =
the mechanism exists but is insufficient for these apps or unverified for them;
**no** = not implemented or not present; **not tested** = no app-level result.

### Shared platform

| Capability | State | Evidence / gap for these apps |
| --- | --- | --- |
| Linux glibc 2.39 core | yes | Boot modules include the loader, libc/libm and the libdl/libpthread/librt/libresolv/libgcc_s closure. The packages' minimum glibc floors (2.28/2.25/2.38) are below 2.39. This is only the core closure; split DSOs such as libmvec/libcrypt/libnsl are not boot modules and must be added if an app's ldd closure needs them. |
| General DSO/FHS runtime | no | `/lib` is a flat boot-module namespace. The working apps use explicit `LD_LIBRARY_PATH` and a data-image tree. The OS root has no `/usr`, no `ld.so.cache`, no NSS/gconv tree and no general `/etc` (only a root-only `/etc/passwd` and `/etc/group` in the boot FAT image); the data image supplies `/data/fonts` and `/data/locale/C.utf8`. |
| Wayland client stack | yes (partial for apps) | The compositor advertises xdg-shell v7, linux-dmabuf, viewporter, single-pixel-buffer, presentation-time, fractional-scale, xdg-output, xdg-decoration, text-input, data-device/primary-selection, relative-pointer, pointer-constraints, keyboard-shortcuts-inhibit, cursor-shape, input-method and xdg-activation. Blender's GUI probe connects and creates a window; Krita's headless probe reaches GL but its OS GUI has not produced a window. Chromium/Electron must be started Wayland-natively; no app has been tried. |
| X11 / XWayland | no | There is no X server, X11 socket or XWayland runtime. The compositor path is Wayland-only. |
| EGL / OpenGL / GLES / dmabuf | yes (partial) | glibc Mesa 26.3.1 (virgl), GLVND 1.7.0 and libdrm 2.4.133 work through the render node; Blender's GUI probe creates a context and presents a dmabuf, and Krita's headless probe creates a context. The guest reports GL 4.2 (13 vertex uniform blocks), not clean GL 4.3. GBM/PRIME is built but not independently verified for these apps. |
| Vulkan | no (driver) | A `libvulkan.so.1` loader is present in the Blender data tree, but Mesa was built with `-Dvulkan-drivers=` and no Vulkan driver is staged. Chrome's package declares `libvulkan1`; it can only use a fallback path until this is resolved. |
| GPU resource lifetime | partial | The 1024-resource provider retires resources instead of reclaiming them; long sessions and multiple GPU apps can exhaust the table. Chrome and OBS are expected to create more resources than the Blender/Krita probes; that has not been measured. |
| Audio (Linux API) | no | The OS has one optional VirtIO-Sound playback path owned by the trusted compositor/audio server: one stream, fixed stereo S16 48 kHz, one request at a time, no capture, mixer, jack status or XRUN recovery. There is no `/dev/snd`, ALSA library, PulseAudio or PipeWire endpoint for Linux apps. |
| Video codecs / acceleration | no | Mesa was configured with `-Dgallium-va=disabled -Dvideo-codecs=`, so there is no VA-API. Software codec work is left to each application's bundle. OBS's official package instead requires the system FFmpeg 6 libs and x264. |
| Network | partial | IPv4 stream/datagram sockets over lwIP exist and are capability-gated per app (`network.connect`/`network.listen`); loopback is runtime-verified. External TCP/UDP and DNS are unverified, IPv6 is unsupported, and no Linux app's network grant has been accepted through the Settings/Permission Broker path. |
| TLS CA store / DNS config | no | There is no CA certificate bundle, `/etc/ssl/certs`, `/etc/resolv.conf`, `/etc/hosts`, `/etc/nsswitch.conf` or `/etc/localtime` in the Linux runtime. HTTPS and GNU resolver/Node DNS cannot be assumed to work. |
| Sandbox syscalls | no | `PR_SET_SECCOMP` is not implemented (only `PR_GET_SECCOMP` returning 0), there are no user/mount/PID/net namespaces (`clone3` rejects namespace-style flags, no `unshare`/`setns`), and there is no setuid/UID model (getuid/geteuid return 0 for the single personality). Chromium/Electron must start with `--no-sandbox` for bring-up; that is a security acceptance blocker, not a normal-use configuration. |
| D-Bus session bus / XDG portals | no | There is no D-Bus daemon, Secret Service, xdg-desktop-portal or portal backend. A libdbus DSO exists only inside the Krita bundle. Chromium can use `--password-store=basic` and degrade, but keyring, portal file dialogs and OBS capture cannot use the normal desktop services. |
| inotify | no | Not in the x86-64 syscall table. VS Code file watching has no inotify path and needs a validated polling fallback (`files.watcherExclude`/watch options) until implemented. |
| procfs | partial | `/proc/self/{exe,maps,stat,status}`, `/proc/<pid>/...`, `/proc/{mounts,cpuinfo,stat,uptime,meminfo}` exist. `/proc/self/fd`, `cmdline`, `environ`, `pagemap`, `net/*` and per-PID maps are not implemented. |
| Device nodes | partial | `/dev/null` and `/dev/dri/renderD128` exist. There is no `/dev/shm`, `/dev/urandom`, `/dev/snd` or `/dev/input`; `getrandom` is implemented. Chromium can use memfd, but fallbacks and audio paths are absent. |
| Threads / processes | partial (not tested at app scale) | Current source allows 4096 threads total, 4080 user threads, 256 per group and an App Manager table of the same order (the earlier 64/48 description in `system-apps.md` is stale). There is no test at Electron scale, and the 4 GiB machine plus per-process 3 GiB/512 MiB mapping rules limit large multi-process shells. |
| Large virtual reservations | not tested | `mmap` allows only lazy `PROT_NONE|MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE` reservations above 512 MiB. Whether V8/PartitionAlloc's reservation and `MAP_FIXED` commit pattern takes that path must be measured; otherwise the 512 MiB cap could reject Chromium's cage. |
| App launch and catalog | partial | Blender and Krita are started by test-built static launchers booted as `linux:smoke`, not through the user app catalog. App Manager Linux launches default to a `/lib` read root; a general launch policy exists in source but no Chrome/VS Code/OBS catalog entry, desktop file, permissions or user-data policy is defined. |
| Shared writable file mapping | partial | File-backed shared writable mappings are supported for memfd and for data-image files through the VFS export path, but shared writable mapping of a regular root-FS file is an open gap. App caches must stay on the ext4 data image. |
| Performance | partial | TCG is the dominant startup cost: Krita's full headless probe took about 11 minutes and its GUI reached no window within 57 minutes. Practical VS Code/Chrome bring-up needs WHPX/KVM or a much faster host target. |

### Per-application matrix

| | VS Code (Electron) | Chrome (Chromium) | OBS Studio (Qt 6 + FFmpeg) |
| --- | --- | --- | --- |
| Pinned artifact | `code_1.151.1-1797643246_amd64.deb` | `google-chrome-stable_159.0.8154.112-1_amd64.deb` | `OBS-Studio-32.2.2-Ubuntu-24.04-x86_64.deb` |
| glibc core | yes (2.28 floor) | yes (2.25 floor) | yes (2.38 floor) |
| Missing system DSOs | GTK 3/4, NSS/NSPR, libsecret, libxkbfile, atk/atk-bridge/atspi, cairo/pango/gdk-pixbuf/epoxy, libdbus, libcurl, libcups, X11/XCB extensions, libxshmfence, Xrandr, Xcomposite, Xdamage; no `/etc` config | Same core plus libvulkan1 use, fonts-liberation, xdg-utils and wget; Chrome's own bundled resources still need GTK/NSS/audio/D-Bus | Qt 6.4+ (Core/Gui/Widgets/Network/Svg/Xml/DBus), FFmpeg 6 (`libavcodec60`, `libavformat60`, `libavutil58`, `libswscale7`, `libswresample4`), x264, NSS, PipeWire, PulseAudio, VA-API/VPL, mbedTLS, jansson, v4l, xcb-*; **not** satisfied by Krita's Qt 6/FFmpeg 8 bundle |
| Wayland | Wayland Ozone mode; no X11 fallback; GUI not tested | Wayland Ozone mode; no X11 fallback; GUI not tested | Qt 6 Wayland platform possible; GUI not tested |
| GPU / EGL / GBM | EGL/GLES + dmabuf; `--disable-gpu` can avoid GPU first; software path and resource use not tested | EGL/GLES + dmabuf; needs GL/GLES and possibly Vulkan; no Vulkan driver; resource exhaustion risk | Needs OpenGL 3.3+ for effects (guest GL 4.2 qualifies on paper), EGL/GBM, VA-API for hardware encode; GBM/VA path not verified |
| Audio | playback/capture not required for editing; missing for embedded media | required for media/WebRTC; no output path at all | required for both playback and capture; no input or output Linux API; no mixer |
| Codecs | none required for the editor shell | Chrome's bundle provides software codecs; no VA-API; audio output missing | requires system FFmpeg/x264; VA-API/VPL absent; no screen capture path |
| Sandbox | Electron renderer sandbox unavailable; `--no-sandbox` needed; UID 0 forces it anyway | Chromium sandbox requires seccomp + namespaces; `--no-sandbox` needed; not acceptable for normal browsing | Main app does not need a sandbox; its CEF browser source does and must be disabled or sandboxed |
| Network | not required for local editing; extensions/marketplace need IPv4 + CA | required; IPv4 capability works in principle, external DNS/TLS unverified, IPv6 absent | optional for local recording; streaming needs the same network/TLS gaps |
| Screen capture | not required | not required | **required** for its main feature; no PipeWire/PulseAudio, xdg-desktop-portal, portal backend, or compositor screencopy protocol exists; the compositor's own screenshot is internal and not a portal |
| Disk (installed) | ~956 MiB + closure | ~459 MiB + closure | ~326 MiB + closure, likely larger than VS Code after Qt/FFmpeg |
| Native launch path | no catalog entry; static launcher pattern only | no catalog entry; static launcher pattern only | no catalog entry; static launcher pattern only |
| Blocking service gaps | `/proc/self/fd`, inotify, sandbox, FHS/CA, large reservations, storage | network/TLS/CA, audio, sandbox, Vulkan, FHS, large reservations, storage | audio capture, PipeWire/portal/screencopy, Qt/FFmpeg closure, VA-API, storage |

## Host facts checked this round

These are host-side observations, not OS results:

- The default WSL distro from `wsl -l -v` is `Ubuntu`, but starting it fails
  with `WSL2: ... ERROR_FILE_NOT_FOUND` on its ext4.vhdx. The running host
  distro is `os-w6-driver-stage`; all WSL checks below used that distro.
- The current `/root/blender-data-gpt.img` is in use by concurrent Krita work
  (it changed while this audit ran and had loop devices attached). It was
  opened only with a fresh read-only loop (`losetup -r -o 1048576`) for
  `debugfs stats` and directory listings; it was not mounted, written or
  passed to QEMU.
- `debugfs stats` reports 4,194,304 blocks of 1 KiB, 528,240 free
  (540,917,760 bytes, ~515.9 MiB). `/` contains `blender`, `krita`, `tests`,
  `users`, `system`, `home`, `fonts` and `locale`; no Chrome, VS Code or OBS
  tree. The `fonts` and `locale` trees contain the fontconfig/DejaVu setup and
  `C.utf8` already used by Blender/Krita.
- `/data/blender/lib` already contains the glibc Mesa/GLVND/Wayland/X11 stack,
  libstdc++, libasound, libvulkan loader and Blender's other DSOs.
  `/data/krita/usr/lib` contains Qt 6 and FFmpeg 8 (`libavcodec.so.62`)
  libraries. Neither tree is a general-purpose app runtime, and the Krita
  FFmpeg major version does not satisfy OBS 32.2.2's `libavcodec60`.
- Host `/root` has Krita 6.0.4 and 6.0.5 AppImages plus Wine/Blender build
  trees, but no Chrome, VS Code or OBS package cache. Windows Downloads has
  Windows installers (`ChromeSetup.exe`, `OBS-Studio-32.1.2-Windows-x64-Installer.exe`),
  which are not Linux artifacts.
- No package was downloaded or staged. Only upstream metadata and `.deb`
  control prefixes (4 MiB per app) were fetched by the verifier; no data image
  or QEMU run was touched.

Reproduce the pin check with:

```powershell
python scripts\check-linux-app-pins.py
```

Reproduce the read-only image and cache checks inside the
`os-w6-driver-stage` WSL shell with:

```bash
L=$(losetup -f --show -r -o 1048576 /root/blender-data-gpt.img)
trap 'losetup -d "$L"' EXIT
debugfs -R "stats" "$L" | grep -E "Block count|Free blocks"
debugfs -R "ls /" "$L"
find /root /opt /usr/local /srv -xdev \
  \( -iname "*.AppImage" -o -iname "*chrome*.deb" -o -iname "*vscode*" \
     -o -iname "OBS-Studio*" \) 2>/dev/null
```

This opens the image only through a read-only loop and `debugfs`; it does not
mount or write the image.

## Blockers, in the order they should be removed

1. **Storage for a real app tree.** The shared image has ~515.9 MiB free;
   VS Code needs ~956 MiB installed before any missing DSOs. Add/expand a data
   volume (preferably a separate per-app or shared runtime volume) before
   downloading. Do not grow or overwrite the Krita/Blender image while the
   Krita work is using it.
2. **A shared general glibc app runtime tree.** Build a root with the
   non-core glibc DSOs, GTK 3/4, NSS/NSPR, libsecret, libxkbfile, atk/atspi,
   cairo/pango/gdk-pixbuf/epoxy, libdbus, libcurl, libcups, the X11/XCB
   extensions and the `/etc` files (nsswitch, hosts, resolv.conf,
   ca-certificates, passwd/group, localtime, fonts) needed by the selected
   apps. Build this as a separate shared tree; do not overwrite the
   Blender/Krita data trees while their agents still need them.
3. **A real Linux app launch policy and catalog entries.** Define the
   per-app read/exec/write roots (app tree, `/etc`, user data, `/tmp`,
   `/proc`, `/dev`, `/sys`), the launch environment (`LD_LIBRARY_PATH`,
   `XDG_RUNTIME_DIR`, `HOME`, `XDG_*`, `WAYLAND_DISPLAY`, `EGL_PLATFORM`),
   the Wayland connection permission, a static launcher or direct `execve`,
   and install/remove/launch rows in the app catalog. Today only boot-smoke
   launchers exist and App Manager Linux launches default to `/lib`.
4. **Electron/Chromium kernel ABI validation and fixes.** Run a tiny probe for
   V8/PartitionAlloc-sized reservations (4 GiB and larger `PROT_NONE`
   reservations with and without `MAP_NORESERVE`, then `MAP_FIXED` commit),
   64+ threads and multiple processes, `/proc/self/fd`, `cmdline`,
   `environ`, inotify, `/dev/shm`/memfd, membarrier/rseq, and AF_NETLINK.
   Add seccomp-bpf and user namespaces only if the project is not willing to
   ship `--no-sandbox`; decide the security policy explicitly.
5. **Chrome network/TLS readiness.** Accept and verify an App Manager
   `network.connect` grant for a Linux app, confirm external TCP/UDP and DNS,
   add the CA store and resolver configuration, and inventory the missing
   IPv6 behavior. Chrome's IPv4 loopback is not enough to call it usable.
6. **Linux audio service.** Expose a Linux-facing audio API (ALSA or
   PulseAudio) backed by a multi-stream OS audio service with playback and
   capture, and then use it for Chrome media and OBS. The current single-shot
   VirtIO-Sound playback endpoint cannot serve these apps.
7. **OBS's media and capture stack.** Add the Qt 6/FFmpeg 6/x264 closure, then
   the PipeWire + xdg-desktop-portal path and a compositor screencopy
   protocol. Without those, OBS has no screen/window source, and without
   audio capture it has no microphone/desktop-audio source.
8. **GPU resource reclamation, acceleration and sandbox hardening.** Add
   bounded GPU resource reclamation and test long/multi-app sessions. Use
   WHPX/KVM or equivalent to make GUI bring-up practical. Implement seccomp
   and namespaces (or another accepted sandbox model) before calling Chrome
   or VS Code normal-use ready.

## Next minimal verification

Do this after a second data image/volume exists, and do not start with a
browser:

1. Run `python scripts/check-linux-app-pins.py` on the host. It must report
   25 checks, 0 failed. This is already true as of 2026-12-29 and proves the
   three pins still match upstream metadata.
2. Build a small glibc "Electron prerequisite" probe (not Electron) and boot
   it in the existing Wayland profile: reserve 4 GiB with
   `PROT_NONE|MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE`, commit a subrange with
   `MAP_FIXED`, create 64 threads and 4 child processes, open `/proc/self/fd`,
   try `inotify_init1`, `memfd_create`, `epoll`, `eventfd`, `PR_SET_SECCOMP`
   and an IPv4 socket with the network grant. This converts the unverified
   rows above into pass/fail facts before any large download.
3. Only then stage the VS Code `.deb` tree on the new volume and launch the
   first window with
   `--ozone-platform=wayland --no-sandbox --disable-gpu
   --password-store=basic` (Electron also accepts
   `ELECTRON_OZONE_PLATFORM_HINT=wayland`). Do not require extensions,
   marketplace/network or file watching for this first acceptance; verify a
   visible window, editor input and a file save through the catalog/launcher
   path. Chrome is the next consumer of the same closure; OBS waits for the
   audio and capture work.

## Non-claims

- This audit does not stage, install or run Chrome, VS Code or OBS, and does
  not claim any OS-side result for them.
- The verifier proves only that the pin metadata and `.deb` control prefixes
  match upstream. It does not verify a full package hash by downloading the
  package, nor does it prove that the package's dependencies can be satisfied
  by the OS.
- The package `Depends` list and control-file fields are Debian metadata; the
  runtime closure still has to be resolved and tested on the OS.
- The Krita/Blender Wayland, GPU and audio facts cited here are their own
  documented outcomes; they are not Chrome/VS Code/OBS results.
