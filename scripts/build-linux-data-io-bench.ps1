param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [string]$Sysroot = 'build/glibc-probe-cache/sysroot'
)

# Build the data-disk write benchmark used to validate removal of the lwext4
# per-bwrite block_device_flush. It requires a data disk mounted at /data.

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $output | Out-Null

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$readobj = Join-Path $llvm 'llvm-readobj.exe'
if (-not (Test-Path -LiteralPath $clang -PathType Leaf)) {
    throw 'LLVM clang was not found; set LLVM to the LLVM bin directory.'
}
if (-not (Test-Path -LiteralPath $readobj -PathType Leaf)) {
    throw 'llvm-readobj was not found; set LLVM to the LLVM bin directory.'
}
$sysrootPath = [IO.Path]::GetFullPath($Sysroot)
if (-not (Test-Path -LiteralPath $sysrootPath -PathType Container)) {
    throw "The pinned glibc 2.39 sysroot was not found: $sysrootPath"
}
$required = @(
    'usr/include/errno.h',
    'usr/include/fcntl.h',
    'usr/include/stdio.h',
    'usr/include/stdlib.h',
    'usr/include/string.h',
    'usr/include/time.h',
    'usr/include/unistd.h',
    'usr/lib/x86_64-linux-gnu/libc.a',
    'usr/lib/x86_64-linux-gnu/crt1.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/crtbeginT.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/libgcc.a'
)
foreach ($relative in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $sysrootPath $relative) -PathType Leaf)) {
        throw "The pinned glibc 2.39 sysroot is incomplete: missing $relative"
    }
}

$source = Join-Path $root 'tests/linux_data_io_bench.c'
$image = Join-Path $output 'linux-data-io-bench.elf'
$log = Join-Path $output 'linux-data-io-bench-build.log'
& $clang '--target=x86_64-unknown-linux-gnu' "--sysroot=$sysrootPath" `
    '-static' '-fno-pie' '-fno-stack-protector' '-O2' `
    '-o' $image $source '-fuse-ld=lld' *> $log
if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 40
    throw 'The data I/O benchmark compile failed.'
}

$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
if ($LASTEXITCODE -or $fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The data I/O benchmark is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'Data-disk lwext4 per-bwrite flush benchmark',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'Boot module: linux:smoke',
    'Requires a data disk mounted at /data and the base /ext volume',
    "Probe SHA-256: $hash",
    'Labels: ext-large, data-large, data-files x10, ext-files; /data/io-bench.tmp and /data/io-bench-<n>.tmp are removed after readback',
    'No Windows/W3 files are created or modified'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'linux-data-io-bench.manifest.txt') -Encoding ascii
Write-Output "Built data I/O benchmark: $image"
Write-Output "Benchmark SHA-256: $hash"
