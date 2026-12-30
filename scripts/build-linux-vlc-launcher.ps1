param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$VersionOnly,
    [switch]$Modules,
    [switch]$NoAudio,
    [switch]$Gui,
    [ValidateSet('avcodec', 'no-stretch', 'aout-file', 'resampler-ugly', 'clock-sync0')]
    [string]$AudioDiag
)

# Build the static glibc x86-64 Linux launcher used as the OS boot module
# linux:smoke for the VLC on Wayland/virtio-gpu compatibility gate, plus the
# uid shim that VLC needs while the OS has no user-identity model.  It does
# not modify the official VLC package tree; the launcher runs the unmodified
# Ubuntu 24.04 vlc 3.0.20 binaries from /data/vlc.

if (($VersionOnly -and $Modules) -or ($VersionOnly -and $NoAudio) -or
    ($Modules -and $NoAudio) -or ($Gui -and ($VersionOnly -or $Modules -or $NoAudio)) -or
    ($AudioDiag -and ($VersionOnly -or $Modules -or $NoAudio -or $Gui))) {
    throw 'Choose only one of -VersionOnly, -Modules, -NoAudio, -AudioDiag, or -Gui.'
}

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

$source = Join-Path $root 'tests/linux_vlc_launcher.c'
$stem = if ($VersionOnly) { 'vlc-version' } elseif ($Modules) { 'vlc-modules' } elseif ($NoAudio) { 'vlc-noaudio' } elseif ($AudioDiag) { "vlc-audiodiag-$AudioDiag" } elseif ($Gui) { 'vlc-gui' } else { 'vlc' }
$image = Join-Path $output "$stem-launcher.elf"
$log = Join-Path $output "$stem-launcher-build.log"
$compileArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
    '-static', '-fno-pie', '-fno-stack-protector', '-O2'
)
if ($VersionOnly) { $compileArguments += '-DVLC_VERSION_ONLY=1' }
if ($Gui) { $compileArguments += '-DVLC_WAYLAND_GUI=1' }
if ($Modules) { $compileArguments += '-DVLC_MODULE_PROBE=1' }
if ($NoAudio) { $compileArguments += '-DVLC_NO_AUDIO_DIAG=1' }
if ($AudioDiag) {
    $compileArguments += '-DVLC_AUDIO_DIAG=1'
    switch ($AudioDiag) {
        'avcodec' { $compileArguments += '-DVLC_AUDIO_DIAG_AVCODEC=1' }
        'no-stretch' { $compileArguments += '-DVLC_AUDIO_DIAG_NO_STRETCH=1' }
        'aout-file' { $compileArguments += '-DVLC_AUDIO_DIAG_AOUT_FILE=1' }
        'resampler-ugly' { $compileArguments += '-DVLC_AUDIO_DIAG_RESAMPLER_UGLY=1' }
        'clock-sync0' { $compileArguments += '-DVLC_AUDIO_DIAG_CLOCK_SYNC0=1' }
    }
}
$compileArguments += @('-o', $image, $source, '-fuse-ld=lld')
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $log
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $log -Tail 30
    throw 'The VLC launcher compile failed.'
}

$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$inspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($inspectResult) { throw 'Could not inspect the VLC launcher.' }
if ($fileHeaders -notmatch 'Type: Executable' -or
    $programHeaders -match 'PT_INTERP' -or
    $fileHeaders -notmatch 'Machine: EM_X86_64') {
    throw 'The VLC launcher is not a static x86-64 ET_EXEC.'
}

# The shim is a freestanding x86-64 shared object: it overrides getuid(),
# geteuid(), getgid() and getegid() and must not pull in any DSO.
$shimSource = Join-Path $root 'tests/linux_vlc_nonroot_shim.c'
$shimImage = Join-Path $output 'libvlc-nonroot.so'
$shimLog = Join-Path $output 'vlc-nonroot-shim-build.log'
$shimArguments = @(
    '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
    '-shared', '-fPIC', '-fno-stack-protector', '-O2', '-nostdlib'
)
$shimArguments += @('-o', $shimImage, $shimSource, '-fuse-ld=lld')
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @shimArguments *> $shimLog
$shimResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($shimResult -or -not (Test-Path -LiteralPath $shimImage -PathType Leaf)) {
    Get-Content -LiteralPath $shimLog -Tail 30
    throw 'The VLC non-root shim compile failed.'
}
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$shimHeaders = & $readobj --file-headers $shimImage 2>&1 | Out-String
$shimProgramHeaders = & $readobj --program-headers $shimImage 2>&1 | Out-String
$shimDynamic = & $readobj --dynamic-table $shimImage 2>&1 | Out-String
$shimSymbols = & $readobj --dyn-symbols $shimImage 2>&1 | Out-String
$shimInspectResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($shimInspectResult) { throw 'Could not inspect the VLC non-root shim.' }
if ($shimHeaders -notmatch 'Type: (DYN|SharedObject)' -or
    $shimProgramHeaders -match 'PT_INTERP' -or
    $shimHeaders -notmatch 'Machine: EM_X86_64' -or
    $shimDynamic -match 'NEEDED' -or
    $shimSymbols -notmatch 'getuid' -or
    $shimSymbols -notmatch 'geteuid') {
    throw 'The VLC non-root shim is not a freestanding x86-64 ET_DYN overriding getuid().'
}

$hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$shimHash = (Get-FileHash -LiteralPath $shimImage -Algorithm SHA256).Hash
$mode = if ($VersionOnly) {
    'vlc --version preflight'
} elseif ($Modules) {
    'vlc --list module probe (gl, egl_wl, wl_shm, pulse, alsa, avcodec, wav, dummy)'
} elseif ($Gui) {
    'Wayland Qt GUI vlc --intf qt with WAV playback and window'
} elseif ($NoAudio) {
    'headless vlc --no-audio diagnostic (audio decoder/ES bypassed; input/exit path)'
} elseif ($AudioDiag) {
    "headless vlc audio-path diagnostic: $AudioDiag"
} else {
    'headless vlc --version and dummy-WAV playback with /data probe log'
}
$expected = if ($VersionOnly) {
    'Expected markers: VLC version 3.0.20 Vetinari, linux-vlc: vlc-version PASS'
} elseif ($Modules) {
    'Expected markers: module gl/egl_wl/wl_shm/pulse/alsa/avcodec/wav/dummy PASS, linux-vlc: vlc-modules PASS'
} elseif ($Gui) {
    'Expected markers: VLC version 3.0.20 Vetinari, preflight PASS, GUI waiting/wayland socket ready, GUI window ready, GUI interface-qt/opened/demux/decoder/audio-out-dummy PASS, linux-vlc: vlc-gui PASS after QMP window close'
} elseif ($NoAudio) {
    'Expected diagnostic markers: VLC version 3.0.20 Vetinari, sigtimedwait PASS, probe-wav PASS, probe-wav-child PASS, playback opened/demux/eof/playlist-end PASS, linux-vlc: vlc-noaudio PASS (diagnostic only, not acceptance)'
} elseif ($AudioDiag) {
    "Expected diagnostic markers: VLC version 3.0.20 Vetinari, sigtimedwait PASS, probe-wav PASS, probe-wav-child PASS, playback opened/demux/eof/playlist-end PASS, selected decoder/audio-output/resampler markers, linux-vlc: vlc-audiodiag PASS (diagnostic only, not acceptance); variant $AudioDiag"
} else {
    'Expected markers: VLC version 3.0.20 Vetinari, sigtimedwait PASS, probe-wav PASS, probe-wav-child PASS, playback opened/demux/decoder/audio-out-dummy PASS, linux-vlc: vlc-probe PASS'
}
$headlessOutputs = if ($Gui) {
    '--intf qt --aout dummy --no-dbus --loop; QT_QPA_PLATFORM=wayland; QT_PLUGIN_PATH=/data/vlc/usr/lib/x86_64-linux-gnu/qt5/plugins; WAYLAND_DISPLAY=/os-wayland-0'
} elseif ($NoAudio) {
    '--intf dummy --aout dummy --vout dummy --no-dbus --no-audio'
} elseif ($AudioDiag -eq 'aout-file') {
    '--intf dummy --aout file --vout dummy --no-dbus'
} elseif ($AudioDiag) {
    '--intf dummy --aout dummy --vout dummy --no-dbus'
} else {
    '--intf dummy --aout dummy --vout dummy --no-dbus'
}
$manifest = @(
    'x86-64 Linux VLC 3.0.20 launcher',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    "Launcher SHA-256: $hash",
    "Non-root shim SHA-256: $shimHash",
    'Boot module: linux:smoke',
    'VLC root: /data/vlc (official Ubuntu 24.04 vlc 3.0.20-3build6 packages)',
    "Probe: $mode",
    "$(if ($Gui) { 'GUI outputs' } else { 'Headless outputs' }): $headlessOutputs",
    'Temporary uid workaround: LD_PRELOAD=/data/vlc/libvlc-nonroot.so',
    $(if ($Gui) { 'GPU context: not asserted (audio-only Wayland GUI startup)' } else { 'GPU context created: false (headless probe only)' }),
    $expected
)
$manifest | Set-Content -LiteralPath (Join-Path $output "$stem-launcher.manifest.txt") -Encoding ascii
Write-Output "Built VLC launcher: $image"
Write-Output "Launcher SHA-256: $hash"
Write-Output "Built VLC non-root shim: $shimImage"
Write-Output "Shim SHA-256: $shimHash"
