$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    '-Ikernel/include' 'tests/settings_modern_ui_test.c' `
    '-o' 'build/tests/settings-modern-ui-test.exe'
if ($LASTEXITCODE) { throw 'Modern Settings host test compilation failed.' }
& 'build/tests/settings-modern-ui-test.exe'
if ($LASTEXITCODE) { throw 'Modern Settings host tests failed.' }
