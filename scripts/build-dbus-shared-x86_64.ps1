param(
    [ValidateRange(1, 32)]
    [int]$Jobs = 4
)

# Builds the shared libdbus-1.so.3 used at runtime by Qt6DBus's QLibrary
# loader. The normal D-Bus cross-build in scripts/build-dbus-x86_64.ps1 is
# intentionally static so dbus-daemon and dbus-send can be boot modules; this
# script adds the shared library to the same target stage.

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$root = (Resolve-Path '.').Path
$dbusSource = Join-Path $root 'build/dbus-src/dbus-1.16.2'
$dbusSharedBuild = Join-Path $root 'build/dbus-shared-x86_64'
$dbusStage = Join-Path $root 'build/dbus-x86_64-stage'
$mlibcStage = Join-Path $root 'build/mlibc-x86_64-shared-stage'
$mlibcLib = Join-Path $mlibcStage 'lib'
$mlibcInclude = Join-Path $mlibcStage 'include'
$expatStage = Join-Path $root 'build/expat-x86_64-stage'
$pkgConfigDir = Join-Path $root 'build/dbus-x86_64-pkgconfig'
$crossFile = Join-Path $root 'build/dbus-shared-x86_64-cross.ini'

$clang = 'C:\msys64\clang64\bin\clang.exe'
$archiver = 'C:\msys64\clang64\bin\llvm-ar.exe'
$strip = 'C:\msys64\clang64\bin\llvm-strip.exe'
$meson = 'C:\msys64\mingw64\bin\meson.exe'
$ninja = 'C:\msys64\mingw64\bin\ninja.exe'
$pkgConfig = 'C:\msys64\mingw64\bin\pkg-config.exe'
$readobj = 'C:\Program Files\LLVM\bin\llvm-readobj.exe'
$resourceInclude = 'C:\msys64\clang64\lib\clang\22\include'
$ffiPkgConfig = Join-Path $root 'build/libffi-x86_64-stage/usr/lib/pkgconfig'
$waylandPkgConfig = Join-Path $root 'build/wayland-native-pkgconfig'

foreach ($required in @(
    $clang, $archiver, $strip, $meson, $ninja, $pkgConfig, $readobj,
    (Join-Path $dbusSource 'meson.build'),
    (Join-Path $mlibcLib 'libc.so'), (Join-Path $mlibcInclude 'stdio.h'),
    (Join-Path $expatStage 'usr/lib/libexpat.a'),
    (Join-Path $pkgConfigDir 'expat.pc'), $resourceInclude
)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Missing shared libdbus build input: $required"
    }
}

New-Item -ItemType Directory -Force -Path $pkgConfigDir | Out-Null

$mlibcUnix = $mlibcStage.Replace('\', '/')
$mlibcLibUnix = $mlibcLib.Replace('\', '/')
$mlibcIncludeUnix = $mlibcInclude.Replace('\', '/')
$expatStageUnix = $expatStage.Replace('\', '/')
$ffiPkgConfigUnix = $ffiPkgConfig.Replace('\', '/')
$waylandPkgConfigUnix = $waylandPkgConfig.Replace('\', '/')
$pkgConfigDirUnix = $pkgConfigDir.Replace('\', '/')
$resourceUnix = $resourceInclude.Replace('\', '/')
$clangUnix = $clang.Replace('\', '/')
$arUnix = $archiver.Replace('\', '/')
$stripUnix = $strip.Replace('\', '/')
$pkgConfigUnix = $pkgConfig.Replace('\', '/')

$cross = @"
[binaries]
c = '$clangUnix'
ar = '$arUnix'
strip = '$stripUnix'
pkg-config = '$pkgConfigUnix'

[properties]
sys_root = '$mlibcUnix'
pkg_config_libdir = ['$ffiPkgConfigUnix', '$waylandPkgConfigUnix', '$pkgConfigDirUnix']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'

[built-in options]
c_args = ['--target=x86_64-unknown-linux-gnu', '-nostdinc', '-idirafter', '$resourceUnix', '-isystem', '$mlibcIncludeUnix', '-D_DEFAULT_SOURCE', '-D_GNU_SOURCE', '-fPIC']
c_link_args = ['--target=x86_64-unknown-linux-gnu', '-fuse-ld=lld', '-nostdlib', '-L$mlibcLibUnix', '-L$expatStageUnix/usr/lib', '-lc', '-lm', '-lpthread']
default_library = 'shared'
c_std = 'c99'
"@
[IO.File]::WriteAllText($crossFile, $cross, [Text.UTF8Encoding]::new($false))

$env:PATH = "C:\msys64\mingw64\bin;C:\msys64\clang64\bin;$env:PATH"
$env:PKG_CONFIG_PATH = $pkgConfigDirUnix

$dbusSharedBuildUnix = $dbusSharedBuild.Replace('\', '/')
$dbusSourceUnix = $dbusSource.Replace('\', '/')
$crossFileUnix = $crossFile.Replace('\', '/')
$mesonOptions = @(
    '--backend=ninja', '--cross-file', $crossFileUnix, '--prefix=/usr',
    '--default-library=shared', '-Dmessage_bus=true',
    '-Dtraditional_activation=true', '-Dsystemd=disabled',
    '-Dselinux=disabled', '-Dapparmor=disabled', '-Dinotify=disabled',
    '-Depoll=enabled', '-Dkqueue=disabled', '-Dlaunchd=disabled',
    '-Dx11_autolaunch=disabled', '-Dxml_docs=disabled',
    '-Ddoxygen_docs=disabled', '-Dducktype_docs=disabled',
    '-Dqt_help=disabled', '-Dmodular_tests=disabled',
    '-Dinstalled_tests=false', '-Dsession_socket_dir=/tmp',
    '-Ddbus_session_bus_listen_address=unix:path=/run/dbus/session.sock',
    '-Ddbus_session_bus_connect_address=unix:path=/run/dbus/session.sock',
    '-Dtest_socket_dir=/tmp'
)
if (Test-Path -LiteralPath (Join-Path $dbusSharedBuild 'meson-private/coredata.dat')) {
    & $meson setup --reconfigure $dbusSharedBuildUnix $dbusSourceUnix @mesonOptions
} else {
    & $meson setup $dbusSharedBuildUnix $dbusSourceUnix @mesonOptions
}
if ($LASTEXITCODE -ne 0) {
    throw 'Shared libdbus configuration failed.'
}

& $meson compile -C $dbusSharedBuildUnix 'dbus-1' "--jobs=$Jobs"
if ($LASTEXITCODE -ne 0) {
    throw 'Shared libdbus build failed.'
}

$built = Get-ChildItem -LiteralPath $dbusSharedBuild -Recurse -File -Filter 'libdbus-1.so.3*' |
    Sort-Object Length -Descending | Select-Object -First 1
if (-not $built) {
    throw 'Shared libdbus build did not produce libdbus-1.so.3.'
}
$stageLibDir = Join-Path $dbusStage 'usr/lib'
New-Item -ItemType Directory -Force -Path $stageLibDir | Out-Null
$aliases = @('libdbus-1.so.3', 'libdbus-1.so', $built.Name) |
    Select-Object -Unique
foreach ($alias in $aliases) {
    Copy-Item -LiteralPath $built.FullName -Destination (Join-Path $stageLibDir $alias) -Force
}

$headers = & $readobj --file-headers --needed-libs $built.FullName | Out-String
if ($LASTEXITCODE -ne 0 -or
    $headers -notmatch 'Type:\s+SharedObject' -or
    $headers -notmatch 'Arch:\s+x86_64' -or
    $headers -notmatch 'LoadName:\s+libdbus-1\.so\.3' -or
    $headers -notmatch 'libc\.so') {
    throw 'Shared libdbus is not the expected x86_64 libdbus-1.so.3 ELF.'
}
if (-not (Test-Path -LiteralPath (Join-Path $stageLibDir 'libdbus-1.so.3') -PathType Leaf) -or
    -not (Test-Path -LiteralPath (Join-Path $stageLibDir 'libdbus-1.so') -PathType Leaf)) {
    throw 'Shared libdbus aliases were not staged.'
}

Write-Output ("Shared libdbus build: {0} ({1} bytes, {2})" -f $built.Name,
    $built.Length, (Join-Path $stageLibDir 'libdbus-1.so.3'))
