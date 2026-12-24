param(
    [string]$KernelImage = 'esp/kernel.elf',
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'whpx',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$directory = 'build/linux-ko-delayed-work-test'
New-Item -ItemType Directory -Force -Path $directory | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$module = Join-Path $directory 'delayed-work-test.ko'
$compileArgs = @(
    '--target=x86_64-unknown-linux-gnu', '-O2', '-ffreestanding',
    '-fno-stack-protector', '-fno-pic', '-fno-pie', '-mno-red-zone',
    '-fno-asynchronous-unwind-tables', '-fno-unwind-tables', '-c',
    'tests/linux_delayed_work_ko_fixture.c', '-o', $module
)
& $clang @compileArgs
if ($LASTEXITCODE) { throw 'Delayed-work test module compilation failed.' }
[IO.File]::WriteAllLines(
    (Join-Path $root "$directory/allowlist.txt"),
    [string[]]@('module_layout', 'alloc_workqueue', 'destroy_workqueue',
                'init_timer_key', 'delayed_work_timer_fn',
                'queue_delayed_work_on', 'mod_delayed_work_on',
                'cancel_delayed_work_sync'),
    [Text.UTF8Encoding]::new($false))
$runArgs = @{
    FixtureDirectory = $directory
    KoFile = 'delayed-work-test.ko'
    AllowlistFile = 'allowlist.txt'
    ModuleName = 'linux-ko-delayed-work-test'
    DriverId = 65008
    RunnerFile = 'delayed-work-test-runner.elf'
    KernelImage = $KernelImage
    KernelBtf = 'build/linux-btf-cache/vmlinux-6.8.0-31-generic'
    TestAutoStopTicks = 500
    Accel = $Accel
    WaitSeconds = $WaitSeconds
}
& 'scripts/run-linux-ko-qemu.ps1' @runArgs
if ($LASTEXITCODE) { throw 'Delayed-work test QEMU validation failed.' }
