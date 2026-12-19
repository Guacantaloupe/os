$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$outputDirectory = Join-Path $root 'build/linux-weak-absence-proof-test'
$outputPath = Join-Path $outputDirectory 'linux_weak_absence_proof_test.exe'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$compiler = Get-Command gcc -ErrorAction Stop
$arguments = @(
    '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
    "-I$(Join-Path $root 'kernel/user')",
    (Join-Path $root 'kernel/user/driver_compat_sha256.c'),
    (Join-Path $root 'kernel/user/driver_compat_linux_weak_absence.c'),
    (Join-Path $root 'tests/driver_compat_linux_weak_absence_host_test.c'),
    '-o', $outputPath
)

Push-Location $root
try {
    & $compiler.Source @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Linux weak-absence proof compile failed: $LASTEXITCODE"
    }
    & $outputPath
    if ($LASTEXITCODE -ne 0) {
        throw "Linux weak-absence proof validation failed: $LASTEXITCODE"
    }
} finally {
    Pop-Location
}
