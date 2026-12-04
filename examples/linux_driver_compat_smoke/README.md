# Linux driver compatibility guest smoke

This fixture is assembled as an ELF64 x86-64 `ET_REL` module and packaged as
an original, read-only `.ko` payload. Its `init_module` calls the registered
`kmalloc` and `kfree` shims through DBT guest thunks; it returns `-ENOMEM` if
allocation fails. The profile's `Module.symvers`, vermagic, and allowlist are
deliberately synthetic and self-consistent so the test is reproducible without
a Linux kernel build tree.

This is an end-to-end smoke for the module parser, profile checks, DBT,
hostcall dispatch, and Ring 3 runner. It is not a third-party Linux driver and
does not prove compatibility with a real Linux kernel build or physical
device.
