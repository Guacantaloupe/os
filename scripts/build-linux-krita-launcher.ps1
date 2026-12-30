param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$VersionOnly,
    [switch]$Diagnostics,
    [switch]$SoftwareBackend,
    [switch]$HardwareGl,
    [switch]$GuestLlvmpipe,
    [switch]$Gui,
    [switch]$Trace
)

# Build the static glibc x86-64 Linux launcher used as the OS boot module
# linux:smoke for the Krita on Wayland/virtio-gpu compatibility gate.
#
# GUI default (the accepted A2 workaround):
#   - QSG_RHI_BACKEND=software and QT_QUICK_BACKEND=software;
#   - ensure OpenGLRenderer=none in kritadisplayrc/kritarc with a one-time
#     <file>.os-raster-backup and line-preserving edits.
# Hardware GL is an explicit opt-in: -HardwareGl (compile-time variant) or
# KRITA_HARDWARE_GL=1 in the launcher environment.  The non-GUI headless GPU
# probe stays hardware-GL by default unless -SoftwareBackend is requested.

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
if ($HardwareGl -and $SoftwareBackend) {
    throw '-HardwareGl and -SoftwareBackend are mutually exclusive.'
}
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

$source = Join-Path $root 'tests/linux_krita_launcher.c'
$configSource = Join-Path $root 'tests/linux_krita_raster_config.c'
$stem = if ($Gui) { if ($Trace) { 'krita-gui-trace' } else { 'krita-gui' } } elseif ($VersionOnly) { 'krita-version' } else { 'krita' }
if ($Diagnostics) { $stem += '-diag' }
if ($SoftwareBackend) { $stem += '-software' }
if ($HardwareGl) { $stem += '-hardware' }
if ($GuestLlvmpipe) { $stem += '-llvmpipe' }
$image = Join-Path $output "$stem-launcher.elf"
$log = Join-Path $output "$stem-launcher-build.log"
$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
    '-static', '-fno-pie', '-fno-stack-protector', '-O2'
)
if ($Gui) { $compileArguments += '-DKRITA_GUI=1' }
if ($Trace) { $compileArguments += '-DKRITA_GUI_TRACE=1' }
if ($VersionOnly) { $compileArguments += '-DKRITA_VERSION_ONLY=1' }
if ($Diagnostics) { $compileArguments += '-DKRITA_DIAGNOSTICS=1' }
if ($SoftwareBackend) { $compileArguments += '-DKRITA_SOFTWARE_BACKEND=1' }
if ($HardwareGl) { $compileArguments += '-DKRITA_HARDWARE_GL_DEFAULT=1' }
if ($GuestLlvmpipe) { $compileArguments += '-DKRITA_GUEST_LLVMPIPE=1' }
$compileArguments += @('-o', $image, $source, $configSource, '-fuse-ld=lld')
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $log
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 30
    throw 'The Krita launcher compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the Krita launcher.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The Krita launcher is not a static x86-64 ET_EXEC.'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$mode = if ($Gui -and $Trace) { 'krita GUI with 15s syscall-500 thread/RIP sampling' } elseif ($Gui) { 'krita GUI --nosplash --new-image with sitecustomize probe' } elseif ($VersionOnly) {
    'krita --version preflight'
} else {
    'kritarunner __main__ with --gl --export'
}
if ($SoftwareBackend) {
    $mode += ' (QSG_RHI_BACKEND=software, QT_QUICK_BACKEND=software; explicit)'
} elseif ($Gui -and -not $HardwareGl) {
    $mode += ' (GUI default software Quick; KRITA_HARDWARE_GL=1 opts out)'
}
if ($HardwareGl) {
    $mode += ' (hardware GL opt-in variant)'
}
if ($GuestLlvmpipe) {
    $mode += ' (guest LIBGL_ALWAYS_SOFTWARE=1)'
}
$probe = if ($Gui) { '/data/krita/probes/sitecustomize.py' } elseif ($VersionOnly) {
    '(none)'
} else {
    '/data/krita/probes/krita_probe.py'
}
$expected = if ($Trace) {
    'Expected markers: linux-krita: trace sample, cpuN[cur=... rip=...], KRITA_GUI, krita-gui PASS'
} elseif ($Gui) {
    'Expected markers: KRITA_GUI_MAINWINDOW, KRITA_GUI_ACTIVE True, linux-krita: krita-gui PASS'
} elseif ($VersionOnly) {
    'Expected markers: krita 6.0.5 (git b765073), linux-krita: krita-version PASS'
} else {
    'Expected markers: KRITA_GL_RENDERER, KRITA_EXPORT True, linux-krita: krita-probe PASS'
}
$manifest = @(
    'x86-64 Linux Krita 6.0.5 launcher',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    "Launcher SHA-256: $hash",
    'Boot module: linux:smoke',
    'Krita root: /data/krita (official 6.0.5 AppImage tree)',
    "Probe: $probe",
    "Mode: $mode",
    "Software Quick: default for GUI unless hardware GL opt-in (explicit force: $SoftwareBackend)",
    "Hardware GL variant: $HardwareGl (also KRITA_HARDWARE_GL=1 runtime opt-in)",
    "Launcher raster-config ensure: GUI and not hardware GL opt-in (.os-raster-backup)",
    "Guest llvmpipe: $GuestLlvmpipe",
    "Diagnostics startup Qt logging: $Diagnostics",
    'GL43 diagnostic override: false (Krita uses the host GL 4.2 capset)',
    'UTF-8 locale: C.UTF-8 via /data/locale',
    $expected
)
$manifestName = "$stem-launcher.manifest.txt"
$manifest | Set-Content -LiteralPath (Join-Path $output $manifestName) -Encoding ascii
Write-Output "Built Krita launcher: $image"
Write-Output "Launcher SHA-256: $hash"
