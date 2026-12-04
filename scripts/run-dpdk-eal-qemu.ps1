param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 1024,
    [ValidateRange(1, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

& 'scripts/build-dpdk-os-meson.ps1' -Architecture x86_64
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& 'scripts/build-dpdk-eal-smoke.ps1'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$previousValue = $env:OS_DPDK_EAL_QEMU_TEST
try {
    $env:OS_DPDK_EAL_QEMU_TEST = '1'
    & 'scripts/build-x86_64.ps1'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
} finally {
    if ($null -eq $previousValue) {
        Remove-Item Env:OS_DPDK_EAL_QEMU_TEST -ErrorAction SilentlyContinue
    } else {
        $env:OS_DPDK_EAL_QEMU_TEST = $previousValue
    }
}

& 'scripts/run-wayland-qemu.ps1' -WaylandOnly -RequireDpdkEal `
    -MemoryMiB $MemoryMiB -WaitSeconds $WaitSeconds
if ($LASTEXITCODE) { exit $LASTEXITCODE }
