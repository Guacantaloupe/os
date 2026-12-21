param(
    [ValidateRange(30, 600)][int]$WaitSeconds = 120,
    [ValidateSet('user', 'hub')][string]$NetBackend = 'user',
    [ValidatePattern('^[A-Za-z0-9_-]{1,48}$')][string]$RunLabel,
    [string]$BaseEsp = 'esp',
    [string]$KernelImage = 'esp/kernel.elf',
    [string]$ExtImage,
    [ValidateSet('tcg', 'whpx')][string]$Accel,
    [ValidateRange(300, 30000)][int]$AutoStopTicks = 3000,
    [switch]$MinimalBoot,
    [switch]$RequireDhcp,
    [switch]$RequireLinuxSmoke
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot
$baseEspPath = (Resolve-Path -LiteralPath $BaseEsp).Path
$extImagePath = if ($ExtImage) { (Resolve-Path -LiteralPath $ExtImage).Path } else { $null }
if ($RequireDhcp -and $NetBackend -ne 'user') {
    throw 'DHCP verification requires the user network backend.'
}

function Read-QemuSerialText([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return '' }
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

$fixtureDir = if ($RunLabel) { "build/e1000-qemu-$RunLabel" } else { 'build/e1000-qemu' }
$kernelDir = 'build/real-linux-ko-ubuntu-6.8.0-31/root'
$ko = 'build/e1000-ubuntu-6.8.0-31.ko'
$allowlist = 'build/e1000-ubuntu-6.8.0-31-allowlist.txt'
$symvers = Join-Path $kernelDir 'usr/src/linux-headers-6.8.0-31-generic/Module.symvers'
$kernelConfig = Join-Path $kernelDir 'boot/config-6.8.0-31-generic'
$systemMap = Join-Path $kernelDir 'boot/System.map-6.8.0-31-generic'
$percpuAllowlist = 'config/linux-e1000-percpu-allowlist.txt'
$headerPackageDir = Split-Path -Parent $kernelDir
$genericHeadersPackage = Join-Path $headerPackageDir 'linux-headers-6.8.0-31-generic_6.8.0-31.31_amd64.deb'
$commonHeadersPackage = Join-Path $headerPackageDir 'linux-headers-6.8.0-31-common_6.8.0-31.31_all.deb'
$kernelBtf = 'build/linux-btf-cache/vmlinux-6.8.0-31-generic'
$pciLayout = 'config/linux-pci-layout-ubuntu-6.8.0-31.json'
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$required = @($ko, $allowlist, $symvers, $kernelConfig, $kernelBtf,
              $genericHeadersPackage, $commonHeadersPackage, $systemMap,
              $percpuAllowlist,
              $pciLayout, $qemu, $ovmf,
              $KernelImage, (Join-Path $baseEspPath 'EFI/BOOT/BOOTX64.EFI'))
foreach ($path in $required) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required Linux .ko QEMU fixture is missing: $path"
    }
}

# The pinned Ubuntu e1000 module has one per-CPU reference to softnet_data.
# R_X86_64_PC32 stores addend 0x76; RIP-relative addressing adds the four-byte
# displacement width, so the effective byte is softnet_data+0x7a, which the
# exact 6.8 profile measures as softnet_data.xmit.more. Refuse a nearby module
# or any relocation/instruction shape that would widen this narrow permission.
$llvmObjdump = 'C:\Program Files\LLVM\bin\llvm-objdump.exe'
$softnetRelocations = @(& $llvmObjdump -r $ko | Select-String '\bsoftnet_data')
if ($LASTEXITCODE -or $softnetRelocations.Count -ne 1 -or
    $softnetRelocations[0].Line -notmatch
        '^\s*000000000000357d\s+R_X86_64_PC32\s+softnet_data\+0x76\s*$') {
    throw 'Pinned e1000 softnet_data relocation does not match the one-byte per-CPU profile.'
}
$softnetAccess = (& $llvmObjdump -d --start-address=0x357a `
    --stop-address=0x3581 $ko | Out-String)
if ($LASTEXITCODE -or $softnetAccess -notmatch
        '(?m)357a:\s+65 8a 05 [0-9a-f ]+\s+movb\s+%gs:\(%rip\),\s*%al') {
    throw 'Pinned e1000 softnet_data access is not the validated GS-relative byte read.'
}
$pcpuHotRelocations = @(& $llvmObjdump -r $ko | Select-String '\bpcpu_hot')
if ($LASTEXITCODE -or $pcpuHotRelocations.Count -ne 2 -or
    $pcpuHotRelocations[0].Line -notmatch
        '^\s*0000000000007202\s+R_X86_64_PC32\s+pcpu_hot\s*$' -or
    $pcpuHotRelocations[1].Line -notmatch
        '^\s*000000000000720d\s+R_X86_64_PC32\s+pcpu_hot\+0x8\s*$') {
    throw 'Pinned e1000 pcpu_hot relocations do not match the two-site per-CPU profile.'
}
$pcpuHotAccess = (& $llvmObjdump -d --start-address=0x71ff `
    --stop-address=0x7212 $ko | Out-String)
if ($LASTEXITCODE -or
    $pcpuHotAccess -notmatch
        '(?s)71ff:\s+65 81 05 [0-9a-f ]+\s+addl\s+\$0x200,\s*%gs:\(%rip\).*?720a:\s+65 8b 05 [0-9a-f ]+\s+movl\s+%gs:\(%rip\),\s*%eax') {
    throw 'Pinned e1000 pcpu_hot operations are not the validated BH disable/cpu number pair.'
}

$outputDirectory = Join-Path $fixtureDir 'os-qemu'
$bootDirectory = Join-Path $outputDirectory 'boot'
$runnerPath = Join-Path $fixtureDir 'e1000-os-runner.elf'
$manifestConfigPath = Join-Path $outputDirectory 'driver-linux-ko-e1000.json'
$manifestPath = Join-Path $outputDirectory 'driver-linux-ko-e1000.manifest'
$templatePath = Join-Path $outputDirectory 'limine-template.conf'
$bootConfigPath = Join-Path $bootDirectory 'limine.conf'
$logPath = Join-Path $outputDirectory 'serial.log'
$netdumpPath = Join-Path $outputDirectory 'net0.pcap'
$moduleTag = 'driver:linux-ko-e1000'
$manifestTag = "manifest:$moduleTag"
$driverId = 65001
$qemuProcess = $null

New-Item -ItemType Directory -Force -Path $outputDirectory, $bootDirectory |
    Out-Null
& 'scripts/build-linux-smoke.ps1' -OutputDirectory (Join-Path $outputDirectory 'smoke')
$linuxSmokeImage = Join-Path $outputDirectory 'smoke/linux-smoke.elf'

& python 'scripts/package-linux-driver-compat.py' $ko $symvers `
    --allowlist $allowlist `
    --vermagic '6.8.0-31-generic SMP preempt mod_unload modversions ' `
    --profile-id 0x680031 --target-isa x86_64 `
    --kernel-config $kernelConfig --fentry-no-consumer `
    --system-map $systemMap --percpu-allowlist $percpuAllowlist `
    --kernel-btf $kernelBtf --pci-layout-json $pciLayout `
    --spinlock-layout x86-qspinlock-v1 `
    --netdev-layout-json config/linux-e1000-netdev-layout-ubuntu-6.8.0-31-generic.json `
    --generic-headers-package $genericHeadersPackage `
    --common-headers-package $commonHeadersPackage `
    --dma-device-cap-handle 0 --dma-broker-cap-handle 2 --dma-address-bits 32 `
    --dma-tx-pool-pages 64 `
    --mmio-device-cap-handle 0 --mmio-grant 1:0:0:0x81000000:32 `
    --test-auto-stop-after-ticks $AutoStopTicks --module-image-max 524288 `
    --guest-memory-broker-cap-handle 2 --service-endpoint-cap-handle 3 `
    --irq-cap-handle 4 --linux-irq-number 22 `
    --output $runnerPath
if ($LASTEXITCODE) { throw 'Linux .ko Ring 3 runner packaging failed.' }

$entryOutput = (& objdump -f $runnerPath | Out-String)
if ($LASTEXITCODE -or
    $entryOutput -notmatch '(?m)^[\t ]*start address 0x([0-9a-f]+)[\t ]*\r?$') {
    throw 'Could not verify the packaged Linux runner entry address.'
}
$entry = [Convert]::ToUInt64($Matches[1], 16)
$manifestConfig = [ordered]@{
    id = $driverId
    name = 'linux-ko-e1000'
    image_module = $moduleTag
    entry = $entry
    user_stack = 2147483648
    io_port = @{ base = 24576; count = 64 }
    resources = @(
        @{
            type = 'pci_device'
            rights = @('read', 'write', 'dma')
            arg0 = 1
            arg1 = 0
            arg2 = 0
        },
        @{
            type = 'mmio_bar'
            rights = @('read', 'write')
            parent_resource = 0
            arg0 = 0
            arg1 = 0
            arg2 = 32
        },
        @{ type = 'mem_broker'; rights = @('write'); arg0 = 2048 },
        @{ type = 'endpoint_private'; rights = @('read', 'write'); arg0 = 1; arg1 = 17 },
        @{ type = 'irq'; rights = @('write'); parent_resource = 0; arg0 = 22 }
    )
}
[IO.File]::WriteAllText(
    $manifestConfigPath,
    ($manifestConfig | ConvertTo-Json -Depth 8) + "`n",
    [Text.UTF8Encoding]::new($false))
& node 'scripts/make-driver-manifest.js' $manifestConfigPath $manifestPath
if ($LASTEXITCODE) { throw 'Linux .ko driver manifest generation failed.' }

$baseConfig = Get-Content -LiteralPath (Join-Path $baseEspPath 'limine.conf') -Raw
foreach ($tag in @(
    'driver:windows-compat-fde8',
    'manifest:driver:windows-compat-fde8',
    'manifest:driver:ahci-dma-test',
    'manifest:driver:cherryusb-host'
)) {
    $pattern = '(?m)^\s*module_path:[^\r\n]*\r?\n\s*module_string:\s*' +
        [regex]::Escape($tag) + '\s*\r?\n'
    $updated = [regex]::Replace($baseConfig, $pattern, '')
    # The baseline image may already omit the optional Windows smoke runner.
    # Strip a matching tag when present but do not make this Linux-only harness
    # depend on that unrelated fixture being built into the ESP image.
    $baseConfig = $updated
}
$modulePattern = '(?m)^\s*module_path:[^\r\n]*\r?\n' +
    '\s*module_string:\s*driver-module:0000fde8:[0-9a-f]{64}\s*\r?\n'
$baseConfig = [regex]::Replace($baseConfig, $modulePattern, '')

if ($MinimalBoot) {
    $requiredTags = @('user:root', 'user:supervisor', 'user:driver-control',
        'linux:smoke', 'osapp:hello', 'fs:fat-demo', 'fs:ext-demo',
        'driver:uart-echo', 'manifest:driver:uart-echo')
    $pairs = [regex]::Matches($baseConfig,
        '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
    foreach ($pair in $pairs) {
        if ($pair.Groups[1].Value.Trim() -notin $requiredTags) {
            $baseConfig = $baseConfig.Replace($pair.Value, '')
        }
    }
}

$bootFiles = [regex]::Matches(
    $baseConfig, '(?m)^\s*(?:module_path|path):\s*boot\(\):/([^#\s]+)')
$extModule = [regex]::Match($baseConfig,
    '(?m)^[\t ]*module_path:[\t ]*boot\(\):/([^#\s]+)[^\r\n]*\r?\n[\t ]*module_string:[\t ]*fs:ext-demo[\t ]*\r?$')
foreach ($match in $bootFiles) {
    $relativePath = $match.Groups[1].Value
    if ($relativePath -match '(^|[/\\])\.\.([/\\]|$)' -or
        [IO.Path]::IsPathRooted($relativePath)) {
        throw "Unsafe boot file path in Limine config: $relativePath"
    }
    $source = if ($relativePath -eq 'linux-smoke.elf') {
        $linuxSmokeImage
    } elseif ($relativePath -eq 'kernel.elf') {
        $KernelImage
    } elseif ($extImagePath -and $extModule.Success -and
              $relativePath -eq $extModule.Groups[1].Value) {
        $extImagePath
    } else {
        Join-Path $baseEspPath $relativePath
    }
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Boot image file referenced by Limine is missing: $source"
    }
    $destination = Join-Path $bootDirectory $relativePath
    New-Item -ItemType Directory -Force `
        -Path (Split-Path -Parent $destination) | Out-Null
    Copy-Item -LiteralPath $source -Destination $destination -Force
}
Copy-Item -LiteralPath (Join-Path $baseEspPath 'EFI') `
    -Destination (Join-Path $bootDirectory 'EFI') -Recurse -Force
Copy-Item -LiteralPath $runnerPath `
    -Destination (Join-Path $bootDirectory 'e1000-os-runner.elf') -Force
Copy-Item -LiteralPath $manifestPath `
    -Destination (Join-Path $bootDirectory 'driver-linux-ko-e1000.manifest') -Force
foreach ($smokeImage in @(
    'windows-pe-smoke.exe', 'windows-pe-smoke-dll.dll',
    'windows-pe-msvcrt-smoke.exe', 'windows-pe-win32-smoke.exe',
    'kernel32.dll', 'msvcrt.dll'
)) {
    $source = Join-Path $baseEspPath $smokeImage
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Kernel boot requires the PE smoke fixture: $source"
    }
    Copy-Item -LiteralPath $source `
        -Destination (Join-Path $bootDirectory $smokeImage) -Force
}

if ($baseConfig -match '(?m)^\s*module_string:\s*' +
        [regex]::Escape($moduleTag) + '\s*$' -or
    $baseConfig -match '(?m)^\s*module_string:\s*' +
        [regex]::Escape($manifestTag) + '\s*$') {
    throw 'Linux .ko QEMU manifest tags already exist in the base Limine config.'
}
$moduleLines = @(
    "    module_path: boot():/windows-pe-smoke.exe",
    '    module_string: windows:pe-smoke',
    "    module_path: boot():/windows-pe-smoke-dll.dll",
    '    module_string: windows:pe-smoke-dll',
    "    module_path: boot():/windows-pe-msvcrt-smoke.exe",
    '    module_string: windows:pe-msvcrt-smoke',
    "    module_path: boot():/windows-pe-win32-smoke.exe",
    '    module_string: windows:pe-win32-smoke',
    "    module_path: boot():/kernel32.dll",
    '    module_string: windows:kernel32',
    "    module_path: boot():/msvcrt.dll",
    '    module_string: windows:msvcrt',
    "    module_path: boot():/e1000-os-runner.elf",
    "    module_string: $moduleTag",
    "    module_path: boot():/driver-linux-ko-e1000.manifest",
    "    module_string: $manifestTag"
)
$template = $baseConfig.TrimEnd() + "`n" + ($moduleLines -join "`n") + "`n"
$template = [regex]::Replace(
    $template,
    '(?m)^([\t ]*(?:module_path|path):[\t ]*boot\(\):/[^\s#]+)#[0-9a-f]{128}',
    '$1')
$template | Set-Content -LiteralPath $templatePath -Encoding ascii
& node 'scripts/make-limine-config.js' $templatePath $bootDirectory $bootConfigPath
if ($LASTEXITCODE) { throw 'Linux .ko QEMU boot image hash generation failed.' }

Remove-Item -LiteralPath $logPath -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $netdumpPath -ErrorAction SilentlyContinue
$netdevSpec = if ($NetBackend -eq 'hub') {
    'hubport,id=net0,hubid=0'
} else {
    'user,id=net0'
}
$netdumpFile = $netdumpPath -replace '\\', '/'
$arguments = if ($Accel -eq 'tcg') {
    @('-accel', 'tcg,tb-size=64')
} elseif ($Accel) {
    @('-accel', $Accel)
} else {
    @()
}
$arguments += @(
    '-machine', 'q35', '-m', '512', '-smp', '4',
    '-device', 'intel-iommu',
    '-netdev', $netdevSpec,
    '-object', "filter-dump,id=netdump,netdev=net0,file=$netdumpFile",
    '-device', 'pcie-root-port,id=rp1,bus=pcie.0,addr=2,chassis=1,slot=1',
    '-device', 'e1000,netdev=net0,bus=rp1,addr=0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
    '-drive', "format=raw,file=fat:rw:$bootDirectory",
    '-serial', "file:$logPath", '-serial', 'null', '-display', 'none',
    '-qmp', 'stdio',
    '-no-reboot', '-no-shutdown'
)
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.WorkingDirectory = $repoRoot
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.RedirectStandardInput = $true
$start.RedirectStandardOutput = $true
$start.RedirectStandardError = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
if ($start.PSObject.Properties.Name -contains 'ArgumentList') {
    foreach ($argument in $arguments) {
        [void]$start.ArgumentList.Add($argument)
    }
} else {
    $start.Arguments = (($arguments | ForEach-Object {
        '"' + $_.Replace('"', '\"') + '"'
    }) -join ' ')
}

try {
    $qemuProcess = [Diagnostics.Process]::Start($start)
    $qemuErrors = $qemuProcess.StandardError.ReadToEndAsync()
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    $initMarker = '[user:linux-ko-e1000] driver-compat: guest init completed'
    $stopMarker = '[user:linux-ko-e1000] driver-compat: orderly stop completed'
    $exitMarker = '[user:linux-ko-e1000] driver-compat runner exit status = 0'
    $failureMarkers = @(
        '[user:linux-ko-e1000] driver-compat: module rejected',
        '[user:linux-ko-e1000] driver-compat: init could not start',
        '[user:irq-supervisor] driver IRQ deadline exceeded',
        'KERNEL PANIC'
    )
    while ([DateTime]::UtcNow -lt $deadline) {
        $serial = Read-QemuSerialText $logPath
        foreach ($failureMarker in $failureMarkers) {
            if ($serial.Contains($failureMarker)) {
                throw "Linux .ko QEMU guest failed at '$failureMarker'. Serial log: $logPath"
            }
        }
        if ($RequireLinuxSmoke -and
            $serial -match 'Linux (?:x86-64 syscall slice|smoke failure:|execve [^\r\n]*):? ?FAIL') {
            throw "Linux syscall smoke failed. Serial log: $logPath"
        }
        if ($serial -match '(?m)^USER FAULT [^\r\n]* after linux-ko-e1000\b') {
            throw "Linux .ko runner faulted in Ring 3. Serial log: $logPath"
        }
        if ($serial -match '(?m)^\[user:linux-ko-e1000\] driver-compat runner exit status = (\d+)\s*$' -and
            $Matches[1] -ne '0') {
            throw "Linux .ko runner exited with status $($Matches[1]). Serial log: $logPath"
        }
        if ($serial.Contains($initMarker)) {
            if ($serial.Contains('[user:linux-ko-e1000] driver-compat: test requested orderly stop') -and
                $serial.Contains($stopMarker) -and $serial.Contains($exitMarker)) {
                Write-Output 'PASS real Ubuntu e1000.ko initialized, ran, executed its unload path, and released runner resources in the OS Ring 3 DBT runner.'
                Write-Output "Serial log: $logPath"
                break
            }
        }
        if ($qemuProcess.HasExited) {
            throw "QEMU exited before the Linux .ko stayed active. Serial log: $logPath"
        }
        [void]$qemuProcess.WaitForExit(250)
    }
    $serial = Read-QemuSerialText $logPath
    if (-not $serial.Contains($initMarker) -or
        -not $serial.Contains($stopMarker) -or
        -not $serial.Contains($exitMarker)) {
        throw "QEMU did not complete Linux .ko init, unload, and cleanup within $WaitSeconds seconds. Serial log: $logPath"
    }
    if ($RequireLinuxSmoke -and
        (-not $serial.Contains('Linux x86-64 syscall + FatFs/lwext4 + Null.sys contract: PASS') -or
         -not $serial.Contains('Linux execve argv/envp: PASS'))) {
        throw "Linux syscall or execve smoke did not pass. Serial log: $logPath"
    }
} finally {
    if ($qemuProcess -and -not $qemuProcess.HasExited) {
        # Request a clean QEMU exit before falling back to termination.
        try {
            $qemuProcess.StandardInput.WriteLine('{"execute":"qmp_capabilities"}')
            $qemuProcess.StandardInput.WriteLine('{"execute":"quit"}')
            $qemuProcess.StandardInput.Flush()
            [void]$qemuProcess.WaitForExit(10000)
        } catch { }
        if (-not $qemuProcess.HasExited) { $qemuProcess.Kill() }
        $qemuProcess.WaitForExit()
    }
    if ($qemuProcess) {
        $qemuErrorText = $qemuErrors.GetAwaiter().GetResult()
        if ($qemuErrorText) { Write-Output "QEMU diagnostics: $qemuErrorText" }
        $qemuProcess.Dispose()
    }
}

if ($RequireDhcp) {
    & python 'scripts/check-dhcp-pcap.py' $netdumpPath
    if ($LASTEXITCODE) { throw "DHCP exchange was incomplete. Capture: $netdumpPath" }
}




