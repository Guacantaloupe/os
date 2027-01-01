# VS Code 1.151.1 host staging and validation (2026-12-31)

Status: host-only record from before the OS QEMU gate. The image was later
rebuilt to fix the GPT/ext4 size mismatch and the kernel/launchers changed; the
current OS version PASS and exact artifacts are in
[20261231-vscode-os-version-gate.md](20261231-vscode-os-version-gate.md). This
record covers the three supplied packages, the first independent `/data` image,
the static launchers/kernel/StageOnly ESPs and the host tests of the actual
version and GUI launchers. The image/kernel/launcher hashes below are the
earlier build, not the current OS gate artifacts.

## Supplied packages

```text
c1deb877948ed2fc6245ed022871e965c75111387ca7a379006008d5386e8255  code-stable-x64-1797643138.tar.gz  (364,382,913 bytes)
a640c30d7111d6d0bddf9e8aa3ebec9a9a541a43d2299453eb75ad77123f7d93  code_1.151.1-1797643246_amd64.deb (263,101,974 bytes)
0337178c493f81f19c1ceef210f48143367d5f81a1734f1cda08b866b03c2de8  code-1.151.1-1797643298.el8.x86_64.rpm (363,624,962 bytes)
```

- Tar: `VSCode-linux-x64/`, 965 MiB extracted, 4,035 tar entries, no symlinks or
  hardlinks, 4032 regular files. `code` is Electron 43.8.13 / Chrome
  150.0.7871.250 / Node 24.22.3, with `RPATH=$ORIGIN` and 34 direct `NEEDED`
  entries. Bundled `libffmpeg.so`, `libEGL.so`, `libGLESv2.so`,
  `libvulkan.so.1`, `libvk_swiftshader.so`, `chrome_crashpad_handler`.
- Deb: control version `1.151.1-1797643246`, Installed-Size 978,908 KiB,
  min glibc 2.28; `/usr/share/code` top-level names match the tar tree; extra
  desktop, appdata, bash completion and maintainer scripts.
- RPM: EL8 x86-64, payload 4,032 cpio entries under `/usr/share/code` plus
  `/usr/bin/code`; not selected for staging (no rpm tool on the OS; EL8 build
  does not match the Ubuntu 24.04 closure).

## Closure

Host: Ubuntu 24.04.5, glibc 2.39. `ldd` on the extracted `code` with its
`$ORIGIN` libraries resolved all direct and transitive DSOs (missing 0). The
stager copied the host-installed Ubuntu 24.04 packages' `ldd` closure plus the
complete `libnss3`/`libnspr4` library set, GTK/GdkPixbuf/GIO module directories
(including the librsvg SVG loader), Adwaita/hicolor icons, GSettings schemas,
DejaVu fonts, C.UTF-8 locale, XKB data, `/usr/share/mime` and CA roots.

The resulting runtime lock contains 99 Ubuntu package entries and 155 file
hashes; 97+ package copyright files are staged under
`/data/linux-runtime/licenses`. The captured lock is
[20261231-linux-apps-runtime-lock.txt](20261231-linux-apps-runtime-lock.txt).
The image runtime `ldd` on `code` again reported 0 missing entries.

Mesa 26.3.1/libglvnd 1.7.0/libdrm 2.4.133 plus the Wayland/EGL/DRM/GBM subset
were read with a read-only loop and `debugfs` from the existing
`/root/blender-data-gpt.img:/blender/lib`. That image was not mounted for
writing.

Two host-only issues found and fixed before the image was final:

1. The GTK icon path initially tried to load the Adwaita `image-missing.svg`
   through a missing `libpixbufloader-svg.so`; the final image includes
   librsvg2 and the icons.
2. The initial `/data/linux-runtime/share/xkb` copy was nested one directory
   too deep; final image has `/data/linux-runtime/share/xkb/rules/evdev`.

## Image and launch artifacts

```text
/root/linux-apps-data-gpt.img
  2,685,420,032 bytes; partition 2560 MiB; ext4 1 KiB blocks;
  features: has_journal dir_index filetype extent sparse_super large_file
  sha256 ac62d75d9d5e59e2fe0a0809f77820a1d084409a8559ba77731d57aeaeaab4ae
  used 1.5 GiB, free 908 MiB
  /data/vscode/app        956 MiB  official tar tree (chrome-sandbox setuid bit cleared)
  /data/linux-runtime     169 MiB  99-package closure, Mesa, fonts, XKB, MIME, CA, licenses
  /data/osu/app           315 MiB  extracted osu AppImage (separate target)
  /data/users/vscode      17 KiB   config/cache/share/data/extensions/run/tmp/work
  e2fsck -fn on the ext4 partition: clean (7528/261120 inodes,
  1556682/2621441 blocks, 0.8% non-contiguous)
```

The image was built twice; after the second build, SVG-librsvg/icon/GSettings
and osu null-ALSA additions were patched into it without a full copy (to avoid
the then-tight C: free space). `scripts/stage-linux-apps-image.sh` now includes
those steps for a clean rebuild, so a future clean build should reproduce the
same contents with a different filesystem UUID/hash.

```text
build/vscode-kernel/kernel.elf
  43f22084316ea59360da842feecb84443d66dfe20e32666890489aed64a7579e
build/vscode-launcher/vscode-version-launcher.elf
  54d24cd476a4cbb9158894441be5732ebc247e1088ca2f4dbfa5ba773a809625
build/vscode-launcher/vscode-gui-launcher.elf
  38efbb26558782fcd9bb45e01404f601d8f42cc9cfd5d2bcacbc1d55ea3790f5
build/wayland-only-vscode-version-esp/linux-smoke.elf  (same version hash)
build/wayland-only-vscode-gui-esp/linux-smoke.elf      (same GUI hash)
```

Both StageOnly runs used the current-source compositor/welcome/input-method
built in `build/vscode-wayland-demo` and verified 38 Limine boot paths. The
base ESP was `build/wayland-file-manager-krita-esp5-esp`; its known-good
compositor scaffold was replaced by the current build outputs listed above.

## Host validation of the actual launchers

Both launchers were run on the WSL host in a private mount namespace with the
image bind-mounted at `/data` and a temporary writable `/data/users` overlay.
The static launchers use the same `/data` paths as the OS boot module.

Version launcher (`vscode-version-launcher.elf`):

```text
linux-vscode: launcher start
linux-vscode: mode version
linux-vscode: env ... (staged runtime paths)
linux-vscode: preflight PASS
linux-vscode: launching /data/vscode/app/code /data/vscode/app/resources/app/out/cli.js --version
1.151.1
5333c1dd678257d8b3d71cbd683e0923ad2d3d0d
x64
linux-vscode: code --version exit status 0
linux-vscode: code-version PASS
```

Full log: [20261231-vscode-launcher-version-host.log](20261231-vscode-launcher-version-host.log).

GUI launcher (`vscode-gui-launcher.elf`) with
`VSCODE_WAYLAND_SOCKET=/mnt/wslg/runtime-dir/wayland-0`, WSLg Wayland and the
host's WSLg runtime directory:

```text
linux-vscode: launcher start
linux-vscode: mode gui
linux-vscode: preflight PASS
linux-vscode: GUI waiting for /mnt/wslg/runtime-dir/wayland-0
linux-vscode: GUI wayland socket ready
linux-vscode: GUI software GPU (--disable-gpu)
linux-vscode: GUI open file /data/users/vscode/work/hello.txt
linux-vscode: launching /data/vscode/app/code
linux-vscode: GUI window log ready
```

The process remained alive until the 35-second host timeout; the only startup
messages were the expected D-Bus connection failures and (because the host has
no `/dev/dri`) the DRM render-node lookup failure. There was no GTK, font,
link-edit or exec failure. Full log:
[20261231-vscode-launcher-gui-host.log](20261231-vscode-launcher-gui-host.log).

An earlier trial with `--no-zygote` caused a child Electron process to abort
with `Running as root without --no-sandbox is not supported`, so the final
launcher does not use `--no-zygote`. `--no-sandbox` is always present. The
bundled `chrome-sandbox` setuid bit was cleared in the image.

Host-only checks are not OS evidence: the OS compositor, virtio-gpu, guest
kernel syscalls, thread/process limits and QMP path have not run VS Code yet.

## Commands left for the OS QEMU gate

```bash
# when the shared QEMU queue is free; starts only when no qemu-system process
nohup bash scripts/run-linux-vscode-qemu.sh version >/tmp/vscode-version-qemu.out 2>&1 &
python3 scripts/qmp-linux-vscode-acceptance.py version \
  --serial-log build/qemu-wsl-vscode-version.log --wait-seconds 600

nohup bash scripts/run-linux-vscode-qemu.sh gui >/tmp/vscode-gui-qemu.out 2>&1 &
python3 scripts/qmp-linux-vscode-acceptance.py gui \
  --serial-log build/qemu-wsl-vscode-gui.log --wait-seconds 10800 \
  --settle-seconds 60 --step-seconds 60 --quit
```

The QMP helper does not start QEMU and does not mount the image. It writes
`window/menu/input` PPM/PNG files. After the VM is stopped, the expected
file-save evidence is `os vscode input` in
`/data/users/vscode/work/hello.txt`. No such file or screenshot has been
produced yet because QEMU was intentionally left to the lead/queue owner.
