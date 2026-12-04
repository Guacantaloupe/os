# Mesa source pin

- Release: Mesa 26.3.1
- Official source archive: <https://archive.mesa3d.org/mesa-26.3.1.tar.xz>
- SHA-256: `4e4e438eac7b840a9383988cbb7c08dad8041da544b9319fc26d319fa7348961`
- Source license: see each file's SPDX identifier and `licenses/`.

This directory is extracted from the release archive. Its 13 in-archive
symbolic links were materialized as copies of their in-tree targets because
the Windows archive utility could not create symlinks. A local cross-build
patch selects Windows flex/bison generators according to the target system,
so a Windows build host does not inject Windows-only scanner code into Linux
cross-builds.

`scripts/build-mesa.ps1` builds Gallium softpipe and GL API dispatch static
archives for x86-64 and AArch64. The optional `-EnableEgl` configuration uses
the libdrm 2.4.133 archive pinned by Mesa's wrap file (SHA-256
`FC68F9D0BA2EA63C9432A299E14FEA09FAD7A8A66E8039FCD7802CA59F77B4F5`) and
produces EGL and Gallium shared ELF objects on both architectures. The
x86-64 and AArch64 shared objects were inspected with `llvm-readobj`; both
report ELF64 for their target architecture and `SharedObject` type.

Mesa's C++ objects use a locally staged LLVM libc++/libc++abi 23.1.6 static
runtime built as PIC archives for both targets. Localization is disabled
because mlibc does not yet provide the locale C API required by that feature.
`kernel/user/linux_mesa_egl_demo.c` links against EGL and SDL3 into x86-64 and
AArch64 dynamic ELFs. `scripts/build-mesa-demo.ps1` stages `libEGL.so.1` and
`libgallium-26.3.1.so` beside each executable. The x86-64 and AArch64 OS build
scripts package the demo and its runtime DSOs as read-only `/lib` modules and
launch it when the optional demo artifacts are present. The executable is
build- and package-verified, but EGL initialization, software rendering, and
framebuffer presentation have not been exercised at runtime.

On this Windows build host, `scripts/build-mesa.ps1` expects Meson/Ninja and
LLVM under the existing MSYS2/LLVM tool paths, staged mlibc shared headers
and libraries, Mako/PyYAML in `build/mesa-python-deps`, and WinFlexBison in
`build/mesa-tools`.
