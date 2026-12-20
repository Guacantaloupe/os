param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 1024,
    [ValidateRange(10, 600)][int]$WaitSeconds = 120,
    [string]$RuntimeImage = 'build/kde-usr-runtime-gpt.img',
    [switch]$ShowDisplay
)
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$appSource = 'build/kde-x86_64-stage/usr/bin/kmimetypefinder5'
$appFile = 'kde-kmimetypefinder5.elf'
$appTag = 'linux:kde-smoke'
$markerFile = 'kde-runtime-usr.marker'
$markerTag = 'runtime:usr'
$baseRuntimeTags = @(
    'lib:ld.so', 'lib:libc.so', 'lib:libpthread.so', 'lib:libm.so',
    'lib:libdl.so', 'lib:librt.so'
)
$forbiddenTags = @(
    'lib:libQt6Core.so.6', 'lib:libQt6DBus.so.6',
    'lib:libKF6CoreAddons.so.6', 'lib:libKF6I18n.so.6',
    'lib:libresolv.so'
)

if (-not (Test-Path -LiteralPath $appSource -PathType Leaf)) {
    throw "Missing KDE smoke input: $appSource"
}
if ([IO.Path]::IsPathRooted($RuntimeImage)) {
    $resolvedRuntimeImage = [IO.Path]::GetFullPath($RuntimeImage)
} else {
    $resolvedRuntimeImage = [IO.Path]::GetFullPath(
        (Join-Path $repoRoot $RuntimeImage))
}
if (-not (Test-Path -LiteralPath $resolvedRuntimeImage -PathType Leaf)) {
    throw "Missing KDE /usr runtime image: $resolvedRuntimeImage; run scripts/build-kde-usr-runtime.ps1 first."
}

$baseEsp = Join-Path $repoRoot 'esp'
if (-not (Test-Path -LiteralPath (Join-Path $baseEsp 'limine.conf') -PathType Leaf)) {
    throw 'The base ESP is missing esp/limine.conf; build the x86-64 image first.'
}

$bootRoot = Join-Path $repoRoot 'build/kde-usr-runtime-esp'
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
Set-Content -LiteralPath (Join-Path $bootRoot $markerFile) -Value 'runtime:usr' -Encoding ascii

$templatePath = Join-Path $repoRoot 'build/kde-usr-runtime-limine.template'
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
foreach ($tag in $forbiddenTags) {
    if ($existingTags.ContainsKey($tag)) {
        throw "Base ESP already defines $tag; the /usr runtime load would not be isolated."
    }
}
foreach ($tag in @($appTag, $markerTag)) {
    if ($existingTags.ContainsKey($tag)) {
        throw "Base ESP already defines $tag; use a clean base image."
    }
}

$templateLines = [Collections.Generic.List[string]]::new()
foreach ($line in $configLines) { $templateLines.Add($line) }
$templateLines.Add("module_path: boot():/$appFile")
$templateLines.Add("module_string: $appTag")
$templateLines.Add("module_path: boot():/$markerFile")
$templateLines.Add("module_string: $markerTag")
Set-Content -LiteralPath $templatePath -Value $templateLines -Encoding ascii
& node 'scripts/make-limine-config.js' $templatePath $bootRoot `
    (Join-Path $bootRoot 'limine.conf')
if ($LASTEXITCODE) { throw 'Could not generate the KDE /usr runtime Limine configuration.' }
& node 'scripts/verify-limine-config.js' $bootRoot
if ($LASTEXITCODE) {
    throw 'KDE /usr runtime ESP Limine paths are stale or invalid.'
}

$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$log = Join-Path $repoRoot 'build/qemu-x86-kde-usr-runtime.log'
if (-not (Test-Path -LiteralPath $qemu -PathType Leaf)) { throw "QEMU was not found at $qemu" }
if (-not (Test-Path -LiteralPath $ovmf -PathType Leaf)) { throw "OVMF was not found at $ovmf" }
$runRuntimeImage = Join-Path $repoRoot 'build/kde-usr-runtime-run.img'
Copy-Item -LiteralPath $resolvedRuntimeImage -Destination $runRuntimeImage -Force
$arguments = @(
    '-machine', 'q35', '-m', $MemoryMiB.ToString(), '-smp', '4',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2',
    '-drive', "if=none,id=ahci-disk,format=raw,file=$runRuntimeImage",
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
$start.RedirectStandardError = $true
$start.RedirectStandardOutput = $true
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
$stderrTask = $process.StandardError.ReadToEndAsync()
$stdoutTask = $process.StandardOutput.ReadToEndAsync()
$markers = @(
    'storage: KDE runtime root mounted read-only at /usr',
    'kde-smoke: launched Linux KDE/Qt application',
    'text/plain',
    'kde-smoke: exited with status 0'
)
$markerFound = $false
$exitedBeforeStop = $false
$exitCodeBeforeStop = 0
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
    $qemuStderr = ''
    $qemuStdout = ''
    try { $qemuStderr = $stderrTask.GetAwaiter().GetResult() } catch { }
    try { $qemuStdout = $stdoutTask.GetAwaiter().GetResult() } catch { }
    Set-Content -LiteralPath (Join-Path $repoRoot 'build/qemu-x86-kde-usr-runtime.stderr.log') -Value $qemuStderr -Encoding utf8
    Set-Content -LiteralPath (Join-Path $repoRoot 'build/qemu-x86-kde-usr-runtime.stdout.log') -Value $qemuStdout -Encoding utf8
}
if (-not $markerFound) {
    $state = if ($exitedBeforeStop) {
        "QEMU exited early with code $exitCodeBeforeStop"
    } else {
        'QEMU was still running'
    }
    $stderrHint = if ($qemuStderr) { " QEMU stderr: $($qemuStderr.Trim())" } else { '' }
    throw "KDE /usr runtime test did not emit the expected markers ($($markers -join ', ')) within $WaitSeconds seconds; $state; inspect $log$stderrHint"
}
if ($exitedBeforeStop -and $exitCodeBeforeStop -ne 0) {
    throw "QEMU exited unexpectedly with code $exitCodeBeforeStop; inspect $log"
}
Write-Output 'PASS KDE/Qt app loaded its Qt/KF6 libraries from the read-only ext4 /usr runtime root'
Write-Output "Serial log: $log"
