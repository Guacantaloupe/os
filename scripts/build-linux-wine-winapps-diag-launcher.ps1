param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

# Build the static glibc x86-64 diagnostic Windows Blender launcher with an
# optional prestart (explorer.exe /desktop or wineboot --init) before Blender.
# It reads /data/tests/wine-gl-diag.conf and samples guest per-CPU task state
# via debug syscall 500 while wineboot/probe children run.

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
    'usr/include/x86_64-linux-gnu/sys/wait.h',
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

$source = Join-Path $root 'tests/linux_wine_winapps_diag.c'
$image = Join-Path $output 'wine-winapps-launcher.elf'
$log = Join-Path $output 'wine-winapps-launcher-build.log'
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
    Get-Content -LiteralPath $log -Tail 30
    throw 'diagnostic Windows Blender launcher compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the diagnostic launcher.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The diagnostic launcher is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'Windows Blender / Wine x86-64 Linux static diagnostic launcher',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    'Boot module: linux:smoke',
    "Launcher SHA-256: $hash",
    'Config: /data/tests/wine-gl-diag.conf',
    'Config keys: WINEDEBUG, WINEDLLOVERRIDES, PREFIX, SAMPLE_SECONDS, SAMPLE_WINEBOOT, LABEL, BLENDER_MODE, PRESTART, WINAPP_ACTION, WINAPP_EXE, WINAPP_ARGS, WINAPP_LABEL, XKB_CONFIG_ROOT',
    'PRESTART: none|explorer|wineboot (default none)',
    'WINAPP_ACTION: install|run; WINAPP_EXE is a /data path for install or a Windows path for run',
    'Sampling: debug syscall 500 per-CPU current task state',
    'Expected final markers: WINAPP_INSTALL/RUN PASS / FAILED (or WINE_BLENDER_* for Blender modes)'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'wine-winapps-launcher.manifest.txt') -Encoding ascii
Write-Output "Built diagnostic Windows Blender launcher: $image"
Write-Output "Launcher SHA-256: $hash"

