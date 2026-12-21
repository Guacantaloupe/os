param(
    [Parameter(Mandatory = $true)][string]$BaseEsp,
    [string]$KernelImage,
    [string]$CompositorImage,
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(512, 8192)][int]$MemoryMiB = 1024,
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$run = [IO.Path]::GetFullPath("build/virtio-split-qemu/$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))")
$boot = Join-Path $run 'boot'
New-Item -ItemType Directory -Path $boot | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:/Program Files/LLVM/bin' }
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-fno-pic', '-mcmodel=small',
    '-mno-red-zone', '-mstackrealign', '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include', '-c')
foreach ($name in @('virtio_gpu_2d', 'virtio_sound_output')) {
    $object = Join-Path $run "$name.o"
    $elf = Join-Path $run "$name.elf"
    $driverFlags = $flags
    if ($name -eq 'virtio_sound_output') { $driverFlags += '-DOS_VIRTIO_SOUND_TX_TEST=1' }
    & "$llvm/clang.exe" @driverFlags -o $object "kernel/user/$name.c"
    if ($LASTEXITCODE) { throw "Compile failed: $name" }
    & "$llvm/ld.lld.exe" -T kernel/user/user.ld -o $elf $object
    if ($LASTEXITCODE) { throw "Link failed: $name" }
}
$config = [IO.File]::ReadAllText((Join-Path $base 'limine.conf')) -replace '#[0-9a-fA-F]{128}', ''
$keep = @('user:root', 'user:supervisor', 'user:driver-control', 'linux:smoke', 'osapp:hello',
    'fs:fat-demo', 'fs:ext-demo', 'driver:uart-echo', 'manifest:driver:uart-echo',
    'windows:pe-smoke', 'windows:pe-smoke-dll', 'windows:pe-win32-smoke', 'windows:pe-msvcrt-smoke',
    'windows:kernel32', 'windows:msvcrt', 'user:os-wayland-compositor',
    'lib:ld.so', 'lib:libc.so', 'lib:libpthread.so', 'lib:libm.so', 'lib:libdl.so', 'lib:librt.so')
$pairs = [regex]::Matches($config, '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
foreach ($pair in $pairs) {
    if ($pair.Groups[1].Value.Trim() -notin $keep) { $config = $config.Replace($pair.Value, '') }
}
if ($config -notmatch 'module_string:\s*user:os-wayland-compositor\s') { throw 'Base ESP lacks the compositor service' }

$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($match in [regex]::Matches($config, 'boot\(\):/([^\s#]+)')) { [void]$paths.Add($match.Groups[1].Value) }
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $base 'EFI') -Recurse -File -Force) {
    [void]$paths.Add($file.FullName.Substring($base.Length + 1))
}
foreach ($relative in $paths) {
    if ([IO.Path]::IsPathRooted($relative) -or $relative -match '(^|[/\\])\.\.([/\\]|$)') { throw "Unsafe boot path $relative" }
    $source = if ($relative -eq 'kernel.elf' -and $KernelImage) { (Resolve-Path -LiteralPath $KernelImage).Path }
        elseif ($relative -eq 'os-wayland-compositor.elf' -and $CompositorImage) { (Resolve-Path -LiteralPath $CompositorImage).Path }
        else { Join-Path $base $relative }
    $file = Get-Item -LiteralPath $source
    if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected reparse point $source" }
    $destination = Join-Path $boot $relative
    New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
    New-Item -ItemType HardLink -Path $destination -Target $file.FullName | Out-Null
}

foreach ($driver in @(
    @{ Image = 'virtio_gpu_2d.elf'; File = 'driver-virtio-gpu-2d.elf'; Config = 'config/driver-virtio-gpu-x86_64.json'; Tag = 'driver:virtio-gpu-2d-x86_64'; Manifest = 'gpu.manifest' },
    @{ Image = 'virtio_sound_output.elf'; File = 'driver-virtio-sound.elf'; Config = 'config/driver-virtio-sound-x86_64.json'; Tag = 'driver:virtio-sound-output-x86_64'; Manifest = 'sound.manifest' }
)) {
    New-Item -ItemType HardLink -Path (Join-Path $boot $driver.File) -Target (Join-Path $run $driver.Image) | Out-Null
    $manifest = Join-Path $boot $driver.Manifest
    $driverConfig = Get-Content -LiteralPath $driver.Config -Raw | ConvertFrom-Json
    $imageBytes = [IO.File]::ReadAllBytes((Join-Path $run $driver.Image))
    $driverConfig.entry = [long][BitConverter]::ToUInt64($imageBytes, 24)
    $generatedConfig = Join-Path $run ($driver.Manifest + '.json')
    $driverConfig | ConvertTo-Json -Depth 16 | Set-Content -LiteralPath $generatedConfig -Encoding ascii
    & node scripts/make-driver-manifest.js $generatedConfig $manifest
    if ($LASTEXITCODE) { throw 'Driver manifest generation failed' }
    $config += "`nmodule_path: boot():/$($driver.File)`nmodule_string: $($driver.Tag)`nmodule_path: boot():/$($driver.Manifest)`nmodule_string: manifest:$($driver.Tag)`n"
}
$template = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($template, $config, [Text.UTF8Encoding]::new($false))
& node scripts/make-limine-config.js $template $boot (Join-Path $boot 'limine.conf')
if ($LASTEXITCODE) { throw 'Limine configuration generation failed' }

$qemu = 'C:/Program Files/qemu/qemu-system-x86_64.exe'
$log = Join-Path $run 'serial.log'
$argsList = @('-accel', $Accel, '-machine', 'q35', '-m', $MemoryMiB.ToString(), '-smp', '4',
    '-device', 'intel-iommu', '-device', 'pcie-root-port,id=rp3,chassis=3,slot=3',
    '-device', 'virtio-gpu-pci,bus=rp3,iommu_platform=on,vectors=0',
    '-audiodev', 'none,id=os_audio', '-device', 'pcie-root-port,id=rp4,chassis=4,slot=4',
    '-device', 'virtio-sound-pci,audiodev=os_audio,bus=rp4,iommu_platform=on',
    '-drive', 'if=pflash,format=raw,readonly=on,file=C:/Program Files/qemu/share/edk2-x86_64-code.fd',
    '-drive', "if=none,id=bootfat,format=raw,readonly=on,file=fat:$boot",
    '-device', 'virtio-blk-pci,drive=bootfat,bootindex=0', '-L', 'C:/Program Files/qemu/share',
    '-serial', "file:$log", '-display', 'none', '-monitor', 'none', '-no-reboot', '-no-shutdown')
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
                if ($serial -match 'KERNEL PANIC|kernel panic|virtio-gpu: initialization rejected|virtio-sound: initialization rejected|virtio-sound: PCM TX smoke FAIL|driver-manager: ELF load failed for virtio-(gpu|sound)|driver-manager: rejecting manifest module manifest:driver:virtio-(gpu|sound)|USER FAULT[^\r\n]*after virtio-(gpu|sound)') { break }
                if ($serial.Contains('virtio-gpu: 2D control queue ready') -and
                    $serial.Contains('Wayland compositor service: GPU output endpoint active') -and
                    $serial.Contains('virtio-gpu: first frame presented') -and
                    $serial.Contains('virtio-sound: stereo S16/48 kHz TX stream ready') -and
                    $serial.Contains('virtio-sound: PCM TX smoke PASS')) { $passed = $true; break }
            } catch [IO.IOException] { }
        }
        [void]$process.WaitForExit(250)
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    [IO.File]::WriteAllText((Join-Path $run 'stderr.log'), $errors.GetAwaiter().GetResult())
}
if (-not $passed) { throw "VirtIO queue QEMU test failed. Inspect $log and $run/stderr.log" }
Write-Output "PASS VirtIO GPU presentation and sound PCM TX. Serial log $log"
