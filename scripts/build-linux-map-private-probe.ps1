param(
    [string]$OutputDirectory = 'build/map-private-probe',
    [string]$Sysroot = 'build/glibc-probe-cache/sysroot'
)

# Build the standalone static x86-64 Linux guest probe used to prove
# file-backed MAP_PRIVATE read-only page-cache coherence.
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$output = [IO.Path]::GetFullPath($OutputDirectory)
if (-not [IO.Path]::IsPathRooted($OutputDirectory)) {
    $output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
}
$sysroot = if ([IO.Path]::IsPathRooted($Sysroot)) {
    [IO.Path]::GetFullPath($Sysroot)
} else {
    [IO.Path]::GetFullPath((Join-Path $root $Sysroot))
}
New-Item -ItemType Directory -Force -Path $output | Out-Null

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$readobj = Join-Path $llvm 'llvm-readobj.exe'
foreach ($tool in @($clang, $readobj)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Required LLVM tool not found: $tool"
    }
}
foreach ($required in @('usr/include/stdio.h',
                        'usr/include/x86_64-linux-gnu/sys/mman.h',
                        'usr/lib/x86_64-linux-gnu/libc.a')) {
    if (-not (Test-Path -LiteralPath (Join-Path $sysroot $required) -PathType Leaf)) {
        throw "The pinned glibc sysroot is incomplete: missing $required"
    }
}

$source = Join-Path $root 'tests/linux_map_private_coherence_probe.c'
$image = Join-Path $output 'map-private-coherence-probe.elf'
$log = Join-Path $output 'map-private-coherence-probe-build.log'
$arguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
    '-static', '-fno-pie', '-fno-stack-protector', '-O2',
    '-o', $image, $source, '-fuse-ld=lld'
)
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @arguments *> $log
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 40
    throw 'The MAP_PRIVATE coherence probe compile failed.'
}

$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
if ($fileHeaders -notmatch 'Type: Executable' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64' -or
    $programHeaders -match 'PT_INTERP') {
    throw 'The MAP_PRIVATE coherence probe is not a static x86-64 ET_EXEC.'
}
$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'Static x86-64 Linux guest probe for file-backed MAP_PRIVATE coherence',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    "Probe SHA-256: $hash",
    'Source: tests/linux_map_private_coherence_probe.c',
    'Tests: read-coherence, wine-mprotect-read, cow-mprotect, mprotect-write-upgrade, kernel-write-cow'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'map-private-coherence-probe.manifest.txt') -Encoding ascii
Write-Output "Built MAP_PRIVATE coherence probe: $image"
Write-Output "Probe SHA-256: $hash"
