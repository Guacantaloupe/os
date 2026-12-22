$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = Join-Path $root 'build/lwext4-block-cache-host-test'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$compiler = (Get-Command gcc -ErrorAction Stop).Source
$exe = Join-Path $out 'lwext4_block_cache_host_test.exe'
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' '-DCONFIG_USE_DEFAULT_CFG=1' `
    "-I$(Join-Path $root 'third_party/lwext4/include')" `
    (Join-Path $root 'tests/lwext4_block_cache_host_test.c') '-o' $exe
if ($LASTEXITCODE) { throw 'Could not compile the lwext4 block cache test.' }
& $exe
if ($LASTEXITCODE) { throw 'The lwext4 block cache test failed.' }
