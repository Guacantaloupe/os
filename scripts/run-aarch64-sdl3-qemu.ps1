param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 512,
    [ValidateRange(1, 300)][int]$WaitSeconds = 60
)
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$sourceEsp = Join-Path $repoRoot 'esp_aarch64'
& node 'scripts/verify-limine-config.js' $sourceEsp
if ($LASTEXITCODE) { throw 'AArch64 ESP Limine paths are stale.' }

$buildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))
$testEsp = Join-Path $buildRoot ("esp-aarch64-sdl3-" + [Guid]::NewGuid().ToString('N'))
Copy-Item -LiteralPath $sourceEsp -Destination $testEsp -Recurse
$configPath = Join-Path $testEsp 'limine.conf'
$config = [IO.File]::ReadAllText($configPath)
$mesaTag = 'module_string: user:os-mesa-demo'
if (-not $config.Contains($mesaTag)) { throw 'Mesa demo module tag was not found in AArch64 Limine config.' }
$config = $config.Replace($mesaTag, 'module_string: test:mesa-disabled-for-sdl3')
[IO.File]::WriteAllText($configPath, $config, [Text.UTF8Encoding]::new($false))
& node 'scripts/verify-limine-config.js' $testEsp
if ($LASTEXITCODE) { throw 'Temporary SDL3 test ESP has invalid Limine path hashes.' }

$qemu = if ($env:QEMU) { $env:QEMU } else { 'C:\Program Files\qemu\qemu-system-aarch64.exe' }
$firmware = if ($env:OVMF) { $env:OVMF } else { 'C:\Program Files\qemu\share\edk2-aarch64-code.fd' }
$log = Join-Path $repoRoot 'build/qemu-aarch64-sdl3.log'
Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
$arguments = @(
    '-machine', 'virt,gic-version=2', '-cpu', 'cortex-a72', '-m', $MemoryMiB.ToString(), '-smp', '1',
    '-device', 'ramfb',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
    '-drive', "format=raw,file=fat:rw:$testEsp",
    '-netdev', 'user,id=net0', '-device', 'virtio-net-device,netdev=net0',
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
function Read-SerialLog([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream)
        try { return $reader.ReadToEnd() }
        finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
try {
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    $sdlPassed = $false
    $sdlExited = $false
    $kernelFailed = $false
    while ([DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $log -PathType Leaf) {
            $text = Read-SerialLog $log
            $sdlPassed = $text.Contains('SDL3 framebuffer drawing and presentation PASS')
            $sdlExited = $text.Contains('AArch64 SDL3 framebuffer demo exited with status 0')
            $kernelFailed = $text.Contains('!!! KERNEL PANIC') -or
                $text.Contains('AArch64 EL1 sync exception') -or
                $text.Contains('AArch64 EL0 fault')
        }
        if ($kernelFailed -or $process.HasExited -or ($sdlPassed -and $sdlExited)) { break }
        Start-Sleep -Milliseconds 250
    }
    if ($sdlPassed -and $sdlExited -and -not $kernelFailed -and -not $process.HasExited) {
        Start-Sleep -Seconds 3
        $text = Read-SerialLog $log
        $kernelFailed = $text.Contains('!!! KERNEL PANIC') -or
            $text.Contains('AArch64 EL1 sync exception') -or
            $text.Contains('AArch64 EL0 fault')
    }
    if (-not (Test-Path -LiteralPath $log -PathType Leaf)) { throw 'QEMU did not create a serial log.' }
    Get-Content -LiteralPath $log
    if ($kernelFailed -or -not $sdlPassed -or -not $sdlExited) {
        throw "AArch64 SDL3 runtime acceptance failed (draw/present=$sdlPassed, exit0=$sdlExited, kernelFault=$kernelFailed); inspect $log"
    }
    Write-Output "AArch64 SDL3 QEMU acceptance passed; serial log: $log"
} finally {
    if ($process -and -not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $resolvedTestEsp = [IO.Path]::GetFullPath($testEsp)
    if (-not $resolvedTestEsp.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar,
            [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove test ESP outside build directory: $resolvedTestEsp"
    }
    Remove-Item -LiteralPath $resolvedTestEsp -Recurse -Force
}
