$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$imagePath = Join-Path $repoRoot 'esp/boot-ext2.img'
$configPath = Join-Path $repoRoot 'esp/limine.conf'
$imageBackup = [IO.File]::ReadAllBytes($imagePath)
$configBackup = [IO.File]::ReadAllBytes($configPath)
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$log = 'build/qemu-x86-lwext4-journal-recovery.log'

try {
    & 'scripts/build-lwext4-journal-image.ps1' `
        -Output 'build/ext4-journal-demo.img' `
        -ExecChild 'build/x86_64/user/linux_exec_child.elf'
    if ($LASTEXITCODE) { throw 'lwext4 journal image build failed' }

    Copy-Item -LiteralPath 'build/ext4-journal-demo.img' `
        -Destination $imagePath -Force
    $configText = [IO.File]::ReadAllText($configPath)
    $template = [regex]::Replace(
        $configText,
        '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
        '$1$2')
    $templatePath = Join-Path $repoRoot 'build/limine-journal-template.conf'
    [IO.File]::WriteAllText($templatePath, $template, [Text.Encoding]::ASCII)
    & node 'scripts/make-limine-config.js' $templatePath 'esp' $configPath
    if ($LASTEXITCODE) { throw 'Limine config hash generation failed' }

    $arguments = @(
        '-machine', 'q35', '-m', '512', '-smp', '4',
        '-device', 'intel-iommu',
        '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
        '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
        '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
        '-device', 'ich9-ahci,id=ahci2,bus=rp2',
        '-drive', 'if=none,id=ahci-disk,format=raw,file=build/ext2-demo.img',
        '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
        '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
        '-drive', 'format=raw,file=fat:rw:esp',
        '-serial', "file:$log", '-serial', 'null', '-display', 'none',
        '-no-reboot', '-no-shutdown')

    $start = [Diagnostics.ProcessStartInfo]::new($qemu)
    $start.WorkingDirectory = $repoRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    # ArgumentList is only available on newer .NET runtimes. OS on Windows
    # may run this script under Windows PowerShell/.NET Framework, so construct
    # a correctly quoted Windows command line for ProcessStartInfo.Arguments.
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
    $process = [Diagnostics.Process]::Start($start)
    if (-not $process.WaitForExit(60000)) {
        # Kill(entireProcessTree) is unavailable on Windows PowerShell's
        # .NET Framework runtime. QEMU is launched directly, so Kill() is
        # sufficient and works on both supported runtimes.
        $process.Kill()
        $process.WaitForExit()
    }

    $serial = [IO.File]::ReadAllText((Join-Path $repoRoot $log))
    foreach ($marker in @(
        'lwext4: journal recovery and startup PASS',
        'Win32 GetFileAttributesW/CreateFileW/ReadFile/CloseHandle bridge PASS',
        'Win32 ANSI GetCommandLineA/GetFileAttributesA/CreateFileA bridge PASS',
        'Win32 environment GetEnvironmentVariableA/W bridge PASS',
        'Win32 CreateDirectoryA/W/RemoveDirectoryA/W bridge PASS',
        'storage: isolated AHCI block service mounted read-only at /sata; ext file verified',
        'Linux x86-64 syscall + FatFs/lwext4 + Null.sys contract: PASS',
        'Linux execve argv/envp: PASS',
        'M9-OK',
        'M10 driver isolation active')) {
        if (-not $serial.Contains($marker)) {
            throw "Journaled lwext4 QEMU run did not reach: $marker"
        }
    }
    if ($serial.Contains('Linux execve argv/envp: FAIL') -or
        $serial.Contains('Linux x86-64 syscall slice: FAIL')) {
        throw 'Linux ABI QEMU smoke reported a failure; inspect the serial log'
    }
    Write-Output "Journaled lwext4 recovery passed; serial log: $log"
} finally {
    [IO.File]::WriteAllBytes($imagePath, $imageBackup)
    [IO.File]::WriteAllBytes($configPath, $configBackup)
}
