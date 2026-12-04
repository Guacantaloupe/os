param(
    [string]$Output = 'build/cherryusb-posix-x86_64-smoke.elf'
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$stage = [IO.Path]::GetFullPath('build/mlibc-x86_64-shared-stage/include')
$mlibc = [IO.Path]::GetFullPath('build/mlibc-x86_64-shared')
$archive = [IO.Path]::GetFullPath(
    'build/cherryusb-posix-x86_64/libcherryusb-posix.a')
$object = [IO.Path]::ChangeExtension([IO.Path]::GetFullPath($Output), '.o')
$outputPath = [IO.Path]::GetFullPath($Output)
$compilerHeaders = Join-Path ((& $clang '-print-resource-dir').Trim()) 'include'

foreach ($path in @(
    $clang,
    (Join-Path $compilerHeaders 'stdarg.h'),
    (Join-Path $stage 'pthread.h'),
    (Join-Path $mlibc 'sysdeps/linux/Scrt1.o'),
    (Join-Path $mlibc 'sysdeps/linux/crti.o'),
    (Join-Path $mlibc 'sysdeps/linux/crtn.o'),
    (Join-Path $mlibc 'libc.so'),
    (Join-Path $mlibc 'libpthread.so'),
    $archive
)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required CherryUSB POSIX smoke input is missing: $path"
    }
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputPath) |
    Out-Null
$compileArgs = @(
    '--target=x86_64-unknown-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fPIE', '-fno-stack-protector', '-nostdinc',
    '-isystem', $compilerHeaders, '-isystem', $stage,
    '-Ithird_party/cherryusb/common', '-c',
    'kernel/user/cherryusb_posix_smoke.c', '-o', $object
)
& $clang @compileArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$linkArgs = @(
    '--target=x86_64-unknown-linux-gnu', '-fuse-ld=lld', '-nostdlib', '-pie',
    '-Wl,-e,_start', '-Wl,--dynamic-linker,/lib/ld.so', '-Wl,-z,now',
    '-Wl,-rpath,/lib',
    (Join-Path $mlibc 'sysdeps/linux/Scrt1.o'),
    (Join-Path $mlibc 'sysdeps/linux/crti.o'), $object,
    '-Wl,--start-group', $archive,
    (Join-Path $mlibc 'libc.so'),
    (Join-Path $mlibc 'libpthread.so'),
    (Join-Path $mlibc 'libm.so'), '-Wl,--end-group',
    (Join-Path $mlibc 'sysdeps/linux/crtn.o'), '-o', $outputPath
)
& $clang @linkArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output "Built CherryUSB POSIX OSAL runtime smoke: $outputPath"
