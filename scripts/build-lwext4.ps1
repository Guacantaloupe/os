param(
    [Parameter(Mandatory = $true)][ValidateSet('x86_64', 'aarch64')][string]$Arch
)
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$target = if ($Arch -eq 'x86_64') { 'x86_64-unknown-none' } else { 'aarch64-unknown-none' }
$out = "build/$Arch/lwext4"
New-Item -ItemType Directory -Force -Path $out | Out-Null
# The default 8-block bcache cannot retain the Wine directory working set;
# 128 blocks cap at ~530 KiB with lwext4's per-block metadata.
$bcacheBlocks = 128
if ($env:LWEXT4_BCACHE_BLOCKS) {
    $bcacheBlocks = [uint32]$env:LWEXT4_BCACHE_BLOCKS
    if ($bcacheBlocks -lt 4 -or $bcacheBlocks -gt 4096) {
        throw 'LWEXT4_BCACHE_BLOCKS must be between 4 and 4096.'
    }
}
$flags = @("--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-Wno-unused-parameter', '-Wno-unused-function', '-ffreestanding', '-fno-stack-protector',
    '-fno-pic', '-nostdlib', '-Ikernel/include', '-Ikernel/src', '-Ikernel/src/net/lwip/compat',
    '-Ithird_party/lwext4/include', '-Ithird_party/lwext4/src',
    '-include', 'kernel/src/storage/lwext4_port.h',
    '-DCONFIG_USE_DEFAULT_CFG=1', '-DCONFIG_USE_USER_MALLOC=1',
    '-DCONFIG_DEBUG_PRINTF=0', '-DCONFIG_DEBUG_ASSERT=0',
    '-DCONFIG_HAVE_OWN_OFLAGS=1', '-DCONFIG_HAVE_OWN_ERRNO=1',
    '-DCONFIG_HAVE_OWN_ASSERT=1', "-DCONFIG_BLOCK_DEV_CACHE_SIZE=$bcacheBlocks",
    '-c')
if ($env:OS_IO_DIAG -eq '1') { $flags += '-DBLOCK_IO_DIAG=1' }
if ($Arch -eq 'x86_64') {
    $flags += @('-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
        '-mno-sse2', '-mno-avx', '-msoft-float', '-mgeneral-regs-only')
} else {
    $flags += @('-mcmodel=large', '-mgeneral-regs-only')
}
$objects = @()
foreach ($source in Get-ChildItem 'third_party/lwext4/src' -Filter '*.c' -File) {
    $object = Join-Path $out ($source.BaseName + '.o')
    & $clang @flags '-o' $object $source.FullName
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}
$portObject = Join-Path $out 'lwext4_port.o'
$portFlags = @("--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-nostdlib', '-Ikernel/include', '-c')
if ($Arch -eq 'x86_64') {
    $portFlags += @('-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
        '-mno-sse2', '-mno-avx', '-msoft-float', '-mgeneral-regs-only')
} else {
    $portFlags += @('-mcmodel=large', '-mgeneral-regs-only')
}
& $clang @portFlags '-o' $portObject 'kernel/src/storage/lwext4_port.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objects += $portObject
$blockdevObject = Join-Path $out 'lwext4_blockdev.o'
& $clang @flags '-o' $blockdevObject 'kernel/src/storage/lwext4_blockdev.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objects += $blockdevObject
$vfsObject = Join-Path $out 'lwext4_vfs.o'
& $clang @flags '-o' $vfsObject 'kernel/src/storage/lwext4_vfs.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objects += $vfsObject
$archive = "build/$Arch/lwext4.a"
if (Test-Path $archive) { Remove-Item -LiteralPath $archive }
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output $archive
