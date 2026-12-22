$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_shortcuts_test.c' `
    '-o' 'build/tests/desktop-shortcuts-test.exe'
if ($LASTEXITCODE) { throw 'Desktop shortcut test compilation failed.' }
& 'build/tests/desktop-shortcuts-test.exe'
if ($LASTEXITCODE) { throw 'Desktop shortcut tests failed.' }
