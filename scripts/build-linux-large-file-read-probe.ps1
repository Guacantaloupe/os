param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

# Build the deterministic Linux large regular-file read/pread probe. The same
# static ELF can be run on a Linux host (with a writable directory argument or
# /tmp) and as the OS linux:smoke module. It is independent of the Windows/W3
# shared launch files.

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

$sysroot = Join-Path $root 'build/glibc-probe-cache/sysroot'
$required = @(
    'usr/include/stdio.h',
    'usr/include/fcntl.h',
    'usr/include/x86_64-linux-gnu/sys/mman.h',
    'usr/include/x86_64-linux-gnu/sys/stat.h',
    'usr/include/unistd.h',
    'usr/lib/x86_64-linux-gnu/libc.a',
    'usr/lib/x86_64-linux-gnu/crt1.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/crtbeginT.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/libgcc.a'
)
foreach ($relative in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $sysroot $relative) -PathType Leaf)) {
        throw "The pinned glibc 2.39 sysroot is incomplete: missing $relative"
    }
}

$source = Join-Path $root 'tests/linux_large_file_read_probe.c'
$image = Join-Path $output 'large-file-read-probe.elf'
$log = Join-Path $output 'large-file-read-probe-build.log'
$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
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
    throw 'The large-file-read probe compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the large-file-read probe.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The large-file-read probe is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'Deterministic Linux regular-file large read/pread probe',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    "Probe SHA-256: $hash",
    'Boot module: linux:smoke',
    'Paths: uses argv[1] as a writable base directory, or /tmp',
    'Checks: 64KiB+1/1MiB read, 1MiB pread, EOF short/zero, invalid-buffer EFAULT, wrapped pointer',
    'No /data or Wine files are created or modified'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'large-file-read-probe.manifest.txt') -Encoding ascii
Write-Output "Built large file read probe: $image"
Write-Output "Probe SHA-256: $hash"
