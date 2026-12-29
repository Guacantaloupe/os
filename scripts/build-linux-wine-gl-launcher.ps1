param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

# Build the static glibc x86-64 Linux launchers for the Windows Blender / Wine
# OpenGL data volume:
#   wine-gl-launcher.elf       - wineboot (if needed) + WGL/OpenGL PE probe
#   wine-blender-launcher.elf  - Wine + official blender.exe --version minimum
# Both are booted as the OS linux:smoke module. The launchers themselves only
# use Linux fork/exec/wait/mkdir/chdir/stat/open/read/unlink, so they do not
# need the OS Linux ABI beyond the already verified glibc baseline.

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

$launchers = @(
    @{ Name = 'wine-gl-launcher.elf'; Source = 'tests/linux_wine_gl_launcher.c'; What = 'Wine GL' },
    @{ Name = 'wine-blender-launcher.elf'; Source = 'tests/linux_wine_blender_launcher.c'; What = 'Wine Blender' }
)
$manifest = @(
    'Windows Blender / Wine x86-64 Linux static launchers',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    'Boot module: linux:smoke',
    'Wine root: /data/system/wine/11.0 (wayland-gui + GL overlay)',
    'GL runtime: /data/wine-runtime/gl (glibc Mesa, virgl)',
    'Wine runtime: /data/wine-runtime/lib (Wayland/font closure)',
    'Prefix: /data/users/w3/wineprefixes/wblender (WINEARCH=wow64)',
    'Probe: /data/tests/wine-gl-x86_64.exe',
    'Blender: /data/blender-win/blender.exe',
    'Display: WAYLAND_DISPLAY=/os-wayland-0, DISPLAY unset',
    'Expected GL launcher marker: linux-wine-gl: WINE_GL_PROBE PASS',
    'Expected Blender launcher marker: linux-wine-blender: WINE_BLENDER_MIN PASS'
)

foreach ($launcher in $launchers) {
    $source = Join-Path $root $launcher.Source
    $image = Join-Path $output $launcher.Name
    $log = Join-Path $output "$($launcher.Name).build.log"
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
        throw "$($launcher.What) launcher compile failed."
    }

    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
    $programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
    $inspectResult = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($inspectResult) { throw "Could not inspect $($launcher.What) launcher." }
    if ($fileHeaders -notmatch 'Type: Executable' -or
        $programHeaders -match 'PT_INTERP' -or
        $fileHeaders -notmatch 'Machine: EM_X86_64') {
        throw "$($launcher.What) launcher is not a static x86-64 ET_EXEC."
    }

    $hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
    $manifest += "$($launcher.Name) SHA-256: $hash"
    Write-Output "Built $($launcher.Name): $hash"
}

$manifest | Set-Content -LiteralPath (Join-Path $output 'wine-gl-launcher.manifest.txt') -Encoding ascii
Write-Output "Wrote $output/wine-gl-launcher.manifest.txt"
