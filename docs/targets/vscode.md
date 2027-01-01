# Visual Studio Code 1.151.1 on the OS Linux/Wayland stack

## Status

**Host-staged; OS QEMU execution pending.** The official VS Code 1.151.1
VSCode-linux-x64 tree, an Ubuntu 24.04 DSO closure, Mesa/EGL/GBM, fonts, XKB,
MIME, CA roots and licenses are staged in an independent OS `/data` image.
Static x86-64 version and GUI launchers, current-source kernel and compositor,
two StageOnly ESPs and a QMP wrapper are prepared. The version launcher passes
on the host through the staged `/data` tree (not QEMU), and the GUI launcher
reaches the guest-side VS Code window-log marker on the WSL host. **No VS Code
OS QEMU run has been executed and no OS window/input result is claimed.**

Priority: **VS Code is the first app in this integration round.** It is the
smallest Chromium/Electron service surface (no audio, capture or network
required for editing) and exercises the shared Electron/GTK/NSS, Wayland,
process/memory and sandbox seams needed by Chrome.

## Packages

Three real packages were provided in `C:\Users\scree\Downloads`:

| Artifact | Version / architecture | Bytes | SHA-256 |
| --- | --- | --- | --- |
| `code-stable-x64-1797643138.tar.gz` | VS Code 1.151.1, x86-64 | 364,382,913 | `c1deb877948ed2fc6245ed022871e965c75111387ca7a379006008d5386e8255` |
| `code_1.151.1-1797643246_amd64.deb` | 1.151.1-1797643246, amd64 | 263,101,974 | `a640c30d7111d6d0bddf9e8aa3ebec9a9a541a43d2299453eb75ad77123f7d93` |
| `code-1.151.1-1797643298.el8.x86_64.rpm` | 1.151.1-1797643298, EL8 x86_64 | 363,624,962 | `0337178c493f81f19c1ceef210f48143367d5f81a1734f1cda08b866b03c2de8` |

Finding: the tar archive contains `VSCode-linux-x64/` (965 MiB extracted) with
`code`, `chrome-sandbox`, `chrome_crashpad_handler`, `libEGL.so`,
`libGLESv2.so`, `libffmpeg.so`, `libvulkan.so.1`, `libvk_swiftshader.so`,
locale/pak files, `bin/code`, `resources/app/out/cli.js` and its own Chromium
licenses. The Deb payload's `/usr/share/code` tree has the same top-level
entries (965 MiB) plus desktop/appdata/bash-completion and maintainer scripts.
The RPM payload has the same application layout under `/usr/share/code`
(4,032 cpio entries) and `/usr/bin/code`. The tar is used for staging because
it needs neither `dpkg` nor `rpm`; the OS has no package manager. The RPM is an
EL8 build and is not the Ubuntu 24.04 closure target; it was not installed.

## Binary and closure audit

The bundled Electron reports **Electron 43.8.13 / Chrome 150.0.7871.250** and
Node 24.22.3. `code` is an x86-64 ELF with `RPATH=$ORIGIN`. Its direct
`DT_NEEDED` entries (34) include the GTK 3, ATK/AT-SPI, NSS/NSPR, CUPS, D-Bus,
Cairo/Pango, X11/Xcomposite/Xdamage/Xext/Xfixes/Xrandr/XCB/XKB, GBM, udev,
ALSA, and Mesa-free system libraries; `libffmpeg.so`, `libEGL.so`,
`libGLESv2.so`, `libvulkan.so.1` and SwiftShader are bundled. `ldd` against the
host Ubuntu 24.04 and against the staged runtime reports **0 missing
libraries**. `libnss3` additionally dlopens `libsoftokn3/libfreebl3/libnssckbi`;
the stager copies the complete NSS/GTK/GdkPixbuf/GIO module sets. The GTK icon
path needs the Adwaita icon theme and the librsvg SVG loader, both staged after
a host-only icon failure exposed them.

The staged `linux-runtime` is 169 MiB / **99 Ubuntu packages / 155 files**
(plus the Mesa subset copied read-only from the Blender data image). The full
package versions, .deb SHA-256 values, filenames, per-file hashes and 97
copyright files are recorded inside the image at
`/data/linux-runtime/runtime-lock.txt` and in
[the captured lock](../evidence/vscode/20261231-linux-apps-runtime-lock.txt).
The lock's package filenames are relative to the Ubuntu 24.04 archive base
`http://archive.ubuntu.com/ubuntu/` (noble, noble-updates and noble-security).
The closure was assembled from the host's installed Ubuntu 24.04 packages
(including GTK3, NSS, X11/XCB, Wayland, ICU/OpenSSL for osu, GSettings schemas,
Adwaita/hicolor icons, DejaVu fonts, XKB data, MIME database and CA bundle).
Mesa 26.3.1, libglvnd 1.7.0 and libdrm 2.4.133 were copied read-only from
`/blender/lib` of the shared Krita/Blender image; that source image was not
written.

## Staged image and artifacts

- Image: `/root/linux-apps-data-gpt.img` (WSL host), 2,685,420,032 bytes,
  SHA-256 `ac62d75d9d5e59e2fe0a0809f77820a1d084409a8559ba77731d57aeaeaab4ae`.
  It is 2.5 GiB (2560 MiB ext4 in a GPT OS-data partition), with 1.5 GiB used
  and 908 MiB free. Ext4 features match the known-good images
  (`has_journal dir_index filetype extent sparse_super large_file`, 1 KiB
  blocks, 256-byte inodes). It is independent of the Krita/Blender/VLC image
  and of the Windows installer volume.
- Contents: `/data/vscode/app` 956 MiB (official archive tree; only the
  `chrome-sandbox` setuid bit was cleared),
  `/data/linux-runtime` 169 MiB, `/data/osu/app` 315 MiB (osu!lazer, see
  [osu-lazer.md](osu-lazer.md)), `/data/users/vscode` 17 KiB.
- Launchers (static glibc x86-64 ET_EXEC, no PT_INTERP):
  - `build/vscode-launcher/vscode-version-launcher.elf` — SHA-256
    `54d24cd476a4cbb9158894441be5732ebc247e1088ca2f4dbfa5ba773a809625`;
    headless `ELECTRON_RUN_AS_NODE=1 code resources/app/out/cli.js --version`.
  - `build/vscode-launcher/vscode-gui-launcher.elf` — SHA-256
    `38efbb26558782fcd9bb45e01404f601d8f42cc9cfd5d2bcacbc1d55ea3790f5`;
    Wayland GUI, software GPU by default.
- Kernel: `build/vscode-kernel/kernel.elf`, built from current source at
  2026-12-31 19:30, SHA-256
  `43f22084316ea59360da842feecb84443d66dfe20e32666890489aed64a7579e`.
- ESPs: `build/wayland-only-vscode-version-esp` and
  `build/wayland-only-vscode-gui-esp`; both include the current-source
  compositor/welcome/input-method build (`build/vscode-wayland-demo`), this
  kernel and the matching launcher. Both StageOnly runs verified 38 Limine
  boot paths. The ESPs use `-WaylandOnly`; the data image is attached only by
  the WSL QEMU wrapper.

## Launcher behavior

The launchers set a HOME/XDG tree under `/data/users/vscode`, the staged
runtime `LD_LIBRARY_PATH` (Mesa, libs, NSS, app), `FONTCONFIG_FILE`,
`GDK_PIXBUF_MODULE_FILE`, `GTK_IM_MODULE_FILE`, `GIO_EXTRA_MODULES`,
`GSETTINGS_SCHEMA_DIR`, `XKB_CONFIG_ROOT`, `LOCPATH`, CA bundle and
`SSL_CERT_FILE`, and the Mesa EGL vendor JSON. They unset `DISPLAY` to force
Wayland and never set `ELECTRON_RUN_AS_NODE` for the GUI.

The GUI launcher starts:

```text
/data/vscode/app/code --no-sandbox --disable-dev-shm-usage
  --ozone-platform=wayland --password-store=basic
  --skip-welcome --skip-release-notes --disable-updates --disable-telemetry
  --disable-workspace-trust --new-window
  --user-data-dir=/data/users/vscode/data
  --extensions-dir=/data/users/vscode/extensions
  --disable-gpu /data/users/vscode/work/hello.txt
```

`--no-sandbox` is mandatory: the OS has no seccomp, user namespaces, setuid
semantics or UID model. `--disable-gpu` is the default software path; the
launcher supports `VSCODE_GPU=1` (omit it) and `VSCODE_OPEN_FILE`/
`VSCODE_NO_FILE`/`VSCODE_WAYLAND_SOCKET` for host/manual experiments, but the
boot module has no environment setter today. The 4755 `chrome-sandbox` bit is
removed in the image. D-Bus/keyring and update failures are expected and
nonfatal with `--password-store=basic`; no D-Bus session bus exists.

The GUI launcher polls the VS Code user-data log tree and emits
`linux-vscode: GUI window log ready` when
`/data/users/vscode/data/logs/<timestamp>/window1` exists. This is a
guest-side window-created marker, not a painted-frame verification. The QMP
wrapper captures the actual screen.

## Host validation (not an OS result)

- `ldd` of `code` against the image runtime: 0 missing.
- `ELECTRON_RUN_AS_NODE=1 code cli.js --version` prints `1.151.1`, the commit
  and `x64`.
- The static version launcher was executed on the WSL host in a private mount
  namespace with the image bind-mounted at `/data`; it printed
  `linux-vscode: code-version PASS` and the three version lines. Log:
  [version launcher host log](../evidence/vscode/20261231-vscode-launcher-version-host.log).
- The static GUI launcher was executed on the WSL host (WSLg Wayland, no
  `/dev/dri`) with the image at `/data`; it reached
  `linux-vscode: GUI window log ready`, emitted no fatal/GTK/font errors and
  stayed alive until the 35-second host timeout. Log:
  [GUI launcher host log](../evidence/vscode/20261231-vscode-launcher-gui-host.log).
  This proves the staged closure and the launcher's Wayland/font/icon path,
  not the OS compositor or virtio-gpu path.
- The host GUI run still logs expected D-Bus connection failures and (on the
  host, which has no `/dev/dri`) `drmGetDevices2()` failure. The OS has
  `/dev/dri/renderD128`, but Krita's real-GL path is currently black-dmabuf
  blocked, so GPU presentation is not assumed here.

## Commands

Stage (already run; it refuses an existing image and does not touch the
Krita/Blender/VLC image):

```bash
cd /mnt/c/Users/scree/Desktop/os
bash scripts/stage-linux-apps-image.sh \
  --image /root/linux-apps-data-gpt.img --size-mib 2560 \
  --vscode-archive /mnt/c/Users/scree/Downloads/code-stable-x64-1797643138.tar.gz \
  --mesa-image /root/blender-data-gpt.img
```

Build the launchers and the kernel:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-vscode-launcher.ps1 -OutputDirectory build\vscode-launcher
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory build\vscode-kernel
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-wayland-framebuffer-demo.ps1 -OutputDirectory build\vscode-wayland-demo
```

StageOnly (already run with `-BaseEsp build\wayland-file-manager-krita-esp5-esp`,
which supplied the known-good compositor scaffold; the current compositor,
welcome and input-method images were passed explicitly):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-wayland-qemu.ps1 `
  -StageOnly -WaylandOnly -BaseEsp build\wayland-file-manager-krita-esp5-esp `
  -KernelImage build\vscode-kernel\kernel.elf `
  -CompositorImage build\vscode-wayland-demo\os-wayland-framebuffer-demo.elf `
  -WelcomeImage build\vscode-wayland-demo\os-wayland-welcome.elf `
  -InputMethodImage build\vscode-wayland-demo\os-wayland-input-method.elf `
  -LinuxSmokeImage build\vscode-launcher\vscode-gui-launcher.elf `
  -DataDisk build\blender-data-gpt.img -StageLabel vscode-gui
```

The placeholder `-DataDisk` only satisfies StageOnly validation. The WSL
wrapper below uses `/root/linux-apps-data-gpt.img`.

Run only when the shared QEMU queue is free:

```bash
nohup bash scripts/run-linux-vscode-qemu.sh version >/tmp/vscode-version-qemu.out 2>&1 &
python3 scripts/qmp-linux-vscode-acceptance.py version \
  --serial-log build/qemu-wsl-vscode-version.log --wait-seconds 600

nohup bash scripts/run-linux-vscode-qemu.sh gui >/tmp/vscode-gui-qemu.out 2>&1 &
python3 scripts/qmp-linux-vscode-acceptance.py gui \
  --serial-log build/qemu-wsl-vscode-gui.log --wait-seconds 10800 \
  --settle-seconds 60 --step-seconds 60 --quit
```

Expected version markers: `linux-vscode: code-version PASS` and the three
version output lines; the QMP script prints `VSCODE-QMP: version markers PASS`
and `VSCODE-QMP: acceptance PASS`.

Expected GUI markers: `linux-vscode: GUI launching`,
`linux-vscode: GUI window log ready`, `linux-vscode: vs-code-gui-exit PASS`;
the QMP script prints markers for open-file request, window screenshot,
Ctrl+Shift+P menu, text input, close and overall acceptance. It saves
`window/menu/input` PPM/PNG files in `build/vscode-gui/` (or the selected
output directory). The menu/text markers mean keys were sent and screenshots
were saved; they are not OCR proof. After the QEMU process is stopped, the
data image should contain `os vscode input` appended to
`/data/users/vscode/work/hello.txt` if the save succeeded.

The QMP helper defaults to a 3-hour window wait because the Krita A2 software
GUI took about 92 minutes under TCG; the wrapper supports
`VSCODE_QEMU_ACCEL`, `VSCODE_QEMU_CPU`, `VSCODE_QEMU_MEMORY_MIB`,
`VSCODE_QEMU_SMP` overrides. `--quit` sends QMP `quit` after the markers; this
is an abrupt VM stop and the data image may need journal replay on its next
mount. Omitting `--quit` leaves QEMU running for separate inspection.

## Open items

1. **No OS QEMU run yet.** Version, window, menu/input, file save and close
   markers are host-validated but not guest-verified. The lead owns the QEMU
   queue; this round did not start QEMU.
2. **Kernel ABI gaps for Electron/Chromium.** The OS still lacks `inotify`,
   `/proc/self/fd`, `cmdline`/`environ`, seccomp/user namespaces, and the
   normal `/dev/shm`/`/dev/urandom` nodes. VS Code file watching will need a
   polling fallback; `--no-sandbox` is a security limitation, not normal-use
   readiness. Large V8/PartitionAlloc reservations and thread/multi-process
   scaling still need the OS run.
3. **No real Linux network/TLS path.** The app image carries a CA bundle for
   future use, but the OS has no `/etc/resolv.conf`, hosts or nsswitch, no CA
   integration, and no verified Linux network grant. Updates, marketplace,
   remote extensions and GitHub need that work; local editing does not.
4. **GPU presentation is unproven.** Software compositing is the default
   because Krita's real-GL dmabuf path is currently black. The launcher's
   `VSCODE_GPU=1` path has not been exercised on the OS and no Vulkan driver is
   staged. The runtime includes the Mesa 26.3.1/GLVND 1.7.0/libdrm 2.4.133
   subset copied from the Blender stack.
5. **No general Linux app catalog entry.** Like Krita/VLC, this is a
   `linux:smoke` acceptance launcher, not installed-app integration. The OS
   data image is a dedicated acceptance image; no app catalog ID, desktop
   entry, permission grant or uninstall flow exists yet.
6. **AArch64 is not evaluated.** All artifacts are x86-64; the package,
   Electron binary, Mesa subset, launcher, kernel, ESP and QMP wrappers are
   x86-64. The tar/AppImage packages are architecture-specific.
7. **TCG is the dominant time cost.** Krita's headless probe took about 11
   minutes and its software SHM GUI first appeared after roughly 92 minutes.
   VS Code has not been timed on the OS. Use WHPX/KVM if the queue allows it
   and expect long QMP waits under TCG.

## References

- [VS Code host staging/validation record](../evidence/vscode/20261231-vscode-host-stage.md)
- [Runtime package/file lock](../evidence/vscode/20261231-linux-apps-runtime-lock.txt)
- [Version launcher host log](../evidence/vscode/20261231-vscode-launcher-version-host.log)
- [GUI launcher host log](../evidence/vscode/20261231-vscode-launcher-gui-host.log)
- [Chrome/VS Code/OBS readiness audit](chrome-vscode-obs-readiness.md)
- [VLC target](vlc.md), [Krita target](krita.md) for the shared Wayland/Mesa
  stack and the software-SHM workaround constraints.
