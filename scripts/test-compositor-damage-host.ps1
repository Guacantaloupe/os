$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/compositor_damage_test.c' `
    '-o' 'build/tests/compositor-damage-test.exe'
if ($LASTEXITCODE) { throw 'Compositor damage test compilation failed.' }
& 'build/tests/compositor-damage-test.exe'
if ($LASTEXITCODE) { throw 'Compositor damage test failed.' }
