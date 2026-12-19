param(
    [ValidateRange(30, 600)][int]$WaitSeconds = 120
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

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

$fixtureDir = 'build/linux-ko-callback'
$kernelDir = 'build/real-linux-ko-ubuntu-6.8.0-31/root'
$ko = Join-Path $fixtureDir 'libcurve25519.ko'
$allowlist = Join-Path $fixtureDir 'allowlist-libcurve25519.txt'
$symvers = Join-Path $kernelDir 'usr/src/linux-headers-6.8.0-31-generic/Module.symvers'
$kernelConfig = Join-Path $kernelDir 'boot/config-6.8.0-31-generic'
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$required = @($ko, $allowlist, $symvers, $kernelConfig, $qemu, $ovmf,
              'esp/kernel.elf', 'esp/EFI/BOOT/BOOTX64.EFI')
foreach ($path in $required) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required Linux .ko QEMU fixture is missing: $path"
    }
}

$outputDirectory = Join-Path $fixtureDir 'os-qemu'
$bootDirectory = Join-Path $outputDirectory 'boot'
$runnerPath = Join-Path $fixtureDir 'libcurve25519-os-runner.elf'
$manifestConfigPath = Join-Path $outputDirectory 'driver-linux-ko-smoke.json'
$manifestPath = Join-Path $outputDirectory 'driver-linux-ko-smoke.manifest'
$templatePath = Join-Path $outputDirectory 'limine-template.conf'
$bootConfigPath = Join-Path $bootDirectory 'limine.conf'
$logPath = Join-Path $outputDirectory 'serial.log'
$moduleTag = 'driver:linux-ko-libcurve25519'
$manifestTag = "manifest:$moduleTag"
$driverId = 65001
$qemuProcess = $null

New-Item -ItemType Directory -Force -Path $outputDirectory, $bootDirectory |
    Out-Null

& python 'scripts/package-linux-driver-compat.py' $ko $symvers `
    --allowlist $allowlist `
    --vermagic '6.8.0-31-generic SMP preempt mod_unload modversions ' `
    --profile-id 0x680031 --target-isa x86_64 `
    --kernel-config $kernelConfig --fentry-no-consumer `
    --test-auto-stop-after-ticks 250 `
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
    name = 'linux-ko-libcurve25519'
    image_module = $moduleTag
    entry = $entry
    user_stack = 2147483648
    resources = @()
}
[IO.File]::WriteAllText(
    $manifestConfigPath,
    ($manifestConfig | ConvertTo-Json -Depth 8) + "`n",
    [Text.UTF8Encoding]::new($false))
& node 'scripts/make-driver-manifest.js' $manifestConfigPath $manifestPath
if ($LASTEXITCODE) { throw 'Linux .ko driver manifest generation failed.' }

$baseConfig = Get-Content -LiteralPath 'esp/limine.conf' -Raw
foreach ($tag in @(
    'driver:windows-compat-fde8',
    'manifest:driver:windows-compat-fde8'
)) {
    $pattern = '(?m)^\s*module_path:[^\r\n]*\r?\n\s*module_string:\s*' +
        [regex]::Escape($tag) + '\s*\r?\n'
    $updated = [regex]::Replace($baseConfig, $pattern, '')
    if ($updated -ceq $baseConfig) {
        throw "Expected isolated Windows test module was not found: $tag"
    }
    $baseConfig = $updated
}
$modulePattern = '(?m)^\s*module_path:[^\r\n]*\r?\n' +
    '\s*module_string:\s*driver-module:0000fde8:[0-9a-f]{64}\s*\r?\n'
$baseConfig = [regex]::Replace($baseConfig, $modulePattern, '')

$bootFiles = [regex]::Matches(
    $baseConfig, '(?m)^\s*(?:module_path|path):\s*boot\(\):/([^#\s]+)')
foreach ($match in $bootFiles) {
    $relativePath = $match.Groups[1].Value
    if ($relativePath -match '(^|[/\\])\.\.([/\\]|$)' -or
        [IO.Path]::IsPathRooted($relativePath)) {
        throw "Unsafe boot file path in Limine config: $relativePath"
    }
    $source = Join-Path 'esp' $relativePath
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Boot image file referenced by Limine is missing: $source"
    }
    $destination = Join-Path $bootDirectory $relativePath
    New-Item -ItemType Directory -Force `
        -Path (Split-Path -Parent $destination) | Out-Null
    Copy-Item -LiteralPath $source -Destination $destination -Force
}
Copy-Item -LiteralPath 'esp/EFI' `
    -Destination (Join-Path $bootDirectory 'EFI') -Recurse -Force
Copy-Item -LiteralPath $runnerPath `
    -Destination (Join-Path $bootDirectory 'libcurve25519-os-runner.elf') -Force
Copy-Item -LiteralPath $manifestPath `
    -Destination (Join-Path $bootDirectory 'driver-linux-ko-smoke.manifest') -Force

if ($baseConfig -match '(?m)^\s*module_string:\s*' +
        [regex]::Escape($moduleTag) + '\s*$' -or
    $baseConfig -match '(?m)^\s*module_string:\s*' +
        [regex]::Escape($manifestTag) + '\s*$') {
    throw 'Linux .ko QEMU manifest tags already exist in the base Limine config.'
}
$moduleLines = @(
    "    module_path: boot():/libcurve25519-os-runner.elf",
    "    module_string: $moduleTag",
    "    module_path: boot():/driver-linux-ko-smoke.manifest",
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
$arguments = @(
    '-machine', 'q35', '-m', '512', '-smp', '4',
    '-device', 'intel-iommu',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
    '-drive', "format=raw,file=fat:rw:$bootDirectory",
    '-serial', "file:$logPath", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown'
)
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.WorkingDirectory = $repoRoot
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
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
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    $initMarker = '[user:linux-ko-libcurve25519] driver-compat: guest init completed'
    $stopMarker = '[user:linux-ko-libcurve25519] driver-compat: orderly stop completed'
    $exitMarker = '[user:linux-ko-libcurve25519] driver-compat runner exit status = 0'
    $failureMarkers = @(
        '[user:linux-ko-libcurve25519] driver-compat: module rejected',
        '[user:linux-ko-libcurve25519] driver-compat: init could not start',
        'KERNEL PANIC'
    )
    while ([DateTime]::UtcNow -lt $deadline) {
        $serial = Read-QemuSerialText $logPath
        foreach ($failureMarker in $failureMarkers) {
            if ($serial.Contains($failureMarker)) {
                throw "Linux .ko QEMU guest failed at '$failureMarker'. Serial log: $logPath"
            }
        }
        if ($serial -match '(?m)^USER FAULT [^\r\n]* after linux-ko-libcurve25519\b') {
            throw "Linux .ko runner faulted in Ring 3. Serial log: $logPath"
        }
        if ($serial -match '(?m)^\[user:linux-ko-libcurve25519\] driver-compat runner exit status = (\d+)\s*$' -and
            $Matches[1] -ne '0') {
            throw "Linux .ko runner exited with status $($Matches[1]). Serial log: $logPath"
        }
        if ($serial.Contains($initMarker)) {
            if ($serial.Contains('[user:linux-ko-libcurve25519] driver-compat: test requested orderly stop') -and
                $serial.Contains($stopMarker) -and $serial.Contains($exitMarker)) {
                Write-Output 'PASS real Ubuntu libcurve25519.ko initialized, ran, executed its unload path, and released runner resources in the OS Ring 3 DBT runner.'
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
} finally {
    if ($qemuProcess -and -not $qemuProcess.HasExited) {
        $qemuProcess.Kill()
        $qemuProcess.WaitForExit()
    }
    if ($qemuProcess) { $qemuProcess.Dispose() }
}
