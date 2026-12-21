param(
    [ValidateSet('x86_64', 'aarch64')][string]$Architecture = 'x86_64',
    [switch]$SimulateHotplug
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$out = if ($SimulateHotplug) { "build/virtio-gpu-hotplug-test-$Architecture" }
    else { "build/virtio-gpu-$Architecture" }
New-Item -ItemType Directory -Force -Path $out | Out-Null

$flags = @(
    "--target=$Architecture-unknown-none", '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin',
    '-fno-stack-protector', '-fno-pic', '-nostdlib', '-Ikernel/include', '-c'
)
if ($Architecture -eq 'x86_64') {
    $flags += @('-mcmodel=small', '-mno-red-zone', '-mstackrealign', '-mno-mmx', '-mno-avx')
    $linkerScript = 'kernel/user/user.ld'
} else {
    $flags += '-mgeneral-regs-only'
    $linkerScript = 'kernel/user/user_aarch64.ld'
}
if ($SimulateHotplug) { $flags += '-DOS_VIRTIO_GPU_TEST_HOTPLUG=1' }
$object = Join-Path $out 'virtio_gpu_2d.o'
$elf = Join-Path $out 'virtio-gpu-2d.elf'
$binary = Join-Path $out 'virtio-gpu-2d.bin'
$manifest = Join-Path $out 'virtio-gpu-2d.manifest'

& $clang @flags '-o' $object 'kernel/user/virtio_gpu_2d.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' $linkerScript '-o' $elf $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$elfHeader = [IO.File]::ReadAllBytes($elf)
if ($elfHeader.Length -lt 64 -or
    $elfHeader[0] -ne 0x7f -or $elfHeader[1] -ne 0x45 -or
    $elfHeader[2] -ne 0x4c -or $elfHeader[3] -ne 0x46 -or
    $elfHeader[4] -ne 2 -or $elfHeader[5] -ne 1) {
    throw 'VirtIO-GPU linker output is not a little-endian ELF64 image.'
}
$elfEntry = [BitConverter]::ToUInt64($elfHeader, 24)
if ($elfEntry -lt [uint64]4194304 -or $elfEntry -ge [uint64]2147483648) {
    throw ('VirtIO-GPU ELF entry is outside its driver image range: 0x{0:X}' -f $elfEntry)
}
$generatedConfig = Join-Path $out "driver-virtio-gpu-$Architecture.generated.json"
$manifestConfig = Get-Content "config/driver-virtio-gpu-$Architecture.json" -Raw |
    ConvertFrom-Json
$manifestConfig.entry = [long]$elfEntry
$manifestConfig | ConvertTo-Json -Depth 16 |
    Set-Content -LiteralPath $generatedConfig -Encoding ascii
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' '--arch' $Architecture `
    $generatedConfig $manifest
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output ('Built opt-in VirtIO-GPU 2D driver artifacts under {0} (entry=0x{1:X}).' -f $out, $elfEntry)
