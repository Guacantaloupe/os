$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/gpu_3d_abi_test.c' `
    '-o' 'build/tests/gpu-3d-abi-test.exe'
if ($LASTEXITCODE) { throw 'GPU 3D ABI test compilation failed.' }
& 'build/tests/gpu-3d-abi-test.exe'
if ($LASTEXITCODE) { throw 'GPU 3D ABI test failed.' }
