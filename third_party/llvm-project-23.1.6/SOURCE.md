# LLVM C++ runtime source snapshot

This directory contains selected runtime subprojects from LLVM Project
`llvmorg-23.1.6`, commit
`5b10d2d74929eae78912771222c9855af97496f4`:

- `libcxx/`
- `libcxxabi/`
- `libunwind/`
- `runtimes/`
- `cmake/`
- `libc/shared/`, `libc/hdr/`, and `libc/src/__support/` (the libc++-shared
  floating-point conversion support and its headers)

The LLVM compiler, tools, and other LLVM libc sources are not included. The
upstream runtime sources are distributed under the Apache License 2.0 with
LLVM Exceptions; component license texts are retained in the relevant
subdirectories. This snapshot is being evaluated as a custom libc++ runtime
port for the OS's mlibc-based Linux targets. It is not yet an integrated or
verified target runtime.
- `libc/include/` (headers shared by the floating-point conversion support)
