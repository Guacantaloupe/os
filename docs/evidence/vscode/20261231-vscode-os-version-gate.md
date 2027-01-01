# VS Code 1.151.1 OS QEMU version gate (2026-12-31)

Status: **PASS, version only.** The guest printed `1.151.1`, commit
`5333c1dd678257d8b3d71cbd683e0923ad2d3d0d` and `x64`, exited with status 0, and
emitted `linux-vscode: code-version PASS`. The QMP wrapper reported
`VSCODE-QMP: version markers PASS` and `VSCODE-QMP: acceptance PASS`.

Only one QEMU was run at a time. It was stopped through QMP after the PASS;
`pgrep -af '^qemu-system-x86_64'` is empty and the data image is retained at
`/root/linux-apps-data-gpt.img`. **The 3-hour GUI run was not started**; the GUI
launcher/ESP were re-staged with the fixed kernel but not booted.

## Artifacts used

```text
image   /root/linux-apps-data-gpt.img
        2,685,420,032 bytes
        SHA-256 2a401164f1a1a60dfbd419a6f73bd486f7c57ed5ed166ae8cb76154468c1d38a
kernel  build/vscode-kernel/kernel.elf
        SHA-256 464fff83475a5745e9ea86da31497cb80c14fa9b0436b8c97eeb9e0ed01e5ea3
version build/vscode-launcher/vscode-version-launcher.elf
        SHA-256 73f80fce263d8763c7f1eab592fa6058c7a32b2a5e11aa8373f18b091739dfa9
gui     build/vscode-launcher/vscode-gui-launcher.elf
        SHA-256 aa3ab1bb5e62b705bac62c572d34dcbc66ab04372a1976ddf6c908bea451fb32
version ESP  build/wayland-only-vscode-version-esp
gui ESP      build/wayland-only-vscode-gui-esp
```

Both ESPs contain the `464fff...` kernel. The version ESP contains the
`73f80f...` launcher; the GUI ESP contains the `aa3ab1...` launcher. The GUI
ESP was re-staged after the kernel fixes and was not booted.

The version QMP invocation was:

```bash
bash scripts/run-linux-vscode-qemu.sh version
python3 scripts/qmp-linux-vscode-acceptance.py version \
  --serial-log build/qemu-wsl-vscode-version.log --wait-seconds 1800 --quit
```

Serial log: [20261231-vscode-os-version-gate.log](20261231-vscode-os-version-gate.log)
(918 lines). QMP transcript: [20261231-vscode-os-version-qmp.txt](20261231-vscode-os-version-qmp.txt).

Guest markers:

```text
lwext4: journal recovery and startup PASS
storage: dedicated OS data partition mounted writable at /data
linux-vscode: preflight PASS
linux-vscode: launching /data/vscode/app/code /data/vscode/app/resources/app/out/cli.js --version
1.151.1
5333c1dd678257d8b3d71cbd683e0923ad2d3d0d
x64
linux-vscode: code --version exit status 0
linux-vscode: code-version PASS
```

## Fixes required to reach the gate

The first version attempt failed at storage, before the launcher. The emulator
then exposed several pre-existing OS ABI gaps in order. Each failure was fixed
in the source and retried with one QEMU.

1. **Data image GPT/ext4 size mismatch.** The stage script used
   `losetup -o 1048576` without `--sizelimit`, so the loop device extended past
   the GPT partition over the backup GPT. `mke2fs` created **2,621,441** 1 KiB
   blocks while the GPT partition is **2,621,440** blocks. lwext4 printed
   `lwext4: journal recovery failed`, mounted the volume read-only at
   `/sata1`, and the launcher failed with `home setup failed: No such file or
   directory` because `/data` was absent. The known-good Blender image has
   block count equal to its GPT partition. The stager now uses
   `losetup --sizelimit $((SIZE_MIB*1024*1024))` and checks that the ext4
   `Block count` equals the partition block count. The image was rebuilt
   cleanly; the guest now reports journal recovery and startup PASS and mounts
   writable at `/data`.
2. **V8/cppgc large PROT_NONE reservations.** V8/cppgc aborted at a deliberate
   `int3` in the main `code` binary after its caged-heap allocation returned
   null. Host Node makes large private anonymous `PROT_NONE` reservations
   (4 GiB, 32 GiB, 16 GiB, 48 GiB) **without** `MAP_NORESERVE`; the OS
   rejected any non-NORESERVE mapping larger than 512 MiB even though a
   `PROT_NONE` reservation commits no frames. `mmap` now treats every private
   anonymous `PROT_NONE` reservation as lazy; `MAP_FIXED`/`mprotect` commit
   subranges later.
3. **`gettimeofday` syscall absent.** Node's libuv `uv_gettimeofday` called
   the legacy `gettimeofday` syscall, which the OS did not implement; Node
   asserted in `node::GetCurrentTimeInMicroseconds`. `SYS_gettimeofday` is now
   implemented in the x86-64 and AArch64 dispatchers (timezone is zeroed;
   timeval is derived from the kernel realtime clock).
4. **No `/dev/urandom`.** Node aborted inside its entropy initialization after
   `open64("/dev/urandom")` failed. The synthetic `/dev` mount now exposes
   `/dev/urandom` and `/dev/random` as character nodes backed by
   `kernel_rng_bytes` (in addition to the existing `/dev/null`, `/dev/udmabuf`
   and `/dev/console`).
5. **`madvise(MADV_DONTNEED)` too strict.** V8 aborted at the cold path after
   `madvise(addr, size, MADV_DONTNEED)` returned an error. The old handler
   required the entire range to be inside one anonymous private region and
   every page to have owned frames; Linux accepts ranges spanning VMAs and
   untouched/PROT_NONE pages. x86-64 MADV_DONTNEED now walks every overlapping
   anonymous private region, skips pages without owned frames, and zeros owned
   pages. Advisory values used by V8 (`MADV_DONTFORK=10`, `MADV_DONTDUMP=16`,
   and related hints) are accepted. The AArch64 madvise path was **not**
   changed and remains a follow-up.
6. **eventfd read length.** The SIGABRT probe identified `uv__async_io` at
   `code+0x4d7fc2e`: libuv reads an eventfd with a **1024-byte** buffer, while
   the OS eventfd handler required a length of exactly 8 and returned
   `EINVAL` (errno 22). Linux allows >= 8 bytes for reads and returns 8.
   Eventfd/timerfd reads now accept >= 8; writes still require exactly 8.

## Diagnostic additions (not part of the final security baseline)

The successful version run used the version launcher built with:

```text
ELECTRON_ENABLE_LOGGING=1
ELECTRON_ENABLE_STACK_DUMPING=1
UV_USE_IO_URING=0
LD_PRELOAD=/data/linux-runtime/lib/libabortprobe.so
```

`libabortprobe.so` is a small LD_PRELOAD SIGABRT handler that prints the errno,
a backtrace and `/proc/self/maps`; it was needed to find the eventfd EINVAL.
It is at `/data/linux-runtime/lib/libabortprobe.so` in the image and is not
listed in the runtime lock. The version launcher still references it; the GUI
launcher does not. The GUI launcher sets `UV_USE_IO_URING=0` because the OS
lacks `io_uring_setup`/`io_uring_enter` but uses no preload or extra logging.
Removing the preload/logging from the version launcher and rebuilding the
image lock are cleanup steps before final catalog packaging.

The image filesystem is left in the normal lwext4 dirty state after the QMP
quit (`needs_recovery`/not clean). It was clean and `e2fsck -fn`-clean when
built; the next lwext4 mount recovers the journal. The image has
2,621,440 1 KiB blocks (exactly the GPT partition).

The kernel fixes are source changes in the shared tree
(`kernel/src/syscall/syscall.c`, `kernel/include/abi/linux_x86_64.h`,
`kernel/include/abi/linux_aarch64.h`, `kernel/src/storage/null_vfs.c`), not in
the data image. Any other target that rebuilds the kernel after this point will
pick them up; only this target's `build/vscode-kernel` was built and tested.
No git commit was made.

## Still open

- GUI window/menu/input/file-save/QMP acceptance: not run.
- AArch64 runtime and the mirrored AArch64 madvise fix: not evaluated.
- `io_uring`, `rseq`, `setpriority`, `/proc/self/fd`, `/proc/self/cmdline`,
  inotify, seccomp/namespaces: still absent or unverified. The version gate
  passed with libuv's eventfd/epoll path; it does not prove the GUI's full
  event loop.
- Network/TLS, hardware GL/dmabuf, real audio, physical hardware and the
  `--no-sandbox` security model remain unverified.
