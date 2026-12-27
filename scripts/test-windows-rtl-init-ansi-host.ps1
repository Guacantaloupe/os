param(
    [string]$BuildDirectory = 'build/windows-rtl-init-ansi-host',
    [string]$Compiler = 'C:\mingw64\bin\gcc.exe'
)

# HOST model test only. Never runs a .sys on the Windows host kernel.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
if (-not (Test-Path -LiteralPath $Compiler)) { $Compiler = (Get-Command gcc -ErrorAction Stop).Source }

& powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-windows-wdm-ansi-string-fixture.ps1' | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'fixture build failed' }

$out = [IO.Path]::GetFullPath((Join-Path $root $BuildDirectory))
New-Item -ItemType Directory -Force -Path $out | Out-Null
$exe = Join-Path $out 'windows_rtl_init_ansi_host_test.exe'
$flags = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-Ikernel/user', '-Ikernel/include')
$sources = @('kernel/user/driver_compat_dbt.c', 'kernel/user/driver_compat_windows_pe.c',
    'kernel/src/arch/x86_64/pe_format.c', 'kernel/user/driver_compat_code_cache.c',
    'kernel/user/driver_compat_windows_module.c', 'kernel/user/driver_compat_windows_shims.c')
& $Compiler @flags 'tests/windows_rtl_init_ansi_host_test.c' @sources '-o' $exe
if ($LASTEXITCODE -ne 0) { throw "host test compile failed: $LASTEXITCODE" }
& $exe 'build/windows-wdm-ansi-string-fixture/wdm_ansi.sys'
if ($LASTEXITCODE -ne 0) { throw "host model test failed: $LASTEXITCODE" }
Write-Output 'RtlInitAnsiString HOST model checks passed (not OS runtime evidence)'
