# Windows Blender 5.2.6 volume: host staging and launcher validation (2026-12-29)

Status: **host-only; no QEMU was started.** This is staging and host-launcher
evidence, not an OS, GPU-window or Windows Blender acceptance result.

## Volume

- `/root/windows-blender-data-gpt.img` in the `os-w6-driver-stage` WSL distro.
- 8,591,000,064 bytes; SHA-256 of the final image state
  `d41406261468a58379535dc66e06bd3459e3f7d64442328536dcc5d63cb2b449`.
- 8192 MiB OS_DATA GPT partition; ext4 with 1024-byte blocks and features
  `has_journal dir_index filetype extent sparse_super large_file`.
- The shared `/root/blender-data-gpt.img` used by Krita was not modified.
- Inside `/data`: `system/wine/11.0` (wayland-gui + GL overlay),
  `wine-runtime/gl` (OS-source glibc Mesa 26.3.1), `wine-runtime/lib` (17-DSO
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

4. **Final state recheck.**
   `build/windows-blender-volume-final-check.log` reran only the GL launcher
   against the post-prewarm/post-background-attempt image and again reported
   `WINE_GL_PROBE PASS`, `GL43=1`, `CONTEXT=core43`, llvmpipe 4.5. This is the
   final image state whose SHA-256 is recorded above.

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
- `build/windows-blender-exe-esp` — same for the Blender launcher.
- `/root/os-ovmf-wblender-vars.fd` — fresh OVMF variables copy.
- `/root/windows-blender-data-gpt.img` — the data disk.

The exact QEMU command and expected serial markers are in
[windows-blender-volume.md](../../targets/windows-blender-volume.md). The OS
run uses the volume's own OS-source glibc Mesa/virgl stack, so the visible
renderer must be `virgl (...)`, not llvmpipe. The virgl default is still GL
4.2; `GL43=0` in the OS log means the Wine GL path works but Blender's GL 4.3
requirement is still unmet.
