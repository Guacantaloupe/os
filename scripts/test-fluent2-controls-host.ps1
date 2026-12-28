$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/fluent2_controls_test.c' `
    '-o' 'build/tests/fluent2-controls-test.exe'
if ($LASTEXITCODE) { throw 'Fluent 2 controls test compilation failed.' }
& 'build/tests/fluent2-controls-test.exe'
if ($LASTEXITCODE) { throw 'Fluent 2 controls test failed.' }
