$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root 'build/desktop-installed-catalog-test'
New-Item -ItemType Directory -Force $directory | Out-Null
$compiler = Get-Command gcc -ErrorAction Stop
foreach ($name in @('app_manager_identity_test', 'desktop_installed_catalog_test')) {
    $output = Join-Path $directory "$name.exe"
    & $compiler.Source -std=c11 -O2 -Wall -Wextra -Werror "-I$(Join-Path $root 'kernel/include')" `
        (Join-Path $root "tests/$name.c") -o $output
    if ($LASTEXITCODE) { throw "$name compilation failed" }
    & $output
    if ($LASTEXITCODE) { throw "$name failed" }
}
