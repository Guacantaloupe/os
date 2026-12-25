param(
    [string]$BuildDirectory = 'build/windows-wdm-lifecycle-host',
    [string]$Compiler = 'C:\mingw64\bin\gcc.exe'
)

# Host-only model test. Does not constitute OS runtime evidence.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
if (-not (Test-Path -LiteralPath $Compiler)) {
    $Compiler = (Get-Command gcc -ErrorAction Stop).Source
}
& powershell -NoProfile -ExecutionPolicy Bypass -File `
    'scripts/build-windows-wdm-lifecycle-fixture.ps1'
if ($LASTEXITCODE -ne 0) { throw 'fixture build failed' }

$out = [IO.Path]::GetFullPath((Join-Path $root $BuildDirectory))
New-Item -ItemType Directory -Force -Path $out | Out-Null
$exe = Join-Path $out 'windows_wdm_lifecycle_host_test.exe'
$flags = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
    '-Ikernel/user', '-Ikernel/include')
$sources = @(
    'kernel/user/driver_compat_dbt.c',
    'kernel/user/driver_compat_windows_pe.c',
    'kernel/src/arch/x86_64/pe_format.c',
    'kernel/user/driver_compat_code_cache.c',
    'kernel/user/driver_compat_windows_module.c',
    'kernel/user/driver_compat_windows_shims.c'
)
& $Compiler @flags 'tests/windows_wdm_lifecycle_host_test.c' @sources `
    '-o' $exe
if ($LASTEXITCODE -ne 0) { throw "host test compilation failed: $LASTEXITCODE" }
& $exe 'build/windows-wdm-lifecycle-fixture/wdm_lifecycle.sys'
if ($LASTEXITCODE -ne 0) { throw "host model test failed: $LASTEXITCODE" }
Write-Output 'WDM lifecycle HOST model checks passed (not OS runtime evidence)'
