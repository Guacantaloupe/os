param(
    [ValidateRange(5, 120)][int]$BootTimeoutSeconds = 35,
    [ValidateRange(1, 30)][int]$EventTimeoutSeconds = 8
)
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

& node 'scripts/verify-limine-config.js' 'esp_aarch64'
if ($LASTEXITCODE) { throw 'AArch64 ESP Limine paths are stale.' }

$qemu = if ($env:QEMU) { $env:QEMU } else { 'C:\Program Files\qemu\qemu-system-aarch64.exe' }
$firmware = if ($env:OVMF) { $env:OVMF } else { 'C:\Program Files\qemu\share\edk2-aarch64-code.fd' }
$log = Join-Path $repoRoot 'build/qemu-aarch64-ged-worker.log'
$qmpPort = 4445
Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue

$arguments = @(
    '-machine', 'virt,gic-version=2', '-cpu', 'cortex-a72', '-m', '512', '-smp', '1',
    '-device', 'ramfb',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
    '-drive', 'format=raw,file=fat:rw:esp_aarch64',
    '-netdev', 'user,id=net0', '-device', 'virtio-net-device,netdev=net0',
    '-qmp', "tcp:127.0.0.1:$qmpPort,server=on,wait=off",
    '-serial', "file:$log", '-display', 'none', '-monitor', 'none',
    '-no-reboot', '-no-shutdown')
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
$process = [Diagnostics.Process]::Start($start)
$client = $null

function Read-QmpReply($reader, [int]$expectedId) {
    while ($true) {
        $line = $reader.ReadLine()
        if ($null -eq $line) { throw 'QMP disconnected before replying.' }
        $message = $line | ConvertFrom-Json
        if ($message.id -eq $expectedId) {
            if ($message.error) { throw "QMP command failed: $line" }
            return $line
        }
    }
}

try {
    $routeDeadline = [DateTime]::UtcNow.AddSeconds($BootTimeoutSeconds)
    while ([DateTime]::UtcNow -lt $routeDeadline) {
        if ($process.HasExited) { throw "QEMU exited before GED route setup; inspect $log" }
        if ((Test-Path -LiteralPath $log -PathType Leaf) -and
            (Select-String -LiteralPath $log -Pattern 'GED _EVT routed on edge SPI 41' -Quiet)) { break }
        Start-Sleep -Milliseconds 200
    }
    if (-not (Test-Path -LiteralPath $log -PathType Leaf) -or
        -not (Select-String -LiteralPath $log -Pattern 'GED _EVT routed on edge SPI 41' -Quiet)) {
        throw "GED SPI 41 route did not become ready within $BootTimeoutSeconds seconds."
    }

    $client = [Net.Sockets.TcpClient]::new()
    $client.ReceiveTimeout = 3000
    $connectDeadline = [DateTime]::UtcNow.AddSeconds(5)
    while (-not $client.Connected -and [DateTime]::UtcNow -lt $connectDeadline) {
        try { $client.Connect('127.0.0.1', $qmpPort) }
        catch { Start-Sleep -Milliseconds 100 }
    }
    if (-not $client.Connected) { throw 'Could not connect to QEMU QMP.' }
    $stream = $client.GetStream()
    $reader = [IO.StreamReader]::new($stream)
    $writer = [IO.StreamWriter]::new($stream)
    $writer.AutoFlush = $true
    $greeting = $reader.ReadLine() | ConvertFrom-Json
    if (-not $greeting.QMP) { throw 'QMP greeting was invalid.' }
    $writer.WriteLine('{"execute":"qmp_capabilities","id":1}')
    $capabilities = Read-QmpReply $reader 1
    $writer.WriteLine('{"execute":"system_powerdown","id":2}')
    $powerdown = Read-QmpReply $reader 2

    $eventDeadline = [DateTime]::UtcNow.AddSeconds($EventTimeoutSeconds)
    while ([DateTime]::UtcNow -lt $eventDeadline) {
        if (Select-String -LiteralPath $log -Pattern 'GED _EVT completed GSI=41' -Quiet) { break }
        if (Select-String -LiteralPath $log -Pattern '!!! KERNEL PANIC|AArch64 EL1 sync exception|AArch64 EL0 fault' -Quiet) { break }
        Start-Sleep -Milliseconds 100
    }
    Start-Sleep -Seconds 3
    $serial = Get-Content -LiteralPath $log -Raw
    if ($serial -match '!!! KERNEL PANIC|AArch64 EL1 sync exception|AArch64 EL0 fault') {
        throw "Kernel fault after GED event; inspect $log"
    }
    if ($serial -notmatch 'GED _EVT completed GSI=41') {
        throw "QMP powerdown did not reach the GED _EVT worker; inspect $log"
    }
    Write-Output 'QMP system_powerdown command: PASS'
    Write-Output 'AArch64 ACPICA GED worker invoked _EVT for GSI 41: PASS'
    Write-Output "Serial log: $log"
} finally {
    if ($client) { $client.Dispose() }
    if ($process -and -not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
}
