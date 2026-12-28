param(
    [string]$Output = 'build/linux-drm-virtgpu-smoke.elf'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
& 'scripts/build-mlibc-linux-app.ps1' -Architecture 'x86_64' `
    -Source 'kernel/user/linux_drm_virtgpu_smoke.c' -Output $Output
if ($LASTEXITCODE) { exit $LASTEXITCODE }
