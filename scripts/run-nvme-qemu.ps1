$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$previousTest = $env:OS_NVME_QEMU_TEST
$log = 'build/qemu-x86-nvme-live-block.log'
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$arguments = @(
    '-machine', 'q35', '-m', '512', '-smp', '2',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-drive', 'if=none,id=nvme-disk,format=raw,file=build/ext2-demo.img',
    '-device', 'nvme,id=nvme0,serial=osnvme0001,bus=rp2',
    '-device', 'nvme-ns,drive=nvme-disk,bus=nvme0,nsid=1',
    '-drive', 'if=pflash,format=raw,readonly=on,file=C:\PROGRA~1\qemu\share\EDK2-X~1.FD',
    '-drive', 'format=raw,file=fat:rw:esp',
    '-serial', "file:$log", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown')

try {
    $env:OS_NVME_QEMU_TEST = '1'
    & 'scripts/build-x86_64.ps1'
    if ($LASTEXITCODE) { throw 'NVMe QEMU test image build failed' }

    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
    $start = [Diagnostics.ProcessStartInfo]::new($qemu)
    $start.WorkingDirectory = $repoRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    # Windows PowerShell 5.1 does not expose ProcessStartInfo.ArgumentList.
    # These QEMU arguments contain no whitespace, so a joined command line is
    # compatible with both Windows PowerShell 5.1 and newer PowerShell hosts.
    $start.Arguments = $arguments -join ' '
    $process = [Diagnostics.Process]::Start($start)
    $deadline = [DateTime]::UtcNow.AddSeconds(90)
    while (-not $process.HasExited -and [DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $log -PathType Leaf) {
            try {
                $snapshot = [IO.File]::ReadAllText((Join-Path $repoRoot $log))
            } catch [IO.IOException] {
                $snapshot = ''
            }
            if ($snapshot.Contains('KERNEL PANIC') -or
                $snapshot.Contains('storage: live NVMe lwext4 read/write/sync/unlink PASS')) {
                $process.Kill()
                break
            }
        }
        if ($process.WaitForExit(500)) { break }
    }
    if (-not $process.HasExited) {
        $process.Kill()
    }
    $process.WaitForExit()
    if (-not (Test-Path -LiteralPath $log -PathType Leaf)) {
        throw 'QEMU did not create the NVMe serial log'
    }
    $logPath = Join-Path $repoRoot $log
    $serial = ''
    for ($attempt = 0; $attempt -lt 20; ++$attempt) {
        try {
            $serial = [IO.File]::ReadAllText($logPath)
            break
        } catch [IO.IOException] {
            Start-Sleep -Milliseconds 100
        }
    }
    foreach ($marker in @(
        'driver-manager: accepted boot manifest manifest:driver:nvme-read-test',
        'NVMe DMA read verified ext2 superblock',
        'NVMe DMA write/readback verified',
        'NVMe endpoint block service registered',
        'storage: live NVMe lwext4 read/write/sync/unlink PASS',
        'storage: NVMe multi-page PRP block I/O PASS',
        'storage: NVMe 1 MiB block request MDTS-split read/write PASS')) {
        if (-not $serial.Contains($marker)) {
            throw "NVMe QEMU run did not reach: $marker"
        }
    }
    if ($serial.Contains('KERNEL PANIC') -or
        $serial.Contains('NVMe test:')) {
        throw 'NVMe QEMU run failed; inspect the serial log'
    }
    Write-Output "Isolated NVMe Identify/Read passed; serial log: $log"
} finally {
    if ($null -eq $previousTest) {
        Remove-Item Env:OS_NVME_QEMU_TEST -ErrorAction SilentlyContinue
    } else {
        $env:OS_NVME_QEMU_TEST = $previousTest
    }
    & 'scripts/build-x86_64.ps1'
    if ($LASTEXITCODE) { throw 'Could not restore the standard x86-64 boot image' }
}
