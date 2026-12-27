# W6 i386 Wayland driver DllMain loader-lock stall (2026-12-26, offline)

Status: test-only offline analysis. No QEMU was started by this analysis.

## What the prestart control shows

In `build/qemu-x86-wayland-only-w6-prestart-x64-parent-whpx.log`:

- The x64 GUI prestart probe exits 0 and the x64 explorer's
  `winewayland.drv` DllMain completes.
- The i386 probe later loads
  `c:\windows\syswow64\winewayland.drv` at 0x7b8b0000 (L9743-L9796).
- `MODULE_InitDLL (winewayland.drv, PROCESS_ATTACH) - CALL` starts at L9798.
  The Unix initialization logs its last capability message at L9896.
- Two i386 threads, 0084 and 0088, then report:

  ```text
  RtlpWaitForCriticalSection section 7BFD31D8 "dlls/ntdll/loader.c: loader_section"
  wait timed out in thread 0084, blocked by 0024
  wait timed out in thread 0088, blocked by 0024
  ```

  The main i386 probe thread 0024 holds the loader section. The
  `winewayland.drv` process_attach never prints RETURN.

## Driver-side code path

In `dlls/winewayland.drv/dllmain.c` DllMain, under the loader section:

1. `__wine_init_unix_call()`.
2. `WAYLANDDRV_UNIX_CALL(init)` -> `wayland_process_init()`.
3. `CreateThread(wayland_read_events_thread)` (unconditional).
4. `WAYLANDDRV_UNIX_CALL(init_clipboard)`.
5. `CreateThread(clipboard_thread)` when init_clipboard returns success.

The test-only driver patch in
`build/w4-clipboard-noexplorer/waylanddrv_main-testonly.c` makes
`waylanddrv_unix_init_clipboard()` return `STATUS_UNSUCCESSFUL` only when
`process_name` equals `explorer.exe`. `process_name` is the lower-cased basename
of `ProcessParameters->ImagePathName`. The W6 i386 probe is
`wine-gui-i386.exe`, so it does not match and both driver threads are created.
The two new thread IDs 0084/0088 correspond to those two DllMain thread
creations.

The log's final `wayland_process_init` message is emitted at the end of
`wayland_process_init()` (after the registry roundtrips and optional-global
checks). That argues against a block inside the Unix init call itself: the
observable stall is after Unix init, at or around DllMain thread creation.
The x64 explorer path (clipboard skipped) reached its message loop, so creating
the unconditional read-events thread alone is not a problem on x64. The
remaining difference on the i386 side is either the clipboard thread or
32-bit/WOW64 thread creation under the loader lock.

## Minimal test

Use the test-only patch:

`build/x86-wine-w6-i386-clipskip-test/waylanddrv-main-clipskip-i386-probe.patch`

It extends the clipboard skip to `wine-gui-i386.exe`. Rebuild only
`winewayland.so`, replace the Unix driver in a fresh test image, and rerun the
x64-prestart / i386-probe control. Adding `+sync` (and `+thread` if available)
to WINEDEBUG is useful but the loader waits are already visible.

- If the i386 driver process_attach now completes and the probe maps its
  window, the per-process clipboard thread is the trigger. The minimal
  test-only fix is to extend the skip to the probe (or all processes in the
  diagnostic driver). A real fix should defer per-process Wayland thread
  creation until after the loader lock is released.
- If the same loader_section stall remains with only the read-events thread,
  the issue is 32-bit/WOW64 thread creation from DllMain (or a loader interaction
  in the read-events thread). The next isolation test should skip both driver
  threads by changing the PE `dllmain.c`; if it still stalls, instrument or
  move the Unix initialization out of DllMain. That requires rebuilding the PE
  `winewayland.drv` (both i386 and x86_64 if applicable), not only
  `winewayland.so`.

A zero-driver-rebuild quick check is to run a copy of the 3072-byte i386 probe
under the filename `explorer.exe`, which satisfies the existing skip condition.
That is less clean because Wine may have process-name-specific behavior; the
driver patch above is the preferred test.

No QEMU was started by this analysis. No W6/WoW64 or baseline claim is made.
