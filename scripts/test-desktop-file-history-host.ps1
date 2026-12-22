$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_file_history_test.c' `
    '-o' 'build/tests/desktop-file-history-test.exe'
if ($LASTEXITCODE) { throw 'Desktop file history test compilation failed.' }
& 'build/tests/desktop-file-history-test.exe'
if ($LASTEXITCODE) { throw 'Desktop file history tests failed.' }
