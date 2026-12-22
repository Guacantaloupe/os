param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$root = (Resolve-Path '.').Path
$source = Join-Path $root 'third_party/wayland-1.26.0'
$scanner = Join-Path $root 'build/wayland-scanner/src/wayland-scanner.exe'
$ffiStage = Join-Path $root "build/libffi-$Architecture-stage"
$mlibcStage = Join-Path $root "build/mlibc-$Architecture-shared-stage"
$output = Join-Path $root "build/wayland-$Architecture"
$stage = Join-Path $root "build/wayland-$Architecture-stage"
$pkgConfig = 'C:/msys64/mingw64/bin/pkg-config.exe'
$meson = 'C:/msys64/mingw64/bin/meson.exe'
$ninja = 'C:/msys64/mingw64/bin/ninja.exe'
$clang = 'C:/msys64/clang64/bin/clang.exe'
$readobj = 'C:/msys64/clang64/bin/llvm-readobj.exe'
$resourceDir = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$target = if ($Architecture -eq 'aarch64') {
    'aarch64-unknown-linux-gnu'
} else {
    'x86_64-unknown-linux-gnu'
}
$cpuFamily = if ($Architecture -eq 'aarch64') { 'aarch64' } else { 'x86_64' }
$buildDir = Join-Path $root 'build/wayland-native-pkgconfig'
$nativeFile = Join-Path $root 'build/wayland-native.ini'
$crossFile = Join-Path $root "build/wayland-$Architecture-cross.ini"

foreach ($required in @($source, $scanner, $pkgConfig, $meson, $ninja, $readobj,
                        "$ffiStage/usr/lib/libffi.a",
                        "$ffiStage/usr/lib/pkgconfig/libffi.pc",
                        "$mlibcStage/include/stdio.h",
                        "$mlibcStage/lib/libc.so")) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required Wayland build input is missing: $required"
    }
}

New-Item -ItemType Directory -Force -Path $buildDir, $output, $stage | Out-Null
$scannerDirectory = (Split-Path -Parent $scanner).Replace('\', '/')
$scannerPc = @"
prefix=$scannerDirectory
bindir=`${prefix}
wayland_scanner=`${bindir}/wayland-scanner.exe

Name: Wayland Scanner
Description: Host protocol scanner for Wayland 1.26.0
Version: 1.26.0
"@
[IO.File]::WriteAllText((Join-Path $buildDir 'wayland-scanner.pc'),
                        $scannerPc, [Text.UTF8Encoding]::new($false))

$native = @"
[binaries]
pkg-config = '$pkgConfig'
"@
[IO.File]::WriteAllText($nativeFile, $native, [Text.UTF8Encoding]::new($false))

$resourceInclude = "$resourceDir/include"
$cross = @"
[binaries]
c = '$clang'
ar = 'C:/msys64/clang64/bin/llvm-ar.exe'
strip = 'C:/msys64/clang64/bin/llvm-strip.exe'
pkg-config = '$pkgConfig'

[properties]
sys_root = '$($mlibcStage.Replace('\', '/'))'
pkg_config_libdir = ['$($ffiStage.Replace('\', '/'))/usr/lib/pkgconfig', '$($buildDir.Replace('\', '/'))']

[host_machine]
system = 'linux'
cpu_family = '$cpuFamily'
cpu = '$cpuFamily'
endian = 'little'

[built-in options]
c_args = ['--target=$target', '-nostdinc', '-idirafter', '$resourceInclude', '-isystem', '$($mlibcStage.Replace('\', '/'))/include']
c_link_args = ['--target=$target', '-fuse-ld=lld', '-nostdlib', '-Wl,-e,main', '-L$($mlibcStage.Replace('\', '/'))/lib', '-L$($ffiStage.Replace('\', '/'))/usr/lib', '-lc', '-lm', '-lpthread']
default_library = 'static'
c_std = 'c99'
"@
[IO.File]::WriteAllText($crossFile, $cross, [Text.UTF8Encoding]::new($false))

$env:PATH = "C:\msys64\mingw64\bin;C:\msys64\clang64\bin;$env:PATH"
$env:PKG_CONFIG_PATH = $buildDir
$env:PKG_CONFIG_PATH_FOR_BUILD = $buildDir
$coreData = Join-Path $output 'meson-private/coredata.dat'
if (Test-Path -LiteralPath $coreData) {
    & $meson setup --wipe $output $source --backend=ninja `
        --cross-file $crossFile --native-file $nativeFile `
        -Dscanner=false -Dlibraries=true -Dtests=false `
        -Ddocumentation=false -Ddtd_validation=false -Dprefix=/usr
} else {
    & $meson setup $output $source --backend=ninja `
        --cross-file $crossFile --native-file $nativeFile `
        -Dscanner=false -Dlibraries=true -Dtests=false `
        -Ddocumentation=false -Ddtd_validation=false -Dprefix=/usr
}
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $meson compile -C $output
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $meson install -C $output --destdir $stage
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# compositor and other consumers need the core protocol XML and a wayland-scanner
# pkg-config entry. The target build disables the scanner (the host scanner is
# built separately), so stage both explicitly.
$waylandDataDir = Join-Path $stage 'usr/share/wayland'
New-Item -ItemType Directory -Force -Path $waylandDataDir | Out-Null
Copy-Item -LiteralPath (Join-Path $source 'protocol/wayland.xml') `
    -Destination (Join-Path $waylandDataDir 'wayland.xml') -Force
$waylandPrefix = [IO.Path]::GetFullPath($stage).Replace('\', '/')
$scannerPath = [IO.Path]::GetFullPath($scanner).Replace('\', '/')
$waylandScannerPc = @'
prefix=__PREFIX__
datarootdir=${prefix}/share
pkgdatadir=${datarootdir}/wayland
wayland_scanner=__SCANNER__

Name: Wayland Scanner
Description: Host protocol scanner for Wayland 1.26.0
Version: 1.26.0
'@
$waylandScannerPc = $waylandScannerPc.Replace('__PREFIX__', "$waylandPrefix/usr").
    Replace('__SCANNER__', $scannerPath)
[IO.File]::WriteAllText((Join-Path $stage 'usr/lib/pkgconfig/wayland-scanner.pc'),
    $waylandScannerPc, [Text.UTF8Encoding]::new($false))

foreach ($library in @('libwayland-client.a', 'libwayland-server.a',
                       'libwayland-cursor.a', 'libwayland-egl.a')) {
    $artifact = Join-Path $stage "usr/lib/$library"
    if (-not (Test-Path -LiteralPath $artifact -PathType Leaf)) {
        throw "Expected Wayland archive is missing: $artifact"
    }
    $headers = & $readobj --file-headers $artifact
    if ($LASTEXITCODE -ne 0) {
        throw "Could not inspect Wayland archive architecture: $artifact"
    }
    $expectedArch = if ($Architecture -eq 'aarch64') { 'aarch64' } else { 'x86_64' }
    if (($headers -join "`n") -notmatch "(?m)^Arch:\s+$expectedArch\s*$") {
        throw "Wayland archive has the wrong target architecture: $artifact"
    }
}

Write-Output "Built and staged Wayland 1.26.0 static libraries for ${Architecture}: $stage"
