# AArch64 SMP validation

Build the kernel without changing `esp_aarch64` or `esp` and run repeated
QEMU boots with the resulting image.

```powershell
powershell -NoProfile -File scripts/build-aarch64-kernel-isolated.ps1 -OutputDirectory build/isolated-aarch64-smp-verify
powershell -NoProfile -File scripts/test-aarch64-smp-qemu.ps1 -KernelImage build/isolated-aarch64-smp-verify/kernel.elf -CpuCount 4 -Boots 3
powershell -NoProfile -File scripts/test-aarch64-smp-qemu.ps1 -KernelImage build/isolated-aarch64-smp-verify/kernel.elf -CpuCount 8 -Boots 3
```

The build uses the existing archives in `build/aarch64`. The test copies
boot artifacts from `esp_aarch64` into a timestamped directory under
`build/aarch64-smp`, generates the QEMU device tree and refreshes the Limine
hashes. Each boot requires the requested CPUs to come online, the migration
and pinned-worker self-tests to pass, and the VFS mount table to be sealed.
Serial output and QEMU errors are retained for each boot.

The check ends at VFS sealing. It covers emulated startup and scheduler
progress, with the self-tests checking affinity and shared counters. It does
not establish long-running stress stability, hardware support or complete
user-space compatibility.
