param(
    [Parameter(Mandatory = $true)][ValidateSet('x86_64', 'aarch64')][string]$Architecture,
    [Parameter(Mandatory = $true)][string]$BaseEsp,
    [Parameter(Mandatory = $true)][string]$KernelImage,
    [Parameter(Mandatory = $true)][string]$SmokeImage,
    [string]$LinuxSmokeImage,
    [string]$ExtVolumeImage,
    [switch]$RequireNoFollowFixture,
    [switch]$RequireLargeAllocation,
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$kernel = (Resolve-Path -LiteralPath $KernelImage).Path
$smoke = (Resolve-Path -LiteralPath $SmokeImage).Path
if ($Architecture -eq 'x86_64' -and -not $ExtVolumeImage) {
    $ExtVolumeImage = 'build/linux-test-volume.img'
    if (-not (Test-Path -LiteralPath $ExtVolumeImage -PathType Leaf)) {
        & (Join-Path $PSScriptRoot 'build-linux-test-volume.ps1') -NoFollowFixture:$RequireNoFollowFixture
        if ($LASTEXITCODE) { throw 'Could not build Linux test volume.' }
    }
}
if ($LinuxSmokeImage) { $LinuxSmokeImage = (Resolve-Path -LiteralPath $LinuxSmokeImage).Path }
if ($ExtVolumeImage) { $ExtVolumeImage = (Resolve-Path -LiteralPath $ExtVolumeImage).Path }
$run = [IO.Path]::GetFullPath("build/mmap-capacity-qemu/$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))")
$boot = Join-Path $run 'boot'
New-Item -ItemType Directory -Path $boot | Out-Null
$smokeName = if ($Architecture -eq 'aarch64') { 'mlibc-aarch64-dynamic-smoke.elf' } else { 'mlibc-linux-app.elf' }
$smokeTag = if ($Architecture -eq 'aarch64') { 'user:mlibc-aarch64-dynamic-smoke' } else { 'linux:mlibc-app' }

$config = [IO.File]::ReadAllText((Join-Path $base 'limine.conf')) -replace '#[0-9a-fA-F]{128}', ''
$keep = @('user:root', 'user:supervisor', 'user:driver-control', 'linux:smoke',
    'user:linux-aarch64-smoke', 'osapp:hello', 'fs:fat-demo', 'fs:ext-demo',
    'driver:uart-echo', 'manifest:driver:uart-echo',
    'windows:pe-smoke', 'windows:pe-smoke-dll', 'windows:pe-win32-smoke',
    'windows:pe-msvcrt-smoke', 'windows:kernel32', 'windows:msvcrt', $smokeTag)
$pairs = [regex]::Matches($config, '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
foreach ($pair in $pairs) {
    $tag = $pair.Groups[1].Value.Trim()
    if ($tag -notin $keep -and -not $tag.StartsWith('lib:')) {
        $config = $config.Replace($pair.Value, '')
    }
}
if ($config -notmatch [regex]::Escape($smokeTag)) { throw "Missing smoke tag $smokeTag" }
# Stage only referenced files and the UEFI loader. Use read-only virtual FAT
# and never overwrite a hard link to an existing artifact.
$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($match in [regex]::Matches($config, 'boot\(\):/([^\s#]+)')) {
    [void]$paths.Add($match.Groups[1].Value)
}
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $base 'EFI') -Recurse -File -Force) {
    [void]$paths.Add($file.FullName.Substring($base.Length + 1))
}
foreach ($relative in $paths) {
    if ([IO.Path]::IsPathRooted($relative) -or $relative -match '(^|[/\\])\.\.([/\\]|$)') {
        throw "Unsafe boot path $relative"
    }
    $source = if ($relative -eq 'kernel.elf') { $kernel }
        elseif ($relative -eq $smokeName) { $smoke }
        elseif ($relative -eq 'linux-smoke.elf' -and $LinuxSmokeImage) { $LinuxSmokeImage }
        elseif ($relative -eq 'boot-ext2.img' -and $ExtVolumeImage) { $ExtVolumeImage }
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

$log = Join-Path $run 'serial.log'
$stderr = Join-Path $run 'stderr.log'
if ($Architecture -eq 'aarch64') {
    if ($Accel -ne 'tcg') { throw 'AArch64 QEMU requires TCG on this host' }
    $qemu = 'C:/Program Files/qemu/qemu-system-aarch64.exe'
    # Bound the TCG translation cache for hosts with a small page file.
    $argsList = @('-accel', 'tcg,tb-size=64',
        '-machine', 'virt,gic-version=2,iommu=smmuv3', '-cpu', 'cortex-a72',
        '-m', '512', '-smp', '4', '-device', 'ramfb,id=video0',
        '-drive', 'if=pflash,format=raw,readonly=on,file=C:/Program Files/qemu/share/edk2-aarch64-code.fd',
        '-drive', "format=raw,readonly=on,file=fat:$boot", '-netdev', 'user,id=net0',
        '-device', 'virtio-net-device,netdev=net0')
    $marker = 'AArch64 mlibc mmap capacity and recovery'
    $required = @("$marker PASS", 'AArch64 mlibc SCM_RIGHTS batches PASS', 'AArch64 mlibc file descriptor capacity PASS', 'AArch64 mlibc realtime timerfd PASS', 'AArch64 mlibc mmap table growth PASS', 'AArch64 mlibc FAT file identities PASS',
        'AArch64 mlibc munmap multiple VMAs and holes PASS',
        'AArch64 mlibc epoll descriptor poll and select PASS',
        'AArch64 mlibc initial stack limit PASS')
    $failures = @("$marker FAIL", 'AArch64 mlibc SCM_RIGHTS batches FAIL', 'AArch64 mlibc realtime timerfd FAIL', 'AArch64 mlibc FAT file identities FAIL',
        'AArch64 mlibc munmap multiple VMAs and holes FAIL',
        'AArch64 mlibc epoll descriptor poll and select FAIL',
        'AArch64 mlibc initial stack limit FAIL')
} else {
    $qemu = 'C:/Program Files/qemu/qemu-system-x86_64.exe'
    $argsList = @('-accel', $Accel, '-machine', 'q35', '-m', '1024', '-smp', '4',
        '-drive', 'if=pflash,format=raw,readonly=on,file=C:/Program Files/qemu/share/edk2-x86_64-code.fd',
        '-drive', "if=none,id=bootfat,format=raw,readonly=on,file=fat:$boot",
        '-device', 'virtio-blk-pci,drive=bootfat,bootindex=0', '-L', 'C:/Program Files/qemu/share')
    $marker = 'mlibc mmap capacity and recovery'
    $required = @("$marker PASS", 'mlibc SCM_RIGHTS batches PASS', 'mlibc file descriptor capacity PASS', 'mlibc realtime timerfd PASS', 'mlibc mmap table growth PASS', 'mlibc FAT file identities PASS',
        'mlibc munmap multiple VMAs and holes PASS',
        'mlibc 1152 adjacent mmap intervals PASS',
        'mlibc file allocation PASS', 'mlibc Linux VM compatibility PASS',
        'mlibc concurrent mmap syscall returns PASS',
        'mlibc epoll descriptor poll and select PASS', 'mlibc initial stack limit PASS',
        'smp migration PASS: 8 switches',
        'smp pinned progress PASS: 4 CPUs')
    $failures = @("$marker FAIL", 'mlibc SCM_RIGHTS batches FAIL', 'mlibc realtime timerfd FAIL', 'mlibc FAT file identities FAIL',
        'mlibc munmap multiple VMAs and holes FAIL',
        'mlibc 1152 adjacent mmap intervals FAIL',
        'mlibc file allocation FAIL', 'mlibc Linux VM compatibility FAIL',
        'mlibc concurrent mmap syscall returns FAIL',
        'mlibc epoll descriptor poll and select FAIL', 'mlibc initial stack limit FAIL')
}
if ($RequireNoFollowFixture) {
    $prefix = if ($Architecture -eq 'aarch64') { 'AArch64 ' } else { '' }
    $required += "${prefix}mlibc O_NOFOLLOW symlink PASS"
    $failures += "${prefix}mlibc O_NOFOLLOW symlink FAIL"
    $required += "${prefix}mlibc POSIX record locks PASS"
    $failures += "${prefix}mlibc POSIX record locks FAIL"
}
if ($RequireLargeAllocation) {
    if ($Architecture -ne 'x86_64') {
        throw '-RequireLargeAllocation requires the x86-64 cache smoke.'
    }
    $required += 'mlibc large file allocation PASS'
    $failures += 'mlibc large file allocation FAIL'
}
$argsList += @('-serial', "file:$log")
if ($Architecture -eq 'x86_64') {
    # The boot UART driver uses COM2 for the M7 handshake.
    $argsList += @('-serial', 'null')
}
$argsList += @('-display', 'none', '-monitor', 'none', '-no-reboot', '-no-shutdown')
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
                if ($serial -match 'KERNEL PANIC|kernel panic' -or
                    @($failures | Where-Object { $serial.Contains($_) }).Count) { break }
                if (@($required | Where-Object { -not $serial.Contains($_) }).Count -eq 0) {
                    $passed = $true; break
                }
            } catch [IO.IOException] { }
        }
        [void]$process.WaitForExit(250)
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    [IO.File]::WriteAllText($stderr, $errorTask.GetAwaiter().GetResult())
}
if (-not $passed) { throw "mmap capacity test failed. Inspect $log and $stderr" }
Write-Output "PASS $Architecture mmap capacity and recovery. Serial log $log"
