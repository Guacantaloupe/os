$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' '-I' 'kernel/include' `
    'tests/desktop_data_handlers_test.c' '-o' 'build/tests/desktop-data-handlers-test.exe'
if ($LASTEXITCODE) { throw 'Data handler test compilation failed.' }
& 'build/tests/desktop-data-handlers-test.exe'
if ($LASTEXITCODE) { throw 'Data handler test failed.' }
