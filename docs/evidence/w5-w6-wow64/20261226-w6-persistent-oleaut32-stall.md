# W6 persistent-compositor run: oleaut32 loader/open stall (2026-12-26, offline)

Status: test-only offline analysis. No QEMU was started for this analysis and
no W6/WoW64 or baseline claim is made.

## Observation

The W6 persistent-compositor run reaches further than the earlier run: the x64
explorer is alive, the Wayland driver is up, and the `007c` i386 probe waits for
it. The last explorer trace is at serial line 4398:

`build/qemu-x86-wayland-only-w6-persistent-whpx.log`:

```text
L4397: ... mprotect ... actxprxy.dll ... .reloc
L4398: 0098:trace:module:load_dll looking for L"oleaut32.dll" in L"C:\windows\system32;..."
```

There is no subsequent `get_load_order`, `find_builtin_dll`,
`map_image_into_view`, or error. The run was stopped after more than 5 minutes
with CPU active and no loader-section timeout. The x64 explorer process is
`0094/0098`; the i386 probe is `007c`.

## What the file/prefix state shows

The W6 4 GiB image was read only. Its prefix contains
`users/w3/wineprefixes/w6gui/drive_c/windows/system32/oleaut32.dll`:

- inode 4480, mode 0666, size 929,792 bytes, one regular extent:
  logical 0, length 908 blocks, physical 694603, unwritten=0.
- content SHA-256 `b3c06f2d218c3aa9258210c1682936a71ea8e17c61d6c2aa88b071e8213fe23e`,
  identical to the W4 clipboard image's prefix file and to the wayland-gui
  package's x86_64 `oleaut32.dll`.
- The prefix directory is a normal indexed ext4 directory; no duplicate or
  unusual `oleaut*` entries were found.
- `e2fsck -fn` reported no structural filesystem errors (it does skip journal
  recovery in read-only mode).
- A host lwext4 read-only mount opened
  `/users/w3/wineprefixes/w6gui/drive_c/windows/system32/oleaut32.dll` and read
  all 929,792 bytes successfully. This rules out a simple missing/corrupt file
  or host-lwext4 directory lookup failure, though it does not exercise the
  guest kernel VFS or wineserver.

The W4 clipboard/noexplorer pass (`build/qemu-x86-wayland-only-w4-clipboard-noexplorer-whpx.log`,
L4312-4316) loaded the same-named file from `C:\windows\system32` immediately;
the explorer module sequence up to oleaut32 is otherwise nearly identical.
That W4 run was an x64 probe starting the x64 explorer; the W6 run starts the
x64 explorer from the i386 probe.

## Where the loader is stopped

In `dlls/ntdll/loader.c`, the trace at line 3333 is at the top of `load_dll()`.
After it, the search/find path is:

```text
load_dll
  -> find_dll_file / search_dll_file
     -> open_dll_file                    (loader.c:2681)
        -> NtOpenFile(...)                (loader.c:2695)
           -> NtCreateFile
              -> open_unix_file           (dlls/ntdll/unix/file.c:4557)
                 -> SERVER_START_REQ(create_file)
                    -> wine_server_call(...)
```

Only after this does `load_native_dll()` log `get_load_order` and the mapping
code log `map_image_into_view`. The current trace stops before all of those, so
the blocker is in the DLL search/open path (or in the activation-context /
API-set lookup that precedes it), not in PE relocation or `DllMain`.

The preceding explorer lines show `load_graphics_driver` succeeded, the shell32
OLE window (`OleMainThreadWndClass`) was created, actxprxy loaded, and then
oleaut32 was requested. This is consistent with the loader holding the process
loader section while calling `NtOpenFile`. It is therefore consistent with the
previously suspected `open_dll_file -> open_unix_file -> wineserver create_file`
path, but the current log alone does not prove that the wait is inside
`create_file`; activation-context lookup or a post-open section operation would
also appear as a stop before `get_load_order`.

The timeout-30m ntdll in this image is a boot-event timeout change, not a
loader-section change; the absence of a loader-section timeout at this point is
therefore not the result of a long loader timeout. There is no other thread in
the explorer loading DLLs in this trace.

## Confounders to control

1. **The W6 image was mutated and may have been reused.** The staged W6 image
   SHA-256 is `698b863ebdf3c1ce7c94a2331b5873ac211ce6a5ce7db71e24171991c00027f2`;
   the current file SHA-256 is
   `717235bf840dc85e925774428e593e801c79d661b0573d5eb962f9bb96b35346`.
   The earlier pointer-smoke-failure run and this persistent run both point at
   the only 4 GiB W6 image found in `build`. The W6 README calls for a fresh
   image copy per attempt. If the persistent attempt did not start from a fresh
   copy, the image/prefix runtime state is an uncontrolled difference from the
   W4 pass.
2. **Different parent architecture.** W4's x64 probe launched the x64 explorer;
   W6's i386 probe launches the same x64 explorer. The stalled file load is
   reached in the explorer while the i386 probe is waiting for the desktop.
   This could be an i386-parent/server interaction rather than a file-content
   issue.
3. **Only the last user-visible trace is known.** The i386 probe and other
   explorer threads are blocked or idle, and the wineserver/client exchange is
   not visible in the current channel set.

## Minimal trace test

Keep the same W6 image/launcher and add the following to the probe's WINEDEBUG
(the current launcher at
`build/x86-wine-w6-gui-fullprefix-noinf/linux_wine_w6_gui_launcher_fullprefix_noinf.c:338`
sets `+process,+module,+loaddll,+wayland,+explorer,+win,err+all`):

```text
+process,+module,+loaddll,+file,+server,+sync,+timestamp,err+all
```

Optionally drop `+wayland,+explorer,+win` to reduce log volume; keep
`+module,+loaddll` and add `+file,+server,+sync`. Ensure the wineserver's stderr
is captured (the server-side `server` channel/debug output may not appear in
the client's serial otherwise).

What to look for:

- `+file`: the client-side `NtCreateFile` trace for `oleaut32.dll` and whether
  it returns; if it returns, the next file/section operation.
- `+server`: the last client/server request. If the last request is
  `create_file` for oleaut32 and has no reply, the server is blocked in file
  open. If the last request is an earlier request from another client, the
  loader is not the direct blocker.
- `+sync`: any `RtlpWaitForCriticalSection`/loader-section wait, and whether
  another thread (e.g. the i386 probe) owns a lock.
- `+timestamp`: elapsed time at the last request, to distinguish a slow open
  from a deadlock.

## Minimal isolation tests and candidate fixes

In order of cost:

1. **Fresh-image control.** Recreate/copy a fresh staged W6 image, e2fsck it,
   and rerun the persistent compositor with no loader changes. If the stall
   disappears, the mutated/reused image state was the cause; if it persists,
   continue with the trace.
2. **x64-parent control on the same W6 prefix/image.** Run the W6 image with the
   x64 GUI probe (or otherwise start the x64 explorer from an x64 process)
   before the i386 probe. If the x64-started explorer loads oleaut32 normally
   and the i386 probe then works, the issue is the i386-parent startup/server
   interaction. A test-only workaround for W6 would then be to prestart the
   x64 explorer/desktop before launching the i386 probe; the real fix would be
   in the WoW64/server desktop-startup path.
3. **Guest-native open test.** On the same image, run a minimal native Linux
   process that `open()`s and reads the exact prefix path. If the guest-native
   open also hangs, the issue is in the OS VFS/ext4 path; if it completes, the
   wineserver/loader path is implicated.
4. If the trace shows the prefix `oleaut32.dll` open itself hanging, test the
   existing fallback: temporarily omit/rename the prefix copy in a fresh test
   image so the loader falls back to the builtin
   `Z:\data\system\wine\11.0\lib\wine\x86_64-windows\oleaut32.dll` (which W3
   earlier loaded successfully). This is test-only and should not be used as a
   baseline or W6 claim.

Do not change the prefix or Wine package before the `+file/+server/+sync` trace
identifies whether the wait is in file open, activation-context lookup, or a
server/client deadlock.

## Reproduction tools left in place

- `build/inspect-prefix-oleaut32.py` — GPT/ext4 metadata/content inspection.
- `build/lwext4-open-prefix-test.c` / `.exe` — host lwext4 read-only open/read
  probe used for the checks above.

No QEMU was started by this analysis. The W6/W4 images and all baseline
artifacts were only read.
