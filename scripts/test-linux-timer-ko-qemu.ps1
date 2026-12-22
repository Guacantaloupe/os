param(
    [string]$KernelImage = 'esp/kernel.elf',
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'whpx',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$directory = 'build/linux-ko-timer-test'
New-Item -ItemType Directory -Force -Path $directory | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$module = Join-Path $directory 'timer-test.ko'
& $clang '--target=x86_64-unknown-linux-gnu' '-O2' '-ffreestanding' `
    '-fno-stack-protector' '-fno-pic' '-fno-pie' '-mno-red-zone' `
    '-fno-asynchronous-unwind-tables' '-fno-unwind-tables' '-c' `
    'tests/linux_timer_ko_fixture.c' '-o' $module
if ($LASTEXITCODE) { throw 'Timer test module compilation failed.' }
[IO.File]::WriteAllLines(
    (Join-Path $root "$directory/allowlist.txt"),
    [string[]]@('module_layout', 'init_timer_key', 'mod_timer', 'timer_delete_sync'),
    [Text.UTF8Encoding]::new($false))
$runArgs = @{
    FixtureDirectory = $directory
    KoFile = 'timer-test.ko'
    AllowlistFile = 'allowlist.txt'
    ModuleName = 'linux-ko-timer-test'
    DriverId = 65003
    RunnerFile = 'timer-test-runner.elf'
    KernelImage = $KernelImage
    KernelBtf = 'build/linux-btf-cache/vmlinux-6.8.0-31-generic'
    Accel = $Accel
    WaitSeconds = $WaitSeconds
}
& 'scripts/run-linux-ko-qemu.ps1' @runArgs
if ($LASTEXITCODE) { throw 'Timer test QEMU validation failed.' }
