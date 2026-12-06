param(
    [string]$DataDisk = 'build/x86_64/os-data-ahci.img',
    [ValidateRange(2, 1024)]
    [int]$SizeMiB = 128,
    [switch]$ShowDisplay
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$qemu = if ($env:QEMU) { $env:QEMU } else { 'C:\Program Files\qemu\qemu-system-x86_64.exe' }
$firmware = if ($env:OVMF) { $env:OVMF } else { 'C:\Program Files\qemu\share\edk2-x86_64-code.fd' }
$dataDiskPath = [IO.Path]::GetFullPath($DataDisk)
$dataDiskDirectory = Split-Path -Parent $dataDiskPath
$seedDirectory = Join-Path $repoRoot 'build/x86_64'
$seedPath = Join-Path $seedDirectory "os-data-seed-$([guid]::NewGuid().ToString('N')).img"

foreach ($bootDisk in @('esp/boot-ext2.img', 'build/ext2-demo.img', 'build/ext4-journal-demo.img')) {
    if ([string]::Equals($dataDiskPath, [IO.Path]::GetFullPath($bootDisk),
                          [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to attach a boot/test filesystem image as writable /data: $dataDiskPath"
    }
}

if (-not (Test-Path -LiteralPath 'esp/EFI/BOOT/BOOTX64.EFI' -PathType Leaf)) {
    throw 'x86-64 boot image is missing; run scripts/build-x86_64.ps1 first.'
}
& node 'scripts/verify-limine-config.js' 'esp'
if ($LASTEXITCODE) {
    throw 'x86-64 ESP Limine paths are stale; run scripts/build-x86_64.ps1 first.'
}

if (Test-Path -LiteralPath $dataDiskPath -PathType Leaf) {
    Write-Output "Using existing persistent data disk without modifying it: $dataDiskPath"
} elseif (Test-Path -LiteralPath $dataDiskPath) {
    throw "Data disk path exists but is not a file: $dataDiskPath"
} else {
    New-Item -ItemType Directory -Force -Path $dataDiskDirectory, $seedDirectory | Out-Null
    try {
        & 'scripts/build-lwext4-journal-image.ps1' -Output $seedPath -SizeMiB $SizeMiB
        if ($LASTEXITCODE) { throw 'Could not create the ext4 data-volume seed.' }
        & python 'scripts/make-os-data-gpt-image.py' --seed $seedPath --output $dataDiskPath
        if ($LASTEXITCODE) { throw 'Could not create the new GPT data disk.' }
    } finally {
        if (Test-Path -LiteralPath $seedPath -PathType Leaf) {
            Remove-Item -LiteralPath $seedPath
        }
    }
}

$arguments = @(
    '-machine', 'q35', '-m', '1024', '-smp', '4',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=osdata-ahci,bus=rp2',
    '-drive', "if=none,id=osdata,format=raw,file=$dataDiskPath",
    '-device', 'ide-hd,drive=osdata,bus=osdata-ahci.0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
    '-drive', 'format=raw,file=fat:rw:esp',
    '-serial', 'stdio', '-display', $(if ($ShowDisplay) { 'gtk' } else { 'none' }),
    '-no-reboot', '-no-shutdown'
)

& $qemu @arguments
exit $LASTEXITCODE
