param(
    [Parameter(Mandatory = $true)][ValidateSet('x86_64', 'aarch64')][string]$Architecture,
    [Parameter(Mandatory = $true)][string]$BaseEsp,
    [Parameter(Mandatory = $true)][string]$CompositorImage,
    [string]$KernelImage,
    [ValidateRange(256, 4096)][int]$MemoryMiB = 1024,
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$compositor = (Resolve-Path -LiteralPath $CompositorImage).Path
$kernel = if ($KernelImage) { (Resolve-Path -LiteralPath $KernelImage).Path } else { Join-Path $base 'kernel.elf' }
$run = [IO.Path]::GetFullPath("build/dmabuf-qemu/$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))")
$boot = Join-Path $run 'boot'
New-Item -ItemType Directory -Path $boot | Out-Null

# Keep the boot tree private without copying large runtime libraries. QEMU uses
# read-only virtual FAT, so the hard-linked source artifacts cannot be modified.
$config = [IO.File]::ReadAllText((Join-Path $base 'limine.conf')) -replace '#[0-9a-fA-F]{128}', ''
$keep = @('user:root', 'user:supervisor', 'user:driver-control', 'linux:smoke',
    'user:linux-aarch64-smoke', 'osapp:hello', 'fs:fat-demo', 'fs:ext-demo',
    'driver:uart-echo', 'manifest:driver:uart-echo', 'driver:pl031', 'manifest:driver:pl031',
    'windows:pe-smoke', 'windows:pe-smoke-dll', 'windows:pe-win32-smoke',
    'windows:pe-msvcrt-smoke', 'windows:kernel32', 'windows:msvcrt', 'user:os-wayland-demo')
$pairs = [regex]::Matches($config, '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
foreach ($pair in $pairs) {
    $tag = $pair.Groups[1].Value.Trim()
    if ($tag -notin $keep -and -not $tag.StartsWith('lib:')) { $config = $config.Replace($pair.Value, '') }
}
if ($config -notmatch 'module_string:\s*user:os-wayland-demo\s') { throw 'Base ESP has no direct Wayland demo' }
if ($Architecture -eq 'x86_64' -and $config -notmatch 'module_string:\s*windows:pe-win32-smoke\s') {
    $config += "`nmodule_path: boot():/windows-pe-win32-smoke.exe`nmodule_string: windows:pe-win32-smoke`n"
}
$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($match in [regex]::Matches($config, 'boot\(\):/([^\s#]+)')) { [void]$paths.Add($match.Groups[1].Value) }
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $base 'EFI') -Recurse -File -Force) {
    [void]$paths.Add($file.FullName.Substring($base.Length + 1))
}
foreach ($relative in $paths) {
    if ([IO.Path]::IsPathRooted($relative) -or $relative -match '(^|[/\\])\.\.([/\\]|$)') { throw "Unsafe boot path $relative" }
    $source = if ($relative -eq 'kernel.elf') { $kernel }
        elseif ($relative -eq 'os-wayland-framebuffer-demo.elf') { $compositor }
        else { Join-Path $base $relative }
    $file = Get-Item -LiteralPath $source
    if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected reparse point $source" }
    $destination = Join-Path $boot $relative
    New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
    New-Item -ItemType HardLink -Path $destination -Target $file.FullName | Out-Null
}
$template = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($template, $config, [Text.UTF8Encoding]::new($false))
& node scripts/make-limine-config.js $template $boot (Join-Path $boot 'limine.conf')
if ($LASTEXITCODE) { throw 'Limine configuration generation failed' }

if ($Architecture -eq 'aarch64') {
    if ($Accel -ne 'tcg') { throw 'AArch64 requires TCG on this host' }
    $qemu = 'C:/Program Files/qemu/qemu-system-aarch64.exe'
    $argsList = @('-accel', 'tcg,tb-size=64',
        '-machine', 'virt,gic-version=2,iommu=smmuv3', '-cpu', 'cortex-a72',
        '-m', $MemoryMiB.ToString(), '-smp', '4', '-device', 'ramfb,id=video0',
        '-drive', 'if=pflash,format=raw,readonly=on,file=C:/Program Files/qemu/share/edk2-aarch64-code.fd',
        '-drive', "format=raw,readonly=on,file=fat:$boot", '-netdev', 'user,id=net0',
        '-device', 'virtio-net-device,netdev=net0')
} else {
    $qemu = 'C:/Program Files/qemu/qemu-system-x86_64.exe'
    $argsList = @('-accel', $Accel, '-machine', 'q35', '-m', $MemoryMiB.ToString(), '-smp', '4',
        '-drive', 'if=pflash,format=raw,readonly=on,file=C:/Program Files/qemu/share/edk2-x86_64-code.fd',
        '-drive', "if=none,id=bootfat,format=raw,readonly=on,file=fat:$boot",
        '-device', 'virtio-blk-pci,drive=bootfat,bootindex=0', '-L', 'C:/Program Files/qemu/share')
}
$log = Join-Path $run 'serial.log'
$stderr = Join-Path $run 'stderr.log'
$argsList += @('-serial', "file:$log", '-display', 'none', '-monitor', 'none', '-no-reboot', '-no-shutdown')
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
$start.RedirectStandardError = $true
if ($start.PSObject.Properties.Name -contains 'ArgumentList') {
    foreach ($arg in $argsList) { [void]$start.ArgumentList.Add($arg) }
} else {
    $start.Arguments = ($argsList | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '
}
$process = [Diagnostics.Process]::Start($start)
$errorTask = $process.StandardError.ReadToEndAsync()
$deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
$passed = $false
try {
    while (-not $process.HasExited -and [DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $log) {
            try {
                $stream = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
                try { $reader = [IO.StreamReader]::new($stream); try { $serial = $reader.ReadToEnd() } finally { $reader.Dispose() } }
                finally { $stream.Dispose() }
                if ($serial -match 'KERNEL PANIC|kernel panic|Wayland linux-dmabuf import smoke: FAIL') { break }
                if ($serial.Contains('Wayland linux-dmabuf v4 device=') -and
                    $serial.Contains('Wayland linux-dmabuf import smoke: PASS') -and
                    $serial.Contains('Wayland linux-dmabuf 4K import and presentation: PASS') -and
                    $serial.Contains('Wayland linux-dmabuf surface composed')) { $passed = $true; break }
            } catch [IO.IOException] { }
        }
        [void]$process.WaitForExit(250)
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    [IO.File]::WriteAllText($stderr, $errorTask.GetAwaiter().GetResult())
}
if (-not $passed) { throw "DMA-BUF QEMU test failed. Inspect $log and $stderr" }
Write-Output "PASS $Architecture DMA-BUF v4 import and presentation. Serial log $log"
