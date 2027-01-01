# 7-Zip installer run: stalled in 7z SFX ShellLink COM path

Status: **in-place diagnosis of the running QEMU only; no second QEMU was
started.** QEMU PID 2630 / run
`build/windows-winapps-qemu-20270101T002323Z` / QMP
`/tmp/os-wblender-exe-qmp-20270101T002323Z.sock`.

## Evidence

- Profile `winapps-7zip-install`, `PRESTART=explorer`, `WINAPP_ARGS=/S`.
- Launcher started `explorer.exe /desktop` (pid 43), then the 7-Zip installer
  (pid 55). The 7z SFX loaded at base 0x400000 (`loaddll` 63 modules).
- No `WINAPP_INSTALL` marker after 20+ minutes; the target is still running.
- QEMU CPU/PC snapshots and serial samples show **no `win32u` raw-input
  `0x1000effa7` PC**. Instead one QMP CPU snapshot caught the 7-Zip SFX at
  `0x401be7` CPL=3; most later samples/snapshots were idle/kernel.
- Disassembly of `7z2607-x64.exe` at `0x401bd1` shows a retry loop calling
  `CoCreateInstance` with `CLSID_ShellLink` (0x409e28) and
  `IID_IShellLinkW` (0x409e18). The SFX has loaded `shell32.dll` and
  `ole32.dll`. So the stall is in the **7-Zip SFX shortcut/shell-link COM
  path**, not the raw-input path and not a visible installer window.
- `explorer.exe /desktop` is running and the QMP screenshot shows only the
  desktop; no 7-Zip window/progress. A silent `/S` install would normally not
  show a window, so the screenshot alone is not failure evidence.
- No child `7zG.exe`/`7zFM.exe` process was created; no new DLLs after the
  shell32/ole32/COM activity. The two `run_wineboot` timeout and MountMgr 126
  messages are generic Wine boot noise.
- `/S` is the documented 7-Zip exe-installer silent switch; the argument is
  being passed as configured. A different argument is not the first suspect.

## Diagnosis

The run is not in Blender's `win32u.so enumerate_devices()` raw-input stall.
The failure is in **7z2607-x64.exe's ShellLink COM creation/retry path** while
trying to create shortcuts. The explorer prestart is a plausible variable:
the ShellLink COM call may be waiting on/completing against the desktop shell.
The 20-minute no-progress state is not a normal silent install duration.

## Recommended next step (only after this QEMU is stopped)

1. Stop the current run (no marker, >20 min, same PC/COM retry; waiting to the
   3600 s timeout is unlikely to help). Preserve the serial/QMP logs.
2. Run the host-created profile `winapps-7zip-install-noexplorer` (same
   `/data/winapps/installers/7z2607-x64.exe /S`, but `PRESTART=none`) with the
   existing `build/windows-winapps-diag-esp`. This tests whether the explorer
   prestart / ShellLink COM state is the blocker. The profile is in `config/`
   but could not be staged while QEMU owns the data image.
3. If it still stalls, run `winapps-7zip-install-ole` (`PRESTART=none`,
   `WINEDEBUG=+ole,+shell,...`) to see the COM/ShellLink error. If the same
   ShellLink path hangs, use the official 7-Zip MSI
   (`7z2607-x64.msi`, SHA-256
   `0b3eed0aafd44d1a22052d84f487ab563fc05ba46260c3181436f2b9f4c3b82b`) with
   `msiexec /i ... /qn`, or an extract/run smoke test, rather than claiming the
   SFX installer works.
4. Only after clearing the shortcut/COM issue, continue DeepSeek/Kimi Electron
   installers. Do not add explorer prestart by default to every installer until
   this COM interaction is understood.

No data image was mounted/modified while QEMU was running; no second QEMU was
started.
