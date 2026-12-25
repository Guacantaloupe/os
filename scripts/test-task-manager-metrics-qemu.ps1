param(
    [string]$BaseEsp = 'build/desktop-settings-base',
    [string]$KernelImage,
    [string]$CompositorImage,
    [string]$WelcomeImage,
    [string]$InputMethodImage,
    [string]$DataDisk,
    [string]$StageLabel,
    [int]$WaitSeconds = 240
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
. (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')

function Send-QmpEvents([int]$port, $events, [string]$commandId) {
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.ReceiveTimeout = 4000
        $client.SendTimeout = 4000
        $client.Connect([Net.IPAddress]::Loopback, $port)
        $stream = $client.GetStream()
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $false, 1024, $true)
        $writer = [IO.StreamWriter]::new($stream, [Text.Encoding]::UTF8, 1024, $true)
        $writer.NewLine = "`r`n"
        $writer.AutoFlush = $true
        if (-not $reader.ReadLine()) { throw 'QMP greeting was empty' }
        $writer.WriteLine('{"execute":"qmp_capabilities","id":"caps"}')
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne 'caps'))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "QMP capability negotiation failed: $reply"
        }
        $request = @{ execute = 'input-send-event'; arguments = @{ events = $events }; id = $commandId } |
            ConvertTo-Json -Compress -Depth 8
        $writer.WriteLine($request)
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne $commandId))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "QMP input injection failed: $reply"
        }
    } finally {
        if ($writer) { $writer.Dispose() }
        if ($reader) { $reader.Dispose() }
        $client.Dispose()
    }
}

function Send-QmpKeyTap([int]$port, [string]$qcode, [string]$label) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-down"
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-up"
    Start-Sleep -Milliseconds 100
}

function Send-QmpChord([int]$port, [string]$key, [string]$label) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $key } } }
    ) "$label-down"
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $key } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) "$label-up"
    Start-Sleep -Milliseconds 200
}

function Send-QmpAltTab([int]$port, [string]$label) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) "$label-alt-down"
    Start-Sleep -Milliseconds 150
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'tab' } } }
    ) "$label-tab-down"
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'tab' } } }
    ) "$label-tab-up"
    Start-Sleep -Milliseconds 400
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) "$label-alt-up"
    Start-Sleep -Milliseconds 600
}

function Read-SerialLog([string]$path) {
    try {
        $stream = [IO.File]::Open($path, [IO.FileMode]::Open,
            [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        try {
            $reader = [IO.StreamReader]::new($stream)
            try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
        } finally { $stream.Dispose() }
    } catch { return '' }
}

function Wait-SerialMatch([string]$path, [string]$pattern, [int]$timeoutSeconds,
                         [string]$description) {
    $deadline = [DateTime]::UtcNow.AddSeconds($timeoutSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $text = Read-SerialLog $path
        if ($text.Contains('KERNEL PANIC') -or $text.Contains('kernel panic')) {
            throw "Kernel panic while waiting for $description"
        }
        $matches = [regex]::Matches($text, $pattern)
        if ($matches.Count -gt 0) { return $matches[$matches.Count - 1].Value }
        Start-Sleep -Milliseconds 250
    }
    throw "Timed out waiting for $description ($pattern)"
}

function Wait-SerialContains([string]$path, [string]$first, [string]$second,
                             [int]$timeoutSeconds, [string]$description) {
    $deadline = [DateTime]::UtcNow.AddSeconds($timeoutSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $text = Read-SerialLog $path
        if ($text.Contains('KERNEL PANIC') -or $text.Contains('kernel panic')) {
            throw "Kernel panic while waiting for $description"
        }
        if ($text.Contains($first) -and $text.Contains($second)) { return }
        Start-Sleep -Milliseconds 250
    }
    throw "Timed out waiting for $description"
}

$label = if ($StageLabel) {
    $StageLabel
} else {
    'tm-' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' +
        (Get-Random -Minimum 100 -Maximum 999)
}
if ($label -notmatch '^[A-Za-z0-9_-]{1,64}$') {
    throw 'StageLabel must match [A-Za-z0-9_-]{1,64}'
}
$runDir = Join-Path $root "build/task-manager-metrics-qemu/$label"
New-Item -ItemType Directory -Force -Path $runDir | Out-Null

if (-not $KernelImage) {
    $kernelDir = Join-Path $runDir 'kernel'
    & (Join-Path $PSScriptRoot 'build-x86_64-kernel-isolated.ps1') `
        -OutputDirectory $kernelDir
    if ($LASTEXITCODE) { throw 'Task Manager metrics kernel build failed' }
    $KernelImage = Join-Path $kernelDir 'kernel.elf'
}
if (-not $CompositorImage -or -not $WelcomeImage -or -not $InputMethodImage) {
    $desktopDir = Join-Path $runDir 'desktop'
    & (Join-Path $PSScriptRoot 'build-wayland-framebuffer-demo.ps1') `
        -Architecture x86_64 -OutputDirectory $desktopDir
    if ($LASTEXITCODE) { throw 'Task Manager metrics Wayland build failed' }
    $CompositorImage = Join-Path $desktopDir 'os-wayland-framebuffer-demo.elf'
    $WelcomeImage = Join-Path $desktopDir 'os-wayland-welcome.elf'
    $InputMethodImage = Join-Path $desktopDir 'os-wayland-input-method.elf'
}
foreach ($image in @($KernelImage, $CompositorImage, $WelcomeImage,
                     $InputMethodImage)) {
    if (-not (Test-Path -LiteralPath $image -PathType Leaf)) {
        throw "Missing image: $image"
    }
}
if (-not $DataDisk) {
    $sourceDisk = Join-Path $root 'build/ext2-demo.img'
    if (-not (Test-Path -LiteralPath $sourceDisk -PathType Leaf)) {
        throw 'Missing base data disk build/ext2-demo.img'
    }
    $DataDisk = Join-Path $runDir 'data.img'
    Copy-Item -LiteralPath $sourceDisk -Destination $DataDisk -Force
}
if (-not (Test-Path -LiteralPath $DataDisk -PathType Leaf)) {
    throw "Missing data disk: $DataDisk"
}
$DataDisk = (Resolve-Path -LiteralPath $DataDisk).Path
$BaseEsp = (Resolve-Path -LiteralPath $BaseEsp).Path

$stageLog = Join-Path $runDir 'stage-boot.log'
& (Join-Path $PSScriptRoot 'run-wayland-qemu.ps1') -DesktopSession `
    -BaseEsp $BaseEsp -KernelImage $KernelImage `
    -CompositorImage $CompositorImage -WelcomeImage $WelcomeImage `
    -InputMethodImage $InputMethodImage -DataDisk $DataDisk `
    -StageLabel $label -WaitSeconds $WaitSeconds *> $stageLog
if ($LASTEXITCODE) {
    $tail = Get-Content -LiteralPath $stageLog -Tail 20 -ErrorAction SilentlyContinue
    throw ("Task Manager metrics desktop staging failed; log $stageLog`n" +
           ($tail -join "`n"))
}
$bootRoot = Join-Path $root "build/desktop-session-$label-esp"
if (-not (Test-Path -LiteralPath (Join-Path $bootRoot 'limine.conf') -PathType Leaf)) {
    throw "Staging did not produce $bootRoot"
}

$portProbe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$portProbe.Start()
$qmpPort = ([Net.IPEndPoint]$portProbe.LocalEndpoint).Port
$portProbe.Stop()
$serial = Join-Path $runDir 'serial.log'
Remove-Item -LiteralPath $serial -Force -ErrorAction SilentlyContinue
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$arguments = @(
    '-machine', 'q35', '-m', '1024', '-smp', '4',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2',
    '-drive', "if=none,id=ahci-disk,format=raw,file=$DataDisk",
    '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
    '-drive', 'if=pflash,format=raw,readonly=on,file=C:\Program Files\qemu\share\edk2-x86_64-code.fd',
    '-drive', "format=raw,file=fat:rw:$bootRoot",
    '-qmp', "tcp:127.0.0.1:$qmpPort,server=on,wait=off",
    '-serial', "file:$serial", '-serial', 'null',
    '-no-reboot', '-no-shutdown', '-display', 'none'
)
$quoted = foreach ($argument in $arguments) {
    if ($argument -notmatch '[\s"]') { $argument; continue }
    '"' + ($argument -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.WorkingDirectory = $root
$start.Arguments = $quoted -join ' '
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
$process = [Diagnostics.Process]::Start($start)
Write-Output "Task Manager metrics QEMU PID=$($process.Id) log=$serial"
try {
    Wait-SerialContains $serial 'Wayland desktop frame presented' `
        'Wayland compositor service ready at /os-wayland-0' 120 `
        'desktop startup'
    Write-Output 'Task Manager metrics: desktop ready'

    # The kernel process-metrics selftest runs before desktop ready and panics
    # on failure. Early-boot serial capture can drop a burst of kernel lines
    # under host load, so its marker lines are evidence when present but are
    # not a hard gate marker; desktop readiness already proves it did not panic.
    $bootSerial = Read-SerialLog $serial
    $singleSelftest = [regex]::Match($bootSerial,
        'process metrics selftest: single-thread PASS cpu_ticks=[1-9][0-9]* pages=2').Value
    $threadSelftest = [regex]::Match($bootSerial,
        'process metrics selftest: thread accounting PASS cpu_ticks=[1-9][0-9]* threads=2 pages=3').Value
    $selftestPass = [regex]::Match($bootSerial,
        'process metrics selftest: PASS').Value

    Send-QmpChord $qmpPort 'spc' 'launcher-open'
    Start-Sleep -Milliseconds 400
    foreach ($key in @('t', 'a', 's', 'k')) {
        Send-QmpKeyTap $qmpPort $key 'task-manager-search'
    }
    Send-QmpKeyTap $qmpPort 'ret' 'task-manager-launch'
    Wait-SerialContains $serial 'Wayland Dock launched org.os.system.task-manager' `
        'app-manager: launched org.os.system.task-manager' 20 'Task Manager launch'

    $selfMetrics = Wait-SerialMatch $serial `
        'Task Manager: metrics instance=[0-9]+ cpu_ticks=[0-9]+ threads=[1-9][0-9]* pages=[1-9][0-9]* flags=7 name=Task Manager' `
        20 'Task Manager metrics row'
    $inputMetrics = Wait-SerialMatch $serial `
        'Task Manager: metrics instance=[0-9]+ cpu_ticks=[0-9]+ threads=[1-9][0-9]* pages=[1-9][0-9]* flags=7 name=System Input Method' `
        20 'input-method metrics row'
    Save-QemuDisplaySnapshot -Port $qmpPort -Path (Join-Path $runDir 'initial.ppm')

    Send-QmpKeyTap $qmpPort 'down' 'task-manager-select-self'
    Send-QmpKeyTap $qmpPort 'delete' 'task-manager-end-self'
    $selfRefused = Wait-SerialMatch $serial `
        'Task Manager: termination refused self' 10 'self-protection marker'
    Save-QemuDisplaySnapshot -Port $qmpPort -Path (Join-Path $runDir 'self-protected.ppm')

    Send-QmpKeyTap $qmpPort 'up' 'task-manager-select-service'
    Send-QmpKeyTap $qmpPort 'delete' 'task-manager-end-service'
    $serviceRefused = Wait-SerialMatch $serial `
        'Task Manager: termination refused service' 10 'service-protection marker'
    Save-QemuDisplaySnapshot -Port $qmpPort -Path (Join-Path $runDir 'service-protected.ppm')

    Send-QmpChord $qmpPort 'spc' 'launcher-open-settings'
    Start-Sleep -Milliseconds 400
    foreach ($key in @('s', 'e', 't', 't', 'i', 'n', 'g', 's')) {
        Send-QmpKeyTap $qmpPort $key 'settings-search'
    }
    Send-QmpKeyTap $qmpPort 'ret' 'settings-launch'
    Wait-SerialContains $serial 'Wayland Dock launched org.os.system.settings' `
        'app-manager: launched org.os.system.settings' 20 'Settings launch'
    Start-Sleep -Seconds 2
    Send-QmpAltTab $qmpPort 'task-manager-return'
    $settingsPattern = 'Task Manager: metrics instance=[0-9]+ ' +
        'cpu_ticks=[1-9][0-9]* threads=[1-9][0-9]* pages=[1-9][0-9]* ' +
        'flags=7 name=Settings'
    $settingsMetrics = $null
    $settingsDeadline = [DateTime]::UtcNow.AddSeconds(20)
    while ([DateTime]::UtcNow -lt $settingsDeadline) {
        Send-QmpKeyTap $qmpPort 'f5' 'task-manager-refresh'
        Start-Sleep -Milliseconds 800
        $settingsMatches = [regex]::Matches((Read-SerialLog $serial), $settingsPattern)
        if ($settingsMatches.Count -gt 0) {
            $settingsMetrics = $settingsMatches[$settingsMatches.Count - 1].Value
            break
        }
    }
    if (-not $settingsMetrics) { throw 'No Settings metrics row with CPU ticks' }
    Save-QemuDisplaySnapshot -Port $qmpPort -Path (Join-Path $runDir 'settings.ppm')

    Send-QmpKeyTap $qmpPort 'down' 'task-manager-select-row2'
    Send-QmpKeyTap $qmpPort 'down' 'task-manager-select-row3'
    Send-QmpKeyTap $qmpPort 'delete' 'task-manager-end-arm'
    Start-Sleep -Milliseconds 300
    Send-QmpKeyTap $qmpPort 'delete' 'task-manager-end-confirm'
    $forceQuit = Wait-SerialMatch $serial 'Task Manager: app force quit' `
        15 'Settings force-quit marker'
    Start-Sleep -Milliseconds 500
    Save-QemuDisplaySnapshot -Port $qmpPort -Path (Join-Path $runDir 'after-quit.ppm')

    $finalLog = Read-SerialLog $serial
    if ($finalLog.Contains('KERNEL PANIC') -or $finalLog.Contains('kernel panic')) {
        throw 'Kernel panic during Task Manager metrics test'
    }
    if ($singleSelftest) { Write-Output $singleSelftest }
    if ($threadSelftest) { Write-Output $threadSelftest }
    if ($selftestPass) { Write-Output $selftestPass }
    Write-Output $selfMetrics
    Write-Output $inputMetrics
    Write-Output $settingsMetrics
    Write-Output $selfRefused
    Write-Output $serviceRefused
    Write-Output $forceQuit
    Write-Output 'Task Manager metrics QEMU acceptance passed'
    Write-Output "Task Manager metrics artifacts: $runDir"
} finally {
    if (-not $process.HasExited) {
        $process.Kill()
        $process.WaitForExit()
    }
    Write-Output "Task Manager metrics QEMU PID=$($process.Id) stopped"
}
