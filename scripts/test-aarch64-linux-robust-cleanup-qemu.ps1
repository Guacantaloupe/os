param(
    [string]$BaseEsp = 'build/aarch64-robust-query/esp-aarch64',
    [string]$KernelImage = '',
    [string]$Firmware = 'build/aarch64-getcpu/edk2-aarch64-code.fd',
    [ValidateRange(60, 600)][int]$WaitSeconds = 300
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$kernelPath = if ($KernelImage) { (Resolve-Path -LiteralPath $KernelImage).Path } else { '' }
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$limineTool = Join-Path $root 'scripts/make-limine-config.js'
$requiredInputs = @($base, $firmwarePath, $clang, $linker, $limineTool,
                    (Join-Path $root 'kernel/user/linux_aarch64_smoke.S'),
                    (Join-Path $root 'kernel/user/user_aarch64.ld'))
if ($kernelPath) { $requiredInputs += $kernelPath }
foreach ($required in $requiredInputs) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required AArch64 robust-list cleanup test input is missing: $required"
    }
}
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/aarch64-linux-robust-cleanup-qemu/$label"
$esp = Join-Path $run 'esp-aarch64'
$log = Join-Path $run 'serial.log'
New-Item -ItemType Directory -Force -Path $run | Out-Null
$smokeObject = Join-Path $run 'linux_aarch64_smoke.o'
$smokeElf = Join-Path $run 'linux_aarch64_smoke.elf'
& $clang '--target=aarch64-unknown-none' '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fno-stack-protector' '-fno-pic' '-mcmodel=small' '-nostdlib' `
    '-Ikernel/include' '-c' 'kernel/user/linux_aarch64_smoke.S' '-o' $smokeObject
if ($LASTEXITCODE) { throw 'AArch64 robust-list cleanup smoke compile failed.' }
& $linker '-T' 'kernel/user/user_aarch64.ld' '-o' $smokeElf $smokeObject
if ($LASTEXITCODE) { throw 'AArch64 robust-list cleanup smoke link failed.' }

Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
if ($kernelPath) {
    Copy-Item -LiteralPath $kernelPath -Destination (Join-Path $esp 'kernel.elf') -Force
}
Copy-Item -LiteralPath $smokeElf -Destination (Join-Path $esp 'linux-aarch64-smoke.elf') -Force
$config = Join-Path $esp 'limine.conf'
$text = [IO.File]::ReadAllText($config)
$template = [regex]::Replace(
    $text,
    '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
    '$1$2')
[IO.File]::WriteAllText(
    (Join-Path $run 'limine-template.conf'), $template, [Text.Encoding]::ASCII)
node scripts/make-limine-config.js (Join-Path $run 'limine-template.conf') $esp $config
if ($LASTEXITCODE) { throw 'AArch64 robust-list cleanup Limine hash generation failed.' }

function Read-Shared([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open(
        $path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
$qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
$arguments = @(
    '-machine', 'virt,gic-version=2,iommu=smmuv3', '-cpu', 'cortex-a72', '-m', '512',
    '-smp', '1', '-device', 'ramfb,id=video0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
    '-drive', "format=raw,file=fat:rw:$esp",
    '-serial', "file:$log", '-display', 'none', '-monitor', 'none',
    '-no-reboot', '-no-shutdown')
$process = Start-Process -FilePath $qemu -ArgumentList $arguments -PassThru -WindowStyle Hidden
$markers = @(
    'AArch64 Linux ABI smoke started',
    'AArch64 Linux getcpu and robust-list compatibility: PASS',
    'AArch64 Linux robust-list exit cleanup: PASS',
    'AArch64 Linux robust-list pending/multi-node: PASS',
    'AArch64 Linux robust-list wake delivery: PASS',
    'AArch64 Linux stat/statx timestamps: PASS',
    'AArch64 Linux fstat timestamps: PASS',
    'AArch64 Linux prctl compatibility: PASS',
    'AArch64 Linux mmap + FatFs/lwext4 + Null.sys PASS',
    'AArch64 Linux execve argv/envp: PASS',
    'aarch64 driver stop test: PASS',
    'M11-OK')
$badPatterns = @(
    'AArch64 Linux robust-list exit cleanup: FAIL',
    'AArch64 Linux stat/statx timestamps: FAIL',
    'AArch64 Linux fstat timestamps: FAIL',
    'AArch64 Linux getcpu and robust-list compatibility: FAIL',
    'AArch64 Linux prctl compatibility: FAIL',
    'AArch64 Linux syscall subset FAIL',
    'KERNEL PANIC')
function Test-Bad([string]$text) {
    foreach ($pattern in $badPatterns) {
        if ($text.Contains($pattern)) { return $true }
    }
    return $false
}
try {
    $bad = $false
    $all = $false
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $text = Read-Shared $log
        if (Test-Bad $text) { $bad = $true; break }
        $all = $true
        foreach ($marker in $markers) {
            if (-not $text.Contains($marker)) { $all = $false; break }
        }
        if ($all) { break }
        if ($process.HasExited) { break }
    }
    Start-Sleep -Seconds 2
    $text = Read-Shared $log
    if (Test-Bad $text) { $bad = $true }
    $all = $true
    foreach ($marker in $markers) {
        if (-not $text.Contains($marker)) { $all = $false }
    }
    Write-Output "smoke_started_seen=$($text.Contains('AArch64 Linux ABI smoke started')) getcpu_seen=$($text.Contains('AArch64 Linux getcpu and robust-list compatibility: PASS')) robust_cleanup_seen=$($text.Contains('AArch64 Linux robust-list exit cleanup: PASS')) robust_pending_seen=$($text.Contains('AArch64 Linux robust-list pending/multi-node: PASS')) robust_wake_seen=$($text.Contains('AArch64 Linux robust-list wake delivery: PASS')) stat_seen=$($text.Contains('AArch64 Linux stat/statx timestamps: PASS')) fstat_seen=$($text.Contains('AArch64 Linux fstat timestamps: PASS')) prctl_seen=$($text.Contains('AArch64 Linux prctl compatibility: PASS')) mmap_seen=$($text.Contains('AArch64 Linux mmap + FatFs/lwext4 + Null.sys PASS')) execve_seen=$($text.Contains('AArch64 Linux execve argv/envp: PASS')) pl031_seen=$($text.Contains('aarch64 driver stop test: PASS')) m11_seen=$($text.Contains('M11-OK')) all=$all bad=$bad"
    if ($bad -or -not $all) {
        throw "AArch64-host robust-list exit cleanup did not pass; inspect $log"
    }
    Write-Output "AArch64 Linux robust-list exit cleanup QEMU PASS; serial log: $log"
} finally {
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}
