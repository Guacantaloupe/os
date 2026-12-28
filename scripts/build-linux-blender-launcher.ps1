param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$ForceGl43,
    [switch]$WaylandGui,
    [switch]$WaylandDebug
)

# Build the static glibc x86-64 Linux launcher used as the OS boot module
# linux:smoke for the B3 Blender headless GPU proof. The launcher itself uses
# only Linux fork/exec/wait/mkdir/chdir/stat; Blender and its DSO closure are
# the compatibility target. It does not patch or unpack the official archive.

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
    throw 'llvm-readobj was not found.'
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

$source = Join-Path $root 'tests/linux_blender_launcher.c'
$image = Join-Path $output 'blender-launcher.elf'
$log = Join-Path $output 'blender-launcher-build.log'
$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
    '-static', '-fno-pie', '-fno-stack-protector', '-O2'
)
if ($ForceGl43) { $compileArguments += '-DBLENDER_FORCE_GL43=1' }
if ($WaylandGui) { $compileArguments += '-DBLENDER_WAYLAND_GUI=1' }
if ($WaylandDebug) { $compileArguments += '-DBLENDER_WAYLAND_DEBUG=1' }
$compileArguments += @('-o', $image, $source, '-fuse-ld=lld')
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $log
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 30
    throw 'The B3 Blender launcher compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the B3 Blender launcher.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The B3 Blender launcher is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$probePath = if ($WaylandGui) {
    '/data/tests/blender_gui_probe.py'
} else {
    '/data/tests/blender_gpu_probe.py'
}
$modeLine = if ($WaylandGui) {
    'Mode: Wayland GUI (WAYLAND_DISPLAY=/os-wayland-0, EGL_PLATFORM=wayland)'
} else {
    'Mode: --background --factory-startup --gpu-backend opengl'
}
$modeLabel = if ($WaylandGui) { 'Wayland GUI' } else { 'headless' }
$manifest = @(
    "B3 x86-64 Linux Blender $modeLabel launcher",
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    "Launcher SHA-256: $hash",
    'Boot module: linux:smoke',
    'Blender root: /data/blender (official 5.2.6 archive)',
    "Probe: $probePath",
    $modeLine,
    "GL43 diagnostic override: $([bool]$ForceGl43)",
    'Expected launcher marker: linux-blender: Blender exit status 0'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'blender-launcher.manifest.txt') -Encoding ascii
Write-Output "Built B3 Blender launcher: $image"
Write-Output "Launcher SHA-256: $hash"
