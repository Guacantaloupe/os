$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$outputDirectory = Join-Path $root 'build/driver-compat-dbt-host-tests'
$outputPath = Join-Path $outputDirectory 'driver_compat_dbt_host_test.exe'

New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$compiler = Get-Command gcc -ErrorAction Stop
$arguments = @(
    '-std=c11',
    '-O2',
    '-Wall',
    '-Wextra',
    '-Werror',
    "-I$(Join-Path $root 'kernel/include')",
    "-I$(Join-Path $root 'kernel/user')",
    (Join-Path $root 'kernel/user/driver_compat_dbt.c'),
    (Join-Path $root 'tests/driver_compat_dbt_host_test.c'),
    '-o',
    $outputPath
)

Push-Location $root
try {
    & $compiler.Source @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "DBT host test compile failed with exit code $LASTEXITCODE"
    }

    & $outputPath
    if ($LASTEXITCODE -ne 0) {
        throw "DBT host validation failed with exit code $LASTEXITCODE"
    }
}
finally {
    Pop-Location
}
