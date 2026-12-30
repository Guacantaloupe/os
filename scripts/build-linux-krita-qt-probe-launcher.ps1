param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

# Build the static glibc linux:smoke launcher for the minimal Qt surface probe.
# The launcher embeds tests/krita_qt_surface_probe.py, writes it to
# /tmp/krita_qt_probe at boot, and runs it through the staged Krita runtime's
# kritarunner.  It sets QSG_RHI_BACKEND=opengl (hardware Qt Quick/QRhi) and
# never changes Krita's renderer config or the A2 default launcher.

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

$source = Join-Path $root 'tests/linux_krita_qt_probe_launcher.c'
$scriptSource = Join-Path $root 'tests/krita_qt_surface_probe.py'
if (-not (Test-Path -LiteralPath $scriptSource -PathType Leaf)) {
    throw "Missing probe script: $scriptSource"
}
$image = Join-Path $output 'krita-qt-probe-launcher.elf'
$log = Join-Path $output 'krita-qt-probe-launcher-build.log'
$header = Join-Path $output 'krita_qt_surface_probe_py.h'

$bytes = [IO.File]::ReadAllBytes($scriptSource)
$builder = [Text.StringBuilder]::new()
[void]$builder.AppendLine('static const unsigned char krita_qt_surface_probe_py[] = {')
for ($i = 0; $i -lt $bytes.Length; $i++) {
    if ($i % 16 -eq 0) { [void]$builder.Append('  ') }
    [void]$builder.Append(('0x{0:X2}, ' -f $bytes[$i]))
    if ($i % 16 -eq 15) { [void]$builder.AppendLine() }
}
if ($bytes.Length % 16 -ne 0) { [void]$builder.AppendLine() }
[void]$builder.AppendLine('};')
[void]$builder.AppendLine("static const unsigned int krita_qt_surface_probe_py_len = $($bytes.Length);")
Set-Content -LiteralPath $header -Value $builder.ToString() -Encoding ascii

$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
    '-static', '-fno-pie', '-fno-stack-protector', '-O2',
    "-I$output", '-o', $image, $source, '-fuse-ld=lld'
)
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $log
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 30
    throw 'The Qt-probe launcher compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the Qt-probe launcher.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The Qt-probe launcher is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$scriptHash = (Get-FileHash -LiteralPath $scriptSource -Algorithm SHA256).Hash
$manifest = @(
    'x86-64 Linux minimal Qt surface probe launcher (Krita runtime)',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    "Launcher SHA-256: $hash",
    "Embedded Python probe: tests/krita_qt_surface_probe.py SHA-256 $scriptHash",
    "Embedded bytes: $($bytes.Length)",
    'Boot module: linux:smoke',
    'Runtime host: /data/krita/usr/bin/kritarunner (PyQt6 from staged Krita 6.0.5)',
    'Hardware Qt opt-in: QSG_RHI_BACKEND=opengl; QT_QUICK_BACKEND unset',
    'Krita renderer config: not modified; A2 default launcher untouched',
    'Modes (sequential): plain QWidget, QQuickView, QOpenGLWidget',
    'Embedded probe hold: 60000 ms per mode',
    'Markers: KRITA_QT_PROBE_*; Wayland diag commits from enhanced compositor',
    'No QEMU run in this build.'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'krita-qt-probe-launcher.manifest.txt') -Encoding ascii
Write-Output "Built Qt-probe launcher: $image"
Write-Output "Launcher SHA-256: $hash"
Write-Output "Probe script SHA-256: $scriptHash"
