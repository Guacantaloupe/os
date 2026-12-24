param(
    [string]$BaseEsp = 'build/aarch64-robust-query/esp-aarch64',
    [string]$RunnerPackage = 'build/windows-volume-runner-current-aarch64',
    [string]$Firmware = 'build/aarch64-getcpu/edk2-aarch64-code.fd',
    [ValidateRange(60, 600)][int]$WaitSeconds = 300
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$package = (Resolve-Path -LiteralPath $RunnerPackage).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$stagingFile = Get-ChildItem -LiteralPath $package -Filter '*-runner.staging.json' -File |
    Select-Object -First 1
if (-not $stagingFile) {
    throw "No Windows driver staging JSON found in $package"
}
$staging = Get-Content -LiteralPath $stagingFile.FullName -Raw | ConvertFrom-Json
$runner = Join-Path $package $staging.runner_file
$manifest = Join-Path $package $staging.manifest_file
$driverImage = Join-Path $package $staging.module_image_source
foreach ($required in @($base, $firmwarePath, $runner, $manifest, $driverImage)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required AArch64 Windows volume driver test input is missing: $required"
    }
}
$limineTool = Join-Path $root 'scripts/make-limine-config.js'
if (-not (Test-Path -LiteralPath $limineTool)) {
    throw "Required AArch64 Windows volume driver test tool is missing: $limineTool"
}
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/aarch64-windows-volume-qemu/$label"
$esp = Join-Path $run 'esp-aarch64'
$log = Join-Path $run 'serial.log'
New-Item -ItemType Directory -Force -Path $run | Out-Null
$stopTestDirectory = Join-Path $run 'driver-stop-test'
& (Join-Path $root 'scripts/build-aarch64-driver-stop-test.ps1') `
    -OutputDirectory $stopTestDirectory
if ($LASTEXITCODE) { throw 'AArch64 driver-stop test build failed.' }
$stopTestImage = Join-Path $stopTestDirectory 'aarch64-driver-stop-test.elf'
if (-not (Test-Path -LiteralPath $stopTestImage -PathType Leaf)) {
    throw "AArch64 driver-stop test build output is missing: $stopTestImage"
}
Set-Location $root
Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $runner -Destination (Join-Path $esp $staging.runner_file) -Force
Copy-Item -LiteralPath $manifest -Destination (Join-Path $esp $staging.manifest_file) -Force
Copy-Item -LiteralPath $driverImage -Destination (Join-Path $esp $staging.module_image_source) -Force
Copy-Item -LiteralPath $stopTestImage -Destination (Join-Path $esp 'aarch64-driver-stop-test.elf') -Force
$config = Join-Path $esp 'limine.conf'
$text = [IO.File]::ReadAllText($config)
$template = [regex]::Replace(
    $text,
    '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
    '$1$2')
$extra = @(
    "module_path: boot():/$($staging.runner_file)",
    "module_string: $($staging.module_tag)",
    "module_path: boot():/$($staging.manifest_file)",
    "module_string: $($staging.manifest_tag)",
    "module_path: boot():/$($staging.module_image_source)",
    "module_string: $($staging.module_image_tag)"
) -join "`n"
[IO.File]::WriteAllText(
    (Join-Path $run 'limine-template.conf'),
    $template.TrimEnd() + "`n" + $extra + "`n",
    [Text.Encoding]::ASCII)
node scripts/make-limine-config.js (Join-Path $run 'limine-template.conf') $esp $config
if ($LASTEXITCODE) { throw 'AArch64 Windows volume driver Limine hash generation failed.' }

function Read-Shared([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open(
        $path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
$qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
$arguments = @(
    '-machine', 'virt,gic-version=2,iommu=smmuv3', '-cpu', 'cortex-a72', '-m', '512',
    '-smp', '1', '-device', 'ramfb,id=video0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
    '-drive', "format=raw,file=fat:rw:$esp",
    '-serial', "file:$log", '-display', 'none', '-monitor', 'none',
    '-no-reboot', '-no-shutdown')
$process = Start-Process -FilePath $qemu -ArgumentList $arguments -PassThru -WindowStyle Hidden
$driverId = [uint32]$staging.driver_id
$markers = @(
    'aarch64 driver stop test: PASS',
    'aarch64 driver stop test: volume starting',
    'aarch64 driver stop test: volume STOP accepted',
    'aarch64 driver stop test: volume RESTART accepted',
    'aarch64 driver stop test: volume CYCLE complete',
    'aarch64 driver stop test: volume PASS',
    "a64-driver-manager: accepted manifest:$($staging.module_tag) (id $driverId)",
    'windows driver cookie setup result = 1',
    'windows-driver-compat: DriverEntry completed; guest isolated',
    'windows-driver-compat: endpoint request service active',
    'M11-OK')
$badPatterns = @(
    'KERNEL PANIC',
    'windows driver guest fault',
    'a64-driver-manager: start failed',
    'a64-driver-manager: launch failed',
    'aarch64 driver stop test: FAIL',
    'AArch64 Linux getcpu and robust-list compatibility: FAIL',
    'AArch64 Linux robust-list exit cleanup: FAIL',
    'AArch64 Linux prctl compatibility: FAIL')
function Test-Bad([string]$text) {
    foreach ($pattern in $badPatterns) {
        if ($text.Contains($pattern)) { return $true }
    }
    if ($text -match 'windows driver runner exit status = (?!0\b)\d+') {
        return $true
    }
    return $false
}
try {
    $bad = $false
    $all = $false
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $text = Read-Shared $log
        if (Test-Bad $text) { $bad = $true; break }
        $all = $true
        foreach ($marker in $markers) {
            if (-not $text.Contains($marker)) { $all = $false; break }
        }
        if ($all) { break }
        if ($process.HasExited) { break }
    }
    Start-Sleep -Seconds 2
    $text = Read-Shared $log
    if (Test-Bad $text) { $bad = $true }
    $all = $true
    foreach ($marker in $markers) {
        if (-not $text.Contains($marker)) { $all = $false }
    }
    Write-Output "accepted_seen=$($text.Contains('accepted manifest:driver:windows-volume')) cookie_seen=$($text.Contains('windows driver cookie setup result = 1')) driver_entry_seen=$($text.Contains('windows-driver-compat: DriverEntry completed; guest isolated')) endpoint_seen=$($text.Contains('windows-driver-compat: endpoint request service active')) m11_seen=$($text.Contains('M11-OK')) pl031_test_seen=$($text.Contains('aarch64 driver stop test: PASS')) volume_empty_seen=$($text.Contains('aarch64 driver stop test: volume absent')) volume_stop_seen=$($text.Contains('aarch64 driver stop test: volume STOP accepted')) volume_restart_seen=$($text.Contains('aarch64 driver stop test: volume RESTART accepted')) volume_pass_seen=$($text.Contains('aarch64 driver stop test: volume PASS')) all=$all bad=$bad"
    if ($bad -or -not $all) {
        throw "AArch64-host Windows volume.sys runner did not pass; inspect $log"
    }
    Write-Output "AArch64-host Windows volume.sys runner QEMU PASS; serial log: $log"
} finally {
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}
