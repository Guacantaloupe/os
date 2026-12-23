$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_file_icons_test.c' `
    '-o' 'build/tests/desktop-file-icons-test.exe'
if ($LASTEXITCODE) { throw 'Desktop file icon compilation failed.' }
& 'build/tests/desktop-file-icons-test.exe'
if ($LASTEXITCODE) { throw 'Desktop file icon tests failed.' }
