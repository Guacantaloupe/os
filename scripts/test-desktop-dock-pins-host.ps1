$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_dock_pins_test.c' `
    '-o' 'build/tests/desktop-dock-pins-test.exe'
if ($LASTEXITCODE) { throw 'Dock pins test compilation failed.' }
& 'build/tests/desktop-dock-pins-test.exe'
if ($LASTEXITCODE) { throw 'Dock pins tests failed.' }
