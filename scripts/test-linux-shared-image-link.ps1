$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = Join-Path $root 'build/linux-shared-image-link-test'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:/Program Files/LLVM/bin' }
$clang = Join-Path $llvm 'clang.exe'
$gcc = (Get-Command gcc -ErrorAction Stop).Source
foreach ($name in @('provider', 'consumer')) {
    & $clang '--target=x86_64-unknown-none' '-c' `
        (Join-Path $root "tests/fixtures/linux_link_$name.S") '-o' (Join-Path $out "$name.o")
    if ($LASTEXITCODE) { throw "Failed to assemble $name" }
}
& $gcc '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' '-ffunction-sections' '-fdata-sections' `
    "-I$(Join-Path $root 'kernel/user')" "-I$(Join-Path $root 'kernel/include')" `
    (Join-Path $root 'kernel/user/driver_compat_elf64_loader.c') `
    (Join-Path $root 'kernel/user/driver_compat_linux_shared_image.c') `
    (Join-Path $root 'kernel/user/driver_compat_dbt.c') `
    (Join-Path $root 'tests/linux_shared_image_link_test.c') '-Wl,--gc-sections' `
    '-o' (Join-Path $out 'shared-image-link.exe')
if ($LASTEXITCODE) { throw 'Failed to compile shared-image test' }
& (Join-Path $out 'shared-image-link.exe') (Join-Path $out 'provider.o') (Join-Path $out 'consumer.o')
if ($LASTEXITCODE) { throw 'Shared-image link validation failed' }
