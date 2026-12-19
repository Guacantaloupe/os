param(
    [ValidateSet('Fetch', 'FetchKWinFrameworks', 'BuildKWinFrameworks', 'ConfigureKWin', 'BuildKWin', 'ConfigurePlasma', 'BuildPlasma', 'ConfigurePortalKDE', 'BuildPortalKDE')]
    [string]$Action = 'Fetch',
    [ValidateRange(1, 32)]
    [int]$Jobs = 4,
    [switch]$WithXwayland,
    [string]$FrameworksStage = 'build/kf6-kwin-x86_64-stage/usr',
    [string]$PlasmaFrameworksStage = 'build/kf6-plasma-x86_64-stage/usr'
)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root

$pin = Get-Content -Raw 'config/kde-plasma-6.8.4.json' | ConvertFrom-Json
$git = (Get-Command git -ErrorAction Stop).Source
$cmake = (Get-Command cmake -ErrorAction Stop).Source
$ninja = (Get-Command ninja -ErrorAction Stop).Source
$llvmRoot = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvmRoot 'clang.exe'
$clangxx = Join-Path $llvmRoot 'clang++.exe'
$qtHostPath = if ($env:QT_HOST_PATH) { $env:QT_HOST_PATH } else { 'C:\msys64\clang64' }
$qtHostCmake = if ($env:QT_HOST_PATH_CMAKE_DIR) {
    $env:QT_HOST_PATH_CMAKE_DIR
} else {
    Join-Path $qtHostPath 'lib/cmake'
}
$qtStage = $pin.qt.stage
$dbusStage = $pin.dbusStage
$kwinSource = $pin.repositories.kwin.source
$plasmaSource = $pin.repositories.'plasma-workspace'.source
$portalKdeSource = $pin.repositories.'portal-kde'.source
$portalCoreSource = $pin.repositories.'portal-core'.source
$xwaylandSource = $pin.repositories.xwayland.source
$kwinBuild = 'build/kde-kwin-x86_64'
$plasmaBuild = 'build/kde-plasma-workspace-x86_64'
$portalKdeBuild = 'build/kde-portal-kde-x86_64'
$portalCoreBuild = 'build/kde-portal-core-x86_64'
$xwaylandBuild = 'build/kde-xwayland-x86_64'
$kdeStage = $pin.stage
$portalStage = 'build/xdg-desktop-portal-x86_64-stage/usr'

function Invoke-PinnedCheckout([string]$Name, [string]$Url,
                               [string]$Commit, [string]$Path) {
    if (Test-Path -LiteralPath $Path) {
        if (-not (Test-Path -LiteralPath (Join-Path $Path '.git'))) {
            throw "Pinned source path exists but is not a Git checkout; preserving it: $Path"
        }
        $actual = (& $git -C $Path rev-parse HEAD).Trim()
        if ($LASTEXITCODE -ne 0) { throw "Cannot inspect existing $Name checkout: $Path" }
        if ($actual -ne $Commit) {
            throw "Existing $Name checkout is $actual, expected pinned $Commit; preserving it."
        }
        Write-Output "$Name already matches pin $Commit"
        return
    }

    New-Item -ItemType Directory -Force -Path $Path | Out-Null
    & $git -C $Path init
    if ($LASTEXITCODE -ne 0) { throw "git init failed for $Name" }
    & $git -C $Path remote add origin $Url
    if ($LASTEXITCODE -ne 0) { throw "Adding $Name remote failed" }
    & $git -C $Path -c protocol.version=2 fetch --filter=blob:none --depth=1 origin $Commit
    if ($LASTEXITCODE -ne 0) { throw "Fetching pinned $Name commit $Commit failed" }
    & $git -C $Path checkout --detach FETCH_HEAD
    if ($LASTEXITCODE -ne 0) { throw "Checking out pinned $Name commit failed" }
    $actual = (& $git -C $Path rev-parse HEAD).Trim()
    if ($actual -ne $Commit) { throw "$Name checkout mismatch: got $actual, expected $Commit" }
    Write-Output "Fetched $Name at pinned commit $Commit"
}

function Invoke-KwinFrameworksFetch {
    foreach ($module in $pin.kwinFrameworkModules) {
        $source = Join-Path 'build/kde-src/kf6' $module.name
        $url = "https://invent.kde.org/frameworks/$($module.name).git"
        Invoke-PinnedCheckout "KF6 $($module.name)" $url $module.commit $source
    }
    foreach ($name in @('kwayland', 'knighttime')) {
        $repo = $pin.repositories.$name
        Invoke-PinnedCheckout $name $repo.url $repo.commit $repo.source
    }
}

function Get-ExistingCxxStage {
    $libcxxHeaders = 'build/libcxx-x86_64-target/include/c++/v1'
    $libcxxArchive = 'build/libcxx-x86_64-target/lib/libc++.a'
    $abiArchive = 'build/libcxxabi-x86_64-port/lib/libc++abi.a'
    $mlibcInclude = 'build/mlibc-x86_64-shared-stage/include'
    $mlibcLib = 'build/mlibc-x86_64-shared'
    $uapiInclude = 'build/linux-uapi-clean/usr/include'
    foreach ($required in @(
        (Join-Path $libcxxHeaders 'vector'), $libcxxArchive, $abiArchive,
        (Join-Path $mlibcInclude 'pthread.h'),
        (Join-Path $mlibcLib 'libc.so'),
        (Join-Path $uapiInclude 'asm/unistd.h')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Missing target C++/MLIBC input: $required"
        }
    }
    return @{
        CxxHeaders = [IO.Path]::GetFullPath($libcxxHeaders).Replace('\', '/')
        CxxArchive = [IO.Path]::GetFullPath($libcxxArchive).Replace('\', '/')
        AbiArchive = [IO.Path]::GetFullPath($abiArchive).Replace('\', '/')
        MlibcInclude = [IO.Path]::GetFullPath($mlibcInclude).Replace('\', '/')
        MlibcLib = [IO.Path]::GetFullPath($mlibcLib).Replace('\', '/')
        UapiInclude = [IO.Path]::GetFullPath($uapiInclude).Replace('\', '/')
    }
}

function Get-KdeConfigureArguments([string]$Component, [string]$Source,
                                  [string]$Build, [string]$ExtraPrefix) {
    foreach ($required in @($clang, $clangxx, $cmake, $ninja)) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Required KDE build tool is missing: $required"
        }
    }
    $qtConfig = Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'
    if (-not (Test-Path -LiteralPath $qtConfig -PathType Leaf)) {
        throw "Qt 6.12.1 target stage is not ready: $qtConfig"
    }
    $qtVersion = Join-Path $qtStage 'lib/cmake/Qt6/Qt6ConfigVersion.cmake'
    if (-not (Test-Path -LiteralPath $qtVersion -PathType Leaf)) {
        throw "Qt target stage is missing Qt6ConfigVersion.cmake: $qtVersion"
    }
    if (-not (Test-Path -LiteralPath (Join-Path $qtHostPath 'share/qt6/bin/moc.exe'))) {
        throw "Qt 6.12.1 host tools are missing from QT_HOST_PATH=$qtHostPath"
    }
    $dbusPkg = Join-Path $dbusStage 'lib/pkgconfig/dbus-1.pc'
    if (-not (Test-Path -LiteralPath $dbusPkg -PathType Leaf)) {
        throw "D-Bus target package metadata is missing: $dbusPkg"
    }
    $ecmConfig = Join-Path $FrameworksStage 'share/ECM/cmake/ECMConfig.cmake'
    if (-not (Test-Path -LiteralPath $ecmConfig -PathType Leaf)) {
        throw "Staged ECM package is missing at the expected prefix: $ecmConfig. Run -Action BuildKWinFrameworks first."
    }

    $cxx = Get-ExistingCxxStage
    $target = $pin.target
    $resourceInclude = (& $clang '-print-resource-dir').Trim() + '/include'
    $resourceInclude = $resourceInclude.Replace('\', '/')
    $quotedResourceInclude = '"' + $resourceInclude.Replace('"', '\"') + '"'
    $cFlags = "--target=$target -nostdinc -isystem $($cxx.MlibcInclude) -isystem $($cxx.UapiInclude) -idirafter $quotedResourceInclude"
    $cxxFlags = "--target=$target -nostdinc -nostdinc++ -stdlib=libc++ -isystem $($cxx.CxxHeaders) -isystem $($cxx.MlibcInclude) -isystem $($cxx.UapiInclude) -idirafter $quotedResourceInclude"
    $linkFlags = "--target=$target -fuse-ld=lld -nostdlib -L$($cxx.MlibcLib) -L$([IO.Path]::GetFullPath('build/libcxx-x86_64-target/lib').Replace('\','/')) -L$([IO.Path]::GetFullPath('build/libcxxabi-x86_64-port/lib').Replace('\','/'))"
    $prefixes = @(
        [IO.Path]::GetFullPath($qtStage),
        [IO.Path]::GetFullPath($dbusStage),
        [IO.Path]::GetFullPath($FrameworksStage),
        [IO.Path]::GetFullPath($PlasmaFrameworksStage),
        [IO.Path]::GetFullPath($kdeStage),
        [IO.Path]::GetFullPath($ExtraPrefix)
    ) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -Unique
    $prefixPath = ($prefixes -join ';')
    $findRoots = $prefixPath
    $pkgConfigDirs = @()
    foreach ($prefix in $prefixes) {
        foreach ($relative in @('lib/pkgconfig', 'share/pkgconfig', 'lib64/pkgconfig')) {
            $candidate = Join-Path $prefix $relative
            if (Test-Path -LiteralPath $candidate -PathType Container) {
                $pkgConfigDirs += [IO.Path]::GetFullPath($candidate)
            }
        }
    }
    $pkgConfigExe = 'C:\msys64\mingw64\bin\pkg-config.exe'
    if (-not (Test-Path -LiteralPath $pkgConfigExe -PathType Leaf)) {
        throw "Host pkg-config required to read target metadata is missing: $pkgConfigExe"
    }
    $env:PKG_CONFIG = $pkgConfigExe
    $env:PKG_CONFIG_PATH = ($pkgConfigDirs -join [IO.Path]::PathSeparator)
    $env:PKG_CONFIG_LIBDIR = $env:PKG_CONFIG_PATH
    Remove-Item Env:PKG_CONFIG_SYSROOT_DIR -ErrorAction SilentlyContinue

    $cmakeArgs = @(
        '-S', $Source, '-B', $Build, '-G', 'Ninja',
        '-DCMAKE_SYSTEM_NAME=Linux',
        '-DCMAKE_SYSTEM_PROCESSOR=x86_64',
        '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY',
        "-DCMAKE_C_COMPILER=$clang",
        "-DCMAKE_CXX_COMPILER=$clangxx",
        "-DCMAKE_C_COMPILER_TARGET=$target",
        "-DCMAKE_CXX_COMPILER_TARGET=$target",
        "-DCMAKE_C_FLAGS=$cFlags",
        "-DCMAKE_CXX_FLAGS=$cxxFlags",
        "-DCMAKE_EXE_LINKER_FLAGS=$linkFlags -lc++ -lc++abi -lc -lm -lpthread -ldl -lrt -lresolv",
        "-DCMAKE_SHARED_LINKER_FLAGS=$linkFlags -lc++ -lc++abi -lc -lm -lpthread -ldl -lrt -lresolv",
        '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_INSTALL_PREFIX=$($pin.installPrefix)",
        "-DCMAKE_PREFIX_PATH=$prefixPath",
        "-DCMAKE_FIND_ROOT_PATH=$findRoots",
        '-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY',
        '-DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY',
        '-DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY',
        '-DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER',
        "-DQt6_DIR=$(Join-Path $qtStage 'lib/cmake/Qt6')",
        "-DECM_DIR=$([IO.Path]::GetFullPath((Split-Path -Parent $ecmConfig)).Replace('\','/'))",
        "-DQT_HOST_PATH=$qtHostPath",
        "-DQT_HOST_PATH_CMAKE_DIR=$qtHostCmake",
        '-DBUILD_TESTING=OFF'
    )
    if ($Component -eq 'KWin') {
        $cmakeArgs += @(
            "-DKWIN_BUILD_X11=$([bool]$WithXwayland)",
            '-DKWIN_BUILD_KCMS=OFF',
            '-DKWIN_BUILD_NOTIFICATIONS=OFF',
            '-DKWIN_BUILD_SCREENLOCKER=OFF',
            '-DKWIN_BUILD_TABBOX=ON',
            '-DKWIN_BUILD_GLOBALSHORTCUTS=ON',
            '-DKWIN_BUILD_RUNNERS=OFF',
            '-DKWIN_BUILD_OVERVIEW=OFF',
            '-DKWIN_BUILD_DECORATIONS=OFF'
        )
    } elseif ($Component -eq 'Plasma') {
        $cmakeArgs += @(
            '-DWITH_X11=OFF',
            '-DWITH_X11_SESSION=OFF',
            '-DBUILD_CAMERAINDICATOR=OFF',
            '-DBUILD_GEOTIMEZONED=OFF'
        )
    }
    return ,$cmakeArgs
}

if ($Action -in @('Fetch', 'FetchKWinFrameworks')) {
    Invoke-KwinFrameworksFetch
    if ($Action -eq 'FetchKWinFrameworks') { exit 0 }
    Invoke-PinnedCheckout 'KWin' $pin.repositories.kwin.url `
        $pin.repositories.kwin.commit $kwinSource
    Invoke-PinnedCheckout 'Plasma Workspace' $pin.repositories.'plasma-workspace'.url `
        $pin.repositories.'plasma-workspace'.commit $plasmaSource
    Invoke-PinnedCheckout 'KDE xdg-desktop-portal backend' $pin.repositories.'portal-kde'.url `
        $pin.repositories.'portal-kde'.commit $portalKdeSource
    Invoke-PinnedCheckout 'xdg-desktop-portal' $pin.repositories.'portal-core'.url `
        $pin.repositories.'portal-core'.commit $portalCoreSource
    Invoke-PinnedCheckout 'Xwayland' $pin.repositories.xwayland.url `
        $pin.repositories.xwayland.commit $xwaylandSource
    exit 0
}

if ($Action -eq 'BuildKWinFrameworks') {
    Invoke-KwinFrameworksFetch
    $driveName = [IO.Path]::GetPathRoot($root).TrimEnd('\').TrimEnd(':')
    $drive = Get-PSDrive -Name $driveName
    $reserveBytes = 8GB
    if ($drive.Free -lt ($reserveBytes + 1GB)) {
        throw "KWin Frameworks build stopped to preserve an 8 GiB disk reserve; currently free: $([math]::Round($drive.Free / 1GB, 2)) GiB."
    }

    $buildList = @()
    foreach ($module in $pin.kwinFrameworkModules) {
        $buildList += @{
            Name = $module.name
            Source = Join-Path 'build/kde-src/kf6' $module.name
        }
    }
    $buildList += @(
        @{ Name = 'kwayland'; Source = $pin.repositories.kwayland.source },
        @{ Name = 'knighttime'; Source = $pin.repositories.knighttime.source }
    )
    foreach ($item in $buildList) {
        if ($drive.Free -lt ($reserveBytes + 256MB)) {
            throw "Stopping before $($item.Name) to preserve an 8 GiB disk reserve. No build artifacts were removed."
        }
        $build = Join-Path 'build/kde-kf6-x86_64' $item.Name
        if ($item.Name -eq 'extra-cmake-modules') {
            $ecmArgs = @(
                '-S', $item.Source, '-B', $build, '-G', 'Ninja',
                '-DCMAKE_SYSTEM_NAME=Linux',
                '-DCMAKE_INSTALL_PREFIX=/usr',
                '-DSHARE_INSTALL_DIR=share',
                '-DBUILD_DOC=OFF',
                '-DBUILD_TESTING=OFF'
            )
            Write-Output 'Configuring architecture-independent ECM 6.30.0'
            & $cmake @ecmArgs
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & $cmake --build $build --parallel $Jobs
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & $cmake --install $build --prefix ([IO.Path]::GetFullPath($FrameworksStage))
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            $ecmConfig = Join-Path $FrameworksStage 'share/ECM/cmake/ECMConfig.cmake'
            if (-not (Test-Path -LiteralPath $ecmConfig -PathType Leaf)) {
                throw "ECM install did not land in the selected FrameworksStage prefix: $ecmConfig"
            }
            continue
        }
        $configure = Get-KdeConfigureArguments 'Frameworks' $item.Source $build $FrameworksStage
        Write-Output "Configuring KF6 module $($item.Name) at pinned release 6.30.0"
        & $cmake @configure '-DBUILD_TESTING=OFF' '-DKDE_INSTALL_LIBDIR=lib'
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --build $build --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $build --prefix ([IO.Path]::GetFullPath($FrameworksStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -in @('ConfigureKWin', 'BuildKWin')) {
    Invoke-PinnedCheckout 'KWin' $pin.repositories.kwin.url `
        $pin.repositories.kwin.commit $kwinSource
    $configure = Get-KdeConfigureArguments 'KWin' $kwinSource $kwinBuild $FrameworksStage
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildKWin') {
        & $cmake --build $kwinBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $kwinBuild --prefix ([IO.Path]::GetFullPath($kdeStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -in @('ConfigurePlasma', 'BuildPlasma')) {
    Invoke-PinnedCheckout 'Plasma Workspace' $pin.repositories.'plasma-workspace'.url `
        $pin.repositories.'plasma-workspace'.commit $plasmaSource
    $configure = Get-KdeConfigureArguments 'Plasma' $plasmaSource $plasmaBuild $FrameworksStage
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildPlasma') {
        & $cmake --build $plasmaBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $plasmaBuild --prefix ([IO.Path]::GetFullPath($kdeStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -in @('ConfigurePortalKDE', 'BuildPortalKDE')) {
    Invoke-PinnedCheckout 'KDE xdg-desktop-portal backend' $pin.repositories.'portal-kde'.url `
        $pin.repositories.'portal-kde'.commit $portalKdeSource
    $configure = Get-KdeConfigureArguments 'PortalKDE' $portalKdeSource `
        $portalKdeBuild $FrameworksStage
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildPortalKDE') {
        & $cmake --build $portalKdeBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $portalKdeBuild --prefix ([IO.Path]::GetFullPath($kdeStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}
