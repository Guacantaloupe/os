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
    '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone', '-mstackrealign',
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
$header = [IO.File]::ReadAllBytes($elf)
if ($header.Length -lt 64 -or $header[0] -ne 0x7f -or $header[1] -ne 0x45 -or
    $header[2] -ne 0x4c -or $header[3] -ne 0x46 -or $header[4] -ne 2 -or
    $header[5] -ne 1) { throw 'Expected a little-endian ELF64 sound driver.' }
$config = Get-Content 'config/driver-virtio-sound-x86_64.json' -Raw | ConvertFrom-Json
$config.entry = [long][BitConverter]::ToUInt64($header, 24)
$generated = Join-Path $out 'driver-virtio-sound.generated.json'
$config | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath $generated -Encoding ascii
& node 'scripts/make-driver-manifest.js' $generated $manifest
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built opt-in VirtIO-Sound playback artifacts under $out."
