$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/os_image_view_test.c' `
    '-o' 'build/tests/os-image-view-test.exe'
if ($LASTEXITCODE) { throw 'Image view test compilation failed.' }
& 'build/tests/os-image-view-test.exe'
if ($LASTEXITCODE) { throw 'Image view test failed.' }
