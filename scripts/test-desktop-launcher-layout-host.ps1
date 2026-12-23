$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' `
    'tests/desktop_launcher_layout_test.c' '-o' 'build/tests/desktop-launcher-layout-test.exe'
if ($LASTEXITCODE) { throw 'Launcher layout test compilation failed.' }
& 'build/tests/desktop-launcher-layout-test.exe'
if ($LASTEXITCODE) { throw 'Launcher layout test failed.' }
