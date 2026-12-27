# W6 persistent-probe run: i386-probe explorer creation stall (2026-12-26, offline)

Status: test-only offline analysis. No QEMU was started by this analysis.

## What the latest stalled run actually shows

`build/qemu-x86-wayland-only-w6-persistent-probe-whpx.log` ends at L4079,
after:

```text
L4048: 00c0:trace:process:NtCreateUserProcess L"\\??\\C:\\windows\\system32\\explorer.exe"
       image L"C:\\windows\\system32\\explorer.exe" cmdline L"\"...explorer.exe\" /desktop" parent (nil) machine 0
L4049: 00c0:trace:file:get_nt_and_unix_names ... C:\\windows\\system32\\ ...
L4050: 00c0:trace:file:get_nt_and_unix_names ... explorer.exe ... unix ".../dosdevices/c:/windows/system32/explorer.exe"
L4051: linux mmap low: address=10000 bytes=100000 hint=10000 flags=4032
...
L4079: linux mmap low: address=10000 bytes=100000 hint=10000 flags=32
```

Thread `00c0` is the 32-bit i386 probe (it is loading syswow64 modules before
this). It is starting a **new x64 explorer**. That is the operation that has
not returned. The low-mmap pair is normal for every process creation: the same
`4032`/`32` pair appears at L424/L450, L456/L481, L614/L639, L818/L843,
L1452/L1477, L1942/L1967, L1993/L2018, L2342/L2367 and L2975/L3003 in this
same log, corresponding to successful earlier process creations.

The absence of a `get_desktop_window started explorer` line is not evidence
that no explorer was started:

- `winstation.c` emits `starting explorer for desktop ...` on the `winstation`
  channel before `NtCreateUserProcess` (that channel was not enabled in this
  run; only `+win` was).
- `winstation.c` emits `started explorer` on the `win` channel only after
  `NtCreateUserProcess` returns, and it has not returned here.

Thus this is the i386 probe waiting for a newly created x64 explorer, not the
i386 probe's own `winewayland.drv` load. The persistent x64 **probe** kept only
the probe process alive; it did not keep an x64 **explorer** (desktop process)
alive, so the i386 probe still had to start one.

## Minimal fix/test

Keep a real x64 explorer alive and wait for its desktop thread before the
i386 probe. A test-only launcher was built for this:

- source:
  `build/x86-wine-w6-gui-explorer-ready/linux_wine_w6_gui_launcher_explorer_ready.c`
- ELF:
  `build/x86-wine-w6-gui-explorer-ready/wine-w6-gui-launcher-explorer-ready.elf`
  - SHA-256 `55116d6990a55c1db96275a571b4f330f1c83fddfc4ee02916dcb153ec8ea3f5`
  - Limine SHA-512
    `910f3136bffa7ff84f92b30cb89bdc474081487f8264b423fe78e6b608d2dcdbd639140973d28ebf3aec1df29dfe99b7863a1632af2bff5a2d16a90ccadd6f5a`
- ESP:
  `build/wayland-only-w6-explorer-ready-esp/`
  (only `linux-smoke.elf` and its Limine digest changed from the persistent-probe ESP)

It:

1. runs `wineboot --init`;
2. starts `bin/wine explorer.exe /desktop` in the background with
   `+explorer,+winstation,err+all`, redirecting stdout/stderr to
   `/data/users/w3/w6-x64-explorer-ready.log`;
3. polls that log for `desktop message loop starting` (up to 90 s);
4. fails with `FAILED stage=explorer-ready` if the explorer exits or the
   message loop never reaches the starting marker;
5. verifies the explorer is alive just before starting the i386 probe;
6. runs the i386 probe with `+winstation,+server`-relevant channels:
   `+process,+module,+loaddll,+wayland,+explorer,+win,+winstation,+file,+driver,+sync,err+all`.

This should prevent the i386 probe's `NtCreateUserProcess explorer.exe` path.
Use a fresh copy of the all-clip W6 image (the one used for the
persistent-probe run); no QEMU was started by staging.

If the i386 probe still starts an explorer, `+winstation` will now show
`starting explorer for desktop ...`, distinguishing a failed persistent
explorer from a successful reuse. To debug the `NtCreateUserProcess` wait
itself, the next channels would be `+winstation,+server,+sync,+thread` (and
possibly a kernel trace around process creation/mmap); the `linux mmap low`
pair alone is not diagnostic.

## Why this is not the previous i386 DllMain issue

The previous run reached i386 `winewayland.drv` DllMain and stalled in its
loader lock. This run stops earlier, at the i386 probe's attempt to create a
new x64 explorer; the i386 driver has not been loaded yet. Keeping an x64
explorer alive removes this process-creation path and lets the all-clip driver
test reach the i386 DllMain again.

No QEMU was started by this analysis; no baseline/W6 claim is made.
