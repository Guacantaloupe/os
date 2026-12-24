param(
    [ValidateSet('clock', 'workqueue', 'delayed-work', 'vmalloc', 'timer',
                 'rss-key', 'textsearch')][string]$Fixture = 'clock',
    [string]$BaseEsp = 'build/aarch64-robust-query/esp-aarch64',
    [string]$Firmware = 'build/aarch64-getcpu/edk2-aarch64-code.fd',
    [string]$KernelBtf = 'build/linux-btf-cache/vmlinux-6.8.0-31-generic',
    [ValidateRange(60, 600)][int]$WaitSeconds = 300
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$fixtureSpecs = @{
    clock = @{
        Source = 'tests/linux_clock_ko_fixture.c'
        Allowlist = @('module_layout', 'ktime_get_real_ts64',
                      'ktime_get_with_offset')
        DriverId = 65010
        AutoStopTicks = 250
        ManifestName = 'linux-ko-clock-aarch64'
    }
    workqueue = @{
        Source = 'tests/linux_workqueue_ko_fixture.c'
        Allowlist = @('module_layout', 'alloc_workqueue', 'queue_work_on',
                      '__flush_workqueue', 'destroy_workqueue')
        DriverId = 65011
        AutoStopTicks = 250
        ManifestName = 'linux-ko-workqueue-aarch64'
    }
    'delayed-work' = @{
        Source = 'tests/linux_delayed_work_ko_fixture.c'
        Allowlist = @('module_layout', 'alloc_workqueue', 'destroy_workqueue',
                      'init_timer_key', 'delayed_work_timer_fn',
                      'queue_delayed_work_on', 'mod_delayed_work_on',
                      'cancel_delayed_work_sync')
        DriverId = 65012
        AutoStopTicks = 500
        ManifestName = 'linux-ko-delayed-work-aarch64'
    }
    vmalloc = @{
        Source = 'tests/linux_vmalloc_ko_fixture.c'
        Allowlist = @('module_layout', 'vmalloc', 'vzalloc', 'vfree')
        DriverId = 65013
        AutoStopTicks = 250
        ManifestName = 'linux-ko-vmalloc-aarch64'
        GeneralRegsOnly = $true
        ExtraCompileArgs = @('-DLINUX_VMALLOC_KO_TEST_PAGES=4',
                             '-DLINUX_VMALLOC_KO_ZERO_BYTES=257')
    }
    timer = @{
        Source = 'tests/linux_timer_ko_fixture.c'
        Allowlist = @('module_layout', 'init_timer_key', 'mod_timer',
                      'timer_delete_sync')
        DriverId = 65014
        AutoStopTicks = 250
        ManifestName = 'linux-ko-timer-aarch64'
    }
    'rss-key' = @{
        Source = 'tests/linux_rss_key_ko_fixture.c'
        Allowlist = @('module_layout', 'netdev_rss_key_fill')
        DriverId = 65015
        AutoStopTicks = 250
        ManifestName = 'linux-ko-rss-key-aarch64'
        GeneralRegsOnly = $true
    }
    textsearch = @{
        Source = 'tests/linux_textsearch_ko_fixture.c'
        Allowlist = @('module_layout', '__kmalloc', 'textsearch_register',
                      'textsearch_unregister', 'textsearch_prepare',
                      'textsearch_destroy', 'textsearch_find_continuous')
        DriverId = 65016
        AutoStopTicks = 300
        ManifestName = 'linux-ko-textsearch-aarch64'
    }
}
$fixtureSpec = $fixtureSpecs[$Fixture]
$moduleTag = "driver:$($fixtureSpec.ManifestName)"
$manifestTag = "manifest:$moduleTag"
$driverId = [uint32]$fixtureSpec.DriverId
$runnerFileName = "$Fixture-test-runner.elf"
$manifestFileName = "$Fixture-runner.manifest"
$koFileName = "$Fixture-test.ko"
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$readobj = Join-Path $llvm 'llvm-readobj.exe'
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$btfPath = (Resolve-Path -LiteralPath $KernelBtf).Path
$symvers = 'build/real-linux-ko-ubuntu-6.8.0-31/root/usr/src/linux-headers-6.8.0-31-generic/Module.symvers'
$kernelConfig = 'build/real-linux-ko-ubuntu-6.8.0-31/root/boot/config-6.8.0-31-generic'
$fixtureSource = Join-Path $root $fixtureSpec.Source
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/aarch64-linux-ko-qemu/$label"
$esp = Join-Path $run 'esp-aarch64'
$log = Join-Path $run 'serial.log'
New-Item -ItemType Directory -Force -Path $run | Out-Null
foreach ($required in @($base, $firmwarePath, $btfPath, $symvers, $kernelConfig,
                        $fixtureSource, $clang, $readobj)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required AArch64 Linux .ko test input is missing: $required"
    }
}
$ko = Join-Path $run $koFileName
$compileArgs = @(
    '--target=x86_64-unknown-linux-gnu', '-O2', '-ffreestanding',
    '-fno-stack-protector', '-fno-pic', '-fno-pie', '-mno-red-zone',
    '-fno-asynchronous-unwind-tables', '-fno-unwind-tables'
)
if ($fixtureSpec.GeneralRegsOnly) {
    $compileArgs += '-mgeneral-regs-only'
}
if ($fixtureSpec.ExtraCompileArgs) {
    $compileArgs += $fixtureSpec.ExtraCompileArgs
}
$compileArgs += @('-c', $fixtureSource, '-o', $ko)
& $clang @compileArgs
if ($LASTEXITCODE) { throw "AArch64 Linux .ko $Fixture fixture compilation failed." }
$allowlist = Join-Path $run 'allowlist.txt'
[IO.File]::WriteAllLines(
    $allowlist,
    [string[]]$fixtureSpec.Allowlist,
    [Text.UTF8Encoding]::new($false))
$runner = Join-Path $run $runnerFileName
python 'scripts/package-linux-driver-compat.py' $ko $symvers `
    --allowlist $allowlist `
    --vermagic '6.8.0-31-generic SMP preempt mod_unload modversions ' `
    --profile-id 0x680031 --target-isa aarch64 `
    --kernel-config $kernelConfig --fentry-no-consumer `
    --test-auto-stop-after-ticks $fixtureSpec.AutoStopTicks `
    --kernel-btf $btfPath --output $runner
if ($LASTEXITCODE) { throw "AArch64 Linux .ko $Fixture runner packaging failed." }
$headerText = (& $readobj '--file-headers' $runner) -join "`n"
if ($headerText -notmatch '(?m)^\s*Entry: 0x([0-9a-fA-F]+)\s*$') {
    throw 'Could not read the AArch64 Linux .ko runner entry address.'
}
$entry = [Convert]::ToUInt64($Matches[1], 16)
$manifestConfig = Join-Path $run "$Fixture-runner.manifest.json"
@{
    id = $driverId
    name = $fixtureSpec.ManifestName
    image_module = $moduleTag
    entry = $entry
    user_stack = 2147483648
    resources = @(
        @{ type = 'mem_broker'; rights = @('write'); arg0 = 4 }
    )
} | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $manifestConfig -Encoding ASCII
$manifest = Join-Path $run $manifestFileName
node 'scripts/make-driver-manifest.js' --arch aarch64 $manifestConfig $manifest
if ($LASTEXITCODE) { throw "AArch64 Linux .ko $Fixture driver manifest generation failed." }
Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $runner -Destination (Join-Path $esp $runnerFileName) -Force
Copy-Item -LiteralPath $manifest -Destination (Join-Path $esp $manifestFileName) -Force
$config = Join-Path $esp 'limine.conf'
$text = [IO.File]::ReadAllText($config)
$template = [regex]::Replace(
    $text,
    '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
    '$1$2')
$extra = @(
    "module_path: boot():/$runnerFileName",
    "module_string: $moduleTag",
    "module_path: boot():/$manifestFileName",
    "module_string: $manifestTag"
) -join "`n"
[IO.File]::WriteAllText(
    (Join-Path $run 'limine-template.conf'),
    $template.TrimEnd() + "`n" + $extra + "`n",
    [Text.Encoding]::ASCII)
node 'scripts/make-limine-config.js' (Join-Path $run 'limine-template.conf') $esp $config
if ($LASTEXITCODE) { throw 'AArch64 Linux .ko Limine hash generation failed.' }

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
    'aarch64 driver stop test: PASS',
    "a64-driver-manager: accepted manifest:$moduleTag (id $driverId)",
    'driver-compat: guest init completed',
    'driver-compat: orderly stop completed',
    'driver-compat runner exit status = 0',
    'M11-OK')
$badPatterns = @(
    'KERNEL PANIC',
    'driver-compat: guest execution faulted',
    'driver-compat: module rejected',
    'ELF relocation/profile validation failed',
    'a64-driver-manager: start failed',
    'a64-driver-manager: launch failed',
    'aarch64 driver stop test: FAIL',
    'AArch64 Linux getcpu and robust-list compatibility: FAIL',
    'AArch64 Linux robust-list exit cleanup: FAIL',
    'AArch64 Linux prctl compatibility: FAIL')
function Test-Bad([string]$text) {
    foreach ($pattern in $badPatterns) {
        if ($text.Contains($pattern)) { return $true }
    }
    if ($text.Contains('driver-compat runner exit status = ') -and
        -not $text.Contains('driver-compat runner exit status = 0')) {
        return $true
    }
    return $false
}
try {
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    $bad = $false
    $all = $false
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
    Write-Output "fixture=$Fixture accepted_seen=$($text.Contains($moduleTag)) init_seen=$($text.Contains('driver-compat: guest init completed')) orderly_seen=$($text.Contains('driver-compat: orderly stop completed')) exit0_seen=$($text.Contains('driver-compat runner exit status = 0')) m11_seen=$($text.Contains('M11-OK')) pl031_test_seen=$($text.Contains('aarch64 driver stop test: PASS')) all=$all bad=$bad"
    if ($bad -or -not $all) {
        throw "AArch64-host Linux .ko runner ($Fixture) did not pass; inspect $log"
    }
    Write-Output "AArch64-host Linux .ko runner ($Fixture) QEMU PASS; serial log: $log"
} finally {
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}
