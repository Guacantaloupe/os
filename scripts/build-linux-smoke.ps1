param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $output | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$object = Join-Path $output 'linux-smoke.o'
$image = Join-Path $output 'linux-smoke.elf'
& $clang '--target=x86_64-unknown-none' '-std=c11' '-O2' '-g' '-Wall' '-Wextra' `
    '-ffreestanding' '-fno-stack-protector' '-fno-pic' '-mcmodel=small' `
    '-mno-red-zone' '-mstackrealign' '-mno-mmx' '-mno-avx' '-nostdlib' `
    '-Ikernel/include' '-c' '-o' $object 'kernel/user/linux_smoke.c'
if ($LASTEXITCODE) { throw 'Linux smoke compilation failed.' }
& $linker '-T' 'kernel/user/user.ld' '-o' $image $object
if ($LASTEXITCODE) { throw 'Linux smoke linking failed.' }
