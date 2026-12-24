$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_recent_apps_test.c' `
    '-o' 'build/tests/desktop-recent-apps-test.exe'
if ($LASTEXITCODE) { throw 'Recent apps test compilation failed.' }
& 'build/tests/desktop-recent-apps-test.exe'
if ($LASTEXITCODE) { throw 'Recent apps tests failed.' }
