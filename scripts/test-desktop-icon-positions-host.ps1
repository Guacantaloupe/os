$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_icon_positions_test.c' `
    '-o' 'build/tests/desktop-icon-positions-test.exe'
if ($LASTEXITCODE) { throw 'Desktop icon position compilation failed.' }
& 'build/tests/desktop-icon-positions-test.exe'
if ($LASTEXITCODE) { throw 'Desktop icon position tests failed.' }

& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_icon_layout_test.c' `
    '-o' 'build/tests/desktop-icon-layout-test.exe'
if ($LASTEXITCODE) { throw 'Desktop icon layout compilation failed.' }
& 'build/tests/desktop-icon-layout-test.exe'
if ($LASTEXITCODE) { throw 'Desktop icon layout tests failed.' }
