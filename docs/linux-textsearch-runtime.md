# Linux textsearch runtime

The x86-64 Linux DBT runner supports `textsearch_register`,
`textsearch_unregister`, `textsearch_prepare`, `textsearch_destroy` and
`textsearch_find_continuous` within one guest image. Registrations and configurations belong to the
runner and image generation. Registration checks the guest name and
callback entry points. Duplicate names are rejected. A registration with
live configurations cannot be removed.

Preparation invokes the registered algorithm's initialization callback in
the guest, propagates error pointers and records the resulting guest heap
allocation. Destruction invokes the optional callback and releases the
allocation. Reentrant removal during a callback is rejected. Remaining
configurations are released during halted-state runner cleanup.

Continuous search invokes the guest algorithm and its optional finish
callback. A private hostcall thunk supplies linear data to the algorithm.
The saved state supports subsequent inline `textsearch_next` calls, including
the end-of-input case. The ELF loader emits the private thunk only when the
corresponding import is present.

The runner supports the pinned Linux 6.8 x86-64 layout. Module autoload
and cross-module algorithm lookup remain unimplemented. Linux module groups remain disabled pending shared address
space and resource ownership support.

The lifecycle fixture exercises nested allocation, error propagation,
duplicate registration, busy removal, repeated matches, end-of-input,
finish callbacks, destruction and halted-state cleanup.
Run it with `scripts/test-linux-textsearch-ko-qemu.ps1`. It requires the
matching Ubuntu 6.8.0-31 headers, symbol versions and BTF cache used by the
Linux driver packaging tools. With those restored, the lifecycle fixture passed
two QEMU runs on the latest x86-64 kernel (logs
`build/linux-ko-textsearch-round63-pass1.log` and `-pass2.log`). The host
registry test runs through `scripts/test-linux-driver-shim-host.ps1`.

The ABI follows the Linux 6.8 [textsearch header](https://github.com/torvalds/linux/blob/v6.8/include/linux/textsearch.h)
and [implementation](https://github.com/torvalds/linux/blob/v6.8/lib/textsearch.c).
The busy and ownership checks are additional runner isolation safeguards.
