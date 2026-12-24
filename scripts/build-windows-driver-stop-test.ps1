param(
    [string]$OutputDirectory = 'build/windows-driver-stop-test',
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:/Program Files/LLVM/bin' })
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$source = 'kernel/user/windows_driver_stop_test.c'
$linkerScript = 'kernel/user/user.ld'
foreach ($required in @($clang, $linker, $source, $linkerScript)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required driver-stop test build input is missing: $required"
    }
}

$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $output | Out-Null
$object = Join-Path $output 'windows_driver_stop_test.o'
$elf = Join-Path $output 'windows-driver-stop-test.elf'

& $clang '--target=x86_64-unknown-none' '-std=c11' '-O2' '-g' `
    '-Wall' '-Wextra' '-Werror' '-ffreestanding' '-fno-stack-protector' `
    '-fno-pic' '-mcmodel=small' '-mno-red-zone' '-mstackrealign' `
    '-mno-mmx' '-mno-avx' '-nostdlib' '-Ikernel/include' '-c' `
    $source '-o' $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $linker '-T' $linkerScript '-o' $elf $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Output "Built Windows driver-control stop test client: $elf"
