param(
    [string]$DriverPath = 'C:\Windows\System32\drivers\storahci.sys',
    [ValidateRange(1, 512)][int]$DmaPages = 128,
    [ValidateRange(30, 600)][int]$WaitSeconds = 180,
    [string]$QemuPath = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [string]$QemuFirmwarePath = 'C:\Program Files\qemu\share',
    [string]$QemuLibraryPath = '',
    [switch]$TraceAhci,
    [switch]$WriteReadback,
    # Explicitly reuse esp/kernel.elf and its system modules for runner-only
    # iterations. Omit this switch after changes to the kernel or its ABI.
    [switch]$ReuseBootImage
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

function Read-QemuSerialText([string]$Path) {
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

function Read-QemuMonitorCommands([int]$Port, [string[]]$Commands) {
    if ($Port -le 0 -or $Port -gt 65535) { return 'QEMU monitor was not enabled.' }
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.Connect([Net.IPAddress]::Loopback, $Port)
        $stream = $client.GetStream()
        $stream.ReadTimeout = 250
        $output = [Text.StringBuilder]::new()
        $bytes = [byte[]]::new(4096)
        # Consume the TCP monitor's greeting before sending a command. If the
        # greeting prompt remains buffered, the first response loop can mistake
        # it for the command's prompt and return before QEMU executes `xp`.
        $promptDeadline = [DateTime]::UtcNow.AddSeconds(2)
        do {
            try {
                $count = $stream.Read($bytes, 0, $bytes.Length)
                if ($count -gt 0) {
                    [void]$output.Append([Text.Encoding]::ASCII.GetString($bytes, 0, $count))
                }
            } catch [IO.IOException] {
                Start-Sleep -Milliseconds 20
            }
        } while (-not $output.ToString().EndsWith('(qemu) ') -and
                 [DateTime]::UtcNow -lt $promptDeadline)
        if (-not $output.ToString().EndsWith('(qemu) ')) {
            throw 'QEMU monitor did not send its initial prompt.'
        }
        [void]$output.Clear()
        foreach ($command in $Commands) {
            $payload = [Text.Encoding]::ASCII.GetBytes($command + "`r")
            $stream.Write($payload, 0, $payload.Length)
            $deadline = [DateTime]::UtcNow.AddSeconds(2)
            do {
                try {
                    $count = $stream.Read($bytes, 0, $bytes.Length)
                    if ($count -gt 0) {
                        [void]$output.Append([Text.Encoding]::ASCII.GetString($bytes, 0, $count))
                    }
                } catch [IO.IOException] {
                    Start-Sleep -Milliseconds 20
                }
                if ($output.ToString().EndsWith('(qemu) ')) { break }
            } while ([DateTime]::UtcNow -lt $deadline)
        }
        $clean = $output.ToString() -replace "`e\[[0-9;?]*[A-Za-z]", ''
        $dumpLines = @($clean -split "`r?`n" | Where-Object {
            $_ -match '^\s*[0-9a-fA-F]{8}:'
        })
        if ($dumpLines.Count) { return ($dumpLines -join "`n") }
        return $clean.Trim()
    } catch {
        return "QEMU monitor read failed: $($_.Exception.Message)"
    } finally {
        $client.Dispose()
    }
}

function Get-QemuGuestQword([int]$Port, [UInt64]$Address) {
    $response = Read-QemuMonitorCommands $Port @(
        ('xp /1gx 0x{0:x}' -f $Address))
    $match = [regex]::Match(
        $response,
        '(?m)^\s*(?:0x)?[0-9a-fA-F]{8,16}:\s*(?:0x)?([0-9a-fA-F]{1,16})\s*$')
    if (-not $match.Success) {
        throw "Could not parse QEMU guest qword at 0x$('{0:x}' -f $Address): $response"
    }
    return [Convert]::ToUInt64($match.Groups[1].Value, 16)
}

function Get-QemuVtdPageWalk([int]$Port, [string]$TracePath, [UInt64]$Iova) {
    $rootLine = Select-String -Path $TracePath `
        -Pattern 'vtd_reg_dmar_root addr 0x([0-9a-fA-F]+) scalable 0' |
        Select-Object -Last 1
    if (-not $rootLine -or
        $rootLine.Line -notmatch 'vtd_reg_dmar_root addr 0x([0-9a-fA-F]+)') {
        return 'VT-d live walk unavailable: no non-scalable root-table trace.'
    }
    $root = [Convert]::ToUInt64($Matches[1], 16)
    try {
    $rootEntryAddress = $root + 2U * 16U # requester bus 02
    $rootEntry = Get-QemuGuestQword $Port $rootEntryAddress
    if (($rootEntry -band 1U) -eq 0) {
        return ('VT-d live walk root=0x{0:x} root-entry@0x{1:x}=0x{2:x} not-present' -f $root, $rootEntryAddress, $rootEntry)
    }
    $addressMask = [UInt64]::MaxValue - [UInt64]4095
    $contextTable = $rootEntry -band $addressMask
    $contextEntryAddress = $contextTable # requester devfn 00
    $contextLow = Get-QemuGuestQword $Port $contextEntryAddress
    $contextHigh = Get-QemuGuestQword $Port ($contextEntryAddress + 8U)
    if (($contextLow -band 1U) -eq 0) {
        return ('VT-d live walk root=0x{0:x} root-entry=0x{1:x} context@0x{2:x}=0x{3:x}/0x{4:x} not-present' -f $root, $rootEntry, $contextEntryAddress, $contextLow, $contextHigh)
    }
    $table = $contextLow -band $addressMask
    $indices = @(
        [int](($Iova -shr 39) -band 0x1ff),
        [int](($Iova -shr 30) -band 0x1ff),
        [int](($Iova -shr 21) -band 0x1ff),
        [int](($Iova -shr 12) -band 0x1ff))
    $walk = [Collections.Generic.List[string]]::new()
    $walk.Add(('root=0x{0:x} RE@0x{1:x}=0x{2:x}' -f $root, $rootEntryAddress, $rootEntry))
    $walk.Add(('CTP=0x{0:x} CE@0x{1:x}=0x{2:x}/0x{3:x}' -f $contextTable, $contextEntryAddress, $contextLow, $contextHigh))
    for ($level = 0; $level -lt 4; $level++) {
        $entryAddress = $table + [UInt64]($indices[$level] * 8)
        $entry = Get-QemuGuestQword $Port $entryAddress
        $walk.Add(('L{0}[{1}] @0x{2:x}=0x{3:x}' -f (4 - $level), $indices[$level], $entryAddress, $entry))
        if (($entry -band 1U) -eq 0) {
            $walk.Add('not-present')
            break
        }
        if ($level -lt 3) {
            $table = $entry -band $addressMask
        }
    }
    return ('VT-d live page walk IOVA=0x{0:x}: {1}' -f $Iova, ($walk -join '; '))
    } catch {
        return ('VT-d live page walk IOVA=0x{0:x} failed: {1}' -f
                $Iova, $_.Exception.Message)
    }
}

function Send-QemuQuit([int]$Port, [Diagnostics.Process]$Process) {
    if ($Port -le 0 -or -not $Process -or $Process.HasExited) { return }
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.Connect([Net.IPAddress]::Loopback, $Port)
        $stream = $client.GetStream()
        $stream.WriteTimeout = 1000
        $payload = [Text.Encoding]::ASCII.GetBytes("quit`r")
        $stream.Write($payload, 0, $payload.Length)
        $stream.Flush()
    } finally {
        $client.Dispose()
    }
    [void]$Process.WaitForExit(10000)
}

function Get-StorAhciGuestPhysicalDump(
    [int]$Port, [string]$TracePath, [string]$SerialText) {
    if ($Port -le 0 -or -not (Test-Path -LiteralPath $TracePath -PathType Leaf)) {
        return ''
    }
    $translation = Select-String -Path $TracePath `
        -Pattern 'vtd_dmar_translate dev 02:00\.00 iova 0x40000 -> gpa 0x([0-9a-fA-F]+)' |
        Select-Object -Last 1
    if (-not $translation -or
        $translation.Line -notmatch '-> gpa 0x([0-9a-fA-F]+)') {
        $walkBuffer = Get-QemuVtdPageWalk $Port $TracePath ([UInt64]0x1000)
        $walkCommon = Get-QemuVtdPageWalk $Port $TracePath ([UInt64]0x40000)
        return "No QEMU VT-d translation event for IOVA 0x40000; using direct page-table reads.`n$walkBuffer`n$walkCommon"
    }
    $guestPhysicalBase = [Convert]::ToUInt64($Matches[1], 16)
    $commands = [Collections.Generic.List[string]]::new()
    # IOVA 0x40000 is PxCLB. The StorAHCI trace shows PxFB at +0x400;
    # the active command table is separately reported by the runner and must
    # be dumped at its actual offset (the CFIS starts at CTBA + 0, not +0x500).
    # Capture all 32 command headers, including slot 1 (the current trace
    # sets PxCI bit 1). A slot-0-only dump cannot explain a zero CTBA fault.
    $commands.Add(('xp /64bx 0x{0:x}' -f $guestPhysicalBase))
    $commands.Add(('xp /32bx 0x{0:x}' -f ($guestPhysicalBase + 0x400)))
    $commands.Add(('xp /16bx 0x{0:x}' -f ($guestPhysicalBase + 0x480)))
    $commands.Add('xp /64bx 0x40000')
    $commands.Add('xp /32bx 0x40400')
    $commands.Add('xp /16bx 0x40480')

    # Resolve the WRITE request's per-SRB data IOVA from serial diagnostics,
    # then capture its latest VT-d GPA translation while the guest is stopped.
    # The runner can reuse an IOVA between SRBs, so associate it with the
    # operation=WRITE record instead of assuming the last translation belongs
    # to the write command.
    $writeDataIova = [UInt64]0
    $requestOperation = -1
    foreach ($line in ($SerialText -split "`r?`n")) {
        if ($line -match 'windows StorAHCI block request operation = (\d+)') {
            $requestOperation = [int]$Matches[1]
        } elseif ($requestOperation -eq 2 -and
                  $line -match 'Storport GPA trace data IOVA = (\d+)') {
            $writeDataIova = [UInt64]$Matches[1]
        }
    }
    if ($writeDataIova -gt 0) {
        $writeDataIovaHex = ('{0:x}' -f $writeDataIova)
        $pattern = ('vtd_dmar_translate dev 02:00\.00 iova 0x{0} -> gpa 0x([0-9a-fA-F]+)' -f $writeDataIovaHex)
        $dataTranslation = Select-String -Path $TracePath -Pattern $pattern |
            Select-Object -Last 1
        if ($dataTranslation -and
            $dataTranslation.Line -match '-> gpa 0x([0-9a-fA-F]+)') {
            $dataGuestPhysical = [Convert]::ToUInt64($Matches[1], 16)
            $commands.Add(('xp /64bx 0x{0:x}' -f $dataGuestPhysical))
            $commands.Add(('xp /64bx 0x{0:x}' -f ($dataGuestPhysical + 0x100)))
        }
    }

    $ctbaMatch = [regex]::Matches(
        $SerialText,
        '(?m)^\[user:StorAHCI\] windows StorAHCI submitted CTBA = (\d+)\s*$') |
        Select-Object -Last 1
    if ($ctbaMatch) {
        $commandTableIova = [Convert]::ToUInt64(
            $ctbaMatch.Groups[1].Value, 10)
        if ($commandTableIova -ge 0x40000 -and
            $commandTableIova - 0x40000 -lt (128 * 4096)) {
            $commandTableGpa = $guestPhysicalBase +
                ($commandTableIova - 0x40000)
            $commands.Add(('xp /32bx 0x{0:x}' -f $commandTableGpa))
            $commands.Add(('xp /16bx 0x{0:x}' -f ($commandTableGpa + 0x80)))
        }
    }
    $memoryDump = Read-QemuMonitorCommands $Port $commands
    # Record the active block backend alongside the guest memory and APIC
    # state so DMA completion can be compared with the actual image target.
    # A monitor-side qemu-io read samples LBA 4095 while QEMU still owns the
    # backing file and the test guest is paused before its own readback.
    $backendData = Read-QemuMonitorCommands $Port @(
        'qemu-io ahci-disk "read -v 2096640 16"')
    $backendState = Read-QemuMonitorCommands $Port @(
        'info block', 'info blockstats', 'info lapic')
    $liveIovaWalk = Get-QemuVtdPageWalk $Port $TracePath ([UInt64]0x1000)
    $liveCommonWalk = Get-QemuVtdPageWalk $Port $TracePath ([UInt64]0x40000)
    return "$memoryDump`n--- VT-d live page tables at write completion ---`n$liveIovaWalk`n$liveCommonWalk`n--- QEMU block data sample at LBA 4095 ---`n$backendData`n--- QEMU block/APIC state ---`n$backendState"
}

function Save-StorAhciFailureSnapshot(
    [string]$Path, [string]$SerialText, [string]$GuestPhysicalDump) {
    $snapshot = @(
        'StorAHCI failure snapshot',
        "Captured at: $([DateTime]::UtcNow.ToString('o'))",
        '',
        '--- runner serial diagnostics ---',
        $SerialText,
        '',
        '--- QEMU guest-physical DMA memory ---',
        $GuestPhysicalDump
    )
    Set-Content -LiteralPath $Path -Value $snapshot -Encoding utf8
}

$driverPathFull = [IO.Path]::GetFullPath($DriverPath)
if (-not (Test-Path -LiteralPath $driverPathFull -PathType Leaf)) {
    throw "Original StorAHCI .sys file was not found: $driverPathFull"
}

$qemu = [IO.Path]::GetFullPath($QemuPath)
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
foreach ($requiredFile in @($qemu, $ovmf, 'build/ext2-demo.img')) {
    if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
        throw "Required QEMU test file is missing: $requiredFile"
    }
}

$outputDirectory = 'build/windows-storahci-qemu'
$activeStageDirectory = 'build/windows-native-drivers-x86_64/storahci-qemu'
$priorStageDescriptor = 'build/windows-native-drivers-x86_64/storahci/storahci-runner.staging.json'
$runnerPath = Join-Path $outputDirectory 'storahci-runner.elf'
$manifestPath = Join-Path $outputDirectory 'storahci.manifest'
$stagingPath = Join-Path $activeStageDirectory 'storahci-runner.staging.json'
$log = 'build/qemu-x86-windows-storahci.log'
$failureSnapshotPath = Join-Path $outputDirectory 'ahci-failure-snapshot.txt'
$writeCompletionSnapshotPath = Join-Path $outputDirectory 'ahci-write-completion-snapshot.txt'
$writeImageSamplePath = Join-Path $outputDirectory 'ahci-write-image-at-completion.txt'
$previousProfile = $env:OS_WINDOWS_STORAHCI_QEMU_TEST
$previousRwProfile = $env:OS_WINDOWS_STORAHCI_QEMU_RW_TEST
$previousPreserveExt2 = $env:OS_PRESERVE_EXT2_DEMO_IMAGE
$sourceExt2Image = [IO.Path]::GetFullPath('build/ext2-demo.img')
$sourceExt2Hash = (Get-FileHash -LiteralPath $sourceExt2Image -Algorithm SHA256).Hash
$diskImagePath = $sourceExt2Image
$testDiskImagePath = ''
$process = $null
$testBootDirectory = Join-Path $outputDirectory 'boot'
$monitorPort = 0

New-Item -ItemType Directory -Force -Path $outputDirectory,
    $activeStageDirectory | Out-Null

if (Test-Path -LiteralPath $priorStageDescriptor -PathType Leaf) {
    $priorStage = Get-Content -LiteralPath $priorStageDescriptor -Raw |
        ConvertFrom-Json -ErrorAction Stop
    if ([Convert]::ToUInt32($priorStage.driver_id) -ne 65000) {
        throw "Refusing to remove an unrelated Windows driver stage: $priorStageDescriptor"
    }
    Remove-Item -LiteralPath $priorStageDescriptor -Force
}

& python 'scripts/package-windows-driver-compat.py' $driverPathFull `
    --target-isa x86_64 `
    --target-nt-version 10.0.26100.9974 `
    --service-name storahci `
    --driver-id 65000 `
    --driver-name StorAHCI `
    --pci-bus 2 --pci-device 0 --pci-function 0 `
    --mmio-bar 5 --mmio-offset-pages 0 --mmio-pages 1 `
    --dma-pages $DmaPages `
    --block-device-id 2 `
    --output $runnerPath --manifest-output $manifestPath
if ($LASTEXITCODE) { throw 'Original StorAHCI .sys packaging failed.' }

Get-ChildItem -LiteralPath $outputDirectory -File | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination $activeStageDirectory -Force
}
if (-not (Test-Path -LiteralPath $stagingPath -PathType Leaf)) {
    throw "Windows driver staging descriptor was not produced: $stagingPath"
}

try {
    if (-not $ReuseBootImage) {
        $env:OS_WINDOWS_STORAHCI_QEMU_TEST = '1'
        if ($WriteReadback) {
            $env:OS_WINDOWS_STORAHCI_QEMU_RW_TEST = '1'
            $env:OS_PRESERVE_EXT2_DEMO_IMAGE = '1'
        }
        & 'scripts/build-x86_64.ps1'
        if ($LASTEXITCODE) { throw 'StorAHCI QEMU boot image build failed.' }
    }
    if ((Get-FileHash -LiteralPath $sourceExt2Image -Algorithm SHA256).Hash -ne
        $sourceExt2Hash) {
        throw 'The source ext2 image changed during the StorAHCI test build.'
    }
    if ($WriteReadback) {
        $timestamp = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss')
        $testDiskImagePath = Join-Path $outputDirectory `
            "storahci-write-test-$timestamp.img"
        $fixture = [IO.File]::ReadAllBytes($sourceExt2Image)
        if ($fixture.Length -ne 2097152) {
            throw 'StorAHCI write fixture must be the expected 2 MiB ext2 image.'
        }
        $ext2Block = 2047U
        $bitmapBit = $ext2Block - 1U
        $bitmapOffset = 3U * 1024U + [int]($bitmapBit -shr 3)
        $mask = 1U -shl ([int]($bitmapBit -band 7U))
        if (($fixture[$bitmapOffset] -band $mask) -ne 0) {
            throw 'StorAHCI test LBA 4095 is allocated in the ext2 source image.'
        }
        Copy-Item -LiteralPath $sourceExt2Image -Destination $testDiskImagePath
        if ((Get-FileHash -LiteralPath $testDiskImagePath -Algorithm SHA256).Hash -ne
            $sourceExt2Hash) {
            throw 'Private StorAHCI test image does not match its source copy.'
        }
        $diskImagePath = [IO.Path]::GetFullPath($testDiskImagePath)
    }

    # QEMU's vvfat backend can keep mapped files open. Give this test its own
    # boot tree and rehash every referenced file after replacing the runner.
    $bootConfig = Get-Content -LiteralPath 'esp/limine.conf' -Raw
    if ($bootConfig -notmatch '(?m)^\s*module_string:\s*driver:windows-compat-fde8\s*$' -or
        $bootConfig -match '(?m)^\s*module_string:\s*manifest:driver:(ahci|cherryusb)') {
        throw 'Reuse requires an isolated StorAHCI boot image; first run without -ReuseBootImage.'
    }
    New-Item -ItemType Directory -Force -Path $testBootDirectory | Out-Null
    Copy-Item -LiteralPath 'esp/EFI' -Destination $testBootDirectory -Recurse -Force
    $bootFiles = [regex]::Matches(
        $bootConfig, '(?m)^\s*(?:module_path|path):\s*boot\(\):/([^#\s]+)')
    foreach ($match in $bootFiles) {
        $relativeFile = $match.Groups[1].Value
        if ($relativeFile -match '(^|[/\\])\.\.([/\\]|$)' -or
            [IO.Path]::IsPathRooted($relativeFile)) {
            throw "Unsafe boot file path: $relativeFile"
        }
        $destination = Join-Path $testBootDirectory $relativeFile
        New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
        Copy-Item -LiteralPath (Join-Path 'esp' $relativeFile) -Destination $destination -Force
    }
    $stage = Get-Content -LiteralPath (Join-Path $outputDirectory 'storahci-runner.staging.json') -Raw |
        ConvertFrom-Json -ErrorAction Stop
    foreach ($file in @($stage.runner_file, $stage.manifest_file, $stage.module_image.file)) {
        if ($file -cne [IO.Path]::GetFileName($file)) { throw "Unsafe driver artifact path: $file" }
        Copy-Item -LiteralPath (Join-Path $outputDirectory $file) -Destination $testBootDirectory -Force
    }
    $bootTemplate = Join-Path $outputDirectory 'limine-reuse-template.conf'
    $bootConfig = [regex]::Replace($bootConfig,
        '(?m)^(\s*(?:module_path|path):\s*boot\(\):/[^#\s]+)#[0-9a-f]{128}', '$1')
    $modulePair = "    module_path: boot():/$($stage.module_image.file)`n" +
                  "    module_string: $($stage.module_image_tag)"
    $bootConfig = [regex]::Replace($bootConfig,
        '(?m)^\s*module_path:[^\r\n]+\r?\n\s*module_string:\s*driver-module:0000fde8:[0-9a-f]{64}\s*$',
        $modulePair)
    $bootConfig | Set-Content -LiteralPath $bootTemplate -Encoding ascii
    & node 'scripts/make-limine-config.js' $bootTemplate $testBootDirectory `
        (Join-Path $testBootDirectory 'limine.conf')
    if ($LASTEXITCODE) { throw 'StorAHCI private boot image hash generation failed.' }

    Remove-Item -LiteralPath $stagingPath -Force -ErrorAction SilentlyContinue

    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
    $traceEvents = Join-Path $outputDirectory 'ahci-trace-events.txt'
    $traceLog = Join-Path $outputDirectory 'ahci-trace.log'
    $interruptLog = Join-Path $outputDirectory 'qemu-interrupt.log'
$stderrLog = Join-Path $outputDirectory 'qemu-stderr.log'
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    try { $monitorPort = ([Net.IPEndPoint]$listener.LocalEndpoint).Port }
    finally { $listener.Stop() }
    if ($TraceAhci) {
        # Keep this trace focused on the DMA permissions and IOTLB lifecycle.
        # The full AHCI/VT-d event set produces large logs and slows the guest
        # enough to obscure the completion-stage snapshot.
        @('vtd_reg_dmar_root', 'vtd_reg_write',
          'vtd_inv_desc_iotlb_global',
          'vtd_inv_qi_fetch', 'vtd_inv_desc_wait_sw',
          'vtd_inv_desc_wait_write_fail', 'vtd_page_walk_one', 'vtd_dmar_fault',
          'vtd_iotlb_page_hit',
          'process_ncq_command', 'execute_ncq_command_write',
          'dma_blk_io', 'blk_co_pwritev', 'bdrv_co_pwritev_part',
          'ncq_finish', 'ahci_populate_sglist') |
            Set-Content -LiteralPath $traceEvents -Encoding ascii
        Remove-Item -LiteralPath $traceLog -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath $interruptLog -ErrorAction SilentlyContinue
    }
    $arguments = @(
        '-machine', 'q35', '-m', '512', '-smp', '4',
        '-device', 'intel-iommu',
        '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
        '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
        '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
        '-device', 'ich9-ahci,id=ahci2,bus=rp2',
        '-drive', "if=none,id=ahci-disk,format=raw,file=$diskImagePath",
        '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
        '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
        '-drive', "format=raw,file=fat:rw:$testBootDirectory",
        '-serial', "file:$log", '-serial', 'null', '-display', 'none',
        '-no-reboot', '-no-shutdown'
    )
    $arguments += @('-monitor', "tcp:127.0.0.1:${monitorPort},server,nowait")
    if ($QemuFirmwarePath) { $arguments += @('-L', $QemuFirmwarePath) }
    if ($TraceAhci) {
        $arguments += @('-trace', "events=$traceEvents,file=$traceLog")
        $arguments += @('-d', 'int', '-D', $interruptLog)
    }

    Remove-Item -LiteralPath $stderrLog -ErrorAction SilentlyContinue
    $start = [Diagnostics.ProcessStartInfo]::new($qemu)
    $start.WorkingDirectory = $repoRoot
    if ($QemuLibraryPath) {
        $start.Environment['PATH'] = $QemuLibraryPath + ';' + [Environment]::GetEnvironmentVariable('PATH')
    }
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    $start.RedirectStandardError = $true
    if ($start.PSObject.Properties.Name -contains 'ArgumentList') {
        foreach ($argument in $arguments) {
            [void]$start.ArgumentList.Add($argument)
        }
    } else {
        $quotedArguments = foreach ($argument in $arguments) {
            if ($argument.Length -gt 0 -and $argument -notmatch '[\s"]') {
                $argument
                continue
            }
            $builder = [Text.StringBuilder]::new()
            [void]$builder.Append('"')
            $slashes = 0
            foreach ($character in $argument.ToCharArray()) {
                if ($character -eq '\') {
                    $slashes++
                    continue
                }
                if ($character -eq '"') {
                    [void]$builder.Append(('\' * (2 * $slashes + 1)))
                    [void]$builder.Append('"')
                    $slashes = 0
                    continue
                }
                if ($slashes) { [void]$builder.Append(('\' * $slashes)) }
                [void]$builder.Append($character)
                $slashes = 0
            }
            if ($slashes) { [void]$builder.Append(('\' * (2 * $slashes))) }
            [void]$builder.Append('"')
            $builder.ToString()
        }
        $start.Arguments = $quotedArguments -join ' '
    }

    $process = [Diagnostics.Process]::Start($start)
    $qemuStderrTask = $process.StandardError.ReadToEndAsync()
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    # This profile includes a kernel client that issues one real 512-byte
    # READ(16) through the Storport endpoint and validates ext2's LBA2 magic.
    # Do not stop QEMU at DriverEntry: that marker precedes the IPC request.
    $successMarker = if ($WriteReadback) {
        'storage: Windows StorAHCI WRITE(16) LBA 4095 readback PASS'
    } else {
        'storage: Windows StorAHCI READ(16) sector 2 ext2 magic PASS'
    }
    $initializationMarker = 'windows-driver-compat: HwInitialize completed; MSI callback active'
    $blockMarker = 'windows-driver-compat: Storport block endpoint registered'
    $writeCompletionMarker = 'storage: Windows StorAHCI WRITE(16) completion captured; pausing before readback'
    $writeCompletionSnapshotCaptured = $false
    $failureMarkers = @(
        'KERNEL PANIC',
        'windows-driver-compat: Native PE guest rejected',
        'windows-driver-compat: PE security cookie setup failed',
        'windows-driver-compat: security cookie RNG failed',
        'windows-driver-compat: DriverEntry execution failed',
        'windows-driver-compat: DriverEntry could not start',
        'windows-driver-compat: HwFindAdapter did not recognize the assigned controller',
        'windows-driver-compat: HwFindAdapter setup or validation failed',
        'windows-driver-compat: HwInitialize returned FALSE',
        'windows-driver-compat: HwInitialize or interrupt callback failed',
        'windows-driver-compat: block device probe/registration failed',
        'Windows StorAHCI QEMU READ(16) sector 2 failed',
        'Windows StorAHCI QEMU read test: block device unavailable',
        'Windows StorAHCI QEMU WRITE(16) LBA 4095 failed',
        'Windows StorAHCI QEMU WRITE(16) readback failed',
        'Windows StorAHCI QEMU WRITE(16) data mismatch'
    )
    $serial = ''
    while ([DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $log -PathType Leaf) {
            try {
                $serial = Read-QemuSerialText (Join-Path $repoRoot $log)
            } catch [IO.IOException] {
                $serial = ''
            }
            if ($serial.Contains($successMarker)) { break }
            if ($WriteReadback -and -not $writeCompletionSnapshotCaptured -and
                $serial.Contains($writeCompletionMarker)) {
                $guestPhysicalDump = Get-StorAhciGuestPhysicalDump `
                    $monitorPort $traceLog $serial
                Save-StorAhciFailureSnapshot `
                    $writeCompletionSnapshotPath $serial $guestPhysicalDump
                try {
                    $diskStream = [IO.File]::Open(
                        $diskImagePath, [IO.FileMode]::Open,
                        [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
                    try {
                        [void]$diskStream.Seek(4095L * 512L,
                            [IO.SeekOrigin]::Begin)
                        $sectorPrefix = [byte[]]::new(16)
                        $sectorBytesRead = $diskStream.Read(
                            $sectorPrefix, 0, $sectorPrefix.Length)
                    } finally {
                        $diskStream.Dispose()
                    }
                    $imageSample = @(
                        "Captured at: $([DateTime]::UtcNow.ToString('o'))",
                        "Image: $diskImagePath",
                        'LBA 4095 byte offset: 2096640',
                        "Bytes read: $sectorBytesRead",
                        "First 16 bytes: $([BitConverter]::ToString($sectorPrefix))",
                        "Image SHA-256: $((Get-FileHash -LiteralPath $diskImagePath -Algorithm SHA256).Hash)",
                        "Source image SHA-256: $((Get-FileHash -LiteralPath $sourceExt2Image -Algorithm SHA256).Hash)"
                    )
                    Set-Content -LiteralPath $writeImageSamplePath `
                        -Value $imageSample -Encoding ascii
                } catch {
                    Set-Content -LiteralPath $writeImageSamplePath `
                        -Value "Read during QEMU pause failed: $($_.Exception.Message)" `
                        -Encoding ascii
                }
                $writeCompletionSnapshotCaptured = $true
            }
            foreach ($failureMarker in $failureMarkers) {
                if ($serial.Contains($failureMarker)) {
                    $guestPhysicalDump = Get-StorAhciGuestPhysicalDump `
                        $monitorPort $traceLog $serial
                    Save-StorAhciFailureSnapshot `
                        $failureSnapshotPath $serial $guestPhysicalDump
                    throw "QEMU StorAHCI guest failed at: $failureMarker`n$serial`nQEMU guest-physical DMA dump:`n$guestPhysicalDump"
                }
            }
            if ($serial -match '(?m)^USER FAULT [^\r\n]* after StorAHCI\b') {
                throw "QEMU StorAHCI runner faulted before adapter initialization.`n$serial"
            }
        }
        if ($process.HasExited) { break }
        [void]$process.WaitForExit(250)
    }

    if (-not $serial.Contains($successMarker)) {
        if (Test-Path -LiteralPath $log -PathType Leaf) {
            $serial = Read-QemuSerialText (Join-Path $repoRoot $log)
        }
        $timeoutStage = if (-not $serial.Contains($initializationMarker)) {
            'StorAHCI initialization'
        } elseif (-not $serial.Contains($blockMarker)) {
            'Storport block discovery/probe after HwInitialize'
        } else {
            'StorAHCI runner completion after block registration'
        }
        $guestPhysicalDump = Get-StorAhciGuestPhysicalDump `
            $monitorPort $traceLog $serial
        Save-StorAhciFailureSnapshot `
            $failureSnapshotPath $serial $guestPhysicalDump
        throw "QEMU timed out during $timeoutStage after $WaitSeconds seconds.`n$serial`nQEMU guest-physical DMA dump:`n$guestPhysicalDump"
    }

    if (-not $serial.Contains($initializationMarker) -or
        -not $serial.Contains($blockMarker)) {
        throw "StorAHCI returned without completing the required adapter and READ CAPACITY block-service path. Serial log: $log"
    }
    if ($serial.Contains('KERNEL PANIC')) {
        throw "QEMU kernel panic after StorAHCI initialization.`n$serial"
    }
    if (-not $serial.Contains($blockMarker)) {
        throw "StorAHCI read test passed without block endpoint registration. Serial log: $log"
    }
    Send-QemuQuit $monitorPort $process
    if ($process -and -not $process.HasExited) {
        throw 'QEMU did not exit cleanly after StorAHCI success.'
    }
    if ($WriteReadback) {
        $fixture = [IO.File]::ReadAllBytes($diskImagePath)
        $sectorOffset = 4095 * 512
        for ($index = 0; $index -lt 512; ++$index) {
            $expected = (0xA5 -bxor (($index * 37) -band 0xFF) -bxor
                ($index -shr 2)) -band 0xFF
            if ($fixture[$sectorOffset + $index] -ne $expected) {
                throw "Persisted StorAHCI test image pattern mismatch at byte $index."
            }
        }
        if ((Get-FileHash -LiteralPath $sourceExt2Image -Algorithm SHA256).Hash -ne
            $sourceExt2Hash) {
            throw 'The original ext2 source image changed during QEMU.'
        }
    }
    if ($WriteReadback) {
        Write-Output 'StorAHCI READ(16), WRITE(16), readback, and ext2 LBA2 checks passed in isolated QEMU.'
        Write-Output "Private writable test image: $diskImagePath"
    } else {
        Write-Output 'Original storahci.sys DriverEntry, HwFindAdapter, HwInitialize, READ CAPACITY registration, READ(16), and ext2 LBA2 magic validation passed in isolated QEMU.'
    }
    Write-Output "Serial log: $log"
} finally {
    if ($process -and -not $process.HasExited) {
        $process.Kill()
        $process.WaitForExit()
    }
    if ($qemuStderrTask) {
        try {
            [IO.File]::WriteAllText(
                $stderrLog, $qemuStderrTask.GetAwaiter().GetResult())
        } catch {
            [IO.File]::WriteAllText(
                $stderrLog, "QEMU stderr capture failed: $($_.Exception.Message)")
        }
    }
    if ($null -eq $previousProfile) {
        Remove-Item Env:OS_WINDOWS_STORAHCI_QEMU_TEST -ErrorAction SilentlyContinue
    } else {
        $env:OS_WINDOWS_STORAHCI_QEMU_TEST = $previousProfile
    }
    if ($null -eq $previousRwProfile) {
        Remove-Item Env:OS_WINDOWS_STORAHCI_QEMU_RW_TEST -ErrorAction SilentlyContinue
    } else {
        $env:OS_WINDOWS_STORAHCI_QEMU_RW_TEST = $previousRwProfile
    }
    if ($null -eq $previousPreserveExt2) {
        Remove-Item Env:OS_PRESERVE_EXT2_DEMO_IMAGE -ErrorAction SilentlyContinue
    } else {
        $env:OS_PRESERVE_EXT2_DEMO_IMAGE = $previousPreserveExt2
    }
    Remove-Item -LiteralPath $stagingPath -Force -ErrorAction SilentlyContinue
}
