# SteamSetup.exe: what it takes to show the original installer GUI

> Status: **analysis only** (2026-12-24). The installer has not been executed by this OS. This document does not claim Steam, 32-bit Windows, or installer support. It records the exact code path from the PE entry point to the first page and separates that from installation and from launching Steam.

## 1. Exact target

- File: `C:\Users\scree\Downloads\SteamSetup.exe`, 2,380,800 bytes.
- SHA-256: `7D3654531C32D941B8CAE81C4137FC542172BFA9635F169CB392F245A0A12BCB`.
- FileVersion `2.10.91.91`; ProductName `Steam`; FileDescription `Steam`.
- Authenticode: valid per `Get-AuthenticodeSignature`; signer `CN=Valve Corp.` (timestamped by `CN=DigiCert Timestamp 2023`). The signing certificate expired 2024-10-09, but the timestamped signature still validates.
- PE: COFF i386 (`0x14C`), `IMAGE_SUBSYSTEM_WINDOWS_GUI`, image base `0x400000`, entry-point RVA `0x33B6`, image size `0x76000` (483,328 bytes), checksum `0x24C33E`.
- The PE has `IMAGE_FILE_RELOCS_STRIPPED` and no base-relocation directory: it must be mapped at `0x400000`. It also has no TLS directory and imports no CRT; its entry point is the NSIS startup code.
- Its resource manifest identifies `Nullsoft.NSIS.exehead`, description `Nullsoft Install System v3.0`, requires `Microsoft.Windows.Common-Controls` 6.0 and `requireAdministrator`. The UAC prompt, when present on Windows, belongs to the host and happens before NSIS code; Wine does not reproduce that prompt.

File layout (from 7-Zip and the data directories):

| Region | Offset/size |
|---|---|
| PE stub (`Headers Size` 1024, image and resources) | `0x1B200` (111,104) bytes |
| NSIS-3 Unicode block, LZMA:23 solid | 2,258,072 bytes |
| NSIS script header (7-Zip `Headers Size`) | 203,614 bytes |
| Authenticode certificate table | starts at 2,369,176, 11,624 bytes |
| End of file | 2,380,800 bytes |

The NSIS archive contains **40 payload files (7,715,053 bytes)**: 5 plugin DLLs, 2 BMPs, 3 EXEs (`Steam.exe`, `bin\SteamService.exe`, `uninstall.exe`), and 30 `public\steambootstrapper_*.txt` language files. Extraction also produces `[NSIS].nsi` (the decompiler's script representation; SHA-256 `F00422D77A31104A5E7F7AA090674B2D22B0F515E607DB46559814F19AC61CA4`). Extraction is analysis input only and does not satisfy any acceptance stage.

Extraction note: 7-Zip 25.01 and the script-enabled 7zz 26.06 report `$PLUGINSDIR\StdUtils.dll` as 130,260 bytes but both extract 113,000 bytes with the same valid Valve-signed PE. The 113,000-byte file is what this analysis uses.

The installer's own PE imports **166 symbols**:

| DLL | Count | Notes |
|---|---:|---|
| KERNEL32.dll | 66 | file, temp, process, registry support, heap, command line |
| USER32.dll | 65 | dialog manager, controls, messages, menus, clipboard |
| ADVAPI32.dll | 13 | registry, tokens, privileges, security |
| GDI32.dll | 8 | fonts, brushes, bitmaps, colors |
| SHELL32.dll | 6 | shell folders, file info, shell execute, file operations |
| COMCTL32.dll | 4 | `ImageList_*` plus ordinal 17 (`InitCommonControls`) |
| ole32.dll | 4 | `OleInitialize`/`OleUninitialize`, `CoCreateInstance`, `CoTaskMemFree` |

The independent i386 PE payloads add these plugins. All are 32-bit, and their direct import counts are binding requirements because the PE loader resolves all imports when each module is loaded:

| Payload | Bytes | Subsystem | Direct imports | First needed |
|---|---:|---|---:|---|
| `$PLUGINSDIR\System.dll` | 23,400 | GUI | 19 (KERNEL32 16, USER32 1, ole32 2) | `.onInit` |
| `$PLUGINSDIR\nsDialogs.dll` | 21,352 | GUI | 54 (USER32 33, KERNEL32 14, comdlg32 3, SHELL32 2, GDI32 1, ole32 1) | Welcome page 0 |
| `$PLUGINSDIR\nsProcess.dll` | 16,232 | GUI | 23 (KERNEL32 19, USER32 4) | GUI install page 3 only |
| `$PLUGINSDIR\nsExec.dll` | 18,280 | GUI | 45 (KERNEL32 38, USER32 5, ADVAPI32 2) | install section, also `/S` |
| `$PLUGINSDIR\StdUtils.dll` | 113,000 | GUI | 92 (MSVCRT 24, KERNEL32 39, USER32 15, ...) | only if closing a running Steam process or using "Run Steam" |

`nsDialogs.dll` contains one `RT_DIALOG` resource, ID 1, with style `DS_CONTROL | WS_CHILD`. The installer's first custom page is built from it.

The installed programs remain 32-bit and much larger surfaces: `Steam.exe` (4,379,496 bytes) imports 325 symbols from 14 DLLs including `WS2_32`, `CRYPT32`, `bcrypt`, `PSAPI`, `OLEAUT32`; `bin\SteamService.exe` (2,654,568 bytes) imports 258 symbols from 11 DLLs, including service/security and networking APIs. Nothing here establishes that either program runs.

## 2. Reconstructed NSIS script

The target manifest reports NSIS 3.0; its behavior here was cross-checked against the NSIS 3.01 exehead source and the target's own script/resources. The script has 29 language tables, 78 language strings per table, **6 page slots**, **1 section**, and **2,029 commands**. Only 30 payload language files are installed; the stub's 29 language tables select the UI strings.

The page sequence is:

| Page | Type | Callbacks | Role |
|---:|---|---|---|
| 0 | custom | `func_237` / `func_333` | Welcome page. `func_1611` aborts this page when the command line contains `/QUICK`. |
| 1 | custom | `func_603` | Language chooser. Skipped when `/LANGUAGE=<name>` was supplied. |
| 2 | directory | `func_334` / `func_337` / `func_345` | Destination selection; `func_195` rejects a non-empty non-Steam folder. |
| 3 | instfiles | `func_347` / `func_351` / `func_357` | Runs `func_44` (nsProcess checks) and then the install thread. |
| 4 | internal COMPLETED | - | Internal NSIS completed page (`PWP_COMPLETED`). |
| 5 | custom | `func_372` / `func_555` | Finish page. Also skipped by `/QUICK`. The checked "Run Steam" box calls `func_204`. |

For a normal no-argument run the first page is page 0 (Welcome). It is not skipped. `/QUICK` is an NSIS-native shortcut that skips Welcome and Finish, but it does not skip the UI plugin or installation; it is not a substitute for `/S` and is not needed for the first-window milestone.

`.onInit` runs before either the visible or silent branch. It:

1. calls `InitPluginsDir` (creates and extracts to `$PLUGINSDIR` under temp);
2. calls `func_0`, which loads `System.dll`, creates the named mutex `SteamSingleInstance` through `System::Call kernel32::CreateMutexW`, and, if the mutex already exists, searches for a `#32770` window titled `Steam Setup` and brings it to the foreground before aborting;
3. selects the language from `/LANGUAGE=` or the default, reads the install directory from `HKLM\SOFTWARE\Valve\Steam\NSIS Path` / `InstallPath`, and otherwise uses `$PROGRAMFILES\Steam`.

There is no message box on the normal path to the first page. Any message box before the wizard is an error (for example a failed temp/plugin initialization), not a successful GUI launch.

The install section writes Steam and the language files, creates desktop and Start Menu shortcuts and a support `.url`, writes HKLM/HKCU registry entries and a "Run Steam" value, and runs `"$INSTDIR\bin\steamservice.exe" /Install` through `nsExec::ExecToLog`. The script does not inspect that command's return code. The section does not start Steam; only the Finish page's "Run Steam" action (through `StdUtils::ExecShellAsUser`) does that. `/S` never reaches the Finish page.

## 3. The earliest GUI window path

Addresses below are VA (`image base 0x400000 + RVA`):

1. Entry point `0x4033B6` performs pre-UI startup: `SetErrorMode`, `GetVersion`, optional `SetDefaultDllDirectories`, preload-library probing, `InitCommonControls`, `OleInitialize`, `SHGetFileInfoW`, command-line parsing, temp-directory validation, then NSIS header loading (LZMA).
   In particular `OleInitialize`, `SHGetFileInfoW`, `InitCommonControls`, and temp/file work happen for silent runs as well.
2. `0x4036FA` calls the UI driver at `0x4039C7`. On the visible branch it reaches `call USER32!DialogBoxParamW` at `0x403C50`, with resource `105 + dlg_offset` (the non-RTL/English offset is 0) and dialog procedure `0x403D6A`.
3. Resource `105` is a 331x222-dialog-unit `#32770` template with 14 controls. It includes the 331x193 placeholder control ID `1044` used by the Welcome/Finish pages. The target has 25 `RT_DIALOG` resources: five page families (`103`, `105`, `106`, `107`, `111`) across five `dlg_offset` variants.
4. The installer's custom `WM_INITDIALOG` runs `.onGUIInit` (branding controls, extracts `modern-header.bmp`, and calls `func_366`, which extracts `modern-wizard.bmp`). NSIS then invokes page 0's pre-function, `func_237`.
5. `func_237` calls `nsDialogs::Create 1044`. The nsDialogs plugin:
   - finds control 1044 with `GetDlgItem` and reads its rectangle (`GetWindowRect`, `MapWindowPoints`);
   - creates its own hidden child dialog from **nsDialogs.dll resource ID 1** with `CreateDialogParamW`;
   - positions it with `SetWindowPos`.
   The script then creates the welcome page's static bitmap, title and body with `nsDialogs::CreateControl` (implemented with `CreateWindowExW`), loads `modern-wizard.bmp` with `LoadImageW`, sends it with `SendMessageW`/`STM_SETIMAGE`, and creates the UI font with `CreateFontIndirectW`.
6. `nsDialogs::Show` sends `WM_NOTIFY_CUSTOM_READY` to the NSIS outer window. NSIS adopts the child and, on its first page, calls `ShowWindow(outer, SW_SHOWDEFAULT)`. `nsDialogs::Show` then calls `ShowWindow(child, SW_SHOWNA)` and enters a `GetMessageW`/`IsDialogMessageW` message loop.

The first NSIS-created top-level window is therefore the outer `#32770` dialog (English title `Steam Setup`). The first complete page is its nsDialogs child with the Welcome bitmap and labels. NSIS's own explicit first show happens through the custom-ready path, so a test that accepts only "a top-level window exists" could observe an empty outer frame briefly; the acceptance target should require the Welcome page content. The string is page 0's custom text (`Welcome to Steam Setup` / the long `LSTR_42` body for language 1033), not a stock license or directory page.

The English path needs no language prompt to reach this window. If `/LANGUAGE=english` is supplied, page 1 is later skipped; if `/QUICK` is supplied, page 0 itself is skipped. Both are target-native options, not substitutes for the normal launch.

New APIs added by the first-page plugins, beyond what the stub imports, include `GetMessageW`, `TranslateMessage`, `IsDialogMessageW`, `MapWindowPoints`, `SetPropW`/`GetPropW`/`RemovePropW`, `GetWindowTextW`, `CreateDialogParamW`, and `GetSaveFileNameW`/`GetOpenFileNameW`/`CommDlgExtendedError` (bound through comdlg32 even if not called on page 0). Resource 1044, the dynamic nsDialogs dialog, `WM_NOTIFY_CUSTOM_READY` (an NSIS-internal message), and the dialog/message pump are essential parts of the path; a bare `CreateWindowExW` call is not the original GUI.

The visible-but-empty case is worth distinguishing from success: the outer window can exist before the custom page is ready. A fatal "NSIS Error" or plugin-initialization MessageBox is also a window, but it is a failed launch, not the target state.

## 4. Minimum behavior before the first window

Imports are a lower bound on the API surface, not the whole implementation. The native-64-bit-only PE/Win32 layer cannot satisfy this by adding exports:

- **32-bit execution.** Execute i386 PE code, provide a 32-bit address space and 32-bit stack/TEB context, and map this image at `0x400000` (no relocations). Load 32-bit PE modules for the stub and the two first-page plugins. The first-window import set is 3 modules, **239 import bindings** (192 distinct DLL+symbol pairs) across **8 directly imported DLLs** (the seven stub DLLs plus comdlg32); this excludes Wine's transitive implementation and all dynamic lookups. A full install that also loads nsProcess and nsExec reaches 307 bindings; clicking "Run Steam" and loading StdUtils reaches 399 bindings/267 distinct pairs across 12 DLLs.
- **NSIS startup/runtime.** Command-line parsing (`/S`, `/QUICK`, `/LANGUAGE=`, `/D=`), a writable temp directory, file creation/read/write/deletion, `GetTempPathW`/`GetWindowsDirectoryW` fallback, NSIS header parsing and solid-LZMA payload decompression, registry reads, `GetProcAddress`/plugin loading, and the NSIS plugin ABI.
- **Win32 initialization already executed even in silent mode.** `InitCommonControls` (COMCTL32 ordinal 17), `OleInitialize`, `SHGetFileInfoW`, icon loading, shell-file info, and the common-controls 6.0 activation manifest. Silent mode skips the dialog, not these imports or initialization.
- **Plugin/UI behavior.** `$PLUGINSDIR` creation and plugin extraction; 32-bit plugin DLL loading; `DialogBoxParamW`/`CreateDialogParamW` nested modal/non-modal dialogs; `#32770` dialog manager semantics; static controls, buttons, focus/default-button behavior, window positioning, and message dispatch; GDI fonts, brushes, and DIB/bitmap display; `WM_NOTIFY_CUSTOM_READY`, `STM_SETIMAGE`, `WM_SETFONT`, and custom-dialog parent callbacks used by nsDialogs.
- **A display backend.** The NSIS GUI ultimately needs a Wine window. That requires a working Wine display path (X11/XWayland and/or Wine's Wayland driver), fonts such as `MS Shell Dlg`, and the desktop window integration. None of this is present as a verified Wine path yet.
- **Not required at this milestone:** Steam.exe, SteamService, network access, Steam account, GPU/Direct3D/Vulkan, audio, installation registry writes, or the install section. The only persistent file-system writes before the first page are the NSIS temp files (the System/nsDialogs plugin DLLs and the two UI bitmaps); the mutex and window state are in memory.

The first-window milestone is best classified as a pre-S2 launch check: reaching the Welcome page proves the stub, its 32-bit loader path, LZMA/NSIS startup, the System plugin, nsDialogs, and the initial dialog path, but it proves **nothing about installation**.

## 5. What `/S` changes, and what it still needs

`/S` sets NSIS's silent flag before header loading. `ui_doinstall` then takes the `install_thread` path instead of calling `DialogBox`. Consequently:

- `.onInit` still runs, including `InitPluginsDir`, the `System.dll` call, the `SteamSingleInstance` mutex, and install-directory selection.
- Pages 0, 1, 2, 3, and 5 and their callback functions do not run. In particular `/S` skips the Welcome/Finish pages, the language chooser, the destination-empty check (`func_195`), and the process checks in page 3's `func_44`. It never offers "Run Steam" and never loads nsDialogs, nsProcess, or StdUtils for that purpose.
- The section still writes the 33 installed files (`Steam.exe`, `SteamService.exe`, 30 language files, `uninstall.exe`; the 5 plugin DLLs and 2 BMPs are temp-only in the payload), creates shortcuts, writes HKLM/HKCU registry values, and invokes `"$INSTDIR\bin\steamservice.exe" /Install` through `nsExec`.
- The silent path still uses **230 bindings across 3 modules (183 distinct pairs, 7 DLLs)** for the stub plus System and nsExec. It still must resolve the stub's own 166 imports at load. The direct imports of nsExec include `CreateProcessW`, `CreatePipe`, `ReadFile`, `PeekNamedPipe`, `WaitForSingleObject`, `GetExitCodeProcess`, file mapping, and temp-file APIs. A child 32-bit process must be created and its output consumed.
- `nsExec::ExecToLog` calls the 32-bit `SteamService.exe /Install`. That child has 258 direct imports, including service/security APIs. The installer does not check the exit status, so a clean NSIS exit is not evidence that the service was installed. Acceptance must record the child process and its result separately.
- File-system work includes both `HKLM\SOFTWARE\...` and `HKCU\SOFTWARE\...`; because this is a 32-bit process with no `SetRegView` in the script, the WOW64 registry view matters for storage. `CreateShortCut` requires OLE/`IShellLink`-style shell-link creation and Start Menu/Desktop shell folders; the support `.url` write is plain file I/O.
- `/S` does **not** prove that the GUI starts, and a successful Welcome page does not prove that `/S` installs. They are separate acceptance claims. Silent mode is also not a "just copy files" path: its PE load, NSIS startup, plugin load, process creation, and registry/shell side effects remain.

A silent run should be made in an isolated Wine prefix (or otherwise disposable filesystem/registry state). Without `/D=`, the destination comes from the registry or `$PROGRAMFILES\Steam`; skipping the directory page also skips the non-empty-folder check.

## 6. Launch, install, and Steam are three different claims

| Claim | What must run | Distinguishing evidence | Still insufficient |
|---|---|---|---|
| Installer GUI launch | Entry point through page 0 and its custom nsDialogs child | Original process, original hash, visible Welcome page content after `DialogBoxParamW`/custom page path; no install section | A process exists, an empty outer frame, an error MessageBox, or a host-extracted copy |
| GUI install (S2) | All preceding pages plus page 3 and the section; Finish | Files/registry/shortcuts/uninstaller effects; service invocation recorded; clean exit | Welcome page alone; extracted files copied by the host |
| Silent install (S2, silent mode) | `.onInit` + section only | All section side effects, exit code, child `steamservice.exe /Install` result, no GUI dependency claims | A log line or a host-side file comparison alone |
| Steam launch (S3) | Installed 32-bit `Steam.exe` (and potentially `SteamService.exe`) | Separate network/self-update/GUI acceptance, 325-import runtime | Installer's "Run Steam" button being present; installing SteamSetup |

The installer's `Finish` page launches `Steam.exe` through the shell (`StdUtils::ExecShellAsUser`) only if "Run Steam" is checked (`func_204`). That action is not reached by `/S` and is not part of the first-window check. Installed Steam remains a 32-bit application with a much larger Win32/network surface.

## 7. Recommended smallest implementation slice

The approved route already points to the right boundary: **use Wine rather than writing a Steam-specific Win32/NSIS stack.** The stub alone binds 166 imports and requires Win32 dialog management, window management, GDI, OLE, shell links, and 32-bit plugin DLLs; the modules loaded for the first page bind 192 distinct direct import edges. Reimplementing that subset natively would be a partial Wine and would still not answer the original DLL's behavior. The smallest honest target-specific slice is therefore generic G3/G5 work, with no Steam code:

1. **Finish the G3 host prerequisites for Wine on x86-64:** dynamic glibc/`ld.so`, threads, signals, futex/epoll, mmap protections, Unix sockets, process creation, and the `wineserver` path. The current static glibc 2.39 probe proves only a static ET_EXEC reaches `main`; it does not provide these.
2. **Add/test only the 32-bit support Wine's WoW64 needs.** Wine's new WoW64 design can run 32-bit Windows applications on a 64-bit Unix installation without 32-bit Unix libraries; use that to avoid a full 32-bit Linux/glibc userland if the OS supports it. It is not "no 32-bit execution": the kernel must still execute i386 user code in a 32-bit address space with working 32-bit exception/signal and TEB context. Verify wine's WoW64 on the OS; if the kernel cannot do this, a 32-bit user-mode personality has to be implemented or the gate fails. A 32-bit Linux userland may still be required if the pinned Wine build needs it; that is a measured outcome, not an assumption.
3. **Pin and build Wine** with its 32-bit PE modules and WoW64 support, 64-bit Unix-side libraries, `wineserver`, and a display driver (XWayland and/or Wine Wayland), plus the prefix, font, filesystem, and registry integration. Run the existing unmodified 32-bit Win32 console and GUI smoke programs first. Do not start with SteamSetup.
4. **Target launch gate:** in a disposable prefix, run the exact hash above, normally (no `/S`, no `/QUICK`, no `/D=`), and require the NSIS Welcome page content, not just process creation/clean exit. This is the smallest target-specific "start the original GUI" proof.
5. **Only after that** test `/S` in an isolated prefix and record all install side effects, including the 32-bit `steamservice.exe /Install` child result. Then test the Finish-page "Run Steam" path if desired. Treat installed Steam as a separate S3 target.

This plan avoids a kernel/Windows VM fallback and does not use host extraction or binary modification. It also avoids claiming that adding native `kernel32`/UCRT exports to the current 64-bit layer is a shortcut.

## 8. Shortcuts considered

**Legitimate and consistent with the route**

- Running the exact installer under Wine's new WoW64 mode, with Wine supplying the Win32, dialog, GDI, shell, OLE, and common-controls behavior, is the intended reuse of a general Windows userland rather than a Steam-specific compatibility layer.
- Stopping at the first Welcome page is a valid partial acceptance checkpoint; it is explicitly not an installation.
- `/QUICK` and `/LANGUAGE=` are NSIS-native switches, but they change which page appears and are not necessary for the primary first-window test.
- `7-Zip`/script extraction is a legitimate way to *analyze* the exact target, not evidence that the OS ran it.

**Rejected**

- Extracting the payload and copying files into place, or launching the extracted `Steam.exe`, as a substitute for running/installing the original.
- A Linux/Windows VM, Windows container, or other kernel/VM fallback used to satisfy G3/G5; that is a plan change, not an implementation shortcut.
- A 64-bit PE loader trick, a wrapper/stub that reimplements the first page, or a synthesized "Steam Setup" window that does not execute the original NSIS code.
- Patching, repacking, or otherwise modifying the executable (including removing the manifest/elevation or changing `/S` handling).
- Treating a fatal NSIS MessageBox, an empty outer dialog, a host-side file copy, or an installer log as the target GUI.
- Treating the installer's "Run Steam" action as proof that installed Steam works.

## Appendix: stub import table (166 bindings)

`KERNEL32.dll` (66): `SetCurrentDirectoryW`, `GetFileAttributesW`, `GetFullPathNameW`, `Sleep`, `GetTickCount`, `CreateFileW`, `GetFileSize`, `MoveFileW`, `SetFileAttributesW`, `GetModuleFileNameW`, `CopyFileW`, `ExitProcess`, `SetEnvironmentVariableW`, `GetWindowsDirectoryW`, `GetTempPathW`, `GetCommandLineW`, `GetVersion`, `SetErrorMode`, `WaitForSingleObject`, `GetCurrentProcess`, `CompareFileTime`, `GlobalUnlock`, `GlobalLock`, `CreateThread`, `GetLastError`, `CreateDirectoryW`, `CreateProcessW`, `RemoveDirectoryW`, `lstrcmpiA`, `GetTempFileNameW`, `WriteFile`, `lstrcpyA`, `lstrcpyW`, `MoveFileExW`, `lstrcatW`, `GetSystemDirectoryW`, `GetProcAddress`, `GetModuleHandleA`, `GlobalFree`, `GlobalAlloc`, `GetShortPathNameW`, `SearchPathW`, `lstrcmpiW`, `SetFileTime`, `CloseHandle`, `ExpandEnvironmentStringsW`, `lstrcmpW`, `GetDiskFreeSpaceW`, `lstrlenW`, `lstrcpynW`, `GetExitCodeProcess`, `FindFirstFileW`, `FindNextFileW`, `DeleteFileW`, `SetFilePointer`, `ReadFile`, `FindClose`, `MulDiv`, `MultiByteToWideChar`, `lstrlenA`, `WideCharToMultiByte`, `GetPrivateProfileStringW`, `WritePrivateProfileStringW`, `FreeLibrary`, `LoadLibraryExW`, `GetModuleHandleW`.

`USER32.dll` (65): `GetSystemMenu`, `SetClassLongW`, `IsWindowEnabled`, `EnableMenuItem`, `SetWindowPos`, `GetSysColor`, `GetWindowLongW`, `SetCursor`, `LoadCursorW`, `CheckDlgButton`, `GetMessagePos`, `LoadBitmapW`, `CallWindowProcW`, `IsWindowVisible`, `CloseClipboard`, `SetClipboardData`, `EmptyClipboard`, `OpenClipboard`, `wsprintfW`, `ScreenToClient`, `GetWindowRect`, `GetSystemMetrics`, `SetDlgItemTextW`, `GetDlgItemTextW`, `MessageBoxIndirectW`, `CharPrevW`, `CharNextA`, `wsprintfA`, `DispatchMessageW`, `PeekMessageW`, `GetDC`, `ReleaseDC`, `EnableWindow`, `InvalidateRect`, `SendMessageW`, `DefWindowProcW`, `BeginPaint`, `GetClientRect`, `FillRect`, `EndDialog`, `RegisterClassW`, `SystemParametersInfoW`, `CreateWindowExW`, `GetClassInfoW`, `DialogBoxParamW`, `CharNextW`, `ExitWindowsEx`, `DestroyWindow`, `LoadImageW`, `SetTimer`, `SetWindowTextW`, `PostQuitMessage`, `ShowWindow`, `GetDlgItem`, `IsWindow`, `SetWindowLongW`, `FindWindowExW`, `TrackPopupMenu`, `AppendMenuW`, `CreatePopupMenu`, `DrawTextW`, `EndPaint`, `CreateDialogParamW`, `SendMessageTimeoutW`, `SetForegroundWindow`.

`ADVAPI32.dll` (13): `RegDeleteKeyW`, `SetFileSecurityW`, `OpenProcessToken`, `LookupPrivilegeValueW`, `AdjustTokenPrivileges`, `RegOpenKeyExW`, `RegEnumValueW`, `RegDeleteValueW`, `RegCloseKey`, `RegCreateKeyExW`, `RegSetValueExW`, `RegQueryValueExW`, `RegEnumKeyW`.

`GDI32.dll` (8): `SelectObject`, `SetBkMode`, `CreateFontIndirectW`, `SetTextColor`, `DeleteObject`, `GetDeviceCaps`, `CreateBrushIndirect`, `SetBkColor`.

`SHELL32.dll` (6): `SHGetSpecialFolderLocation`, `SHGetPathFromIDListW`, `SHBrowseForFolderW`, `SHGetFileInfoW`, `ShellExecuteW`, `SHFileOperationW`.

`COMCTL32.dll` (4): `ImageList_AddMasked`, ordinal 17 (`InitCommonControls`), `ImageList_Destroy`, `ImageList_Create`.

`ole32.dll` (4): `OleUninitialize`, `OleInitialize`, `CoTaskMemFree`, `CoCreateInstance`.

## References and reproduction

- NSIS exehead startup and dialog path: [Main.c](https://raw.githubusercontent.com/NSIS-Dev/nsis/v301/Source/exehead/Main.c), [Ui.c](https://raw.githubusercontent.com/NSIS-Dev/nsis/v301/Source/exehead/Ui.c), [resource.h](https://raw.githubusercontent.com/NSIS-Dev/nsis/v301/Source/exehead/resource.h).
- nsDialogs custom page creation: [nsDialogs.c](https://raw.githubusercontent.com/nsis-dev/nsis/master/Contrib/nsDialogs/nsDialogs.c), [dialog.rc](https://raw.githubusercontent.com/nsis-dev/nsis/master/Contrib/nsDialogs/dialog.rc).
- Wine new WoW64 (32-bit Windows applications on a purely 64-bit Unix installation): [Wine 9.0 release notes](https://gitlab.winehq.org/wine/wine/-/releases/wine-9.0).
- Analysis artifacts (ignored build output, not committed): `build/steam-launch-analysis/`, including `7z-list-slt.txt`, `installer-readobj.txt`, `installer-resources.txt`, `payload-script/[NSIS].nsi`, parsed dialogs, plugin import dumps, and the script-enabled 7zz binary. To regenerate the script, use 7-Zip built with `NSIS_SCRIPT`; stock 7-Zip 25.01 does not emit `[NSIS].nsi`.
