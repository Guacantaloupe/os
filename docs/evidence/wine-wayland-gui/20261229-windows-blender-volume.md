# Windows Blender 5.2.6 volume: host staging and launcher validation (2026-12-29)

Status: **host-only; no QEMU was started.** This is staging and host-launcher
evidence, not an OS, GPU-window or Windows Blender acceptance result.

## Volume

- `/root/windows-blender-data-gpt.img` in the `os-w6-driver-stage` WSL distro.
- 8,591,000,064 bytes; SHA-256 after the two 2026-12-29 OS runs, the
  2026-12-30 host-GL/diagnostic/fixed-kernel runs, v2 override staging and the
  current `prewarmed-no-menubuilder-trace`/`+loaddll` profile staging, after
  the no-winedevice and +wgl runs, the `prewarmed-no-winedevice-wgl` profile
  addition, the `libzstd.so.1` runtime fix, the GL 4.3 pass, the version and
  background Blender attempts, background/isolation profile staging,
  XKB/probe installation and the profile-switch/rollback verification:
  `f03caacb68a202843a27f67564cc100d4f7f34253f4e876b6ee4c8e4024745ba`.
- 8192 MiB OS_DATA GPT partition; ext4 with 1024-byte blocks and features
  `has_journal dir_index filetype extent sparse_super large_file`.
- The shared `/root/blender-data-gpt.img` used by Krita was not modified.
- Inside `/data`: `system/wine/11.0` (wayland-gui + GL overlay),
  `wine-runtime/gl` (OS-source glibc Mesa 26.3.1), `wine-runtime/lib` (18-DSO
  Wine GUI closure), `wine-runtime/egl_vendor.json`, `blender-win` (official
  Windows Blender 5.2.6), `archives/blender-5.2.6-windows-x64.zip`,
  `tests` (probes + both static launchers), prewarmed prefix
  `users/w3/wineprefixes/wblender`, fonts, fontconfig and
  `MANIFEST-WINDOWS-BLENDER.txt`.
- At staging completion the filesystem used 2.2 GiB and had 5.3 GiB free; the
  host C: drive had about 2.0 GiB free because the image is sparse inside the
  WSL ext4 VHD.

## Pinned Windows Blender archive

- URL: `https://ftp.blender.org/release/Blender5.2/blender-5.2.6-windows-x64.zip`
- Size: 405,737,032 bytes
- SHA-256:
  `005457c5228eb777adadc3587a8d8eef864cac730b92001f6cffd1918c1f033e`
- The archive was downloaded into the mounted volume, verified, extracted to
  `blender-win`, and retained under `/data/archives`. The extracted tree is
  906 MiB; `blender.exe` is 113,106,392 bytes.

## Pinned Wine inputs

- `wine-11.0-wow64-wayland-gui.tar.gz` SHA-256
  `427805ada3d6086678567dadb2d5f0d7a158e773a7c7c7952986a7361cd1a431`.
- GL overlay modules:
  - `win32u.so` `cbb85e65a715ab0d01fb74812c5b61ecdcecf72caccb91a9abc0cceae8cc794f`
  - `winewayland.so` `5e658172e6bc29e44d76c50aa75a16b5ee7b05244a902ab89aadc5eb6ab22698`
  - `opengl32.so` `7163a0789d91bb1befc73b0075ff50d0436cd66e87a9f86475a26191c1b8d2c8`

## Launchers

- `/data/tests/wine-gl-launcher.elf` SHA-256
  `b599573c39d797c6e99622eefdf239432f33597d6f7520d659f7a7fc27517b78`.
- `/data/tests/wine-blender-launcher.elf` SHA-256
  `5d1b440c82e8067983c7a3a5c8ceadaa06ada08038d8808e38da1e71d06ffa44`.

Both are static glibc 2.39 x86-64 ET_EXEC. They wait for `/os-wayland-0`,
export `LD_LIBRARY_PATH=/data/wine-runtime/gl:/data/wine-runtime/lib`,
`LIBGL_DRIVERS_PATH=/data/wine-runtime/gl/dri`,
`GBM_BACKENDS_PATH=/data/wine-runtime/gl/gbm`,
`MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu`, `EGL_PLATFORM=wayland`,
`__EGL_VENDOR_LIBRARY_FILENAMES=/data/wine-runtime/egl_vendor.json`, set
`WINEPREFIX=/data/users/w3/wineprefixes/wblender`, and unset `DISPLAY`.
The GL launcher runs wineboot only when the prefix lacks `system.reg`; the
staged volume already contains a host-prewarmed prefix, so it skips wineboot.

## Host validation

`scripts/host-validate-windows-blender-volume.sh` mounted the image with a loop
device, started Weston 13 headless with the real `/os-wayland-0` socket, and
ran each launcher in a private mount namespace with the volume bind-mounted at
`/data`. For host GL, `/usr/lib/x86_64-linux-gnu` was bind-mounted over
`/data/wine-runtime/gl` so the WSL host Mesa/llvmpipe was used; the volume's
OS-source Mesa was not modified.

1. **Prefix creation.** `build/windows-blender-volume-host-gl.log` records
   `linux-wine-gl: wineboot --init exit status 0` in the volume prefix.
2. **GL launcher.**
   `build/windows-blender-volume-host-gl3.log` (later run, no
   `MESA_LOADER_DRIVER_OVERRIDE`) records:

   ```text
   linux-wine-gl: prefix system.reg exists; skipping wineboot --init
   marker-begin
   wine opengl test PASS
   CONTEXT=core43
   GL_VENDOR=Mesa
   GL_RENDERER=llvmpipe (LLVM 20.1.2, 256 bits)
   GL_VERSION=4.5 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
   marker-end
   linux-wine-gl: WINE_GL_PROBE PASS
   linux-wine-gl: GL43=1
   ```

3. **Blender minimum start.**
   `build/windows-blender-volume-host-blender.log` records
   `Blender 5.2.6 LTS`, `build hash 7ff2de0bb2c1`, `build platform: Windows`,
   `Windows Blender --version exit status 0`, and
   `linux-wine-blender: WINE_BLENDER_MIN PASS`.

4. **Final host state recheck.**
   `build/windows-blender-volume-final-check.log` reran only the GL launcher
   against the post-prewarm/post-background-attempt image and again reported
   `WINE_GL_PROBE PASS`, `GL43=1`, `CONTEXT=core43`, llvmpipe 4.5. This was the
   host-validated image state before the OS runs; the image was then mounted
   read-write by QEMU and its post-OS-run SHA-256 is recorded at the top.

These are host runs. The GL renderer is llvmpipe, not the OS virgl GPU, and the
Blender command only prints the version; it does not create a window or a GPU
context. No QEMU was started for any of them.

5. **Background attempt (not passed).**
   `blender.exe --background --factory-startup --python
   /data/tests/blender_bg_probe.py` was tried on the host with the same host
   Mesa binding and the prewarmed prefix. The command timed out after 300
   seconds with only `TBBmalloc: skip allocation functions replacement in
   ucrtbase.dll: unknown prologue for function free` in
   `build/windows-blender-volume-host-blender-bg.log`. No background Blender
   marker was printed. The `--version` result therefore demonstrates only PE
   loading, Wine startup and Blender's version output, not full Blender
   initialization or GPU use.

The extra probe script remains at `/data/tests/blender_bg_probe.py` for a
future OS run; the staging script does not yet install a launcher for it.

## Prepared QEMU payloads

- `build/windows-blender-gl-esp` — copy of `build/round74-krita-esp` with
  `linux-smoke.elf` replaced by the GL launcher; Limine BLAKE2b digest updated.
  It still contains the old AHCI driver and cannot read the 8 GiB backup GPT.
- `build/windows-blender-gl-esp-lba48` — same ESP with the fixed AHCI driver
  and updated Limine digest; use this one for the 8 GiB volume.
- `build/windows-blender-exe-esp` — same as the GL ESP for the Blender launcher
  (still has the old AHCI driver; copy the fixed driver before a 8 GiB run).
- `build/windows-blender-gl-diag-esp` — fixed-AHCI ESP with the v2 diagnostic
  launcher (counter/usleep syscall-500 sampling and configurable
  `WINEDLLOVERRIDES`); the v1 ESP used in the 2026-12-30 run is preserved as
  `build/windows-blender-gl-diag-esp-v1`; see
  [windows-blender-wine-diagnostics.md](../../targets/windows-blender-wine-diagnostics.md).
- `build/windows-blender-gl-diag-esp-futexfix` — the v2 diagnostic ESP with
  the candidate fixed kernel (kernel SHA-256
  `a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`,
  BLAKE2b-512
  `78b9bb935f994b92abfad9346673b8c0ee150a6976be0204199720cc9e0487c9246ff4dcecca072bf74fc876c38d1dbe3dfca6582ca035e44aa8e7a518509585`);
  fixed AHCI LBA48 and v2 launcher preserved; pending QEMU retest.
- `/root/os-ovmf-wblender-vars.fd` — fresh OVMF variables copy.
- `/root/windows-blender-data-gpt.img` — the data disk.

The exact QEMU command and expected serial markers are in
[windows-blender-volume.md](../../targets/windows-blender-volume.md). The OS
run uses the volume's own OS-source glibc Mesa/virgl stack, so the visible
renderer must be `virgl (...)`, not llvmpipe. The virgl default is still GL
4.2; `GL43=0` in the OS log means the Wine GL path works but Blender's GL 4.3
requirement is still unmet.

## OS runs (2026-12-29, no marker)

Both OS runs used `scripts/run-windows-blender-gl-qemu.sh`, which selected the
alternate `/root/virgl-ubo` library, started one QEMU with the 8 GiB volume and
the GL ESP, and recorded serial/QMP/QEMU logs.

- Attempt 1 (`build/windows-blender-gl-qemu-20261229T213907Z/`, old ESP):
  the 8 GiB data disk did not mount. Serial line 293:
  `storage: AHCI GPT is malformed or unsupported; refusing whole-disk fallback`;
  the launcher then failed with
  `linux-wine-gl: prefix setup failed: No such file or directory`.
  The AHCI user driver's LBA48 FIS put LBA[31:24] in the wrong HOB register;
  the backup GPT lies at LBA 16,779,296 (above 2^24 sectors), so the backup
  GPT could not be read. `kernel/user/ahci_dma_test.c` `issue_ata_poll()` was
  fixed (`fis[8]=LBA[31:24]`, `fis[9]=LBA[39:32]`, `fis[10]=LBA[47:40]`);
  only the AHCI driver ELF was rebuilt and placed in
  `build/windows-blender-gl-esp-lba48` with an updated Limine digest.
- Attempt 2 (`build/windows-blender-gl-qemu-20261229T214306Z/`,
  fixed ESP): serial line 294 confirmed
  `storage: dedicated OS data partition mounted writable at /data`. The
  launcher skipped wineboot and reached
  `linux-wine-gl: running x86_64 WGL/OpenGL probe`. The serial log stopped at
  16:55:02 local (line 402 plus kernel mprotect/mmap output); no
  `WINE_GL_PROBE PASS`, `GL43`, `GL_VERSION` or failure marker appeared before
  the 30-minute supervisor timeout at 17:13. QEMU stayed near 117% CPU and was
  terminated; no marker is claimed.
- The host QEMU stderr for both runs contains `libEGL warning: failed to get
  driver name for fd -1`, `ZINK: failed to choose pdev`,
  `egl: failed to create dri2 screen` and `Gdk-WARNING: eglMakeCurrent failed`.
  The saved startup host process maps show `libgbm` but not
  `libvirglrenderer`; whether the alternate virglrenderer was actually loaded
  after device initialization was not verified.

Next diagnostic: stop spending the slot on GL first. Use a diagnostic GL
launcher (for example `WINEDEBUG=+module,+loaddll,+wayland,+driver,+win,err+all`)
and/or guest thread-state sampling to locate the x86_64 Wine probe stall after
`running x86_64 WGL/OpenGL probe`. Then fix the host GL allocation
(`-display egl-headless`/`none` or the correct WSL Mesa D3D12 environment) and
confirm `/root/virgl-ubo/lib/.../libvirglrenderer.so.1` is in the QEMU maps
after the GPU device initializes.
