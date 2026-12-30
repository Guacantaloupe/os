$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' `
    'tests/desktop_start_menu_test.c' '-o' 'build/tests/desktop-start-menu-test.exe'
if ($LASTEXITCODE) { throw 'Windows-style Start menu host test compilation failed.' }
& 'build/tests/desktop-start-menu-test.exe'
if ($LASTEXITCODE) { throw 'Windows-style Start menu host tests failed.' }
