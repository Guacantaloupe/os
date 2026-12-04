$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$previousProbe = $env:OS_AHCI_DMA_FAULT_PROBE
$log = 'build/qemu-x86-ahci-dma-fault-quarantine.log'
$arguments = @(
    '-machine', 'q35', '-m', '512', '-smp', '4',
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2',
    '-drive', 'if=none,id=ahci-disk,format=raw,file=build/ext2-demo.img',
    '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
    '-drive', 'if=pflash,format=raw,readonly=on,file=C:\Program Files\qemu\share\edk2-x86_64-code.fd',
    '-drive', 'format=raw,file=fat:rw:esp',
    '-serial', "file:$log", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown')

try {
    $env:OS_AHCI_DMA_FAULT_PROBE = '1'
    & 'scripts/build-x86_64.ps1'
    if ($LASTEXITCODE) { throw 'QEMU fault-probe build failed' }

    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
    $start = [Diagnostics.ProcessStartInfo]::new(
        'C:\Program Files\qemu\qemu-system-x86_64.exe')
    $start.WorkingDirectory = $repoRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    if ($start.PSObject.Properties.Name -contains 'ArgumentList') {
        foreach ($argument in $arguments) {
            [void]$start.ArgumentList.Add($argument)
        }
    } else {
        # Windows PowerShell on .NET Framework lacks ArgumentList. Quote the
        # command line using the Windows backslash-before-quote rules.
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
    if (-not $process.WaitForExit(30000)) {
        # QEMU is launched directly, so Kill() also works on .NET Framework.
        $process.Kill()
        $process.WaitForExit()
    }
    if (-not (Test-Path -LiteralPath $log -PathType Leaf)) {
        throw 'QEMU did not create the serial log'
    }
    $serial = [IO.File]::ReadAllText((Join-Path $repoRoot $log))
    foreach ($marker in @(
        'AHCI DMA read verified ext2 superblock',
        'AHCI DMA fault probe armed',
        'VT-d quarantined requester',
        'blocked DMA address',
        'VT-d fault reason',
        'M10 driver isolation active')) {
        if (-not $serial.Contains($marker)) {
            throw "QEMU DMA-fault quarantine run did not reach: $marker"
        }
    }
    if ($serial.Contains('AHCI DMA fault probe failed') -or
        $serial.Contains('KERNEL PANIC')) {
        throw 'QEMU DMA-fault quarantine run failed'
    }
    Write-Output "Unauthorized AHCI DMA fault was quarantined; serial log: $log"
} finally {
    if ($null -eq $previousProbe) {
        Remove-Item Env:OS_AHCI_DMA_FAULT_PROBE -ErrorAction SilentlyContinue
    } else {
        $env:OS_AHCI_DMA_FAULT_PROBE = $previousProbe
    }
    & 'scripts/build-x86_64.ps1'
    if ($LASTEXITCODE) { throw 'Could not restore the standard non-fault-probe boot image' }
}
