$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' '-Ikernel/include' `
    'tests/process_metrics_snapshot_test.c' `
    '-o' 'build/tests/process-metrics-snapshot-test.exe'
if ($LASTEXITCODE) { throw 'Process metrics snapshot test compilation failed.' }
& 'build/tests/process-metrics-snapshot-test.exe'
if ($LASTEXITCODE) { throw 'Process metrics snapshot tests failed.' }
