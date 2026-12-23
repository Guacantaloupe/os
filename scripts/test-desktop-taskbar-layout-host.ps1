$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' `
    'tests/desktop_taskbar_layout_test.c' '-o' 'build/tests/desktop-taskbar-layout-test.exe'
if ($LASTEXITCODE) { throw 'Taskbar layout test compilation failed.' }
& 'build/tests/desktop-taskbar-layout-test.exe'
if ($LASTEXITCODE) { throw 'Taskbar layout test failed.' }
