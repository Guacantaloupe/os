$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/os_bmp24_test.c' `
    '-o' 'build/tests/os-bmp24-test.exe'
if ($LASTEXITCODE) { throw 'BMP test compilation failed.' }
& 'build/tests/os-bmp24-test.exe'
if ($LASTEXITCODE) { throw 'BMP tests failed.' }
