Upstream: https://github.com/managarm/mlibc
Upstream commit: c347931f4b12a10c9151c7087f9df4f95335a3f3
Upstream tree date: 2026-11-25
License: MIT (see `LICENSE`)

The source is vendored for a future userland libc. The libc and `ld.so` are
not built or installed. A headers-only x86-64 Linux ABI configuration is
available through `scripts/build-mlibc-headers.ps1`; the script can reconfigure
an existing Meson build tree and stages 308 headers at
`build/mlibc-x86_64-stage/include`. The Meson reconfigure command must retain
both the build and source directory arguments.

A full Linux-sysdeps build still needs an installed Linux kernel UAPI header
tree (from `make headers_install`), a C/C++ cross toolchain targeting
x86-64 Linux, and the pinned Meson subprojects in `subprojects/*.wrap`,
including Frigg and libsmarter. These dependencies are not available in the
current local toolchain/cache. The existing x86-64 Linux syscall personality
is partial and does not yet provide the process, signal, threading, dynamic
ELF, filesystem-root, and syscall surface expected by mlibc's Linux sysdeps.

The near-term direction is to build mlibc's Linux sysdeps for x86-64 against
this kernel's Linux ABI, then add a kernel-specific sysdeps port if the ABI
needs to diverge. A working libc still requires an ELF interpreter, shared
object loading, TLS module support, and broad Linux syscall compatibility.
