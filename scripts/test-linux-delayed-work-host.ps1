$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$outputDirectory = Join-Path $root 'build/linux-delayed-work-host-test'
$outputPath = Join-Path $outputDirectory 'driver_compat_linux_delayed_work_host_test.exe'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$compiler = Get-Command gcc -ErrorAction Stop
$arguments = @(
    '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
    '-ffunction-sections', '-fdata-sections',
    '-DOS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE=5',
    '-DOS_LINUX_DRIVER_MMIO_PROFILE_ENABLE=1',
    '-DDRIVER_COMPAT_LINUX_HOST_TEST=1',
    '-DDRIVER_COMPAT_LINUX_TIMER_TEST=1',
    '-DDRIVER_COMPAT_LINUX_RANDOM_TEST=1',
    "-I$(Join-Path $root 'kernel/include')",
    "-I$(Join-Path $root 'kernel/user')",
    (Join-Path $root 'kernel/user/driver_compat_dbt.c'),
    (Join-Path $root 'kernel/user/driver_compat_code_cache.c'),
    (Join-Path $root 'kernel/user/driver_compat_elf64_loader.c'),
    (Join-Path $root 'kernel/user/driver_compat_linux_shims.c'),
    (Join-Path $root 'kernel/user/driver_compat_linux_weak_absence.c'),
    (Join-Path $root 'kernel/user/driver_compat_sha256.c'),
    (Join-Path $root 'kernel/user/driver_compat_linux_netdev_bridge.c'),
    (Join-Path $root 'tests/driver_compat_linux_delayed_work_host_test.c'),
    '-Wl,--gc-sections', '-o', $outputPath
)

Push-Location $root
try {
    & $compiler.Source @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Linux delayed-work host test compile failed with exit code $LASTEXITCODE"
    }
    & $outputPath
    if ($LASTEXITCODE -ne 0) {
        throw "Linux delayed-work validation failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}
