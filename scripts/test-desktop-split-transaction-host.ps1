$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' `
    'tests/desktop_split_transaction_test.c' '-o' 'build/tests/desktop-split-transaction-test.exe'
if ($LASTEXITCODE) { throw 'Split transaction test compilation failed.' }
& 'build/tests/desktop-split-transaction-test.exe'
if ($LASTEXITCODE) { throw 'Split transaction test failed.' }
