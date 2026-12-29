$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$out = 'build/virtio-input-host-test'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$compiler = (Get-Command gcc -ErrorAction Stop).Source

foreach ($test in @(
    @{ Source = 'tests/virtio_split_queue_host_test.c'; Name = 'split_queue' },
    @{ Source = 'tests/virtio_input_mouse_host_test.c'; Name = 'mouse_mapping' }
)) {
    $exe = Join-Path $out "$($test.Name).exe"
    & $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
        $test.Source '-o' $exe
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $exe
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
Write-Output 'PASS VirtIO-input host tests'
