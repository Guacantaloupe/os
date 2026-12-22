param(
    [string]$KernelImage = 'esp/kernel.elf',
    [string]$KernelBtf = 'build/linux-btf-cache/vmlinux-6.8.0-31-generic',
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$directory = 'build/linux-ko-textsearch-lifecycle-test'
New-Item -ItemType Directory -Force -Path $directory | Out-Null
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$module = Join-Path $directory 'textsearch-lifecycle.ko'
$flags = @('--target=x86_64-unknown-linux-gnu', '-O2', '-ffreestanding',
    '-fno-stack-protector', '-fno-pic', '-fno-pie', '-mno-red-zone',
    '-mgeneral-regs-only', '-fno-asynchronous-unwind-tables', '-fno-unwind-tables',
    '-c', 'tests/linux_textsearch_ko_fixture.c', '-o', $module)
& $clang @flags
if ($LASTEXITCODE) { throw 'Textsearch fixture compilation failed.' }
[IO.File]::WriteAllLines(
    (Join-Path $root "$directory/allowlist.txt"),
    [string[]]@('module_layout', '__kmalloc', 'textsearch_register',
        'textsearch_unregister', 'textsearch_prepare', 'textsearch_destroy',
        'textsearch_find_continuous'),
    [Text.UTF8Encoding]::new($false))
$runArgs = @{
    FixtureDirectory = $directory
    KoFile = 'textsearch-lifecycle.ko'
    AllowlistFile = 'allowlist.txt'
    ModuleName = 'linux-ko-textsearch-lifecycle'
    DriverId = 65006
    RunnerFile = 'textsearch-lifecycle-runner.elf'
    KernelImage = $KernelImage
    KernelBtf = $KernelBtf
    Accel = $Accel
    WaitSeconds = $WaitSeconds
    TestAutoStopTicks = 300
}
& 'scripts/run-linux-ko-qemu.ps1' @runArgs
if ($LASTEXITCODE) { throw 'Textsearch lifecycle QEMU validation failed.' }
