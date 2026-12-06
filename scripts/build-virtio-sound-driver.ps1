$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$out = 'build/virtio-sound-x86_64'
New-Item -ItemType Directory -Force -Path $out | Out-Null

$flags = @(
    '--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding',
    '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone',
    '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include', '-c'
)
$object = Join-Path $out 'virtio_sound_output.o'
$elf = Join-Path $out 'virtio-sound-output.elf'
$binary = Join-Path $out 'virtio-sound-output.bin'
$manifest = Join-Path $out 'virtio-sound-output.manifest'

& $clang @flags '-o' $object 'kernel/user/virtio_sound_output.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' `
    'config/driver-virtio-sound-x86_64.json' $manifest
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built opt-in VirtIO-Sound playback artifacts under $out."
