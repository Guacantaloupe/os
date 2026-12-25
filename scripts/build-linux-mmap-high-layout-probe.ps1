param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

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

$source = Join-Path $root 'tests/linux_mmap_high_layout_probe.c'
$image = Join-Path $output 'mmap-high-layout-probe.elf'
$compileLog = Join-Path $output 'mmap-high-layout-probe-build.log'
$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu',
    '-fPIE', '-fno-stack-protector', '-O2',
    '-nostdlib', '-static-pie',
    '-Wl,-e,_start', '-Wl,--no-dynamic-linker',
    '-fuse-ld=lld',
    '-o', $image, $source
)
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $compileLog
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $compileLog -Tail 30
    throw 'The high-address mmap layout probe compile failed.'
}

$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$neededLibraries = & $readobj --needed-libs $image 2>&1 | Out-String
if ($LASTEXITCODE -or
    $fileHeaders -notmatch 'Type: SharedObject' -or
    $programHeaders -match 'PT_INTERP' -or
    $programHeaders -notmatch 'PT_LOAD' -or
    $programHeaders -notmatch 'PT_DYNAMIC' -or
    $neededLibraries -match 'Shared library') {
    throw 'The high-address mmap layout probe is not a freestanding static PIE ELF.'
}

$probeHash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'Target: x86_64 Linux static PIE ELF (no PT_INTERP, no shared libraries)',
    'Probe: Wine high-address mmap layout regression',
    "Probe SHA-256: $probeHash",
    'Interpreter: none (static PIE)'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'mmap-high-layout-probe.manifest.txt') -Encoding ascii
Write-Output "Built high-address mmap layout probe: $image"
Write-Output "Probe SHA-256: $probeHash"

