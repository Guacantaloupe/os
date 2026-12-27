# W6 i386 GUI user-driver diagnosis (2026-12-26, offline)

Status: test-only offline analysis. No QEMU was started for this analysis and
no W6/WoW64 or baseline claim is made.

## Short answer

The current trace does **not** show a WOW64 user-driver load failing, a
registry-view failure, or missing i386 driver files. The i386 GUI probe
(`007c`) never reaches its user-driver load because the x64 explorer process it
started is terminated when the **Wayland framebuffer-demo self-test's x86_64
pointer smoke fails and exits the compositor session**. The i386 process then
creates its first non-message windows and falls into `nodrv_CreateWindow`.
The default message `"The explorer process failed to start."` is misleading:
the explorer had in fact started and loaded its x86_64 driver, then died with
the compositor session.

W5's i386 console pass is not a control for this path: that console serial has
no `winewayland.drv`, no `explorer.exe`, no `user32.dll` and no `win32u.dll`
activity. It proves the i386/WoW64 console stack, not GUI user-driver loading.

## Exact sequence in the W6 serial

Source: `build/qemu-x86-wayland-only-w6-clipboard-noexplorer-whpx.log`.

1. The W6 launcher reports full-prefix noinf setup, wineboot exits 0, then
   starts the i386 probe (lines 393-395, 2039-2044).
2. The i386 probe `007c` starts the x64 explorer process as part of
   `get_desktop_window()`:

   - line 2828: `NtCreateUserProcess ... explorer.exe`
   - line 2894-2895: explorer pid `0098`, tid `009c`;
     `get_desktop_window started explorer`

   After this, the i386 process has no further `007c` trace until line 3681;
   it is blocked waiting for the desktop/explorer startup.
3. Explorer `009c` loads the **x86_64**
   `C:\windows\system32\winewayland.drv` at lines 3532-3572 and calls
   `load_graphics_driver ... driver L"winewayland.drv"` at line 3654. It
   creates the desktop window `#32769` at line 3665.
4. The compositor's x86_64 test client reports `Wayland pointer smoke ready`
   at line 3443, waits in `wait_for_pointer_smoke()` for a fixed 5,000 ms, and
   fails at line 3672:

   ```text
   Wayland pointer event delivery failed: enter=0 at 0,0 left-press=0
   Wayland client: cleanup result=1
   wayland: framebuffer smoke exited and released its session
   ```

   Lines 3672-3674. The compositor exits, closing the Wayland session.
5. Explorer's Wayland event thread `00a0` then logs at line 3680:

   ```text
   Failed to read events from the compositor, terminating process
   ```

   There are no further explorer `0098`/`009c` lines after this; the explorer
   has been terminated.
6. Only now does probe `007c` resume, load `uxtheme.dll`, create its
   `STATIC` and IME windows, and hit `nodrv_CreateWindow` at lines 3828-3829:

   ```text
   007c:err:winediag:nodrv_CreateWindow Application tried to create a window,
   but no driver could be loaded.
   007c:err:winediag:nodrv_CreateWindow L"The explorer process failed to start."
   ```

   There is **no** `007c` attempt to load `winewayland.drv` anywhere in the
   serial (the only `007c` driver-related line is the `nodrv` error itself).
   The probe exits 2 at line 3861.

## Why this is not (yet) evidence of WOW64 driver-loading failure

In `dlls/win32u/driver.c`:

- `load_desktop_driver()` first waits on the desktop window, reads the
  display-device GUID atom from that window's
  `__wine_display_device_guid` property, opens the corresponding
  `...\Control\Video\{guid}\0000` key, and only then looks up
  `GraphicsDriver` and calls `KeUserModeCallback(NtUserLoadDriver, ...)`.
- `"The explorer process failed to start."` is initialized as the default
  `driver_load_error` (line 952). It is emitted whenever
  `load_desktop_driver()` fails to obtain a usable desktop/registry driver
  entry; it does not prove a registry-view or architecture failure.
- The i386 probe's `load_display_driver()` is reached at CreateWindow time,
  which in this trace is line 3805, **after** the explorer has been killed at
  line 3680. With the desktop window/explorer gone there is no guaranteed
  GUID property or live desktop state from which to load the driver.

The package and full W6 prefix do have both driver architectures:

- `i386-windows/winewayland.drv` 32,768 bytes (prefix `syswow64`)
- `x86_64-windows/winewayland.drv` 36,864 bytes (prefix `system32`)
- `x86_64-unix/winewayland.so` (test-only 6A8AB0FB...)

The absence of `i386-unix/` is the normal new-WoW64 layout here, not by itself
evidence of missing i386 plumbing. The i386 probe loads i386 user32/gdi32/
win32u/uxtheme/imm32 and its own x64 win32u, but no i386 driver is attempted
because the desktop is gone.

Registry view/path is therefore **untested** in this run, not validated as
good. If the i386 driver still fails after the compositor/explorer stays alive,
the next check is the i386 process's `GraphicsDriver` lookup
(`Control\Video` is not under a `Software\Wow6432Node` tree, but this must be
verified in the live trace rather than assumed).

## Confounder: the compositor pointer self-test

In `kernel/user/wayland_framebuffer_demo.c`:

- The x86_64 block at line 32127 unconditionally runs the cursor/pointer
  self-test; `wait_for_pointer_smoke()` waits 5,000 ms (`line 29205`).
- The x86_64 seat path advertises pointer, keyboard and touch unconditionally
  (line 12991), while pointer events can only be delivered by an OS input
  source. The test harness deliberately has no QMP/input device, so no
  pointer events arrive; the test times out.
- The W4 clipboard/noexplorer run passed because the W4 probe finished at
  line 5377 **before** the compositor's self-test client reached pointer smoke
  (its `seat capabilities` line is after the probe result, line 5415). It did
  not prove the compositor remains alive indefinitely.
- Other W4/W5 runs that lived long enough show the same pointer-smoke exit;
  W5 console still passes because console doesn't need the compositor or
  explorer. The W6 full-prefix i386 startup is slow enough to hit this timer.

## Minimal next test

Keep the W6 image, full prefix, launcher and i386 probe unchanged, but avoid
the compositor self-test timeout while it runs. The smallest decisive harness
change is one of:

- boot the existing `os-wayland-compositor.elf` in its `--server` session mode
  (same binary SHA 300D7D1C...) instead of the self-testing
  `os-wayland-demo` mode, so the pointer self-test client does not run; or
- use a test-only compositor build that omits/guards the x86_64 pointer smoke
  block (or otherwise does not exit on that self-test failure).

Also add `+driver,+reg` to the probe's WINEDEBUG (the current W6 launcher uses
`+process,+module,+loaddll,+wayland,+explorer,+win,err+all`; win32u's driver
channel is `driver`, not `win`).

Expected discriminator:

- If `007c` now attempts to load `winewayland.drv` (likely from
  `syswow64`), reaches `load_desktop_driver`, and maps the window, the original
  failure was downstream of the compositor self-test exit, not missing
  WOW64/i386 driver plumbing.
- If `007c` still emits `nodrv` without a driver load while explorer stays
  alive, the `+driver,+reg` trace will show whether the GUID property, the
  `GraphicsDriver` registry lookup, or `NtUserLoadDriver`/the i386 driver
  callback failed; only then does a registry-view/path or i386-driver plumbing
  fix become the next target.

A lower-confidence timing-only variant is to skip the extra `wineboot --init`
stage on this already populated full prefix, so the probe reaches its window
load before the 5 s compositor timer. It is not recommended as the primary
test because it works around a harness timer rather than isolating the
driver path.

No QEMU was started by this analysis. Baseline W6/W4/W5 artifacts were only
read.
