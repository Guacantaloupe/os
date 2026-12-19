param(
    [ValidateRange(1, 32)]
    [int]$Jobs = 4
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$root = (Resolve-Path '.').Path
$downloads = Join-Path $root 'build/downloads'
$dbusSourceRoot = Join-Path $root 'build/dbus-src'
$expatSourceRoot = Join-Path $root 'build/expat-src'
$dbusSource = Join-Path $dbusSourceRoot 'dbus-1.16.2'
$expatSource = Join-Path $expatSourceRoot 'expat-2.11.0'
$dbusBuild = Join-Path $root 'build/dbus-x86_64'
$expatBuild = Join-Path $root 'build/expat-x86_64'
$dbusStage = Join-Path $root 'build/dbus-x86_64-stage'
$expatStage = Join-Path $root 'build/expat-x86_64-stage'
$pkgConfigDir = Join-Path $root 'build/dbus-x86_64-pkgconfig'
$crossFile = Join-Path $root 'build/dbus-x86_64-cross.ini'

$clang = 'C:\msys64\clang64\bin\clang.exe'
$archiver = 'C:\msys64\clang64\bin\llvm-ar.exe'
$strip = 'C:\msys64\clang64\bin\llvm-strip.exe'
$meson = 'C:\msys64\mingw64\bin\meson.exe'
$ninja = 'C:\msys64\mingw64\bin\ninja.exe'
$pkgConfig = 'C:\msys64\mingw64\bin\pkg-config.exe'
$cmake = 'C:\Program Files\CMake\bin\cmake.exe'
$readobj = 'C:\Program Files\LLVM\bin\llvm-readobj.exe'
$objdump = 'C:\Program Files\LLVM\bin\llvm-objdump.exe'
$mlibcStage = Join-Path $root 'build/mlibc-x86_64-shared-stage'
$mlibcLib = Join-Path $mlibcStage 'lib'
$mlibcInclude = Join-Path $mlibcStage 'include'
$resourceInclude = 'C:\msys64\clang64\lib\clang\22\include'
$sessionBusAddress = 'unix:path=/run/dbus/session.sock'

foreach ($required in @(
    $clang, $archiver, $strip, $meson, $ninja, $pkgConfig, $cmake,
    $readobj, $objdump, (Join-Path $mlibcLib 'Scrt1.o'),
    (Join-Path $mlibcLib 'crti.o'), (Join-Path $mlibcLib 'crtn.o'),
    (Join-Path $mlibcLib 'libc.so'), (Join-Path $mlibcInclude 'stdio.h'),
    $resourceInclude
)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required D-Bus cross-build input is missing: $required"
    }
}

New-Item -ItemType Directory -Force -Path $downloads, $dbusSourceRoot,
    $expatSourceRoot, $pkgConfigDir | Out-Null

function Get-VerifiedSource {
    param(
        [Parameter(Mandatory = $true)][string]$Uri,
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Sha256
    )

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        Invoke-WebRequest -Uri $Uri -OutFile $Path
    }
    $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $Sha256.ToLowerInvariant()) {
        throw "SHA-256 mismatch for $Path; expected $Sha256, got $actual"
    }
}

$dbusArchive = Join-Path $downloads 'dbus-1.16.2.tar.xz'
$expatArchive = Join-Path $downloads 'expat-2.11.0.tar.xz'
Get-VerifiedSource `
    'https://dbus.freedesktop.org/releases/dbus/dbus-1.16.2.tar.xz' `
    $dbusArchive '0ba2a1a4b16afe7bceb2c07e9ce99a8c2c3508e5dec290dbb643384bd6beb7e2'
Get-VerifiedSource `
    'https://github.com/libexpat/libexpat/releases/download/R_2_11_0/expat-2.11.0.tar.xz' `
    $expatArchive '61e7614b602201c28a189dafee78f5bceaee192bbde46a930752ff09cf5542fa'

if (-not (Test-Path -LiteralPath (Join-Path $dbusSource 'meson.build'))) {
    & tar.exe '-xf' $dbusArchive '-C' $dbusSourceRoot
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
if (-not (Test-Path -LiteralPath (Join-Path $expatSource 'CMakeLists.txt'))) {
    & tar.exe '-xf' $expatArchive '-C' $expatSourceRoot
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

# The upstream post-install hook adjusts Unix ownership/mode bits for the
# system-bus helper. This cross-build runs on Windows and produces a
# per-session-only image, so those host-side operations are intentionally
# skipped; the session helper remains an ordinary executable.
$postInstall = Join-Path $dbusSource 'meson_post_install.py'
$postText = [IO.File]::ReadAllText($postInstall)
$postMarker = 'def post_install_exe():'
if (-not $postText.Contains($postMarker)) {
    throw 'Could not locate the upstream dbus-daemon-launch-helper install hook.'
}
if (-not $postText.Contains("if os.name == 'nt':`r`n        print('Skipping POSIX setuid/ownership adjustment during Windows cross staging')`r`n        return")) {
    $postReplacement = @"
def post_install_exe():
    if os.name == 'nt':
        print('Skipping POSIX setuid/ownership adjustment during Windows cross staging')
        return
"@
    $postText = $postText.Replace($postMarker, $postReplacement.TrimEnd())
    [IO.File]::WriteAllText($postInstall, $postText,
                            [Text.UTF8Encoding]::new($false))
}

$mlibcUnix = $mlibcStage.Replace('\', '/')
$expatStageUnix = (Join-Path $expatStage 'usr').Replace('\', '/')
$crossFileUnix = $crossFile.Replace('\', '/')
$expatCFlags = "--target=x86_64-unknown-linux-gnu -nostdinc -idirafter $resourceInclude -isystem $mlibcUnix/include -D_DEFAULT_SOURCE"
$expatLinkFlags = "--target=x86_64-unknown-linux-gnu -fuse-ld=lld -nostdlib -L$mlibcUnix/lib -lc -lm -lpthread"

& $cmake -S $expatSource -B $expatBuild -G Ninja `
    -DCMAKE_SYSTEM_NAME=Linux `
    -DCMAKE_SYSTEM_PROCESSOR=x86_64 `
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY `
    "-DCMAKE_C_COMPILER=$clang" `
    -DCMAKE_C_COMPILER_TARGET=x86_64-unknown-linux-gnu `
    "-DCMAKE_C_FLAGS=$expatCFlags" `
    "-DCMAKE_EXE_LINKER_FLAGS=$expatLinkFlags" `
    -DCMAKE_INSTALL_PREFIX=/usr `
    -DCMAKE_INSTALL_LIBDIR=lib `
    -DEXPAT_BUILD_TOOLS=OFF `
    -DEXPAT_BUILD_EXAMPLES=OFF `
    -DEXPAT_BUILD_TESTS=OFF `
    -DEXPAT_BUILD_DOCS=OFF `
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON `
    -DEXPAT_SHARED_LIBS=OFF `
    -DEXPAT_BUILD_PKGCONFIG=ON
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cmake --build $expatBuild --parallel $Jobs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cmake --install $expatBuild --prefix (Join-Path $expatStage 'usr')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Meson cross pkg-config must point at the target Expat archive, not the host
# package database or the Meson wrap's older fallback.
$expatPc = @"
prefix=$expatStageUnix
exec_prefix=`${prefix}
libdir=`${prefix}/lib
includedir=`${prefix}/include

Name: expat
Description: Expat XML parser for the OS Linux ABI
Version: 2.11.0
Libs: -L`${libdir} -lexpat
Cflags: -I`${includedir}
"@
[IO.File]::WriteAllText((Join-Path $pkgConfigDir 'expat.pc'), $expatPc,
                        [Text.UTF8Encoding]::new($false))

$pkgConfigDirUnix = $pkgConfigDir.Replace('\', '/')
$ffiPkgConfig = (Join-Path $root 'build/libffi-x86_64-stage/usr/lib/pkgconfig').Replace('\', '/')
$waylandPkgConfig = (Join-Path $root 'build/wayland-native-pkgconfig').Replace('\', '/')
$clangDir = (Split-Path -Parent $clang).Replace('\', '/')
$clangUnix = $clang.Replace('\', '/')
$arUnix = $archiver.Replace('\', '/')
$stripUnix = $strip.Replace('\', '/')
$pkgConfigUnix = $pkgConfig.Replace('\', '/')
$mlibcLibUnix = $mlibcLib.Replace('\', '/')
$mlibcIncludeUnix = $mlibcInclude.Replace('\', '/')
$scrtUnix = (Join-Path $mlibcLib 'Scrt1.o').Replace('\', '/')
$crtiUnix = (Join-Path $mlibcLib 'crti.o').Replace('\', '/')
$crtnUnix = (Join-Path $mlibcLib 'crtn.o').Replace('\', '/')
$resourceUnix = $resourceInclude.Replace('\', '/')
$cross = @"
[binaries]
c = '$clangUnix'
ar = '$arUnix'
strip = '$stripUnix'
pkg-config = '$pkgConfigUnix'

[properties]
sys_root = '$mlibcUnix'
pkg_config_libdir = ['$ffiPkgConfig', '$waylandPkgConfig', '$pkgConfigDirUnix']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'

[built-in options]
c_args = ['--target=x86_64-unknown-linux-gnu', '-nostdinc', '-idirafter', '$resourceUnix', '-isystem', '$mlibcIncludeUnix', '-D_DEFAULT_SOURCE', '-D_GNU_SOURCE']
c_link_args = ['--target=x86_64-unknown-linux-gnu', '-fuse-ld=lld', '-nostdlib', '-pie', '-Wl,-e,_start', '-Wl,--dynamic-linker,/lib/ld.so', '-Wl,-rpath,/lib', '$scrtUnix', '$crtiUnix', '$crtnUnix', '-L$mlibcLibUnix', '-L$expatStageUnix/lib', '-lc', '-lm', '-lpthread']
default_library = 'static'
c_std = 'c99'
"@
[IO.File]::WriteAllText($crossFile, $cross, [Text.UTF8Encoding]::new($false))

$env:PATH = "C:\msys64\mingw64\bin;C:\msys64\clang64\bin;$env:PATH"
$env:PKG_CONFIG_PATH = $pkgConfigDirUnix
$mesonOptions = @(
    '--backend=ninja', '--cross-file', $crossFileUnix, '--prefix=/usr',
    '--default-library=static', '-Dmessage_bus=true',
    '-Dtraditional_activation=true', '-Dsystemd=disabled',
    '-Dselinux=disabled', '-Dapparmor=disabled', '-Dinotify=disabled',
    '-Depoll=enabled', '-Dkqueue=disabled', '-Dlaunchd=disabled',
    '-Dx11_autolaunch=disabled', '-Dxml_docs=disabled',
    '-Ddoxygen_docs=disabled', '-Dducktype_docs=disabled',
    '-Dqt_help=disabled', '-Dmodular_tests=disabled',
    '-Dinstalled_tests=false', '-Dsession_socket_dir=/tmp',
    "-Ddbus_session_bus_listen_address=$sessionBusAddress",
    "-Ddbus_session_bus_connect_address=$sessionBusAddress",
    '-Dtest_socket_dir=/tmp'
)
$dbusBuildUnix = $dbusBuild.Replace('\', '/')
$dbusSourceUnix = $dbusSource.Replace('\', '/')
$coreData = Join-Path $dbusBuild 'meson-private/coredata.dat'
if (Test-Path -LiteralPath $coreData) {
    & $meson setup --reconfigure $dbusBuildUnix $dbusSourceUnix @mesonOptions
} else {
    & $meson setup $dbusBuildUnix $dbusSourceUnix @mesonOptions
}
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$targetJson = & $meson introspect --targets $dbusBuildUnix
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$targets = $targetJson | ConvertFrom-Json
$installTargets = @($targets | Where-Object { $_.installed } |
                    Select-Object -ExpandProperty name)
if (-not $installTargets -or $installTargets -notcontains 'dbus-daemon' -or
    $installTargets -notcontains 'dbus-run-session' -or
    $installTargets -notcontains 'dbus-1') {
    throw 'Meson did not expose the required D-Bus daemon, launcher, and library install targets.'
}
& $meson compile -C $dbusBuildUnix "--jobs=$Jobs" @installTargets
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$dbusStageUnix = $dbusStage.Replace('\', '/')
& $meson install -C $dbusBuildUnix --no-rebuild --destdir $dbusStageUnix
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$sessionMetadataPath = Join-Path $dbusStage `
    'usr/share/dbus-1/os-session-service.json'
$sessionMetadata = [ordered]@{
    schema = 'os-session-service-v1'
    service_id = 'org.freedesktop.DBus'
    scope = 'single-desktop-session'
    launcher = '/usr/bin/dbus-daemon'
    launcher_arguments = @(
        '--nofork', '--config-file=/usr/share/dbus-1/session.conf'
    )
    session_wrapper = '/usr/bin/dbus-run-session'
    daemon = '/usr/bin/dbus-daemon'
    daemon_mode = 'session'
    daemon_arguments = @(
        '--nofork', '--config-file=/usr/share/dbus-1/session.conf'
    )
    config = '/usr/share/dbus-1/session.conf'
    listen_address = $sessionBusAddress
    required_runtime_directories = @('/run/dbus')
    ready_probe = @(
        '/usr/bin/dbus-send',
        '--address=unix:path=/run/dbus/session.sock',
        '--type=method_call', '--dest=org.freedesktop.DBus', '/',
        'org.freedesktop.DBus.ListNames'
    )
    exported_environment = @(
        'DBUS_SESSION_BUS_ADDRESS=unix:path=/run/dbus/session.sock',
        'DBUS_SESSION_BUS_PID'
    )
    lifecycle = 'The session manager creates /run/dbus, starts the daemon in the foreground, exports DBUS_SESSION_BUS_ADDRESS, launches the desktop session, then stops the daemon when the session exits.'
    system_bus = $false
    systemd_integration = $false
}
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $sessionMetadataPath) |
    Out-Null
$metadataJson = $sessionMetadata | ConvertTo-Json -Depth 6
[IO.File]::WriteAllText($sessionMetadataPath, $metadataJson + [Environment]::NewLine,
                        [Text.UTF8Encoding]::new($false))

$stageBin = Join-Path $dbusStage 'usr/bin'
foreach ($binaryName in @('dbus-daemon', 'dbus-run-session', 'dbus-send')) {
    $binary = Join-Path $stageBin $binaryName
    if (-not (Test-Path -LiteralPath $binary -PathType Leaf)) {
        throw "Required staged D-Bus executable is missing: $binary"
    }
    $headers = & $readobj --file-headers --program-headers --needed-libs $binary |
        Out-String
    if ($LASTEXITCODE -ne 0 -or $headers -notmatch 'Arch:\s+x86_64' -or
        $headers -notmatch 'Type:\s+SharedObject' -or
        $headers -notmatch 'Entry:\s+0x[1-9a-fA-F][0-9a-fA-F]*' -or
        $headers -notmatch 'PT_INTERP' -or $headers -notmatch 'libc\.so') {
        throw "Staged D-Bus executable is not a loadable x86_64 mlibc PIE: $binary"
    }
    $interpreter = & $objdump '-s' '-j' '.interp' $binary | Out-String
    if ($LASTEXITCODE -ne 0 -or $interpreter -notmatch '/lib/ld\.so') {
        throw "Staged D-Bus executable does not use the OS dynamic loader: $binary"
    }
}

$sessionConfig = Join-Path $dbusStage 'usr/share/dbus-1/session.conf'
if (-not (Select-String -LiteralPath $sessionConfig -SimpleMatch `
          "<listen>$sessionBusAddress</listen>" -Quiet)) {
    throw 'Staged D-Bus session configuration has an unexpected listener address.'
}
$dbusArchiveOut = Join-Path $dbusStage 'usr/lib/libdbus-1.a'
if (-not (Test-Path -LiteralPath $dbusArchiveOut -PathType Leaf)) {
    throw 'Staged libdbus-1.a is missing.'
}
$archiveMembers = & $archiver 't' $dbusArchiveOut
if ($LASTEXITCODE -ne 0 -or -not $archiveMembers) {
    throw 'Staged libdbus-1.a is empty or unreadable.'
}

Write-Output "Built D-Bus 1.16.2 and Expat 2.11.0 for x86_64 Linux ABI/MLIBC."
Write-Output "Staged runtime: $dbusStage"
Write-Output "Session service metadata: $sessionMetadataPath"
