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

For sustained progress checks, build and run the opt-in stress profile.

```powershell
powershell -NoProfile -File scripts/build-aarch64-kernel-isolated.ps1 -SmpStressTest -OutputDirectory build/aarch64-smp-stress-kernel
powershell -NoProfile -File scripts/test-aarch64-smp-qemu.ps1 -KernelImage build/aarch64-smp-stress-kernel/kernel.elf -CpuCount 8 -Boots 3 -RequireStress -WaitSeconds 300
```

The stress profile runs three additional rounds. Each round samples every
pinned worker five times while the workers update a shared atomic counter,
then checks affinity, counter consistency and migration. Four-CPU (two boots)
and eight-CPU (three boots) QEMU runs passed. The test stages hard links in
a private read-only virtual FAT tree and keeps generated files separate.

The check ends at VFS sealing. It covers emulated startup and scheduler
progress, with the self-tests checking affinity and shared counters. It does
not establish long-running stress stability, hardware support or complete
user-space compatibility.

The current isolated stress kernel also passed three four-CPU boots with
`-RequireStress`. The QEMU test bounds the TCG translation cache to 64 MiB
for both device-tree generation and each boot. A separate current-kernel
run passed the AArch64 mmap capacity and recovery smoke and the Wayland
DMA-BUF v4 import and presentation test.
