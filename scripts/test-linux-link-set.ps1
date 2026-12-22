$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
& (Join-Path $PSScriptRoot 'test-linux-shared-image-link.ps1')
if ($LASTEXITCODE) { throw 'Shared-image fixtures failed' }
$out = Join-Path $root 'build/linux-shared-image-link-test'
$gcc = (Get-Command gcc -ErrorAction Stop).Source
& $gcc '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' '-ffunction-sections' '-fdata-sections' `
    "-I$(Join-Path $root 'kernel/user')" "-I$(Join-Path $root 'kernel/include')" `
    (Join-Path $root 'kernel/user/driver_compat_elf64_loader.c') `
    (Join-Path $root 'kernel/user/driver_compat_linux_shared_image.c') `
    (Join-Path $root 'kernel/user/driver_compat_linux_link_set.c') `
    (Join-Path $root 'kernel/user/driver_compat_sha256.c') `
    (Join-Path $root 'kernel/user/driver_compat_dbt.c') `
    (Join-Path $root 'tests/linux_link_set_test.c') '-Wl,--gc-sections' '-o' (Join-Path $out 'link-set.exe')
if ($LASTEXITCODE) { throw 'Link-set test compilation failed' }
& (Join-Path $out 'link-set.exe') (Join-Path $out 'provider.o') (Join-Path $out 'consumer.o')
if ($LASTEXITCODE) { throw 'Link-set test failed' }
