param(
    [string]$BuildDirectory = 'build/lwext4-inode-stat-host'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = [IO.Path]::GetFullPath((Join-Path $root $BuildDirectory))
$cmakeRoot = Join-Path $out 'cmake'
New-Item -ItemType Directory -Force -Path $out | Out-Null

$cmake = (Get-Command cmake -ErrorAction Stop).Source
$gcc = (Get-Command gcc -ErrorAction Stop).Source

& $cmake -S (Join-Path $root 'scripts/lwext4-journal-image') -B $cmakeRoot -G Ninja `
    '-DCMAKE_POLICY_VERSION_MINIMUM=3.5' "-DCMAKE_C_COMPILER=$gcc"
if ($LASTEXITCODE -ne 0) { throw 'Could not configure the host lwext4 build.' }
& $cmake --build $cmakeRoot --target lwext4
if ($LASTEXITCODE -ne 0) { throw 'Could not build the host lwext4 library.' }

$lib = Join-Path $cmakeRoot 'lwext4/src/liblwext4.a'
$source = Join-Path $root 'tests/lwext4_file_inode_stat_host_test.c'
$exe = Join-Path $out 'lwext4_file_inode_stat_host_test.exe'
& $gcc '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' '-DCONFIG_USE_DEFAULT_CFG=0' `
    "-I$(Join-Path $root 'third_party/lwext4/include')" `
    "-I$(Join-Path $cmakeRoot 'lwext4/include')" `
    $source $lib '-o' $exe
if ($LASTEXITCODE -ne 0) { throw 'Could not compile the lwext4 inode-stat host test.' }
& $exe
if ($LASTEXITCODE -ne 0) { throw 'The lwext4 inode-stat host test failed.' }
