param(
    [string]$BuildDirectory = 'build/windows-c-specific-handler-host',
    [string]$Compiler = 'C:\mingw64\bin\gcc.exe',
    [string]$SampleDriver = 'C:\Windows\System32\drivers\smclib.sys'
)

# HOST model test only. Never runs any .sys on the Windows host kernel.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
if (-not (Test-Path -LiteralPath $Compiler)) { $Compiler = (Get-Command gcc -ErrorAction Stop).Source }

$out = [IO.Path]::GetFullPath((Join-Path $root $BuildDirectory))
New-Item -ItemType Directory -Force -Path $out | Out-Null
$exe = Join-Path $out 'windows_c_specific_handler_host_test.exe'
$flags = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-Ikernel/user', '-Ikernel/include')
$sources = @('kernel/user/driver_compat_dbt.c', 'kernel/user/driver_compat_windows_pe.c',
    'kernel/src/arch/x86_64/pe_format.c', 'kernel/user/driver_compat_code_cache.c',
    'kernel/user/driver_compat_windows_module.c', 'kernel/user/driver_compat_windows_shims.c')
& $Compiler @flags 'tests/windows_c_specific_handler_host_test.c' @sources '-o' $exe
if ($LASTEXITCODE -ne 0) { throw "host test compile failed: $LASTEXITCODE" }
& $exe
if ($LASTEXITCODE -ne 0) { throw "host model test failed: $LASTEXITCODE" }

if (Test-Path -LiteralPath $SampleDriver) {
    $audit = & python 'scripts/audit-windows-driver-imports.py' $SampleDriver `
        '--profile' 'nt_io_device_10_0_26100_9974' 2>&1
    if ($LASTEXITCODE -ne 0) { throw "import audit failed: $audit" }
    $line = ($audit | Where-Object { "$_" -match '__C_specific_handler:' }) | Select-Object -First 1
    if (-not $line -or "$line" -notmatch '^OK\s+ntoskrnl\.exe!__C_specific_handler:') {
        throw "Expected OK ntoskrnl.exe!__C_specific_handler in audit output, got: $audit"
    }
    Write-Output ($audit | Where-Object { "$_" -match 'imports;' })
    Write-Output $line
}
Write-Output 'C-specific-handler HOST fail-closed checks passed (not OS runtime evidence)'
