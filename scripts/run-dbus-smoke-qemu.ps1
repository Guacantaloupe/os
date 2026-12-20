param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 1024,
    [ValidateRange(10, 600)][int]$WaitSeconds = 120,
    [switch]$ShowDisplay
)
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$appSource = 'build/dbus-x86_64-stage/usr/bin/dbus-daemon'
$clientSource = 'build/dbus-x86_64-stage/usr/bin/dbus-send'
$configSource = 'config/dbus-session-smoke.conf'
$appFile = 'dbus-daemon'
$appTag = 'linux:dbus-smoke'
$clientFile = 'dbus-send'
$clientTag = 'linux:dbus-send-smoke'
$configFile = 'dbus-session-smoke.conf'
$configTag = 'lib:dbus-session-smoke.conf'
$baseRuntimeTags = @(
    'lib:ld.so', 'lib:libc.so', 'lib:libpthread.so', 'lib:libm.so',
    'lib:libdl.so', 'lib:librt.so'
)

foreach ($required in @($appSource, $clientSource, $configSource)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Missing D-Bus smoke input: $required"
    }
}
$baseEsp = Join-Path $repoRoot 'esp'
if (-not (Test-Path -LiteralPath (Join-Path $baseEsp 'limine.conf') -PathType Leaf)) {
    throw 'The base ESP is missing esp/limine.conf; build the x86-64 image first.'
}

$bootRoot = Join-Path $repoRoot 'build/dbus-smoke-esp'
if (Test-Path -LiteralPath $bootRoot) {
    $resolvedBootRoot = [IO.Path]::GetFullPath($bootRoot)
    $resolvedBuildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))
    if (-not $resolvedBootRoot.StartsWith($resolvedBuildRoot + [IO.Path]::DirectorySeparatorChar,
                                           [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to replace staging path outside build/: $resolvedBootRoot"
    }
    Remove-Item -LiteralPath $resolvedBootRoot -Recurse -Force
}
New-Item -ItemType Directory -Path $bootRoot | Out-Null
Get-ChildItem -LiteralPath $baseEsp -Force |
    Copy-Item -Destination $bootRoot -Recurse -Force
Copy-Item -LiteralPath $appSource -Destination (Join-Path $bootRoot $appFile) -Force
Copy-Item -LiteralPath $clientSource -Destination (Join-Path $bootRoot $clientFile) -Force
Copy-Item -LiteralPath $configSource -Destination (Join-Path $bootRoot $configFile) -Force

$templatePath = Join-Path $repoRoot 'build/dbus-smoke-limine.template'
$configLines = @((Get-Content -LiteralPath (Join-Path $bootRoot 'limine.conf')) |
    ForEach-Object { $_ -replace '#[0-9a-fA-F]{128}', '' })
$existingTags = @{}
foreach ($line in $configLines) {
    if ($line -match '^\s*module_string:\s*(\S+)\s*$') {
        $existingTags[$Matches[1]] = $true
    }
}
foreach ($tag in $baseRuntimeTags) {
    if (-not $existingTags.ContainsKey($tag)) {
        throw "Base ESP does not provide the required module tag $tag."
    }
}
foreach ($tag in @($appTag, $clientTag, $configTag)) {
    if ($existingTags.ContainsKey($tag)) {
        throw "Base ESP already defines $tag; use a clean base image."
    }
}

$templateLines = [Collections.Generic.List[string]]::new()
foreach ($line in $configLines) { $templateLines.Add($line) }
$templateLines.Add("module_path: boot():/$appFile")
$templateLines.Add("module_string: $appTag")
$templateLines.Add("module_path: boot():/$clientFile")
$templateLines.Add("module_string: $clientTag")
$templateLines.Add("module_path: boot():/$configFile")
$templateLines.Add("module_string: $configTag")
Set-Content -LiteralPath $templatePath -Value $templateLines -Encoding ascii
& node 'scripts/make-limine-config.js' $templatePath $bootRoot `
    (Join-Path $bootRoot 'limine.conf')
if ($LASTEXITCODE) { throw 'Could not generate the D-Bus smoke Limine configuration.' }
& node 'scripts/verify-limine-config.js' $bootRoot
if ($LASTEXITCODE) {
    throw 'D-Bus smoke ESP Limine paths are stale or invalid.'
}

$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$log = Join-Path $repoRoot 'build/qemu-x86-dbus-smoke.log'
if (-not (Test-Path -LiteralPath $qemu -PathType Leaf)) { throw "QEMU was not found at $qemu" }
if (-not (Test-Path -LiteralPath $ovmf -PathType Leaf)) { throw "OVMF was not found at $ovmf" }
if (-not (Test-Path -LiteralPath 'build/ext2-demo.img' -PathType Leaf)) {
    throw 'build/ext2-demo.img is required by the standard x86-64 boot test.'
}
$arguments = @(
    '-machine', 'q35', '-m', $MemoryMiB.ToString(), '-smp', '4',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2',
    '-drive', 'if=none,id=ahci-disk,format=raw,file=build/ext2-demo.img',
    '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
    '-drive', "format=raw,file=fat:rw:$bootRoot",
    '-serial', "file:$log", '-serial', 'null',
    '-no-reboot', '-no-shutdown'
)
if ($ShowDisplay) {
    $arguments += @('-display', 'gtk')
} else {
    $arguments += @('-display', 'none')
}
$quoted = foreach ($argument in $arguments) {
    if ($argument -notmatch '[\s"]') { $argument; continue }
    '"' + ($argument -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.WorkingDirectory = $repoRoot
$start.Arguments = $quoted -join ' '
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
function Read-SerialLog([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}

$process = [Diagnostics.Process]::Start($start)
$markers = @(
    'dbus-smoke: launched session bus daemon',
    'unix:path=/ext/dbus-smoke.sock',
    'dbus-send-smoke: launched D-Bus client probe',
    'dbus-send-smoke: exited with status 0'
)
$markerFound = $false
$exitedBeforeStop = $false
$exitCodeBeforeStop = 0
$earlyExit = $false
try {
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($process.HasExited) { break }
        $serial = Read-SerialLog $log
        $allMarkers = $true
        foreach ($marker in $markers) {
            if (-not $serial.Contains($marker)) { $allMarkers = $false; break }
        }
        if ($allMarkers) {
            $markerFound = $true
            Start-Sleep -Milliseconds 1000
            $serial = Read-SerialLog $log
            $earlyExit = $serial.Contains('dbus-smoke: exited with status')
            break
        }
        Start-Sleep -Milliseconds 500
    }
} finally {
    $exitedBeforeStop = $process.HasExited
    if ($exitedBeforeStop) { $exitCodeBeforeStop = $process.ExitCode }
    if (-not $process.HasExited) {
        try { $process.Kill() } catch { }
        try { [void]$process.WaitForExit(5000) } catch { }
    }
}
if (-not $markerFound) {
    throw "D-Bus smoke did not emit the expected markers ($($markers -join ', ')) within $WaitSeconds seconds; inspect $log"
}
if ($earlyExit) {
    throw "dbus-daemon exited after printing its address; inspect $log"
}
if ($exitedBeforeStop -and $exitCodeBeforeStop -ne 0) {
    throw "QEMU exited unexpectedly with code $exitCodeBeforeStop; inspect $log"
}
Write-Output 'PASS D-Bus session daemon served dbus-send ListNames under the OS Linux ABI'
Write-Output "Serial log: $log"
