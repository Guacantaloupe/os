$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null

$tests = @(
    @{ Source = 'tests/gpu_info_abi_test.c'; Name = 'gpu-info-abi-test' },
    @{ Source = 'tests/gpu_capability_model_test.c'; Name = 'gpu-capability-model-test' },
    @{ Source = 'tests/gpu_lease_model_test.c'; Name = 'gpu-lease-model-test' },
    @{ Source = 'tests/gpu_compat_table_test.c'; Name = 'gpu-compat-table-test' },
    @{ Source = 'tests/gpu_status_page_test.c'; Name = 'gpu-status-page-test' }
)

foreach ($test in $tests) {
    $output = "build/tests/$($test.Name).exe"
    & $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' $test.Source '-o' $output
    if ($LASTEXITCODE) { throw "GPU foundation host test compilation failed: $($test.Source)" }
    & $output
    if ($LASTEXITCODE) { throw "GPU foundation host test failed: $($test.Name)" }
}

Write-Output 'GPU foundation host tests PASS'
