param(
    [string]$BaseEsp = 'esp',
    [string]$KernelImage = 'build/x86-storahci-isolated-kernel/kernel.elf',
    [string]$DriverPath = 'C:/Windows/System32/drivers/storahci.sys',
    [switch]$WriteReadback,
    # Explicit opt-in for layered tests on local 10.0.26100.10248 StorAHCI.
    # Results are never .9974 evidence. Default stays pinned to .9974 hash.
    [switch]$Allow10248LayeredTest,
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$kernel = (Resolve-Path -LiteralPath $KernelImage).Path
$driver = (Resolve-Path -LiteralPath $DriverPath).Path
$version = (Get-Item -LiteralPath $driver).VersionInfo.FileVersion
$hash = (Get-FileHash -LiteralPath $driver -Algorithm SHA256).Hash
$allow10248 = $Allow10248LayeredTest -and
    ($version -match '^10\.0\.26100\.10248(?:\s|$)')
if (-not $allow10248) {
    if ($version -notmatch '^10\.0\.26100\.9974(?:\s|$)') {
        throw "StorAHCI requires the 10.0.26100.9974 profile, got $version"
    }
    if ($hash -ne 'E7D3E11341DF38CB8169379C73510D1F4A88674CC6977BC86B2BC99620EE6A8D') {
        throw 'StorAHCI does not match the verified 10.0.26100.9974 image.'
    }
} else {
    Write-Output "WARNING: opt-in layered test on StorAHCI version=$version SHA-256=$hash (not 10.0.26100.9974 evidence)"
}
$run = [IO.Path]::GetFullPath("build/storahci-isolated-qemu/$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))")
$boot = Join-Path $run 'boot'
New-Item -ItemType Directory -Path $boot | Out-Null
$runner = Join-Path $run 'storahci-runner.elf'
$manifest = Join-Path $run 'storahci.manifest'
& python scripts/package-windows-driver-compat.py $driver --target-isa x86_64 `
    --target-nt-version 10.0.26100.9974 --service-name storahci `
    --driver-id 65000 --driver-name StorAHCI --pci-bus 2 --pci-device 0 `
    --pci-function 0 --mmio-bar 5 --mmio-offset-pages 0 --mmio-pages 1 `
    --dma-pages 128 --block-device-id 2 --output $runner --manifest-output $manifest
if ($LASTEXITCODE) { throw 'StorAHCI packaging failed' }
$stage = Get-Content -LiteralPath (Join-Path $run 'storahci-runner.staging.json') -Raw | ConvertFrom-Json

# All source boot files are linked into a private, read-only virtual FAT tree.
# The AHCI disk is a separate writable copy of the test fixture.
$config = [IO.File]::ReadAllText((Join-Path $base 'limine.conf')) -replace '#[0-9a-fA-F]{128}', ''
$keep = @('user:root', 'user:supervisor', 'user:driver-control', 'linux:smoke',
    'osapp:hello', 'fs:fat-demo', 'fs:ext-demo', 'windows:pe-smoke',
    'windows:pe-smoke-dll', 'windows:pe-win32-smoke', 'windows:pe-msvcrt-smoke',
    'windows:kernel32', 'windows:msvcrt', 'driver:uart-echo',
    'manifest:driver:uart-echo')
$pairs = [regex]::Matches($config, '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
foreach ($pair in $pairs) {
    $tag = $pair.Groups[1].Value.Trim()
    if ($tag -notin $keep -and -not $tag.StartsWith('lib:')) { $config = $config.Replace($pair.Value, '') }
}
$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($match in [regex]::Matches($config, 'boot\(\):/([^\s#]+)')) { [void]$paths.Add($match.Groups[1].Value) }
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $base 'EFI') -Recurse -File -Force) {
    [void]$paths.Add($file.FullName.Substring($base.Length + 1))
}
foreach ($relative in $paths) {
    if ([IO.Path]::IsPathRooted($relative) -or $relative -match '(^|[/\\])\.\.([/\\]|$)') { throw "Unsafe boot path $relative" }
    $source = if ($relative -eq 'kernel.elf') { $kernel } else { Join-Path $base $relative }
    $file = Get-Item -LiteralPath $source
    if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unexpected reparse point $source" }
    $destination = Join-Path $boot $relative
    New-Item -ItemType Directory -Force -Path (Split-Path $destination -Parent) | Out-Null
    New-Item -ItemType HardLink -Path $destination -Target $file.FullName | Out-Null
}
foreach ($name in @('storahci-runner.elf', 'storahci.manifest', $stage.module_image.file)) {
    if ($name -cne [IO.Path]::GetFileName($name)) { throw 'Unsafe driver artifact name' }
    New-Item -ItemType HardLink -Path (Join-Path $boot $name) -Target (Join-Path $run $name) | Out-Null
}
$config += "`nmodule_path: boot():/storahci-runner.elf`nmodule_string: $($stage.module_tag)`n"
$config += "module_path: boot():/storahci.manifest`nmodule_string: $($stage.manifest_tag)`n"
$config += "module_path: boot():/$($stage.module_image.file)`nmodule_string: $($stage.module_image_tag)`n"
$template = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($template, $config, [Text.UTF8Encoding]::new($false))
& node scripts/make-limine-config.js $template $boot (Join-Path $boot 'limine.conf')
if ($LASTEXITCODE) { throw 'Limine configuration generation failed' }
$disk = Join-Path $run 'ahci-disk.img'
$sourceDisk = (Resolve-Path -LiteralPath 'build/ext2-demo.img').Path
$sourceDiskHash = (Get-FileHash -LiteralPath $sourceDisk -Algorithm SHA256).Hash
if ($WriteReadback) {
    $fixture = [IO.File]::ReadAllBytes($sourceDisk)
    if ($fixture.Length -ne 2097152 -or
        $fixture[1080] -ne 0x53 -or $fixture[1081] -ne 0xEF) {
        throw 'StorAHCI write test requires the 2 MiB ext2 fixture.'
    }
    $bitmapBit = 2046
    $bitmapOffset = (3 * 1024) + [int]($bitmapBit -shr 3)
    $mask = 1 -shl ([int]($bitmapBit -band 7))
    if (($fixture[$bitmapOffset] -band $mask) -ne 0) {
        throw 'StorAHCI test LBA 4095 is allocated in the ext2 fixture.'
    }
}
Copy-Item -LiteralPath $sourceDisk -Destination $disk
$qemu = 'C:/Program Files/qemu/qemu-system-x86_64.exe'
$log = Join-Path $run 'serial.log'
$arguments = @('-accel', $Accel, '-machine', 'q35', '-m', '512', '-smp', '4', '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2', '-drive', "if=none,id=disk,format=raw,file=$disk",
    '-device', 'ide-hd,drive=disk,bus=ahci2.0',
    '-drive', 'if=pflash,format=raw,readonly=on,file=C:/Program Files/qemu/share/edk2-x86_64-code.fd',
    '-drive', "if=none,id=bootfat,format=raw,readonly=on,file=fat:$boot",
    '-device', 'virtio-blk-pci,drive=bootfat,bootindex=0', '-serial', "file:$log", '-serial', 'null',
    '-display', 'none', '-monitor', 'none', '-no-reboot', '-no-shutdown')
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
$start.RedirectStandardError = $true
if ($start.PSObject.Properties.Name -contains 'ArgumentList') {
    foreach ($arg in $arguments) { [void]$start.ArgumentList.Add($arg) }
} else {
    $start.Arguments = ($arguments | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '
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
                if ($serial -match 'KERNEL PANIC|kernel panic|windows-driver-compat: Native PE guest rejected|windows Storport block probe result = 18446744073709551615') { break }
                if ($serial.Contains('windows-driver-compat: HwInitialize completed; MSI callback active') -and
                    $serial.Contains('windows-driver-compat: Storport block endpoint registered') -and
                    $serial.Contains('storage: Windows StorAHCI READ(16) sector 2 ext2 magic PASS') -and
                    (-not $WriteReadback -or $serial.Contains(
                        'storage: Windows StorAHCI WRITE(16) LBA 4095 readback PASS'))) {
                    $passed = $true
                    break
                }
            } catch [IO.IOException] { }
        }
        [void]$process.WaitForExit(250)
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    [IO.File]::WriteAllText((Join-Path $run 'stderr.log'), $errors.GetAwaiter().GetResult())
}
if (-not $passed) { throw "StorAHCI QEMU test failed. Inspect $log and $run/stderr.log" }
if ((Get-FileHash -LiteralPath $sourceDisk -Algorithm SHA256).Hash -ne $sourceDiskHash) {
    throw 'The source ext2 fixture changed during the test.'
}
if ($WriteReadback) {
    $actual = [IO.File]::ReadAllBytes($disk)
    $offset = 4095 * 512
    if ($actual.Length -ne $fixture.Length) { throw 'Unexpected private disk size.' }
    for ($i = 0; $i -lt 512; ++$i) {
        $expected = (0xA5 -bxor ($i * 37) -bxor ($i -shr 2)) -band 255
        if ($actual[$offset + $i] -ne $expected) {
            throw "Private disk write mismatch at sector offset $i."
        }
    }
    # Check that the write changed only the intended sector of the private copy.
    [Buffer]::BlockCopy($fixture, $offset, $actual, $offset, 512)
    $sha = [Security.Cryptography.SHA256]::Create()
    try { $normalizedHash = [BitConverter]::ToString($sha.ComputeHash($actual)).Replace('-', '') }
    finally { $sha.Dispose() }
    if ($normalizedHash -ne $sourceDiskHash) { throw 'Unexpected changes outside the test sector.' }
    Write-Output "PASS StorAHCI READ(16), WRITE(16) and readback. Serial log $log"
} else {
    Write-Output "PASS StorAHCI initialization, block registration and READ(16). Serial log $log"
}
