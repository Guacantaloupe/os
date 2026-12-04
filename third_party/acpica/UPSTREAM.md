Upstream: https://github.com/open-acpica/acpica/releases/tag/20260930
Release tag: 20260930; source commit: e85aa3bebaae81ed1e6d163511ac7e1eafe732cf
This port uses the BSD-3-Clause option. See LICENSE.BSD-3-Clause.
The complete upstream source tree is vendored under `upstream/` at this commit.
The local patch adds `ACPI_OS_OS` selection in
`upstream/source/include/platform/acenv.h` and the corresponding freestanding
definitions in `upstream/source/include/platform/acos.h`, including native
zeroed allocation through the kernel OSL. The x86-64 build
compiles the interpreter/runtime components (excluding the debugger and host
tools) into `build/acpica.a`. Kernel OSL runtime services are implemented
separately; namespace initialization and firmware runtime behavior still need
boot-time validation.
