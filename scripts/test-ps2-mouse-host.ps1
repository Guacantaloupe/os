$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/ps2_mouse_test.c' `
    '-o' 'build/tests/ps2-mouse-test.exe'
if ($LASTEXITCODE) { throw 'PS/2 mouse test compilation failed.' }
& 'build/tests/ps2-mouse-test.exe'
if ($LASTEXITCODE) { throw 'PS/2 mouse test failed.' }
