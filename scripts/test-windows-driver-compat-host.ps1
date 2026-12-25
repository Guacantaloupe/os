param(
    [string]$OutputDirectory = 'build/windows-driver-compat-host-tests'
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build')) + [IO.Path]::DirectorySeparatorChar
$testDirectory = if ([IO.Path]::IsPathRooted($OutputDirectory)) {
    [IO.Path]::GetFullPath($OutputDirectory)
} else {
    [IO.Path]::GetFullPath((Join-Path $repoRoot $OutputDirectory))
}
if (-not $testDirectory.StartsWith($buildRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be inside the workspace build directory'
}
New-Item -ItemType Directory -Force -Path $testDirectory | Out-Null
$compiler = (Get-Command gcc -ErrorAction Stop).Source
$commonFlags = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
    '-Ikernel/user', '-Ikernel/include')
$dbt = 'kernel/user/driver_compat_dbt.c'
$peSources = @($dbt, 'kernel/user/driver_compat_windows_pe.c',
    'kernel/src/arch/x86_64/pe_format.c')
$cases = @(
    @{ Name = 'windows_storport_topology'; Test = 'tests/windows_storport_topology_host_test.c'; Sources = @() },
    @{ Name = 'windows_srb'; Test = 'tests/windows_srb_host_test.c'; Sources = @($dbt) },
    @{ Name = 'windows_pe_cookie'; Test = 'tests/driver_compat_windows_pe_cookie_host_test.c'; Sources = $peSources },
    @{ Name = 'windows_storport_pipeline'; Test = 'tests/windows_storport_pipeline_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_storport_dpc'; Test = 'tests/windows_storport_dpc_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_remove_lock'; Test = 'tests/windows_remove_lock_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_device_stack'; Test = 'tests/windows_device_stack_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_irp_allocation'; Test = 'tests/windows_irp_allocation_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_security_shims'; Test = 'tests/windows_security_shims_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_null_se_exports'; Test = 'tests/windows_null_se_exports_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_volume'; Test = 'tests/windows_volume_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') },
    @{ Name = 'windows_wdm_ioctl'; Test = 'tests/windows_wdm_ioctl_host_test.c';
       Sources = $peSources + @('kernel/user/driver_compat_code_cache.c',
           'kernel/user/driver_compat_windows_module.c',
           'kernel/user/driver_compat_windows_shims.c') }
)
Push-Location $repoRoot
try {
    foreach ($case in $cases) {
        $output = Join-Path $testDirectory ($case.Name + '.exe')
        & $compiler @commonFlags $case.Test @($case.Sources) '-o' $output
        if ($LASTEXITCODE -ne 0) { throw "$($case.Name) compilation failed: $LASTEXITCODE" }
        & $output
        if ($LASTEXITCODE -ne 0) { throw "$($case.Name) checks failed: $LASTEXITCODE" }
    }
} finally {
    Pop-Location
}
