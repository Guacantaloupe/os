param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$WineDebug,
    [switch]$WineLoaderDebug,
    [string]$WineDebugChannels,
    [switch]$StateDiagnostic
)

# Build the static glibc x86-64 Linux launcher used as the OS boot module
# linux:smoke for the W3 Wine console proof. The launcher itself only uses
# Linux fork/exec/wait/mkdir; Wine and the PE probe are the compatibility
# target.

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

$source = Join-Path $root 'tests/linux_wine_console_launcher.c'
$image = Join-Path $output 'wine-console-launcher.elf'
$log = Join-Path $output 'wine-console-launcher-build.log'
$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
    '-static', '-fno-pie', '-fno-stack-protector', '-O2'
)
if ($WineDebug) { $compileArguments += '-DW3_WINE_DEBUG_LEVEL=1' }
if ($WineLoaderDebug) { $compileArguments += '-DW3_WINE_LOADER_DEBUG=1' }
if ($WineDebugChannels) {
    $compileArguments += ('-DW3_WINE_DEBUG_CHANNELS=' + $WineDebugChannels)
}
if ($StateDiagnostic) { $compileArguments += '-DW3_STATE_DIAGNOSTIC=1' }
$compileArguments += @('-o', $image, $source, '-fuse-ld=lld')
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $log
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 30
    throw 'The W3 Wine console launcher compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the W3 Wine console launcher.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The W3 Wine console launcher is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'W3 x86-64 Linux Wine console launcher',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    "Launcher SHA-256: $hash",
    'Boot module: linux:smoke',
    'Wine root: /data/system/wine/11.0 (relocatable via argv0/WINEDLLPATH)',
    'Prefix: /data/users/w3/wineprefixes/w3 (WINEARCH=wow64)',
    'Probe: /data/tests/wine-console-x86_64.exe'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'wine-console-launcher.manifest.txt') -Encoding ascii
Write-Output "Built W3 Wine console launcher: $image"
Write-Output "Launcher SHA-256: $hash"
