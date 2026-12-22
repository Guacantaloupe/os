param(
    [string]$KernelImage = 'esp/kernel.elf',
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'whpx',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$directory = 'build/linux-ko-vmalloc-test'
New-Item -ItemType Directory -Force -Path $directory | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$module = Join-Path $directory 'vmalloc-test.ko'
& $clang '--target=x86_64-unknown-linux-gnu' '-O2' '-ffreestanding' `
    '-fno-stack-protector' '-fno-pic' '-fno-pie' '-mno-red-zone' '-mgeneral-regs-only' `
    '-fno-asynchronous-unwind-tables' '-fno-unwind-tables' '-c' `
    'tests/linux_vmalloc_ko_fixture.c' '-o' $module
if ($LASTEXITCODE) { throw 'vmalloc test module compilation failed.' }
[IO.File]::WriteAllLines(
    (Join-Path $root "$directory/allowlist.txt"),
    [string[]]@('module_layout', 'vmalloc', 'vzalloc', 'vfree'),
    [Text.UTF8Encoding]::new($false))
$runArgs = @{
    FixtureDirectory = $directory
    KoFile = 'vmalloc-test.ko'
    AllowlistFile = 'allowlist.txt'
    ModuleName = 'linux-ko-vmalloc-test'
    DriverId = 65005
    RunnerFile = 'vmalloc-test-runner.elf'
    KernelImage = $KernelImage
    Accel = $Accel
    WaitSeconds = $WaitSeconds
}
& 'scripts/run-linux-ko-qemu.ps1' @runArgs
if ($LASTEXITCODE) { throw 'vmalloc test QEMU validation failed.' }
