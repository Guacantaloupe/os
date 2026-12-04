$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

& 'scripts/build-aarch64.ps1'
if ($LASTEXITCODE) { throw 'AArch64 kernel build failed' }
& 'scripts/build-lwext4-journal-image.ps1' `
    -Output 'build/ext4-journal-demo.img' `
    -ExecChild 'build/aarch64/linux_aarch64_exec_child.elf'
if ($LASTEXITCODE) { throw 'lwext4 journal image build failed' }

$imagePath = Join-Path $repoRoot 'esp_aarch64/boot-ext2.img'
$configPath = Join-Path $repoRoot 'esp_aarch64/limine.conf'
$imageBackup = [IO.File]::ReadAllBytes($imagePath)
$configBackup = [IO.File]::ReadAllBytes($configPath)
$qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
$firmware = 'C:\Program Files\qemu\share\edk2-aarch64-code.fd'
$log = 'build/qemu-aarch64-lwext4-journal-recovery.log'

try {
    Copy-Item -LiteralPath 'build/ext4-journal-demo.img' `
        -Destination $imagePath -Force
    $configText = [IO.File]::ReadAllText($configPath)
    $template = [regex]::Replace(
        $configText,
        '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
        '$1$2')
    $templatePath = Join-Path $repoRoot 'build/limine-aarch64-journal-template.conf'
    [IO.File]::WriteAllText($templatePath, $template, [Text.Encoding]::ASCII)
    & node 'scripts/make-limine-config.js' `
        $templatePath 'esp_aarch64' $configPath
    if ($LASTEXITCODE) { throw 'AArch64 Limine hash generation failed' }

    $arguments = @(
        '-machine', 'virt,gic-version=2', '-cpu', 'cortex-a72', '-m', '512',
        '-smp', '1', '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
        '-drive', 'format=raw,file=fat:rw:esp_aarch64',
        '-serial', "file:$log", '-display', 'none', '-monitor', 'none',
        '-no-reboot', '-no-shutdown')
    $start = [Diagnostics.ProcessStartInfo]::new($qemu)
    $start.WorkingDirectory = $repoRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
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
        $process.Kill()
        $process.WaitForExit()
    }

    $serial = [IO.File]::ReadAllText((Join-Path $repoRoot $log))
    foreach ($marker in @(
        'lwext4: journal recovery and startup PASS',
        'storage: AArch64 lwext4 VFS create/write/sync/read/unlink PASS',
        'AArch64 Linux execve argv/envp: PASS',
        'M11-OK: EL0 syscall, isolated address space, IPC, timer preemption')) {
        if (-not $serial.Contains($marker)) {
            throw "AArch64 journaled lwext4 run did not reach: $marker"
        }
    }
    if ($serial.Contains('AArch64 Linux execve argc: FAIL') -or
        $serial.Contains('AArch64 Linux execve argv: FAIL') -or
        $serial.Contains('AArch64 Linux execve envp: FAIL')) {
        throw 'AArch64 execve smoke reported a failure; inspect the serial log'
    }
    Write-Output "AArch64 journaled lwext4 recovery passed; serial log: $log"
} finally {
    [IO.File]::WriteAllBytes($imagePath, $imageBackup)
    [IO.File]::WriteAllBytes($configPath, $configBackup)
}
