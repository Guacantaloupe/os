param(
    [ValidateSet('x86_64', 'aarch64')][string]$Architecture = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$out = "build/virtio-input-$Architecture"
New-Item -ItemType Directory -Force -Path $out | Out-Null

$flags = @(
    "--target=$Architecture-unknown-none", '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin',
    '-fno-stack-protector', '-fno-pic', '-nostdlib', '-Ikernel/include', '-c'
)
if ($Architecture -eq 'x86_64') {
    $flags += @('-mcmodel=small', '-mno-red-zone', '-mstackrealign',
        '-mno-mmx', '-mno-avx')
    $linkerScript = 'kernel/user/user.ld'
} else {
    $flags += '-mgeneral-regs-only'
    $linkerScript = 'kernel/user/user_aarch64.ld'
}
$object = Join-Path $out 'virtio_input.o'
$elf = Join-Path $out 'virtio-input-pointer.elf'
$binary = Join-Path $out 'virtio-input-pointer.bin'
$manifest = Join-Path $out 'virtio-input-pointer.manifest'

& $clang @flags '-o' $object 'kernel/user/virtio_input.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' $linkerScript '-o' $elf $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$header = [IO.File]::ReadAllBytes($elf)
if ($header.Length -lt 64 -or $header[0] -ne 0x7f -or $header[1] -ne 0x45 -or
    $header[2] -ne 0x4c -or $header[3] -ne 0x46 -or $header[4] -ne 2 -or
    $header[5] -ne 1) {
    throw 'Expected a little-endian ELF64 VirtIO-input driver.'
}
$entry = [BitConverter]::ToUInt64($header, 24)
if ($entry -lt [uint64]4194304 -or $entry -ge [uint64]2147483648) {
    throw ('VirtIO-input ELF entry is outside its driver image range: 0x{0:X}' -f $entry)
}
$config = Get-Content "config/driver-virtio-input-$Architecture.json" -Raw |
    ConvertFrom-Json
$config.entry = [long]$entry
$generated = Join-Path $out "driver-virtio-input-$Architecture.generated.json"
$config | ConvertTo-Json -Depth 16 |
    Set-Content -LiteralPath $generated -Encoding ascii
& node 'scripts/make-driver-manifest.js' '--arch' $Architecture `
    $generated $manifest
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output ('Built opt-in VirtIO-input pointer artifacts under {0} (entry=0x{1:X}).' -f $out, $entry)
