$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$outputDirectory = Join-Path $root 'build/linux-weak-import-loader-test'
$outputPath = Join-Path $outputDirectory 'linux_weak_import_loader_test.exe'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$compiler = Get-Command gcc -ErrorAction Stop
$arguments = @(
    '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
    '-ffunction-sections', '-fdata-sections',
    "-I$(Join-Path $root 'kernel/user')",
    (Join-Path $root 'kernel/user/driver_compat_elf64_loader.c'),
    (Join-Path $root 'tests/linux_weak_import_loader_test.c'),
    '-Wl,--gc-sections', '-o', $outputPath
)

Push-Location $root
try {
    & $compiler.Source @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Linux weak-import loader test compile failed with exit code $LASTEXITCODE"
    }
    & $outputPath
    if ($LASTEXITCODE -ne 0) {
        throw "Linux weak-import loader validation failed with exit code $LASTEXITCODE"
    }
    $dbtOutput = Join-Path $outputDirectory 'linux_percpu_dbt_test.exe'
    $dbtArguments = @(
        '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
        '-DTEST_REAL_DBT', '-ffunction-sections', '-fdata-sections',
        "-I$(Join-Path $root 'kernel/user')",
        "-I$(Join-Path $root 'kernel/include')",
        (Join-Path $root 'kernel/user/driver_compat_elf64_loader.c'),
        (Join-Path $root 'kernel/user/driver_compat_dbt.c'),
        (Join-Path $root 'tests/linux_weak_import_loader_test.c'),
        '-Wl,--gc-sections', '-o', $dbtOutput
    )
    & $compiler.Source @dbtArguments
    if ($LASTEXITCODE -ne 0) {
        throw "Linux per-CPU DBT test compile failed with exit code $LASTEXITCODE"
    }
    & $dbtOutput
    if ($LASTEXITCODE -ne 0) {
        throw "Linux per-CPU DBT validation failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}
