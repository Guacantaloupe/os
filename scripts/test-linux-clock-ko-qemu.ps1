param(
    [string]$KernelImage = 'esp/kernel.elf',
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'whpx',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$directory = 'build/linux-ko-clock-test'
New-Item -ItemType Directory -Force -Path $directory | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$module = Join-Path $directory 'clock-test.ko'
$compileArgs = @(
    '--target=x86_64-unknown-linux-gnu', '-O2', '-ffreestanding',
    '-fno-stack-protector', '-fno-pic', '-fno-pie', '-mno-red-zone',
    '-fno-asynchronous-unwind-tables', '-fno-unwind-tables', '-c',
    'tests/linux_clock_ko_fixture.c', '-o', $module
)
& $clang @compileArgs
if ($LASTEXITCODE) { throw 'Clock test module compilation failed.' }
[IO.File]::WriteAllLines(
    (Join-Path $root "$directory/allowlist.txt"),
    [string[]]@('module_layout', 'ktime_get_real_ts64', 'ktime_get_with_offset'),
    [Text.UTF8Encoding]::new($false))
$runArgs = @{
    FixtureDirectory = $directory
    KoFile = 'clock-test.ko'
    AllowlistFile = 'allowlist.txt'
    ModuleName = 'linux-ko-clock-test'
    DriverId = 65002
    RunnerFile = 'clock-test-runner.elf'
    KernelImage = $KernelImage
    Accel = $Accel
    WaitSeconds = $WaitSeconds
}
& 'scripts/run-linux-ko-qemu.ps1' @runArgs
if ($LASTEXITCODE) { throw 'Clock test QEMU validation failed.' }
