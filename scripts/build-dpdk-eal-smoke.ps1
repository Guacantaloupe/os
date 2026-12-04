param(
    [string]$DpdkBuildDirectory = 'build/dpdk-os-meson-x86_64',
    [string]$Output = 'build/dpdk-eal-smoke.elf',
    [switch]$Static
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$clang = if ($env:LLVM) { Join-Path $env:LLVM 'clang.exe' } `
         else { 'C:\Program Files\LLVM\bin\clang.exe' }
$compilerHeaders = Join-Path ((& $clang '-print-resource-dir').Trim()) 'include'
$dpdkBuild = [IO.Path]::GetFullPath($DpdkBuildDirectory)
$mlibcBuild = [IO.Path]::GetFullPath('build/mlibc-x86_64-shared')
$mlibcInclude = [IO.Path]::GetFullPath('build/mlibc-x86_64-shared-stage/include')
$dpdkSource = 'third_party/spdk/dpdk'
$sysdeps = Join-Path $mlibcBuild 'sysdeps/linux'
$outputPath = [IO.Path]::GetFullPath($Output)
$object = [IO.Path]::ChangeExtension($outputPath, '.o')

foreach ($required in @(
    $clang,
    (Join-Path $dpdkBuild 'lib/librte_eal.a'),
    (Join-Path $dpdkBuild 'drivers/librte_bus_pci.a'),
    (Join-Path $sysdeps 'crt1.o'),
    (Join-Path $mlibcBuild 'libc.so'),
    (Join-Path $mlibcInclude 'stdio.h')
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required DPDK EAL smoke input is missing: $required"
    }
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputPath) |
    Out-Null
$targetFlags = @(
    '--target=x86_64-unknown-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fPIE', '-fno-stack-protector', '-nostdinc',
    '-D_GNU_SOURCE', '-march=x86-64', '-mssse3', '-mno-sse4.1',
    '-mno-sse4.2',
    '-isystem', $compilerHeaders, '-isystem', $mlibcInclude, '-isystem', $dpdkBuild,
    '-isystem', (Join-Path $dpdkBuild 'config'),
    '-include', 'rte_config.h', '-I', (Join-Path $dpdkBuild 'config'),
    '-I', "$dpdkSource/config", '-I', "$dpdkSource/lib/eal/include",
    '-I', "$dpdkSource/lib/eal/os/include",
    '-I', "$dpdkSource/lib/eal/x86/include",
    '-I', "$dpdkSource/lib/eal/common",
    '-I', "$dpdkSource/drivers/net/ring",
    '-I', "$dpdkSource/kernel/include", '-I', 'kernel/include',
    '-I', 'kernel/user'
)
foreach ($library in Get-ChildItem "$dpdkSource/lib" -Directory) {
    $targetFlags += "-I$($library.FullName)"
}
& $clang @targetFlags '-c' 'kernel/user/dpdk_eal_smoke.c' '-o' $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$libraries = @(
    Get-ChildItem (Join-Path $dpdkBuild 'lib') -Filter '*.a' |
        ForEach-Object FullName
)
$drivers = @(
    'drivers/librte_bus_pci.a',
    'drivers/librte_bus_vdev.a',
    'drivers/librte_mempool_ring.a',
    'drivers/librte_net_ring.a'
) | ForEach-Object { Join-Path $dpdkBuild $_ }

$startup = if ($Static) { 'crt1.o' } else { 'Scrt1.o' }
$linkArgs = @('--target=x86_64-unknown-linux-gnu', '-fuse-ld=lld', '-nostdlib')
if ($Static) {
    $linkArgs += @('-static', '-no-pie', '-Wl,-e,_start',
        '-Wl,--export-dynamic')
} else {
    $linkArgs += @('-pie', '-Wl,-e,_start',
        '-Wl,--dynamic-linker,/lib/ld.so', '-Wl,-z,now',
        '-Wl,-rpath,/lib', '-Wl,--export-dynamic')
}
$linkArgs += @((Join-Path $sysdeps $startup),
    (Join-Path $sysdeps 'crti.o'), $object, '-Wl,--start-group')
foreach ($driver in $drivers) {
    $linkArgs += @('-Wl,--whole-archive', $driver, '-Wl,--no-whole-archive')
}
$linkArgs += $libraries
$linkArgs += @('-Wl,--end-group', '-L', $mlibcBuild, '-lc')
if ($Static) {
    $linkArgs += @('-lgcc')
} else {
    $linkArgs += @('-lpthread', '-lm', '-ldl')
}
$linkArgs += @((Join-Path $sysdeps 'crtn.o'), '-o', $outputPath)
& $clang @linkArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built DPDK EAL runtime smoke: $outputPath"

