param(
    [string]$OutputDirectory = 'build/windows-wdm-ioctl-fixture'
)

# Build the WDM fixture from real Windows driver headers, then compile and run
# the host DBT acceptance test. The test must report PASS, not SKIP; a missing
# fixture is a failure for this script.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $output | Out-Null
$fixture = Join-Path $output 'wdm_ioctl.sys'
$hostTest = Join-Path $output 'windows_wdm_ioctl_host_test.exe'
$log = Join-Path $output 'host-test.log'

& powershell -NoProfile -ExecutionPolicy Bypass -File `
    'scripts/build-windows-wdm-ioctl-fixture.ps1' `
    -OutputDirectory $OutputDirectory
if ($LASTEXITCODE -ne 0) { throw "WDM fixture build failed: $LASTEXITCODE" }
if (-not (Test-Path -LiteralPath $fixture)) {
    throw "WDM fixture was not produced: $fixture"
}

$compiler = (Get-Command gcc -ErrorAction Stop).Source
$flags = @(
    '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
    '-Ikernel/user', '-Ikernel/include',
    'tests/windows_wdm_ioctl_host_test.c',
    'kernel/user/driver_compat_dbt.c',
    'kernel/user/driver_compat_windows_pe.c',
    'kernel/src/arch/x86_64/pe_format.c',
    'kernel/user/driver_compat_code_cache.c',
    'kernel/user/driver_compat_windows_module.c',
    'kernel/user/driver_compat_windows_shims.c',
    '-o', $hostTest
)
& $compiler @flags 2>&1 | Tee-Object -FilePath $log | Out-Host
if ($LASTEXITCODE -ne 0) { throw "WDM host test compilation failed: $LASTEXITCODE" }
$outputLines = @(& $hostTest $fixture 2>&1)
$outputLines | Tee-Object -FilePath $log -Append | Out-Host
if ($LASTEXITCODE -ne 0) { throw "WDM host test failed: $LASTEXITCODE" }
$text = ($outputLines | Out-String)
if ($text -notmatch 'PASS WDM PE32\+ Native fixture') {
    throw 'WDM host test did not emit the PASS marker'
}
Write-Output "WDM IOCTL host acceptance PASS: $log"
