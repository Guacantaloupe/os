$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_launcher_sections_test.c' `
    '-o' 'build/tests/desktop-launcher-sections-test.exe'
if ($LASTEXITCODE) { throw 'Launcher sections test compilation failed.' }
& 'build/tests/desktop-launcher-sections-test.exe'
if ($LASTEXITCODE) { throw 'Launcher sections tests failed.' }
