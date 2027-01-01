# 7-Zip 26.07 MSI fallback preparation

Status: **host-side download/verification and profile/ESP preparation only;
no QEMU started and no data volume mounted.** A QEMU using
`/root/windows-blender-data-gpt.img` was running at the time; the current
noexplorer run was not disturbed.

## Downloaded official MSI

- URL: https://github.com/ip7z/7zip/releases/download/26.07/7z2607-x64.msi
- Local file: `build/winapps-audit/7z2607-x64.msi`
- Size: 2,006,528 bytes
- SHA-256: `0b3eed0aafd44d1a22052d84f487ab563fc05ba46260c3181436f2b9f4c3b82b`
  (matches the official `ip7z/7zip` 26.07 release asset)
- Authenticode: NotSigned (official 7-Zip release style; hash matches the
  official asset)
- This is the legal official fallback for the SFX ShellLink/COM stall. It is
  not yet staged because QEMU owns the data image.

## New profile

`config/wine-gl-diag-winapps-7zip-msi-install.conf`:

```text
LABEL=winapps-7zip-msi-install
PREFIX=/data/users/w3/wineprefixes/wblender
WINEDEBUG=+wgl,+loaddll,+threadpool,+server,+sync,err+all
WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d;winedevice.exe=d
XKB_CONFIG_ROOT=/data/system/X11/xkb
SAMPLE_SECONDS=30
SAMPLE_WINEBOOT=1
WINAPP_ACTION=install
WINAPP_EXE=C:\windows\system32\msiexec.exe
WINAPP_ARGS=/i Z:\data\winapps\installers\7z2607-x64.msi /qn /norestart
WINAPP_LABEL=7-Zip MSI installer
PRESTART=none
```

The existing `winapps-7zip-install-ole` (`+ole,+shell`, `PRESTART=none`) and
`winapps-7zip-install-noexplorer` profiles are host-side; the noexplorer
profile was already used by the current run. The OLE profile and MSI profile
are not written to the volume while QEMU owns it.

## ESP v2

The generic winapps launcher previously required `WINAPP_EXE` under `/data` for
`WINAPP_ACTION=install`. That would reject `C:\windows\system32\msiexec.exe`.
The new launcher only performs the host-path stat check when the target starts
with `/`, so msiexec/MSI installs work.

- New ESP: `build/windows-winapps-diag-esp-v2`
- Launcher SHA-256:
  `6b96d42ad18b2b2f36cbbbc3551ebeb66435485b9166506dc58823aaa419a2a9`
- limine.conf SHA-256:
  `177f40f629df67acbbe6b40937997d260215ff876a59fd1506c850382ddb5dd5`
- Limine digest:
  `fb1ee610a8f34111f9b23f23494468a0fda1f70906e2296f4d4c660cf4a6e300055bf3f94c5e176da5b851b05236090de1fd73ad22061c0252ed00d336b1a19d`
- Kernel/AHCI unchanged; old ESP `windows-winapps-diag-esp` preserved.
- Manifest: `build/windows-winapps-diag-esp-v2.manifest.txt`

## Staging commands (only after QEMU stops)

Add new profiles (keeps existing background/window profiles):

```bash
scripts/add-windows-blender-diag.sh \
  --image /root/windows-blender-data-gpt.img \
  --diag-launcher build/x86-wine-gl-diag-launcher-v2/wine-gl-launcher-diag.elf \
  --profiles-dir config \
  --active-profile prewarmed-no-winedevice-wgl-blender-background
```

Stage the verified MSI (script refuses a mounted/QEMU image):

```bash
scripts/stage-windows-7zip-msi.sh --stage
scripts/stage-windows-7zip-msi.sh --check
```

Verify the new profile exists in the volume; then run:

```bash
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --profile winapps-7zip-msi-install
scripts/run-windows-winapps-qemu.sh \
  --esp build/windows-winapps-diag-esp-v2 \
  --image /root/windows-blender-data-gpt.img \
  --timeout 3600 --display gtk --smp 8 --mem 4096
```

Expected:

```text
linux-wine-blender: config ... WINAPP_ACTION=install ... WINAPP_EXE=C:\windows\system32\msiexec.exe WINAPP_ARGS=/i Z:\data\winapps\installers\7z2607-x64.msi /qn /norestart
linux-wine-blender: winapp action=install label=7-Zip MSI installer ...
...
linux-wine-blender: WINAPP_INSTALL PASS
```

Failure: `WINAPP_INSTALL FAILED status=...`; if a different stall occurs,
capture the last loaddll/COM trace and PC.

After installation, the existing run profile:

```bash
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --profile winapps-7zip-run
scripts/run-windows-winapps-qemu.sh \
  --esp build/windows-winapps-diag-esp-v2 \
  --image /root/windows-blender-data-gpt.img \
  --timeout 3600 --display gtk --smp 8 --mem 4096
```

Expected `WINAPP_RUN PASS` for `C:\Program Files\7-Zip\7z.exe i`.

## MSI run result (host log analysis)

The lead's stopped MSI run `build/windows-winapps-qemu-20270101T010450Z/` was
inspected host-side (no QEMU touched):

- `msiexec` reached the MSI engine (`msi.dll` loaded), copied the package to
  `C:\windows\Installer\4a8c.msi`, created shell-folder registry entries, and
  spawned `explorer.exe /desktop` during installation.
- No ShellLink `CoCreateInstance` retry PC was observed in this run.
- Last sample (elapsed 390): `linux-fork` at `0x1000effa7` (the Wine raw-input
  `enumerate_devices()` path); 14 samples, 68 `loaddll`, no `WINAPP_INSTALL`
  marker after ~17 minutes.
- Conclusion: this MSI attempt is also blocked, but the last evidence is
  **raw-input/explorer/MSI service execution**, not the 7-Zip SFX ShellLink
  COM loop. Do not keep waiting; record MSI as unusable under the current
  Wine/raw-input state and prefer app-direct trees.

## Notes

- Do not run the MSI profile with the old ESP; it will reject the Windows-path
  `msiexec.exe` target. Use `build/windows-winapps-diag-esp-v2`.
- `PRESTART=none` for MSI; explorer/ShellLink is not needed.
- Staging script source:
  `build/winapps-audit/7z2607-x64.msi`; target
  `/data/winapps/installers/7z2607-x64.msi`; it appends
  `7ZIP-MSI-MANIFEST.txt` and `SHA256SUMS`, and supports `--rollback`.
- No data volume was mounted/modified while QEMU was running; no second QEMU
  was started; no other subsystem was touched; no git commit.
