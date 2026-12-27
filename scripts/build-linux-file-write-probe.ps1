param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [string]$Sysroot = 'build/glibc-probe-cache/sysroot'
)

# Build the deterministic Linux write/pwrite64 semantics and 560 KiB benchmark
# probe. It uses the ext4 /ext volume and does not touch Windows/W3 files.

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
    'usr/include/stdio.h',
    'usr/include/fcntl.h',
    'usr/include/time.h',
    'usr/include/unistd.h',
    'usr/include/x86_64-linux-gnu/sys/socket.h',
    'usr/include/x86_64-linux-gnu/sys/stat.h',
    'usr/include/x86_64-linux-gnu/sys/types.h',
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

$source = Join-Path $root 'tests/linux_file_write_probe.c'
$image = Join-Path $output 'file-write-probe.elf'
$log = Join-Path $output 'file-write-probe-build.log'
$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysrootPath",
    '-static', '-fno-pie', '-fno-stack-protector', '-O2',
    '-o', $image, $source, '-fuse-ld=lld'
)
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $log
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 40
    throw 'The file write probe compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the file write probe.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The file write probe is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'Deterministic Linux write/pwrite64 semantics and 560 KiB benchmark probe',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    "Probe SHA-256: $hash",
    'Boot module: linux:smoke',
    'Path: temporary files under /ext (lwext4 ext volume)',
    'Checks: 560 KiB write in 64 KiB calls, 560 KiB pwrite in 64 KiB calls, pwrite position restore, O_APPEND, 64 KiB cap EINVAL, bad-buffer EFAULT, readback verification',
    'No Windows/W3 files are created or modified'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'file-write-probe.manifest.txt') -Encoding ascii
Write-Output "Built file write probe: $image"
Write-Output "Probe SHA-256: $hash"
