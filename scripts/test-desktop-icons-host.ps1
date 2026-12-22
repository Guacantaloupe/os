$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
$compiler = (Get-Command gcc -ErrorAction Stop).Source
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_icons_test.c' `
    '-o' 'build/tests/desktop-icons-test.exe'
if ($LASTEXITCODE) { throw 'Desktop icon test compilation failed.' }
& 'build/tests/desktop-icons-test.exe'
if ($LASTEXITCODE) { throw 'Desktop icon test failed.' }
