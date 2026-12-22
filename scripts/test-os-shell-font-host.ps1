$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/os_shell_font_test.c' `
    '-o' 'build/tests/os-shell-font-test.exe'
if ($LASTEXITCODE) { throw 'OS shell font test compilation failed.' }
& 'build/tests/os-shell-font-test.exe'
if ($LASTEXITCODE) { throw 'OS shell font test failed.' }
