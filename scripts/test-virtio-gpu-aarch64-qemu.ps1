param(
    [string]$BaseEsp = 'esp_aarch64',
    [string]$KernelImage = 'build/aarch64-gpu-kernel/kernel.elf',
    [string]$CompositorImage,
    [switch]$FramebufferOnly,
    [ValidateRange(30, 600)][int]$WaitSeconds = 240
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$kernel = (Resolve-Path -LiteralPath $KernelImage).Path
$compositor = if ($CompositorImage) { (Resolve-Path -LiteralPath $CompositorImage).Path } else { $null }
if (-not $FramebufferOnly) {
    & scripts/build-virtio-gpu-driver.ps1 -Architecture aarch64
    if ($LASTEXITCODE) { throw 'AArch64 VirtIO-GPU build failed' }
}
$run = [IO.Path]::GetFullPath("build/virtio-gpu-aarch64-qemu/$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))")
$boot = Join-Path $run 'boot'
New-Item -ItemType Directory -Path $boot | Out-Null

# The virtual FAT drive is read-only. Hard-link source files only into this
# private boot tree and generate all modified files separately.
$config = [IO.File]::ReadAllText((Join-Path $base 'limine.conf')) -replace '#[0-9a-fA-F]{128}', ''
$keep = @('user:root', 'user:supervisor', 'user:driver-control',
    'user:linux-aarch64-smoke', 'osapp:hello', 'fs:fat-demo', 'fs:ext-demo',
    'driver:pl031', 'manifest:driver:pl031', 'user:os-wayland-demo',
    'user:os-wayland-compositor')
$pairs = [regex]::Matches($config, '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
foreach ($pair in $pairs) {
    $tag = $pair.Groups[1].Value.Trim()
    if ($tag -notin $keep -and -not $tag.StartsWith('lib:')) { $config = $config.Replace($pair.Value, '') }
}
if ($config -notmatch 'module_string:\s*user:os-wayland-compositor\s') { throw 'Missing Wayland compositor' }
$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($match in [regex]::Matches($config, 'boot\(\):/([^\s#]+)')) { [void]$paths.Add($match.Groups[1].Value) }
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $base 'EFI') -Recurse -File -Force) {
    [void]$paths.Add($file.FullName.Substring($base.Length + 1))
}
foreach ($relative in $paths) {
    if ([IO.Path]::IsPathRooted($relative) -or $relative -match '(^|[/\\])\.\.([/\\]|$)') { throw "Unsafe boot path $relative" }
    $source = if ($relative -eq 'kernel.elf') { $kernel }
        elseif ($relative -eq 'os-wayland-compositor.elf' -and $compositor) { $compositor }
        else { Join-Path $base $relative }
    $file = Get-Item -LiteralPath $source
    if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected reparse point $source" }
    $destination = Join-Path $boot $relative
    New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
    New-Item -ItemType HardLink -Path $destination -Target $file.FullName | Out-Null
}
if (-not $FramebufferOnly) {
    New-Item -ItemType HardLink -Path (Join-Path $boot 'virtio-gpu.elf') `
        -Target (Resolve-Path 'build/virtio-gpu-aarch64/virtio-gpu-2d.elf').Path | Out-Null
    New-Item -ItemType HardLink -Path (Join-Path $boot 'virtio-gpu.manifest') `
        -Target (Resolve-Path 'build/virtio-gpu-aarch64/virtio-gpu-2d.manifest').Path | Out-Null
    $config += "`nmodule_path: boot():/virtio-gpu.elf`nmodule_string: driver:virtio-gpu-2d-aarch64`n"
    $config += "module_path: boot():/virtio-gpu.manifest`nmodule_string: manifest:driver:virtio-gpu-2d-aarch64`n"
}
$template = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($template, $config, [Text.UTF8Encoding]::new($false))
& node scripts/make-limine-config.js $template $boot (Join-Path $boot 'limine.conf')
if ($LASTEXITCODE) { throw 'Limine configuration generation failed' }

$qemu = 'C:/Program Files/qemu/qemu-system-aarch64.exe'
$argsList = @('-machine', 'virt,gic-version=2,iommu=smmuv3', '-cpu', 'cortex-a72',
    '-m', '512', '-smp', '4', '-device', 'ramfb,id=video0',
    '-drive', 'if=pflash,format=raw,readonly=on,file=C:/Program Files/qemu/share/edk2-aarch64-code.fd',
    '-drive', "format=raw,readonly=on,file=fat:$boot", '-netdev', 'user,id=net0',
    '-device', 'virtio-net-device,netdev=net0')
if (-not $FramebufferOnly) {
    $argsList += @('-device', 'pcie-root-port,id=rp3,chassis=3,slot=3',
        '-device', 'virtio-gpu-pci,bus=rp3,iommu_platform=on,vectors=0')
}
$log = Join-Path $run 'serial.log'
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
$errors = $process.StandardError.ReadToEndAsync()
$deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
$passed = $false
try {
    while (-not $process.HasExited -and [DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $log) {
            try {
                $stream = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
                try { $reader = [IO.StreamReader]::new($stream); try { $serial = $reader.ReadToEnd() } finally { $reader.Dispose() } }
                finally { $stream.Dispose() }
                if ($serial -match 'KERNEL PANIC|kernel panic|virtio-gpu: initialization rejected|driver-manager: ELF load failed for virtio-gpu|USER FAULT[^\r\n]*after virtio-gpu|SMMUv3[^\r\n]*fatal fault') { break }
                if ($FramebufferOnly) {
                    if ($serial.Contains('Wayland compositor service: display present ready') -and
                        $serial.Contains('Wayland server: entering display event loop') -and
                        $serial.Contains('smp: 4 AArch64 CPU(s) online')) { $passed = $true; break }
                } elseif ($serial.Contains('virtio-gpu: 2D control queue ready') -and
                    $serial.Contains('Wayland compositor service: GPU output endpoint active') -and
                    $serial.Contains('virtio-gpu: first frame presented') -and
                    $serial.Contains('SMMUEN=1 isolated-translation=1') -and
                    $serial.Contains('smp: 4 AArch64 CPU(s) online')) { $passed = $true; break }
            } catch [IO.IOException] { }
        }
        [void]$process.WaitForExit(250)
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    [IO.File]::WriteAllText((Join-Path $run 'stderr.log'), $errors.GetAwaiter().GetResult())
}
if (-not $passed) { throw "AArch64 display test failed. Inspect $log and $run/stderr.log" }
$profile = if ($FramebufferOnly) { 'firmware framebuffer' } else { 'VirtIO-GPU presentation' }
Write-Output "PASS AArch64 Wayland $profile. Serial log $log"
