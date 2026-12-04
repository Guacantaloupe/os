Upstream: https://github.com/gkostka/lwext4
Upstream commit: b2d8fe025940cf4091fc40334aedd64d56034cdc
License: BSD-3-Clause (see `LICENSE`)

The upstream source is built into freestanding x86-64 and AArch64 static
archives. The local config disables libc debug output and routes the ext4
allocator hooks to `kmalloc`/`kfree`. A kernel block adapter maps physical
operations to the sector-based block registry with partition bounds and write
flushes. A VFS bridge provides mount, file/directory I/O, stat and basic
namespace operations, protected by a per-mount spinlock. The kernel has no
physical block backend and does not call the mount API yet, so there is no
runtime ext4 mount or file access.
