# Target application: SteamSetup.exe

> Status: **blocked** as of 2026-12-24. This document records a specific user-requested target and its prerequisites. The installer has not been executed by the OS; this is not a support claim.
>
> **S2 staging update (2026-12-25):** a separate S2 data image, clean normal/silent
> prefixes and normal/`/S` launchers are staged from the exact installer, with
> the SHA-256 verified by reading the file back from the final image. No OS or
> host execution was performed. See
> [steam-setup-s2-staging.md](steam-setup-s2-staging.md) and
> [staging evidence](../evidence/steam-setup-s2/20261225-staging.md).

## Exact target

The requested file is `C:\Users\scree\Downloads\SteamSetup.exe` (not copied into this repository):

- Size: 2,380,800 bytes
- SHA-256: `7D3654531C32D941B8CAE81C4137FC542172BFA9635F169CB392F245A0A12BCB`
- FileVersion/ProductVersion: `2.10.91.91`
- ProductName: `Steam`
- PE image: COFF i386 (`IMAGE_FILE_MACHINE_I386`), 32-bit, `IMAGE_SUBSYSTEM_WINDOWS_GUI`
- Container: NSIS-3 Unicode installer using LZMA.

## What the installer contains

`7z l -slt C:\Users\scree\Downloads\SteamSetup.exe` reports the installer stub plus these payload entries (among others):

- `Steam.exe` — 4,379,496 bytes; COFF i386, Windows GUI.
- `bin\SteamService.exe` — 2,654,568 bytes; COFF i386, Windows console.
- `uninstall.exe`
- Public language text files under `public\steambootstrapper_*.txt`.
- `$PLUGINSDIR\System.dll`, `nsProcess.dll`, `StdUtils.dll`, `nsDialogs.dll`, `nsExec.dll` — 32-bit NSIS plugin DLLs (architecture checked for representative DLLs).
- Modern UI wizard bitmaps.

The installer stub itself imports 166 symbols across KERNEL32.DLL (66), USER32.DLL (65), ADVAPI32.DLL (13), GDI32.DLL (8), SHELL32.DLL (6), COMCTL32.DLL (4) and ole32.dll (4). Running it therefore needs 32-bit Windows process support and a substantial Win32 GUI/installer runtime, not only a file-copy routine. `/S` silent mode still executes the same 32-bit NSIS stub and its plugins.

## Current OS blockers

- The native x86-64 PE loader accepts only AMD64 images: `kernel/src/arch/x86_64/pe_format.c` enforces `PE64_MACHINE_AMD64` and rejects this i386 image.
- The native Win32 compatibility layer has no 32-bit user mode and does not provide the general Win32 GUI/installer stack (`user32`, `gdi32`, `comctl32`, `shell32`, `ole32`, NSIS plugin loading, installer script semantics).
- There is no Wine runtime. The native-only compatibility route chosen on 2026-12-24 requires the G3 Linux userland runtime plus a pinned Wine build before general Windows userland can be attempted.
- The embedded `Steam.exe` and `SteamService.exe` are themselves 32-bit. Even a completed installer would leave a Steam installation that needs the same 32-bit Windows runtime plus network, GUI and self-update behavior.

## Compatible implementation route

Under the current native-only route (no real Linux/Windows kernel compatibility VM), the maintainable path is:

1. **G3**: complete the Linux userland compatibility environment and pass the Wine feasibility gate.
2. **G5**: pin Wine and pass a 32-bit Windows/WoW64 sub-gate. That sub-gate must first run unmodified minimal 32-bit Windows console and GUI test programs and determine the exact host interfaces (including whether any 32-bit Linux personality is required). The 64-bit-only 32-bit scope decision does not cover this sub-gate; SteamSetup is the first explicitly registered 32-bit target.
3. **SteamSetup acceptance**: run the exact hash above under Wine with 32-bit WoW64, using an isolated per-user prefix and capability-scoped filesystem access. The installation stage must be checked for silent and/or normal UI behavior, created files, registry side effects, uninstaller behavior and clean exit. The installed payload remains 32-bit; only then can a Steam launch/self-update follow-up be attempted.
4. Add an explicit support-matrix entry only after the gate passes. Do not list SteamSetup as installable before then.

This follows the roadmap decisions in [roadmap.md](../roadmap.md) and the Windows stack constraints in [windows-compatibility-stack.md](../windows-compatibility-stack.md).

## Acceptance staging

- **S0 — runtime**: G3 Linux runtime and Wine feasibility gate pass on x86-64 QEMU.
- **S1 — 32-bit Windows**: an unmodified 32-bit Windows console program and a minimal GUI program run under Wine without a Linux/Windows kernel VM; crash/fault and capability boundaries are recorded.
- **S2 — installer (primary target)**: the exact `SteamSetup.exe` hash above installs under Wine; record installer mode, files, registry, uninstaller and clean exit. Installer-invoked Steam startup may be recorded but does not by itself establish Steam runtime support.
- **S3 — Steam launch (follow-up)**: installed `Steam.exe` starts and reaches a defined state with network and GUI requirements documented. This is a separate claim and remains blocked until verified.
- **S4 — matrix**: only after S2 (and separately S3 if claimed) add a matrix entry with the exact file hash, Wine version, host/runtime version, architecture, prefix, evidence and limitations.

S2 is the minimum answer to “install this file”. S3 is required before claiming Steam itself works.

## Progress toward S0 (2026-12-24)

The G3 runtime has advanced, but S0 itself is still not met:

- A pinned static `glibc 2.39-0ubuntu8.14` probe reaches `main` under the OS x86-64 Linux ABI in QEMU and prints `glibc x86-64 static Linux runtime probe: main PASS`.
- This needed two kernel fixes: static ELF images with `PT_TLS` are accepted without requiring a dynamic interpreter, and `mprotect` now works on loader-created ELF/interpreter mappings (keeping the existing checks for tracked `mmap` ranges).
- The `linux-glibc-static` G3 gate passed twice on clean commit `bfa2d9ff`, with both the glibc marker and the existing Wayland acceptance. See [the gate summary](../evidence/linux-glibc-static/20261224-222034.md).
- Dynamic glibc is verified: on x86-64 QEMU a pinned glibc 2.39 PIE with `PT_INTERP=/lib64/ld-linux-x86-64.so.2` loads `libc.so.6` and `libm.so.6`, reaches `main`, and enumerates loaded objects; the `linux-glibc-dynamic` G3 gate passed twice at commit `8e521ba2` ([evidence](../evidence/linux-glibc-dynamic/20261224-225953.md)).
- The first process-creation slice is verified: a dynamic glibc probe forks a separate address space, waits for `_exit(42)`, execves a static Linux fixture with argv/envp and checks child `getppid`; the `linux-glibc-fork` G3 gate passed twice at commit `92ab9610` ([evidence](../evidence/linux-glibc-fork/20261224-233815.md), [details](glibc-fork-exec.md)).
- glibc `posix_spawn` (clone3) and `vfork` (SYS_vfork) are verified next: each execs the static Linux fixture and waits; the `linux-glibc-spawn` G3 gate passed twice at commit `6ae19cf3` ([evidence](../evidence/linux-glibc-spawn/20261225-004241.md), [details](glibc-clone3-vfork.md)).
- x86-64 user signal frames are verified: `rt_sigaction`/signalfd, siginfo/ucontext/mask, altstack, `rt_sigreturn`, fatal defaults, SIGCHLD, cross-process signals and `tgkill` cross-thread delivery pass; the `linux-glibc-signal` G3 gate passed twice at commit `6ae19cf3` ([evidence](../evidence/linux-glibc-signal/20261225-004241.md), [details](../linux-signals.md)). The Wayland signalfd smoke was corrected to keep SIGUSR1 blocked while verifying signalfd instead of expecting delivery to be suppressed after SIG_UNBLOCK.
- A Wine 11.0 console-only package was built in the isolated WSL2 Ubuntu 24.04 builder and its x86_64/i386 console probes pass there under new WoW64. This is host build validation only; no Wine process has run under the OS Linux ABI ([evidence](../evidence/wine-console-build/20261224-233200.md)).
- The glibc runtime closure is verified: `libdl.so.2`, `libpthread.so.0`, `librt.so.1`, `libresolv.so.2` and `libgcc_s.so.1` (pinned from `libgcc-s1 14.2.0-4ubuntu2~24.04.1`) are staged as boot modules; `dlopen`/`dlsym` and pthread/TLS pass under QEMU. The `linux-glibc-runtime` G3 gate passed twice at commit `07fd6c0f` ([evidence](../evidence/linux-glibc-runtime/20261225-030542.md)).
- The first W3 OS-side Wine console attempt booted Wine from a staged `/data` ext4 disk and ran `wineboot`/the x86_64 probe, but Wine failed before the console PE launched: its preloader/shared-user-data address-space mappings collide with the current low Linux stack, `MAP_FIXED_NOREPLACE` is unimplemented, and large PROT_NONE/MAP_NORESERVE reservations are not lazy. W3 is still blocked; the `/tmp` POSIX-mode issue is the next expected blocker. Details: [w3-wine-console.md](w3-wine-console.md).
- Still missing: remaining signal semantics (`SA_RESTART`/EINTR, asynchronous delivery to user-spinning threads, compat32 signal frames, stop/continue), LDT/`modify_ldt`, waitid and full process-group semantics, remaining procfs surface (`/proc/self/fd`, pagemap, net, thread `comm`, scoped `/proc` access), futex/robust lists, epoll/eventfd/timerfd, sockets, a complete read-only glibc runtime filesystem, XWayland/font runtime, OS execution of Wine/`wineserver`, and the complete 32-bit Windows/WoW64 path. None of these runtime/build probes runs SteamSetup code and the target remains blocked.

## What does not count

- Extracting the NSIS payload on the host with 7-Zip and copying files into the OS is analysis/staging only, not proof that the installer runs.
- A 64-bit Win32 loader that rejects the i386 stub does not satisfy this target.
- A Linux or Windows VM fallback is explicitly outside the approved route; if it is reconsidered, that is a plan change, not an implementation detail.
- A future success with a different SteamSetup hash must be re-recorded separately.

## First actionable work

The shortest honest path is to complete G3 and add the G5 32-bit Windows/WoW64 sub-gate. Until then, no native `kernel32`/UCRT export additions or 64-bit PE changes will make this i386 installer run. The project has now made this target the priority ahead of remaining G0/G1 desktop work; the G3 host-interface milestones (process creation and user signal frames first) are the active critical path.
