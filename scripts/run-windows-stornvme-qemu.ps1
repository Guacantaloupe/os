param(
    [string]$DriverPath = 'C:\Windows\System32\drivers\stornvme.sys',
    [ValidateRange(20, 300)][int]$WaitSeconds = 90,
    [string]$KernelImage = 'esp/kernel.elf',
    [string]$ReuseBootArtifacts = '',
    [switch]$ProbeOpaqueFeatureFlags,
    [switch]$ProbeMsixRoutes,
    [switch]$NativeDbt,
    [switch]$TraceNvme,
    [switch]$TraceNvmeErrors,
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(1, 64)][int]$NvmeIoQueues = 4,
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
if ($ReuseBootArtifacts) {
    $reuseRoot = [IO.Path]::GetFullPath('build/windows-stornvme-qemu')
    $ReuseBootArtifacts = [IO.Path]::GetFullPath($ReuseBootArtifacts)
    if (-not $ReuseBootArtifacts.StartsWith($reuseRoot + [IO.Path]::DirectorySeparatorChar,
            [StringComparison]::OrdinalIgnoreCase) -or
        -not (Test-Path -LiteralPath $ReuseBootArtifacts -PathType Container)) {
        throw 'ReuseBootArtifacts must name an isolated StorNVMe boot directory.'
    }
}
function Copy-BootArtifact([string]$Source, [string]$Relative, [string]$Destination) {
    if ($ReuseBootArtifacts) {
        $candidate = Join-Path $ReuseBootArtifacts $Relative
        if ((Test-Path -LiteralPath $candidate -PathType Leaf) -and
            -not ((Get-Item -LiteralPath $candidate).Attributes -band [IO.FileAttributes]::ReparsePoint) -and
            (Get-FileHash -LiteralPath $candidate -Algorithm SHA256).Hash -eq
                (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash) {
            try {
                New-Item -ItemType HardLink -Path $Destination -Target $candidate -ErrorAction Stop | Out-Null
                return
            } catch { }
        }
    }
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}
function Copy-GeneratedArtifact([string]$Source, [string]$Destination) {
    $buildRoot = [IO.Path]::GetFullPath('build') + [IO.Path]::DirectorySeparatorChar
    $fullSource = [IO.Path]::GetFullPath($Source)
    if ($ReuseBootArtifacts -and $fullSource.StartsWith($buildRoot,
            [StringComparison]::OrdinalIgnoreCase) -and
        -not ((Get-Item -LiteralPath $fullSource).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        try {
            New-Item -ItemType HardLink -Path $Destination -Target $fullSource -ErrorAction Stop | Out-Null
            return
        } catch { }
    }
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}
& 'scripts/build-linux-smoke.ps1' -OutputDirectory (Join-Path $outputRoot 'smoke')
$linuxSmokeImage = Join-Path $outputRoot 'smoke/linux-smoke.elf'
$probeArguments = @('--trace-stornvme')
if ($ProbeOpaqueFeatureFlags) { $probeArguments += '--probe-opaque-storport-features' }
if ($ProbeMsixRoutes) { $probeArguments += '--probe-storport-msix-routes' }
if ($NativeDbt) { $probeArguments += '--native-dbt' }
& python 'scripts/package-windows-driver-compat.py' $driverPath `
    --target-isa x86_64 --target-nt-version 10.0.26100.9974 `
    --service-name stornvme --driver-id 65000 --driver-name StorNVMe `
    --pci-bus 2 --pci-device 0 --pci-function 0 `
    --mmio-bar 0 --mmio-offset-pages 0 --mmio-pages 2 `
    --dma-pages 128 --dma-address-bits 48 --block-device-id 2 `
    --output $runnerPath --manifest-output $manifestPath @probeArguments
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
    if ($relative -in @('kernel.elf', 'linux-smoke.elf')) {
        Copy-GeneratedArtifact $source $destination
    } else {
        Copy-BootArtifact $source $relative $destination
    }
}
# The Limine module paths exclude its UEFI executable. Keep the boot manager
# in the isolated directory so this test never edits the shared ESP.
$efiSource = Join-Path $baseBoot 'EFI'
if (-not (Test-Path -LiteralPath $efiSource -PathType Container)) {
    throw "Base ESP is missing the Limine UEFI tree: $efiSource"
}
foreach ($efiFile in Get-ChildItem -LiteralPath $efiSource -Recurse -File) {
    if ($efiFile.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "UEFI boot artifact must be a regular file: $($efiFile.FullName)"
    }
    $relative = $efiFile.FullName.Substring($baseBoot.Length + 1)
    $destination = Join-Path $bootDirectory $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
    Copy-BootArtifact $efiFile.FullName $relative $destination
}
foreach ($file in @($stage.runner_file, $stage.manifest_file,
                     $stage.module_image.file)) {
    if ($file -cne [IO.Path]::GetFileName($file)) {
        throw "Unsafe staged StorNVMe file name: $file"
    }
    Copy-GeneratedArtifact (Join-Path $outputRoot $file) (Join-Path $bootDirectory $file)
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
    Copy-BootArtifact $source $smoke[0] (Join-Path $bootDirectory $smoke[0])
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
$arguments = @('-accel', $Accel) + @(
    '-machine', 'q35', '-m', '512', '-smp', '4',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-drive', 'if=none,id=nvme-disk,format=raw,readonly=on,file=build/ext2-demo.img',
    '-device', "nvme,id=nvme0,serial=osnvme0001,bus=rp2,max_ioqpairs=$NvmeIoQueues,msix_qsize=$($NvmeIoQueues + 1)",
    '-device', 'nvme-ns,drive=nvme-disk,bus=nvme0,nsid=1',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
    # Boot artifacts may be hard-linked to an earlier verified test directory.
    '-drive', "if=none,id=bootfat,format=raw,readonly=on,file=fat:$bootDirectory",
    '-device', 'virtio-blk-pci,drive=bootfat',
    '-serial', "file:$serialLog", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown',
    '-monitor', "tcp:127.0.0.1:${monitorPort},server,nowait"
)
if ($QemuFirmwarePath) { $arguments += @('-L', $QemuFirmwarePath) }
if ($TraceNvme -or $TraceNvmeErrors) {
    $traceEvents = Join-Path $outputRoot 'nvme-trace-events.txt'
    $traceLog = Join-Path $outputRoot 'nvme-trace.log'
    $events = @('pci_nvme_create_sq', 'pci_nvme_create_cq',
        'pci_nvme_del_sq', 'pci_nvme_del_cq', 'pci_nvme_err_req_status',
        'pci_nvme_err_invalid_dma', 'pci_nvme_err_addr_read',
        'pci_nvme_err_addr_write', 'pci_nvme_err_invalid_create_cq_vector',
        'pci_nvme_setfeat', 'pci_nvme_setfeat_numq', 'pci_nvme_getfeat_numq')
    if ($TraceNvme) {
        $events += @('pci_nvme_admin_cmd', 'pci_nvme_mmio_doorbell_cq',
            'pci_nvme_mmio_doorbell_sq', 'pci_nvme_enqueue_req_completion',
            'pci_nvme_identify', 'pci_nvme_identify_ctrl',
            'pci_nvme_identify_ns', 'pci_nvme_identify_nslist',
            'pci_nvme_identify_ns_ind', 'pci_nvme_identify_ns_csi')
    }
    [IO.File]::WriteAllLines($traceEvents, $events)
    $arguments += @('-trace', "events=$traceEvents,file=$traceLog")
}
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
$failureObservedAt = $null
try {
    while ([DateTime]::UtcNow -lt $deadline -and -not $process.HasExited) {
        if (Test-Path -LiteralPath $serialLog -PathType Leaf) {
            try { $serial = Read-SerialLog $serialLog }
            catch [IO.IOException] { $serial = '' }
            if ($serial -match 'KERNEL PANIC|Storport block endpoint registered|windows driver runner exit status = [1-9]') {
                break
            }
            if ($serial -match 'HwFindAdapter .*failed|DriverEntry .*failed|HwPassiveInitialize returned FALSE|windows driver runner exit status = [1-9]') {
                if ($null -eq $failureObservedAt) { $failureObservedAt = [DateTime]::UtcNow }
                # Allow the runner to write its diagnostic trace before stopping QEMU.
                if (([DateTime]::UtcNow - $failureObservedAt).TotalSeconds -ge 5) { break }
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
