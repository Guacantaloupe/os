$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    '-Ikernel/include' '-Ikernel/user' 'tests/desktop_language_host_test.c' `
    '-o' 'build/tests/desktop-language-host-test.exe'
if ($LASTEXITCODE) { throw 'Desktop language host test compilation failed.' }
& 'build/tests/desktop-language-host-test.exe'
if ($LASTEXITCODE) { throw 'Desktop language host tests failed.' }
