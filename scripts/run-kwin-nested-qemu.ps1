param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 2048,
    [ValidateRange(10, 1800)][int]$WaitSeconds = 600,
    [ValidateRange(0, 300)][int]$PostMarkerSeconds = 10,
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(1, 16)][int]$CpuCount = 4,
    [string]$RuntimeImage = 'build/kwin-runtime-gpt.img',
    [string]$ExtVolumeImage = 'build/kwin-ext-volume.img',
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$CompositorImage,
    [string]$LinuxSmokeImage,
    [string]$MlibcAppImage,
    [switch]$ShowDisplay,
    [switch]$WithPlasmaShell,
    [switch]$RequireDmaBufFrame,
    [switch]$RequireKWinShmFrame,
    [switch]$PreferBuiltKWinLibrary,
    [switch]$PreferBuiltMesaLibraries
)
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$appSource = 'build/kde-x86_64-stage/usr/bin/kwin_wayland'
$appFile = 'kwin_wayland'
$appTag = 'linux:kwin-nested'
$markerFile = 'kwin-runtime-usr.marker'
$markerTag = 'runtime:usr'
$dbusDaemonSource = 'build/dbus-x86_64-stage/usr/bin/dbus-daemon'
$dbusDaemonFile = 'dbus-daemon'
$dbusDaemonTag = 'linux:dbus-smoke'
$dbusSendSource = 'build/dbus-x86_64-stage/usr/bin/dbus-send'
$dbusSendFile = 'dbus-send'
$dbusSendTag = 'linux:dbus-send-smoke'
$dbusConfigSource = 'config/dbus-session-smoke.conf'
$dbusConfigFile = 'dbus-session-smoke.conf'
$dbusConfigTag = 'lib:dbus-session-smoke.conf'
$plasmaShellSource = 'build/kde-x86_64-stage/usr/bin/plasmashell'
$plasmaShellFile = 'plasmashell'
$plasmaShellTag = 'linux:plasmashell-smoke'
$baseRuntimeTags = @(
    'lib:ld.so', 'lib:libc.so', 'lib:libpthread.so', 'lib:libm.so',
    'lib:libdl.so', 'lib:librt.so'
)
$forbiddenTags = @(
    'lib:libQt6Core.so.6', 'lib:libQt6DBus.so.6',
    'lib:libQt6Gui.so.6', 'lib:libQt6WaylandClient.so.6',
    'lib:libKF6CoreAddons.so.6', 'lib:libKF6WindowSystem.so.6',
    'lib:libkwin.so.6', 'lib:libresolv.so'
)

$requiredInputs = @($appSource, $dbusDaemonSource, $dbusSendSource, $dbusConfigSource)
if ($WithPlasmaShell) { $requiredInputs += $plasmaShellSource }
if ($PreferBuiltKWinLibrary) {
    $requiredInputs += 'build/kde-kwin-x86_64/bin/libkwin.so.6'
}
if ($PreferBuiltMesaLibraries) {
    $requiredInputs += 'build/mesa-egl-x86_64-stage/usr/lib/libEGL.so.1'
    $gallium = @(Get-ChildItem 'build/mesa-egl-x86_64-stage/usr/lib' `
        -Filter 'libgallium-*.so' -File -ErrorAction SilentlyContinue)
    if ($gallium.Count -ne 1) {
        throw 'The Mesa stage must contain exactly one libgallium-*.so library.'
    }
    $builtGallium = Join-Path 'build/mesa-x86_64/src/gallium/targets/dri' $gallium[0].Name
    if ((Test-Path -LiteralPath $builtGallium -PathType Leaf) -and
        (Get-FileHash -LiteralPath $builtGallium).Hash -ne
            (Get-FileHash -LiteralPath $gallium[0].FullName).Hash) {
        throw 'The Mesa stage is stale. Run scripts/stage-mesa-egl-gbm.ps1 after building Mesa.'
    }
    $requiredInputs += $gallium[0].FullName
}
foreach ($required in $requiredInputs) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Missing KWin nested smoke input: $required"
    }
}
if ([IO.Path]::IsPathRooted($RuntimeImage)) {
    $resolvedRuntimeImage = [IO.Path]::GetFullPath($RuntimeImage)
} else {
    $resolvedRuntimeImage = [IO.Path]::GetFullPath(
        (Join-Path $repoRoot $RuntimeImage))
}
if (-not (Test-Path -LiteralPath $resolvedRuntimeImage -PathType Leaf)) {
    throw "Missing KWin nested /usr runtime image: $resolvedRuntimeImage; run scripts/build-kwin-runtime.ps1 first."
}
if ([IO.Path]::IsPathRooted($ExtVolumeImage)) {
    $resolvedExtVolumeImage = [IO.Path]::GetFullPath($ExtVolumeImage)
} else {
    $resolvedExtVolumeImage = [IO.Path]::GetFullPath(
        (Join-Path $repoRoot $ExtVolumeImage))
}
if (-not (Test-Path -LiteralPath $resolvedExtVolumeImage -PathType Leaf)) {
    throw "Missing KDE /ext volume: $resolvedExtVolumeImage; run scripts/build-kwin-ext-volume.ps1 first."
}
if ((Get-Item -LiteralPath $resolvedExtVolumeImage).Length -gt 64MB) {
    throw "KDE /ext volume exceeds the 64 MiB bootdisk limit: $resolvedExtVolumeImage"
}

$baseEsp = if ([IO.Path]::IsPathRooted($BaseEsp)) {
    [IO.Path]::GetFullPath($BaseEsp)
} else {
    [IO.Path]::GetFullPath((Join-Path $repoRoot $BaseEsp))
}
if (-not (Test-Path -LiteralPath (Join-Path $baseEsp 'limine.conf') -PathType Leaf)) {
    throw "The base ESP is missing limine.conf: $baseEsp"
}

$mlibcMarkers = @(
    'mlibc concurrent VFS and poll PASS',
    'mlibc 1152 adjacent mmap intervals PASS',
    'mlibc mmap capacity and recovery PASS',
    'mlibc KSharedDataCache allocation PASS',
    'mlibc Linux VM compatibility PASS',
    'mlibc concurrent futex bitsets PASS',
    'mlibc concurrent mmap syscall returns PASS'
)
$baseConfig = [IO.File]::ReadAllText((Join-Path $baseEsp 'limine.conf'))
$mlibcModule = [regex]::Match($baseConfig,
    '(?m)^[\t ]*module_path:[\t ]*boot\(\):/([^\s#]+)[^\r\n]*\r?\n[\t ]*module_string:[\t ]*linux:mlibc-app[\t ]*\r?$')
if ($mlibcModule.Success) {
    $mlibcImage = if ($MlibcAppImage) { $MlibcAppImage } else {
        Join-Path $baseEsp $mlibcModule.Groups[1].Value
    }
    $mlibcBytes = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes(
        (Resolve-Path -LiteralPath $mlibcImage).Path))
    foreach ($marker in $mlibcMarkers) {
        if (-not $mlibcBytes.Contains($marker)) {
            throw "The mlibc smoke image lacks '$marker'. Rebuild it with build-mlibc-linux-app.ps1."
        }
    }
}

$runId = [Guid]::NewGuid().ToString('N')
$bootRoot = Join-Path $repoRoot "build/kwin-nested-esp-$runId"
New-Item -ItemType Directory -Path $bootRoot | Out-Null
function Set-KWinBootFile([string]$Source, [string]$Relative) {
    $target = [IO.Path]::GetFullPath((Join-Path $bootRoot $Relative))
    $prefix = [IO.Path]::GetFullPath($bootRoot) + [IO.Path]::DirectorySeparatorChar
    if (-not $target.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Unsafe private boot path: $Relative"
    }
    $sourceFile = Get-Item -LiteralPath $Source
    if ($sourceFile.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Unexpected boot source reparse point: $Source"
    }
    New-Item -ItemType Directory -Force -Path (Split-Path $target -Parent) | Out-Null
    # Remove the private link before replacing it, so the source stays intact.
    if (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Force }
    New-Item -ItemType HardLink -Path $target -Target $sourceFile.FullName | Out-Null
}
foreach ($file in Get-ChildItem -LiteralPath $baseEsp -Recurse -File -Force) {
    $relative = $file.FullName.Substring($baseEsp.Length + 1)
    if ($relative -ieq 'limine.conf') { continue }
    Set-KWinBootFile $file.FullName $relative
}
Copy-Item -LiteralPath (Join-Path $baseEsp 'limine.conf') -Destination (Join-Path $bootRoot 'limine.conf')
if ($KernelImage) { Set-KWinBootFile $KernelImage 'kernel.elf' }
if ($CompositorImage) { Set-KWinBootFile $CompositorImage 'os-wayland-compositor.elf' }
if ($LinuxSmokeImage) { Set-KWinBootFile $LinuxSmokeImage 'linux-smoke.elf' }
if ($MlibcAppImage) { Set-KWinBootFile $MlibcAppImage 'mlibc-linux-app.elf' }
Set-KWinBootFile $appSource $appFile
Remove-Item -LiteralPath (Join-Path $bootRoot $markerFile) -Force -ErrorAction SilentlyContinue
Set-Content -LiteralPath (Join-Path $bootRoot $markerFile) -Value 'runtime:usr' -Encoding ascii
Set-KWinBootFile $dbusDaemonSource $dbusDaemonFile
Set-KWinBootFile $dbusSendSource $dbusSendFile
Set-KWinBootFile $dbusConfigSource $dbusConfigFile
if ($WithPlasmaShell) {
    Set-KWinBootFile $plasmaShellSource $plasmaShellFile
}
# Keep the fs:ext-demo module tag and path, but give KDE a larger writable
# home/cache volume than the legacy 2 MiB demo. The Limine config is rehashed
# below, so replacing boot-ext2.img before that step is intentional.
Set-KWinBootFile $resolvedExtVolumeImage 'boot-ext2.img'

$templatePath = "$bootRoot.limine.template"
$configLines = @((Get-Content -LiteralPath (Join-Path $bootRoot 'limine.conf')) |
    ForEach-Object { $_ -replace '#[0-9a-fA-F]{128}', '' })
$mesaModules = @()
if ($PreferBuiltMesaLibraries) {
    $mesaModules = @(
        @{ Name = 'libEGL.so.1'; Source = 'build/mesa-egl-x86_64-stage/usr/lib/libEGL.so.1' },
        @{ Name = $gallium[0].Name; Source = $gallium[0].FullName }
    )
    foreach ($module in $mesaModules) {
        $module.File = "mesa-override-$($module.Name)"
        $module.Tag = "lib:$($module.Name)"
        $module.InConfig = $false
        for ($i = 1; $i -lt $configLines.Count; ++$i) {
            if ($configLines[$i] -notmatch '^\s*module_string:\s*(\S+)\s*$' -or
                $Matches[1] -ne $module.Tag) { continue }
            if ($configLines[$i - 1] -notmatch '^\s*module_path:') {
                throw "Cannot locate the boot path for $($module.Tag)."
            }
            $configLines[$i - 1] = "    module_path: boot():/$($module.File)"
            $module.InConfig = $true
            break
        }
        Set-KWinBootFile $module.Source $module.File
    }
}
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
$newTags = @($appTag, $markerTag, $dbusDaemonTag, $dbusSendTag, $dbusConfigTag)
if ($WithPlasmaShell) { $newTags += $plasmaShellTag }
if ($PreferBuiltKWinLibrary) { $newTags += 'lib:libkwin.so.6' }
if ($PreferBuiltKWinLibrary -or $PreferBuiltMesaLibraries) {
    $newTags += 'runtime:kde-boot-libraries'
}
foreach ($tag in $newTags) {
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
$templateLines.Add("module_path: boot():/$dbusDaemonFile")
$templateLines.Add("module_string: $dbusDaemonTag")
$templateLines.Add("module_path: boot():/$dbusSendFile")
$templateLines.Add("module_string: $dbusSendTag")
$templateLines.Add("module_path: boot():/$dbusConfigFile")
$templateLines.Add("module_string: $dbusConfigTag")
if ($WithPlasmaShell) {
    $templateLines.Add("module_path: boot():/$plasmaShellFile")
    $templateLines.Add("module_string: $plasmaShellTag")
}
if ($PreferBuiltKWinLibrary) {
    Set-KWinBootFile 'build/kde-kwin-x86_64/bin/libkwin.so.6' 'libkwin.so.6'
    $templateLines.Add('module_path: boot():/libkwin.so.6')
    $templateLines.Add('module_string: lib:libkwin.so.6')
}
foreach ($module in $mesaModules) {
    if (-not $module.InConfig) {
        $templateLines.Add("module_path: boot():/$($module.File)")
        $templateLines.Add("module_string: $($module.Tag)")
    }
}
if ($PreferBuiltKWinLibrary -or $PreferBuiltMesaLibraries) {
    Remove-Item -LiteralPath (Join-Path $bootRoot 'kde-boot-libraries.marker') -Force -ErrorAction SilentlyContinue
    Set-Content -LiteralPath (Join-Path $bootRoot 'kde-boot-libraries.marker') `
        -Value 'runtime:kde-boot-libraries' -Encoding ascii
    $templateLines.Add('module_path: boot():/kde-boot-libraries.marker')
    $templateLines.Add('module_string: runtime:kde-boot-libraries')
}
Set-Content -LiteralPath $templatePath -Value $templateLines -Encoding ascii
& node 'scripts/make-limine-config.js' $templatePath $bootRoot `
    (Join-Path $bootRoot 'limine.conf')
if ($LASTEXITCODE) { throw 'Could not generate the KWin nested /usr runtime Limine configuration.' }
& node 'scripts/verify-limine-config.js' $bootRoot
if ($LASTEXITCODE) {
    throw 'KWin nested /usr runtime ESP Limine paths are stale or invalid.'
}

$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$log = Join-Path $repoRoot "build/qemu-x86-kwin-nested-$([DateTime]::UtcNow.Ticks).log"
if (-not (Test-Path -LiteralPath $qemu -PathType Leaf)) { throw "QEMU was not found at $qemu" }
if (-not (Test-Path -LiteralPath $ovmf -PathType Leaf)) { throw "OVMF was not found at $ovmf" }
# Bound the translation cache on hosts with limited commit space.
$arguments = if ($Accel -eq 'tcg') {
    @('-accel', 'tcg,tb-size=64')
} else {
    @('-accel', $Accel)
}
$arguments += @(
    '-machine', 'q35', '-m', $MemoryMiB.ToString(), '-smp', $CpuCount.ToString(),
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2',
    '-drive', "if=none,id=ahci-disk,format=raw,snapshot=on,file=$resolvedRuntimeImage",
    '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
    '-drive', "if=none,id=bootfat,format=raw,readonly=on,file=fat:$bootRoot",
    '-device', 'virtio-blk-pci,drive=bootfat,bootindex=0',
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
    'dbus-smoke: launched session bus daemon',
    'kwin-nested: private Wayland socket bound',
    'kwin-nested: connected to outer Wayland compositor',
    'dbus-send-smoke: exited with status 0'
)
if ($CpuCount -gt 1) {
    $markers += "smp pinned progress PASS: $CpuCount CPUs"
}
if ($RequireDmaBufFrame) {
    $markers += 'Wayland linux-dmabuf surface composed'
}
if ($RequireKWinShmFrame) {
    $markers += 'Wayland wl_shm subsurface composed: KDE Wayland Compositor'
}
if ($existingTags.ContainsKey('linux:smoke')) {
    $markers += 'Linux x86-64 syscall + FatFs/lwext4 + Null.sys contract: PASS'
}
if ($existingTags.ContainsKey('linux:mlibc-app')) {
    $markers += $mlibcMarkers
}
if ($WithPlasmaShell) {
    $markers += @(
        'plasmashell-smoke: launched Linux Plasma Shell',
        'wayland client: connected to KWin private socket'
    )
}
$failureMarkers = @(
    'KERNEL PANIC',
    'Linux x86-64 syscall slice: FAIL',
    'Linux /dev/null contract: FAIL',
    'kwin_core: The used windowing system requires compositing',
    'Wayland connection broke',
    'AHCI block service: reply failed',
    'SPIN-STUCK',
    'mlibc concurrent VFS and poll FAIL',
    'mlibc 1152 adjacent mmap intervals FAIL',
    'mlibc mmap capacity and recovery FAIL',
    'mlibc concurrent mmap syscall returns FAIL',
    'mlibc KSharedDataCache allocation FAIL',
    'mlibc Linux VM compatibility FAIL',
    'mlibc concurrent futex bitsets FAIL',
    'QThread::start: Thread creation error',
    '__ensure(!mlibc::sysdep<AnonAllocate>',
    'KERNEL STACK GUARD FAULT',
    'EXCEPTION general protection, error',
    'EXCEPTION page fault at',
    'EXCEPTION double fault, error',
    'kwin-nested: exited with status',
    'after linux-kwin-nested',
    'kwin-nested: user address space unavailable',
    'qt.core.library: "libdbus-1" cannot load',
    'Cannot find libdbus-1',
    'dbus-smoke: exited with status',
    'dbus-send-smoke: thread creation failed',
    'dbus-send-smoke: ELF load failed',
    'dbus-send-smoke: user address space unavailable'
)
if ($WithPlasmaShell) {
    $failureMarkers += @(
        'plasmashell-smoke: exited with status',
        'after linux-plasmashell-smoke',
        'plasmashell-smoke: thread creation failed',
        'plasmashell-smoke: ELF load failed',
        'plasmashell-smoke: user address space unavailable',
        'failed to configure Plasma Shell task',
        'failed to start Plasma Shell task'
    )
}
$markerFound = $false
$exitedBeforeStop = $false
$exitCodeBeforeStop = 0
$failureText = ''
try {
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($process.HasExited) { break }
        $serial = Read-SerialLog $log
        foreach ($failureMarker in $failureMarkers) {
            if ($serial.Contains($failureMarker)) { $failureText = $failureMarker; break }
        }
        if ($failureText) { Start-Sleep -Milliseconds 1500; break }
        $allMarkers = $true
        foreach ($marker in $markers) {
            if (-not $serial.Contains($marker)) { $allMarkers = $false; break }
        }
        if ($allMarkers) {
            $postDeadline = [DateTime]::UtcNow.AddSeconds($PostMarkerSeconds)
            do {
                $serial = Read-SerialLog $log
                foreach ($failureMarker in $failureMarkers) {
                    if ($serial.Contains($failureMarker)) { $failureText = $failureMarker; break }
                }
                if ($failureText -or $process.HasExited -or
                    [DateTime]::UtcNow -ge $postDeadline) { break }
                Start-Sleep -Milliseconds 500
            } while ($true)
            if (-not $failureText -and -not $process.HasExited) {
                $markerFound = $true
            }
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
    Set-Content -LiteralPath (Join-Path $repoRoot 'build/qemu-x86-kwin-nested.stderr.log') -Value $qemuStderr -Encoding utf8
    Set-Content -LiteralPath (Join-Path $repoRoot 'build/qemu-x86-kwin-nested.stdout.log') -Value $qemuStdout -Encoding utf8
}
if ($failureText) {
    throw "KWin nested runtime failed at '$failureText' before completing startup; inspect $log"
}
if (-not $markerFound) {
    $state = if ($exitedBeforeStop) {
        "QEMU exited early with code $exitCodeBeforeStop"
    } else {
        'QEMU was still running'
    }
    $stderrHint = if ($qemuStderr) { " QEMU stderr: $($qemuStderr.Trim())" } else { '' }
    throw "KWin nested /usr runtime test did not emit the expected markers ($($markers -join ', ')) within $WaitSeconds seconds; $state; inspect $log$stderrHint"
}
if ($exitedBeforeStop -and $exitCodeBeforeStop -ne 0) {
    throw "QEMU exited unexpectedly with code $exitCodeBeforeStop; inspect $log"
}
if ($WithPlasmaShell) {
    Write-Output 'PASS KWin 6.8.4 connected its nested Wayland backend to the outer compositor, exposed the wayland-kde server with a live session D-Bus, and Plasma Shell connected to wayland-kde from the read-only ext4 /usr runtime root'
} else {
    Write-Output 'PASS KWin 6.8.4 connected its nested Wayland backend to the outer compositor and exposed the wayland-kde server with a live session D-Bus from the read-only ext4 /usr runtime root'
}
Write-Output "Serial log: $log"
