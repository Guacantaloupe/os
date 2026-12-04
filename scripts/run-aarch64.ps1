$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$qemu = if ($env:QEMU) { $env:QEMU } else { 'C:\Program Files\qemu\qemu-system-aarch64.exe' }
$firmware = if ($env:OVMF) { $env:OVMF } else { 'C:\Program Files\qemu\share\edk2-aarch64-code.fd' }
& $qemu -machine virt,gic-version=2,iommu=smmuv3 -cpu cortex-a72 -m 512 -smp 1 `
    -device ramfb `
    -drive "if=pflash,format=raw,readonly=on,file=$firmware" `
    -drive 'format=raw,file=fat:rw:esp_aarch64' `
    -netdev user,id=net0 -device virtio-net-device,netdev=net0 `
    -serial stdio -display none -monitor none -no-reboot -no-shutdown
exit $LASTEXITCODE
