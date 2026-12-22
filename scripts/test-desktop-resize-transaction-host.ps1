$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_resize_transaction_test.c' '-o' 'build/tests/desktop-resize-transaction-test.exe'
if ($LASTEXITCODE) { throw 'Resize transaction test compilation failed.' }
& 'build/tests/desktop-resize-transaction-test.exe'
if ($LASTEXITCODE) { throw 'Resize transaction test failed.' }
