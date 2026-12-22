$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_launcher_search_test.c' `
    '-o' 'build/tests/desktop-launcher-search-test.exe'
if ($LASTEXITCODE) { throw 'Desktop launcher search test compilation failed.' }
& 'build/tests/desktop-launcher-search-test.exe'
if ($LASTEXITCODE) { throw 'Desktop launcher search tests failed.' }
