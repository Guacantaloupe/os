param(
    [string]$DriverPath = 'C:\Windows\System32\drivers\stornvme.sys',
    [ValidateRange(20, 300)][int]$WaitSeconds = 90,
    [string]$KernelImage = 'esp/kernel.elf',
    [string]$QemuPath = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [string]$QemuFirmwarePath = 'C:\Program Files\qemu\share'
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot
$driverPath = [IO.Path]::GetFullPath($DriverPath)
$qemu = [IO.Path]::GetFullPath($QemuPath)
$firmware = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$baseBoot = [IO.Path]::GetFullPath('esp')
$outputTag = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$outputRoot = [IO.Path]::GetFullPath("build/windows-stornvme-qemu/verify-$outputTag")
$bootDirectory = Join-Path $outputRoot "boot-$outputTag"
$serialLog = Join-Path $outputRoot "qemu-$outputTag.log"
$stderrLog = Join-Path $outputRoot "qemu-$outputTag-stderr.log"
$runnerPath = Join-Path $outputRoot 'stornvme-runner.elf'
$manifestPath = Join-Path $outputRoot 'stornvme.manifest'

function Read-SerialLog([string]$Path) {
    $stream = [IO.File]::Open(
        $Path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream)
        try { return $reader.ReadToEnd() }
        finally { $reader.Dispose() }
    } finally {
        $stream.Dispose()
    }
}

foreach ($required in @($driverPath, $qemu, $firmware,
                         (Join-Path $baseBoot 'limine.conf'),
                         $KernelImage, 'esp/EFI/BOOT/BOOTX64.EFI',
                         'build/ext2-demo.img')) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required StorNVMe QEMU input is missing: $required"
    }
}
$fileVersion = (Get-Item -LiteralPath $driverPath).VersionInfo.FileVersion
if ($fileVersion -notmatch '^10\.0\.26100\.9974(?:\s|$)') {
    throw "StorNVMe test requires exact NT profile 10.0.26100.9974; got $fileVersion"
}
$sourceHash = (Get-FileHash -LiteralPath $driverPath -Algorithm SHA256).Hash.ToLowerInvariant()

& python 'scripts/audit-windows-driver-imports.py' $driverPath `
    --profile nt_io_device_10_0_26100_9974
if ($LASTEXITCODE) { throw 'StorNVMe import audit failed.' }

New-Item -ItemType Directory -Force -Path $outputRoot, $bootDirectory | Out-Null
& 'scripts/build-linux-smoke.ps1' -OutputDirectory (Join-Path $outputRoot 'smoke')
$linuxSmokeImage = Join-Path $outputRoot 'smoke/linux-smoke.elf'
& python 'scripts/package-windows-driver-compat.py' $driverPath `
    --target-isa x86_64 --target-nt-version 10.0.26100.9974 `
    --service-name stornvme --driver-id 65000 --driver-name StorNVMe `
    --pci-bus 2 --pci-device 0 --pci-function 0 `
    --mmio-bar 0 --mmio-offset-pages 0 --mmio-pages 2 `
    --dma-pages 128 --dma-address-bits 48 --block-device-id 2 `
    --output $runnerPath --manifest-output $manifestPath
if ($LASTEXITCODE) { throw 'StorNVMe runner packaging failed.' }
$stagePath = Join-Path $outputRoot 'stornvme-runner.staging.json'
$stage = Get-Content -LiteralPath $stagePath -Raw | ConvertFrom-Json
if ($stage.module_tag -cne 'driver:windows-compat-fde8' -or
    $stage.manifest_tag -cne 'manifest:driver:windows-compat-fde8' -or
    $stage.module_image.sha256 -cne $sourceHash) {
    throw 'StorNVMe staging identity/hash does not match the exact source image.'
}

if ($stage.module_image_tag -cne "driver-module:0000fde8:$sourceHash") {
    throw 'StorNVMe module tag does not match the source image.'
}
$bootConfig = Get-Content -LiteralPath (Join-Path $baseBoot 'limine.conf') -Raw
# Build a private boot configuration from the shared base. The test driver is
# appended below, so no driver entries are required in the shared ESP.
$requiredTags = @('user:root', 'user:supervisor', 'user:driver-control',
    'linux:smoke', 'osapp:hello', 'fs:fat-demo', 'fs:ext-demo',
    'driver:uart-echo', 'manifest:driver:uart-echo')
$pairs = [regex]::Matches($bootConfig,
    '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
foreach ($pair in $pairs) {
    if ($pair.Groups[1].Value.Trim() -notin $requiredTags) {
        $bootConfig = $bootConfig.Replace($pair.Value, '')
    }
}
$modulePaths = [regex]::Matches(
    $bootConfig, '(?m)^\s*(?:module_path|path):\s*boot\(\):/([^#\s]+)')
$copied = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)
foreach ($match in $modulePaths) {
    $relative = $match.Groups[1].Value
    if ($relative -match '(^|[/\\])\.\.([/\\]|$)' -or
        [IO.Path]::IsPathRooted($relative)) {
        throw "Unsafe Limine boot path: $relative"
    }
    if (-not $copied.Add($relative)) { continue }
    $source = if ($relative -eq 'linux-smoke.elf') { $linuxSmokeImage } elseif ($relative -eq 'kernel.elf') { $KernelImage } else {
        Join-Path $baseBoot $relative
    }
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Limine module is absent from the base boot image: $source"
    }
    $destination = Join-Path $bootDirectory $relative
    New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
    Copy-Item -LiteralPath $source -Destination $destination -Force
}
# The Limine module paths exclude its UEFI executable. Keep the boot manager
# in the isolated directory so this test never edits the shared ESP.
$efiSource = Join-Path $baseBoot 'EFI'
if (-not (Test-Path -LiteralPath $efiSource -PathType Container)) {
    throw "Base ESP is missing the Limine UEFI tree: $efiSource"
}
Copy-Item -LiteralPath $efiSource -Destination $bootDirectory -Recurse -Force
foreach ($file in @($stage.runner_file, $stage.manifest_file,
                     $stage.module_image.file)) {
    if ($file -cne [IO.Path]::GetFileName($file)) {
        throw "Unsafe staged StorNVMe file name: $file"
    }
    Copy-Item -LiteralPath (Join-Path $outputRoot $file) `
        -Destination (Join-Path $bootDirectory $file) -Force
}

$bootConfig = [regex]::Replace(
    $bootConfig,
    '(?m)^(\s*(?:module_path|path):\s*boot\(\):/[^#\s]+)#[0-9a-f]{128}', '$1')
$bootConfig = $bootConfig.TrimEnd() + "`n" + (@(
    "    module_path: boot():/$($stage.runner_file)",
    "    module_string: $($stage.module_tag)",
    "    module_path: boot():/$($stage.manifest_file)",
    "    module_string: $($stage.manifest_tag)",
    "    module_path: boot():/$($stage.module_image.file)",
    "    module_string: $($stage.module_image_tag)"
) -join "`n") + "`n"
foreach ($smoke in @(
    @('windows-pe-smoke.exe', 'windows:pe-smoke'),
    @('windows-pe-smoke-dll.dll', 'windows:pe-smoke-dll'),
    @('windows-pe-msvcrt-smoke.exe', 'windows:pe-msvcrt-smoke'),
    @('windows-pe-win32-smoke.exe', 'windows:pe-win32-smoke'),
    @('kernel32.dll', 'windows:kernel32'), @('msvcrt.dll', 'windows:msvcrt')
)) {
    $source = Join-Path $baseBoot $smoke[0]
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Required Windows smoke image is missing: $source"
    }
    Copy-Item -LiteralPath $source -Destination (Join-Path $bootDirectory $smoke[0]) -Force
    $bootConfig += "    module_path: boot():/$($smoke[0])`n    module_string: $($smoke[1])`n"
}
foreach ($tag in @($stage.module_tag, $stage.manifest_tag,
                   $stage.module_image_tag)) {
    if ($bootConfig -notmatch [regex]::Escape($tag)) {
        throw "Isolated QEMU config is missing StorNVMe tag $tag"
    }
}
$template = Join-Path $outputRoot "limine-$outputTag.conf"
$bootConfig | Set-Content -LiteralPath $template -Encoding ascii
& node 'scripts/make-limine-config.js' $template $bootDirectory `
    (Join-Path $bootDirectory 'limine.conf')
if ($LASTEXITCODE) { throw 'Isolated StorNVMe boot config generation failed.' }

$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $monitorPort = ([Net.IPEndPoint]$listener.LocalEndpoint).Port }
finally { $listener.Stop() }
$arguments = @(
    '-machine', 'q35', '-m', '512', '-smp', '4',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-drive', 'if=none,id=nvme-disk,format=raw,readonly=on,file=build/ext2-demo.img',
    '-device', 'nvme,id=nvme0,serial=osnvme0001,bus=rp2',
    '-device', 'nvme-ns,drive=nvme-disk,bus=nvme0,nsid=1',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
    '-drive', "format=raw,file=fat:rw:$bootDirectory",
    '-serial', "file:$serialLog", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown',
    '-monitor', "tcp:127.0.0.1:${monitorPort},server,nowait"
)
if ($QemuFirmwarePath) { $arguments += @('-L', $QemuFirmwarePath) }
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.WorkingDirectory = $repoRoot
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
$start.RedirectStandardError = $true
if ($start.PSObject.Properties.Name -contains 'ArgumentList') {
    foreach ($argument in $arguments) { [void]$start.ArgumentList.Add($argument) }
} else {
    $start.Arguments = ($arguments | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    }) -join ' '
}
$process = [Diagnostics.Process]::Start($start)
$stderrTask = $process.StandardError.ReadToEndAsync()
$deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
$serial = ''
try {
    while ([DateTime]::UtcNow -lt $deadline -and -not $process.HasExited) {
        if (Test-Path -LiteralPath $serialLog -PathType Leaf) {
            try { $serial = Read-SerialLog $serialLog }
            catch [IO.IOException] { $serial = '' }
            if ($serial -match 'KERNEL PANIC|HwFindAdapter .*failed|DriverEntry .*failed|windows driver runner exit status = [1-9]|Storport block endpoint registered') {
                break
            }
        }
        [void]$process.WaitForExit(250)
    }
} finally {
    if (-not $process.HasExited) {
        $process.Kill()
        $process.WaitForExit()
    }
    [IO.File]::WriteAllText($stderrLog, $stderrTask.GetAwaiter().GetResult())
}
if (Test-Path -LiteralPath $serialLog -PathType Leaf) {
    $serial = Read-SerialLog $serialLog
}
Write-Output "StorNVMe source version: $fileVersion"
Write-Output "StorNVMe source SHA-256: $sourceHash"
Write-Output "QEMU NVMe BDF: 02:00.0; BAR0 grant: first 2 pages; DMA: 128 pages, 48-bit"
Write-Output "Isolated boot directory: $bootDirectory"
Write-Output "Serial log: $serialLog"
Write-Output '--- QEMU serial tail ---'
$serial -split "`r?`n" | Select-Object -Last 100
Write-Output '--- QEMU stderr tail ---'
Get-Content -LiteralPath $stderrLog -Tail 40
if ($serial -match 'KERNEL PANIC|HwFindAdapter .*failed|DriverEntry .*failed|windows driver runner exit status = [1-9]' -or
    $serial -notmatch 'windows-driver-compat: Storport block endpoint registered') {
    throw "StorNVMe did not register its block endpoint. Serial log: $serialLog"
}
Write-Output 'PASS StorNVMe initialized and registered a block endpoint in QEMU. Block I/O was not tested.'
