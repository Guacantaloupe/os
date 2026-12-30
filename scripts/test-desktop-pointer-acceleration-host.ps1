$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_pointer_acceleration_test.c' '-o' 'build/tests/desktop-pointer-acceleration-test.exe'
if ($LASTEXITCODE) { throw 'Pointer acceleration test compilation failed.' }
& 'build/tests/desktop-pointer-acceleration-test.exe'
if ($LASTEXITCODE) { throw 'Pointer acceleration test failed.' }
