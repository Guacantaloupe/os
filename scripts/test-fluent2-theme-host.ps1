$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/fluent2_theme_test.c' `
    '-o' 'build/tests/fluent2-theme-test.exe' '-lm'
if ($LASTEXITCODE) { throw 'Fluent 2 theme test compilation failed.' }
& 'build/tests/fluent2-theme-test.exe'
if ($LASTEXITCODE) { throw 'Fluent 2 theme test failed.' }
