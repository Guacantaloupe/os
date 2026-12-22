$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$outputDirectory = Join-Path $root 'build/linux-driver-shim-host-test'
$outputPath = Join-Path $outputDirectory 'linux_driver_shim_host_test.exe'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
$compiler = Get-Command gcc -ErrorAction Stop
$arguments = @(
    '-std=c11', '-O2', '-s', '-pipe', '-Wall', '-Wextra', '-Werror',
    '-ffunction-sections', '-fdata-sections',
    '-DOS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE=5',
    '-DOS_LINUX_DRIVER_MMIO_PROFILE_ENABLE=1',
    '-DOS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE=6',
    '-DOS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE=7',
    '-DOS_LINUX_DRIVER_DMA_ADDRESS_BITS=48',
    "-I$(Join-Path $root 'kernel/include')",
    "-I$(Join-Path $root 'kernel/user')",
    (Join-Path $root 'kernel/user/driver_compat_dbt.c'),
    (Join-Path $root 'kernel/user/driver_compat_code_cache.c'),
    (Join-Path $root 'kernel/user/driver_compat_elf64_loader.c'),
    (Join-Path $root 'kernel/user/driver_compat_linux_weak_absence.c'),
    (Join-Path $root 'kernel/user/driver_compat_sha256.c'),
    (Join-Path $root 'kernel/user/driver_compat_linux_netdev_bridge.c'),
    (Join-Path $root 'tests/linux_driver_shim_host_test.c'),
    '-Wl,--gc-sections', '-o', $outputPath
)
Push-Location $root
try {
    & $compiler.Source @arguments
    if ($LASTEXITCODE -ne 0) { throw "Driver shim test compile failed: $LASTEXITCODE" }
    & $outputPath
    if ($LASTEXITCODE -ne 0) { throw "Driver shim test failed: $LASTEXITCODE" }
} finally {
    Pop-Location
}
