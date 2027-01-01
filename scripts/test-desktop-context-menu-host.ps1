$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_context_menu_test.c' `
    '-o' 'build/tests/desktop-context-menu-test.exe'
if ($LASTEXITCODE) { throw 'Desktop context menu compilation failed.' }
& 'build/tests/desktop-context-menu-test.exe'
if ($LASTEXITCODE) { throw 'Desktop context menu tests failed.' }
