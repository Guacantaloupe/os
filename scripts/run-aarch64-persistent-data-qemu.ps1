param(
    [string]$DataDisk = 'build/aarch64/os-data-nvme.img',
    [ValidateRange(2, 1024)]
    [int]$SizeMiB = 128
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$qemu = if ($env:QEMU) { $env:QEMU } else { 'C:\Program Files\qemu\qemu-system-aarch64.exe' }
$firmware = if ($env:OVMF) { $env:OVMF } else { 'C:\Program Files\qemu\share\edk2-aarch64-code.fd' }
$dataDiskPath = [IO.Path]::GetFullPath($DataDisk)
$seedPath = Join-Path 'build/aarch64' "os-data-seed-$([guid]::NewGuid().ToString('N')).img"

if (-not (Test-Path -LiteralPath 'esp_aarch64/EFI/BOOT/BOOTAA64.EFI' -PathType Leaf)) {
    throw 'AArch64 boot image is missing; run scripts/build-aarch64.ps1 first.'
}

if (Test-Path -LiteralPath $dataDiskPath -PathType Leaf) {
    Write-Output "Using existing persistent data disk without modifying it: $dataDiskPath"
} elseif (Test-Path -LiteralPath $dataDiskPath) {
    throw "Data disk path exists but is not a file: $dataDiskPath"
} else {
    if (-not (Test-Path -LiteralPath 'esp_aarch64/driver-nvme-block-aarch64.manifest' -PathType Leaf) -or
        -not (Test-Path -LiteralPath 'esp_aarch64/nvme-block-aarch64.elf' -PathType Leaf)) {
        throw 'AArch64 NVMe boot modules are missing; run scripts/build-aarch64.ps1 first.'
    }
    try {
        & 'scripts/build-lwext4-journal-image.ps1' -Output $seedPath -SizeMiB $SizeMiB
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        & python 'scripts/make-os-data-gpt-image.py' --seed $seedPath --output $dataDiskPath
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    } finally {
        if (Test-Path -LiteralPath $seedPath -PathType Leaf) {
            Remove-Item -LiteralPath $seedPath
        }
    }
}

& $qemu -machine virt,gic-version=2,iommu=smmuv3 -cpu cortex-a72 -m 512 -smp 1 `
    -device ramfb `
    -drive "if=pflash,format=raw,readonly=on,file=$firmware" `
    -drive 'format=raw,file=fat:rw:esp_aarch64' `
    -device 'pcie-root-port,id=osdata-pcie,bus=pcie.0,addr=0x3,chassis=3,slot=3' `
    -drive "if=none,id=osdata,format=raw,file=$dataDiskPath" `
    -device 'nvme,drive=osdata,serial=OSDATA0001,bus=osdata-pcie' `
    -netdev user,id=net0 -device virtio-net-device,netdev=net0 `
    -serial stdio -display none -monitor none -no-reboot -no-shutdown
exit $LASTEXITCODE
