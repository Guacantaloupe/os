param(
    [string]$BaseEsp = 'build/aarch64-robust-query/esp-aarch64',
    [string]$RunnerPackage = 'build/windows-null-runner-query-aarch64',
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
$clientSource = Join-Path $root 'kernel/user/windows_driver_io_test.c'
$clientConfig = Join-Path $root 'config/driver-windows-null-io-test.json'
$linkerScript = Join-Path $root 'kernel/user/user_aarch64.ld'
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
foreach ($required in @($base, $firmwarePath, $runner, $manifest, $driverImage,
                        $clientSource, $clientConfig, $linkerScript, $clang, $linker)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required AArch64 Windows driver test input is missing: $required"
    }
}
foreach ($tool in @('scripts/make-limine-config.js', 'scripts/make-driver-manifest.js')) {
    $toolPath = Join-Path $root $tool
    if (-not (Test-Path -LiteralPath $toolPath)) {
        throw "Required AArch64 Windows driver test tool is missing: $toolPath"
    }
}
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/aarch64-windows-null-qemu/$label"
$esp = Join-Path $run 'esp-aarch64'
$log = Join-Path $run 'serial.log'
New-Item -ItemType Directory -Force -Path $run | Out-Null
Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $runner -Destination (Join-Path $esp $staging.runner_file) -Force
Copy-Item -LiteralPath $manifest -Destination (Join-Path $esp $staging.manifest_file) -Force
Copy-Item -LiteralPath $driverImage -Destination (Join-Path $esp $staging.module_image_source) -Force
$ioConfig = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json
$ioObject = Join-Path $run 'windows-null-io-test.o'
$ioElf = Join-Path $run 'windows-null-io-test.elf'
$ioManifest = Join-Path $run 'windows-null-io-test.manifest'
& $clang '--target=aarch64-unknown-none' '-std=c11' '-O2' '-g' `
    '-Wall' '-Wextra' '-Werror' '-ffreestanding' '-fno-stack-protector' `
    '-fno-pic' '-mcmodel=small' '-nostdlib' '-Ikernel/include' `
    '-c' $clientSource '-o' $ioObject
if ($LASTEXITCODE) { throw 'AArch64 Windows driver IO client compilation failed.' }
& $linker '-T' $linkerScript '-o' $ioElf $ioObject
if ($LASTEXITCODE) { throw 'AArch64 Windows driver IO client link failed.' }
node scripts/make-driver-manifest.js --arch aarch64 $clientConfig $ioManifest
if ($LASTEXITCODE) { throw 'AArch64 Windows driver IO client manifest generation failed.' }
Copy-Item -LiteralPath $ioElf -Destination (Join-Path $esp 'windows-null-io-test.elf') -Force
Copy-Item -LiteralPath $ioManifest -Destination (Join-Path $esp 'windows-null-io-test.manifest') -Force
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
    "module_string: $($staging.module_image_tag)",
    "module_path: boot():/windows-null-io-test.elf",
    "module_string: $($ioConfig.image_module)",
    "module_path: boot():/windows-null-io-test.manifest",
    "module_string: manifest:$($ioConfig.image_module)"
) -join "`n"
[IO.File]::WriteAllText(
    (Join-Path $run 'limine-template.conf'),
    $template.TrimEnd() + "`n" + $extra + "`n",
    [Text.Encoding]::ASCII)
$templatePath = Join-Path $run 'limine-template.conf'
node scripts/make-limine-config.js $templatePath $esp $config
if ($LASTEXITCODE) { throw 'AArch64 Windows driver Limine hash generation failed.' }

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
$markers = @(
    'aarch64 driver stop test: PASS',
    'windows-driver-compat: DriverEntry completed; guest isolated',
    'windows-driver-compat: endpoint request service active',
    'windows driver endpoint IO test: PASS',
    'M11-OK')
$badPatterns = @(
    'windows driver guest fault',
    'windows driver runner exit status',
    'windows driver endpoint IO test: FAIL',
    'a64-driver-manager: start failed',
    'aarch64 driver stop test: FAIL',
    'AArch64 Linux getcpu and robust-list compatibility: FAIL',
    'AArch64 Linux robust-list exit cleanup: FAIL',
    'AArch64 Linux prctl compatibility: FAIL',
    'KERNEL PANIC')
function Test-Bad([string]$text) {
    foreach ($pattern in $badPatterns) {
        if ($text.Contains($pattern)) { return $true }
    }
    return $false
}
try {
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    $bad = $false
    $all = $false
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
    Write-Output "driver_entry_seen=$($text.Contains('windows-driver-compat: DriverEntry completed; guest isolated')) endpoint_seen=$($text.Contains('windows-driver-compat: endpoint request service active')) io_seen=$($text.Contains('windows driver endpoint IO test: PASS')) m11_seen=$($text.Contains('M11-OK')) pl031_test_seen=$($text.Contains('aarch64 driver stop test: PASS')) all=$all bad=$bad"
    if ($bad -or -not $all) {
        throw "AArch64 Windows Null.sys runner did not pass; inspect $log"
    }
    Write-Output "AArch64-host Windows Null.sys runner and endpoint IO QEMU PASS; serial log: $log"
} finally {
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}
