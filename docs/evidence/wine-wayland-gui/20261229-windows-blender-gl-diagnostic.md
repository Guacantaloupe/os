# Windows Blender GL retry and Wine diagnostic (2026-12-29 local / 2026-12-30 UTC)

Status: **no `WINE_GL_PROBE` marker and no GL version**. The normal GTK retry
timed out at 900 s. The v1 WINEDEBUG diagnostic showed Wine loader progress
(51 modules, last `imm32.dll`) followed by a user-mode spin at
`0x40023be0`/`0x40023bef`, matching `wineserver`'s
`cancel_terminating_thread_asyncs` loop. Host GL is no longer the suspected
blocker.

## Runs

| Run | Directory | Result |
| --- | --- | --- |
| `--display egl-headless` | `build/windows-blender-gl-qemu-20261230T010833Z/` | QEMU exited before boot: `egl: no drm render node available` / `render node init failed`; no serial. |
| `--display none` | `build/windows-blender-gl-qemu-20261230T010858Z/` | QEMU exited before boot: `virtio-gpu-gl-pci: opengl is not available`; no serial. |
| normal ESP + GTK + `GALLIUM_DRIVER=d3d12` | `build/windows-blender-gl-qemu-20261230T010909Z/` | Booted; guest `virtio-gpu: 3D virgl submit ready = 1`; Wine probe started; no marker at 900 s (`TIMEOUT`). Late maps contain the alternate `/root/virgl-ubo/.../libvirglrenderer.so.1.8.8`. |
| v1 diagnostic ESP + GTK | `build/windows-blender-gl-qemu-20261230T012420Z/` | 51 `loaddll:build_module` lines, last `imm32.dll`; serial quiet after 20:35:02; QMP found a user-mode spin matching wineserver; stopped at 20:45 after 10 min no output; reported `TIMEOUT`. |

The normal run's `qemu.stderr.log` and the diag run's `qemu.stderr.log` both
contain the host GtkGLArea warnings:

```text
qemu: GtkGLArea console lacks DMABUF support.
Gdk-WARNING: eglMakeCurrent failed
```

These are **not** treated as guest virgl failure evidence: the known-passing
Linux Blender GL 4.3 run has the same warnings and still reports
`BLENDER_GPU_VERSION 4.3`. Guest virgl readiness (`3D virgl submit ready = 1`)
and the alternate host library maps are the relevant checks. In this WSL host
there is no DRM render node for `egl-headless`; `-display none` cannot provide
OpenGL for `virtio-gpu-gl-pci`.

## Normal retry serial

The normal `build/windows-blender-gl-esp-lba48` serial reached:

```text
storage: dedicated OS data partition mounted writable at /data
linux-wine-gl: prefix system.reg exists; skipping wineboot --init
linux-wine-gl: running x86_64 WGL/OpenGL probe
```

and had no `WINE_GL_PROBE PASS`/`FAILED`, `GL43` or `CONTEXT=...` line at the
900 s timeout. `WINEDEBUG=-all` was set, so it has no loader detail.

## Diagnostic loader progress

The v1 diagnostic ESP used `WINEDEBUG=+loaddll,err+all`, the prewarmed
`wblender` prefix, and `SAMPLE_SECONDS=30`. The serial log records 51
`loaddll:build_module` lines after the probe started, including:

- `wineboot.exe`
- `winemenubuilder.exe`
- `winedevice.exe` and `ntoskrnl.exe`
- `imm32.dll` (the last `Loaded L"` line)

The last serial write was at **20:35:02 local**. The QEMU process stayed around
120% CPU. There was no new serial or DLL for more than 10 minutes. The 900 s
supervisor was paused at 20:37 to follow the lead's extension instruction; the
QEMU was stopped manually at 20:45:16 after the 10-minute no-output rule, and
the resumed supervisor wrote `result: TIMEOUT`. Full serial:
`build/windows-blender-gl-qemu-20261230T012420Z/serial.log` (127,301 bytes at
the stop).

## QMP CPU evidence

`qmp-spin-samples.log` (eight `info registers -a` samples from 20:43:37 to
20:43:52) shows one vCPU in user mode at:

```text
CPU#5
RIP=0000000040023bef ... CPL=3 HLT=0
```

with the other CPUs mostly idle (`HLT=1`). Earlier samples caught the same
addresses on CPU7 and CPU5. The RIP alternated `0x40023be0` and `0x40023bef`.

`build/wine-wow64/rootfs/system/wine/11.0/bin/wineserver` disassembles at file
offset `0x23be0` inside `cancel_terminating_thread_asyncs`:

```text
23be0: cmpq  %rbx, -0x18(%rax)
23be4: jne   0x23bef
23be6: movzwl 0x70(%rax), %ecx
23bea: testb $0x30, %cl
23bed: je    0x23bf9
23bef: movq  (%rax), %rax
23bf2: cmpq  %r14, %rax
23bf5: jne   0x23be0
```

The observed `0x40023be0`/`0x40023bef` loop matches this exact instruction
sequence with the ELF at base 0x400000. This is strong evidence of a
**wineserver spin walking an async/thread list**; the GL probe process is never
reached. It is not yet confirmed by a guest thread-name sample, and the active
CPU's full registers (RAX/RBX/R14 list pointers) were not captured during the
spin. The v1 launcher's syscall-500 sampling produced no markers; the v2
launcher (counter + `usleep`) is built and staged for that follow-up.

The final host maps (`virgl-host-maps-final.txt`) contain the alternate
`/root/virgl-ubo/lib/x86_64-linux-gnu/libvirglrenderer.so.1.8.8` mapping.

## Artifacts after the runs

- v2 diagnostic launcher: `build/x86-wine-gl-diag-launcher-v2/wine-gl-launcher-diag.elf`,
  SHA-256 `5a6297bc65bf5e9ebd32ec3b98a669610b3f0053b4911136edf5fd3582303305`.
  It adds configurable `WINEDLLOVERRIDES`.
- Canonical `build/windows-blender-gl-diag-esp` is now v2; the v1 ESP used in
  this run is preserved as `build/windows-blender-gl-diag-esp-v1`.
- Volume copy `/data/tests/wine-gl-launcher-diag.elf` is now v2; active config
  remains `prewarmed-loader`.
- Data volume SHA-256 after these runs and staging:
  `e2a208035a1795f84015c01037c2d7a8d951fcfb6b9e7ee44b8a42d5a3d5c4b2`.
- Host root-cause analysis:
  [20261229-wineserver-async-analysis.md](20261229-wineserver-async-analysis.md).

## Next

Run the canonical v2 diagnostic ESP with `prewarmed-loader` (or first with
`prewarmed-no-menubuilder-trace` as the low-risk helper bypass), collect the
syscall-500 `sample-begin` block and, if the spin persists, the active CPU's
full QMP registers / Wine thread names. If the Wine thread is blocked rather
than CPU-active, a Wine-filtered all-thread dump (e.g. debug syscall 502) is
needed; 501 currently filters only `/data/krita/`. Investigate
`cancel_terminating_thread_asyncs` and the async/thread list state in
`wineserver`.
