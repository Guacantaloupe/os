$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_window_layout_test.c' `
    '-o' 'build/tests/desktop-window-layout-test.exe'
if ($LASTEXITCODE) { throw 'Window layout test compilation failed.' }
& 'build/tests/desktop-window-layout-test.exe'
if ($LASTEXITCODE) { throw 'Window layout test failed.' }
