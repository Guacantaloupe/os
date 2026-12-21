param(
    [ValidateSet('Fetch', 'StageKdeFonts', 'CleanTargetElfRpaths', 'FetchKWinFrameworks', 'BuildKWinFrameworks', 'BuildPlasmaFrameworks', 'BuildPlasmaLibraries', 'BuildHostKConfigCompiler', 'BuildKWindowSystem', 'BuildPlasmaWaylandProtocols', 'ConfigureKWayland', 'BuildKWayland', 'ConfigureKDecoration', 'BuildKDecoration', 'ConfigureKGlobalAccelD', 'BuildKGlobalAccelD', 'ConfigureKWin', 'BuildKWin', 'ConfigureQCoro', 'BuildQCoro', 'ConfigurePlasma', 'BuildPlasma', 'ConfigurePlasmaIntegration', 'BuildPlasmaIntegration', 'ConfigureBreeze', 'BuildBreeze', 'ConfigureFrameworkIntegration', 'BuildFrameworkIntegration', 'ConfigureUnitConversion', 'BuildUnitConversion', 'ConfigurePlasma5Support', 'BuildPlasma5Support', 'ConfigureKScreen', 'BuildKScreen', 'ConfigureKdeCliTools', 'BuildKdeCliTools', 'ConfigurePortalKDE', 'BuildPortalKDE')]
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
$env:PYTHONUTF8 = '1'
$hostTemp = [IO.Path]::GetFullPath('build/qt6-host-temp')
New-Item -ItemType Directory -Force -Path $hostTemp | Out-Null
$env:TEMP = $hostTemp
$env:TMP = $hostTemp
$env:TMPDIR = $hostTemp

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
# Host Qt 6.12.1 on Windows is linked against libc++ 23.x. The MSYS2
# installation at QT_HOST_PATH can still carry an older libc++ runtime, so
# prepend the provisioned runtime (and the host Qt bin directory) for every
# action, including build-only actions that invoke host Qt tools.
$hostRuntimeBin = [IO.Path]::GetFullPath('build/qt6-host-runtime/bin')
$hostQtBin = [IO.Path]::GetFullPath((Join-Path $qtHostPath 'bin'))
$hostPathPrefix = @()
if (Test-Path -LiteralPath (Join-Path $hostRuntimeBin 'libc++.dll') -PathType Leaf) {
    $hostPathPrefix += $hostRuntimeBin
}
if (Test-Path -LiteralPath $hostQtBin -PathType Container) {
    $hostPathPrefix += $hostQtBin
}
if ($hostPathPrefix.Count -gt 0) {
    $env:PATH = (($hostPathPrefix -join ';') + ';' + $env:PATH)
}
$qtStage = $pin.qt.stage
$dbusStage = $pin.dbusStage
$kwinSource = $pin.repositories.kwin.source
$kdecorationSource = $pin.repositories.kdecoration.source
$kglobalacceldSource = $pin.repositories.kglobalacceld.source
$plasmaSource = $pin.repositories.'plasma-workspace'.source
$plasmaIntegrationSource = $pin.repositories.'plasma-integration'.source
$breezeSource = $pin.repositories.breeze.source
$frameworkIntegrationSource = $pin.repositories.frameworkintegration.source
$unitConversionSource = $pin.repositories.unitconversion.source
$plasma5SupportSource = $pin.repositories.plasma5support.source
$kscreenSource = $pin.repositories.kscreen.source
$kdeCliToolsSource = $pin.repositories.'kde-cli-tools'.source
$portalKdeSource = $pin.repositories.'portal-kde'.source
$portalCoreSource = $pin.repositories.'portal-core'.source
$qcoroSource = $pin.repositories.qcoro.source
$qrencodeSource = $pin.repositories.qrencode.source
$xwaylandSource = $pin.repositories.xwayland.source
$kwinBuild = 'build/kde-kwin-x86_64'
$qcoroBuild = 'build/kde-qcoro-x86_64'
$qrencodeBuild = 'build/kde-qrencode-x86_64'
$plasmaBuild = 'build/kde-plasma-workspace-x86_64'
$plasmaIntegrationBuild = 'build/kde-plasma-integration-x86_64'
$breezeBuild = 'build/kde-breeze-x86_64'
$frameworkIntegrationBuild = 'build/kde-frameworkintegration-x86_64'
$unitConversionBuild = 'build/kde-unitconversion-x86_64'
$plasma5SupportBuild = 'build/kde-plasma5support-x86_64'
$kscreenBuild = 'build/kde-kscreen-x86_64'
$kdeCliToolsBuild = 'build/kde-cli-tools-x86_64'
$portalKdeBuild = 'build/kde-portal-kde-x86_64'
$portalCoreBuild = 'build/kde-portal-core-x86_64'
$xwaylandBuild = 'build/kde-xwayland-x86_64'
$kdeStage = $pin.stage
$portalStage = 'build/xdg-desktop-portal-x86_64-stage/usr'
$waylandStage = 'build/wayland-x86_64-stage/usr'
$waylandProtocolsStage = 'build/wayland-protocols-x86_64-stage/usr'
$plasmaWaylandProtocolsStage = 'build/plasma-wayland-protocols-x86_64-stage/usr'
$eglStage = 'build/mesa-egl-x86_64-stage/usr'

function Invoke-PinnedCheckout([string]$Name, [string]$Url,
                               [string]$Commit, [string]$Path,
                               [string[]]$Exclude = @()) {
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
    if ($Exclude.Count -gt 0) {
        & $git -C $Path config core.sparseCheckout true
        if ($LASTEXITCODE -ne 0) { throw "Configuring sparse checkout failed for $Name" }
        & $git -C $Path config core.sparseCheckoutCone false
        if ($LASTEXITCODE -ne 0) { throw "Configuring sparse checkout mode failed for $Name" }
        & $git -C $Path config core.protectNTFS false
        if ($LASTEXITCODE -ne 0) { throw "Configuring NTFS path protection failed for $Name" }
        & $git -C $Path config core.protectHFS false
        if ($LASTEXITCODE -ne 0) { throw "Configuring HFS path protection failed for $Name" }
        $sparseLines = @('/*') + ($Exclude | ForEach-Object { "!/$($_.TrimStart('/'))" })
        $sparsePath = Join-Path (Join-Path $Path '.git') 'info/sparse-checkout'
        [IO.File]::WriteAllText($sparsePath, (($sparseLines -join "`n") + "`n"),
            (New-Object System.Text.UTF8Encoding($false)))
    }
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
    foreach ($name in @('wayland-protocols', 'plasma-wayland-protocols')) {
        $repo = $pin.repositories.$name
        Invoke-PinnedCheckout $name $repo.url $repo.commit $repo.source
    }
}

function Build-TargetQREncode {
    $stageLib = Join-Path $PlasmaFrameworksStage 'lib/libqrencode.so'
    $stageHeader = Join-Path $PlasmaFrameworksStage 'include/qrencode.h'
    if ((Test-Path -LiteralPath $stageLib -PathType Leaf) -and
        (Test-Path -LiteralPath $stageHeader -PathType Leaf)) {
        return
    }
    Invoke-PinnedCheckout 'QRencode' $pin.repositories.qrencode.url `
        $pin.repositories.qrencode.commit $qrencodeSource
    $configure = Get-KdeConfigureArguments 'QRencode' $qrencodeSource $qrencodeBuild $PlasmaFrameworksStage
    & $cmake @configure '-DBUILD_SHARED_LIBS=ON' '-DWITH_TOOLS=OFF' `
        '-DWITH_TESTS=OFF' '-DWITHOUT_PNG=ON' '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $qrencodeBuild --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --install $qrencodeBuild --prefix ([IO.Path]::GetFullPath($PlasmaFrameworksStage))
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if (-not (Test-Path -LiteralPath $stageLib -PathType Leaf) -or
        -not (Test-Path -LiteralPath $stageHeader -PathType Leaf)) {
        throw "QRencode did not stage libqrencode.so and qrencode.h under $PlasmaFrameworksStage"
    }
}

function Invoke-PlasmaFrameworksFetch {
    foreach ($module in $pin.plasmaFrameworkModules) {
        $source = Join-Path 'build/kde-src/kf6' $module.name
        $url = "https://github.com/KDE/$($module.name).git"
        Invoke-PinnedCheckout "KF6 Plasma $($module.name)" $url $module.commit $source
    }
}

function Invoke-PlasmaLibrariesFetch {
    foreach ($module in $pin.plasmaLibraryModules) {
        $source = Join-Path 'build/kde-src' $module.name
        $url = "https://github.com/KDE/$($module.name).git"
        Invoke-PinnedCheckout -Name "Plasma library $($module.name)" -Url $url `
            -Commit $module.commit -Path $source -Exclude @('/.vim-template:*')
    }
}

function Stage-ScreenSaverDBusInterface {
    $repo = $pin.repositories.kscreenlocker
    Invoke-PinnedCheckout -Name 'KScreenLocker' -Url $repo.url -Commit $repo.commit `
        -Path $repo.source -Exclude @('/.vim-template:*')
    $xmlDir = Join-Path $repo.source 'dbus'
    $destDir = Join-Path $kdeStage 'share/dbus-1/interfaces'
    New-Item -ItemType Directory -Force -Path $destDir | Out-Null
    Copy-FileIfChanged (Join-Path $xmlDir 'org.freedesktop.ScreenSaver.xml') `
        (Join-Path $destDir 'kf6_org.freedesktop.ScreenSaver.xml')
    Copy-FileIfChanged (Join-Path $xmlDir 'org.kde.screensaver.xml') `
        (Join-Path $destDir 'org.kde.screensaver.xml')
    $cmakeDir = Join-Path $kdeStage 'lib/cmake/ScreenSaverDBusInterface'
    New-Item -ItemType Directory -Force -Path $cmakeDir | Out-Null
    $config = @'
get_filename_component(PACKAGE_PREFIX_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(SCREENSAVER_DBUS_INTERFACE "${PACKAGE_PREFIX_DIR}/share/dbus-1/interfaces/kf6_org.freedesktop.ScreenSaver.xml")
'@
    Set-TextIfChanged (Join-Path $cmakeDir 'ScreenSaverDBusInterfaceConfig.cmake') $config
}

function Stage-WaylandProtocols {
    $source = [IO.Path]::GetFullPath($pin.repositories.'wayland-protocols'.source)
    $stage = [IO.Path]::GetFullPath($waylandProtocolsStage)
    foreach ($protocolDir in @('stable', 'staging', 'unstable')) {
        $sourceDir = Join-Path $source $protocolDir
        if (-not (Test-Path -LiteralPath $sourceDir -PathType Container)) {
            throw "wayland-protocols source is missing $protocolDir at $source"
        }
        $targetDir = Join-Path $stage "share/wayland-protocols/$protocolDir"
        New-Item -ItemType Directory -Force -Path $targetDir | Out-Null
        Copy-Item -Path (Join-Path $sourceDir '*') -Destination $targetDir -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $stage 'lib/pkgconfig') | Out-Null
    $prefix = $stage.Replace('\', '/')
    $pcLines = @(
        "prefix=$prefix",
        'pkgdatadir=${prefix}/share/wayland-protocols',
        'Name: wayland-protocols',
        'Description: Wayland protocol specifications',
        'Version: 1.49'
    )
    [IO.File]::WriteAllText((Join-Path $stage 'lib/pkgconfig/wayland-protocols.pc'),
        ($pcLines -join "`n") + "`n",
        (New-Object System.Text.UTF8Encoding($false)))
}

function Build-PlasmaWaylandProtocols {
    $source = $pin.repositories.'plasma-wayland-protocols'.source
    $build = 'build/kde-plasma-wayland-protocols-x86_64'
    $configure = Get-KdeConfigureArguments 'Protocols' $source $build `
        $plasmaWaylandProtocolsStage
    & $cmake @configure '-DBUILD_TESTING=OFF'
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $build --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --install $build --prefix ([IO.Path]::GetFullPath($plasmaWaylandProtocolsStage))
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $config = Join-Path $plasmaWaylandProtocolsStage `
        'share/cmake/PlasmaWaylandProtocols/PlasmaWaylandProtocolsConfig.cmake'
    if (-not (Test-Path -LiteralPath $config -PathType Leaf)) {
        throw "PlasmaWaylandProtocols config was not installed: $config"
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

function Copy-FileIfChanged([string]$Source, [string]$Destination) {
    if (Test-Path -LiteralPath $Destination -PathType Leaf) {
        $sourceHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $Source).Hash
        $destinationHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $Destination).Hash
        if ($sourceHash -eq $destinationHash) { return }
    }
    $directory = Split-Path -Parent $Destination
    if ($directory) { New-Item -ItemType Directory -Force -Path $directory | Out-Null }
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}

function Set-TextIfChanged([string]$Path, [string]$Text) {
    $normalized = $Text.Replace("`r`n", "`n")
    if (Test-Path -LiteralPath $Path -PathType Leaf) {
        $existing = [IO.File]::ReadAllText($Path).Replace("`r`n", "`n")
        if ($existing -eq $normalized) { return }
    }
    $directory = Split-Path -Parent $Path
    if ($directory) { New-Item -ItemType Directory -Force -Path $directory | Out-Null }
    [IO.File]::WriteAllText($Path, $normalized,
        (New-Object System.Text.UTF8Encoding($false)))
}

function Build-TargetCanberraMini {
    $cxx = Get-ExistingCxxStage
    $target = $pin.target
    $resourceDir = (& $clang '-print-resource-dir').Trim()
    $resourceIncludeLong = Join-Path $resourceDir 'include'
    $resourceInclude = (& cmd.exe /d /c "for %I in (`"$resourceIncludeLong`") do @echo %~sI").Trim()
    if (-not (Test-Path -LiteralPath (Join-Path $resourceInclude 'stddef.h') -PathType Leaf)) {
        $resourceInclude = $resourceIncludeLong
    }
    $resourceInclude = $resourceInclude.Replace('\','/')
    $llvmAr = Join-Path $llvmRoot 'llvm-ar.exe'
    if (-not (Test-Path -LiteralPath $llvmAr -PathType Leaf)) {
        throw "Target archiver is missing: $llvmAr"
    }
    $buildDir = [IO.Path]::GetFullPath('build/canberra-mini-target')
    New-Item -ItemType Directory -Force -Path $buildDir | Out-Null
    $includeDir = [IO.Path]::GetFullPath('third_party/libcanberra-mini/include')
    $source = [IO.Path]::GetFullPath('third_party/libcanberra-mini/canberra.c')
    $header = [IO.Path]::GetFullPath('third_party/libcanberra-mini/include/canberra.h')
    $object = Join-Path $buildDir 'canberra.o'
    $archive = Join-Path $buildDir 'libcanberra.a'
    $needsBuild = -not (Test-Path -LiteralPath $archive -PathType Leaf)
    if (-not $needsBuild) {
        $archiveTime = (Get-Item -LiteralPath $archive).LastWriteTimeUtc
        if ((Get-Item -LiteralPath $source).LastWriteTimeUtc -gt $archiveTime -or
            (Get-Item -LiteralPath $header).LastWriteTimeUtc -gt $archiveTime) {
            $needsBuild = $true
        }
    }
    if ($needsBuild) {
        $targetFlags = @(
            "--target=$target", '-nostdinc',
            '-isystem', $cxx.MlibcInclude, '-isystem', $cxx.UapiInclude,
            '-idirafter', $resourceInclude, '-fPIC', '-O2'
        )
        & $clang @targetFlags "-I$includeDir" '-c' $source '-o' $object | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw 'Compiling the target minimal libcanberra failed.'
        }
        & $llvmAr rcs $archive $object | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw 'Archiving the target minimal libcanberra failed.'
        }
    }
    return [pscustomobject]@{
        Library = $archive.Replace('\','/')
        IncludeDir = $includeDir.Replace('\','/')
    }
}

function Stage-TargetMiniLibraries {
    $cxx = Get-ExistingCxxStage
    $target = $pin.target
    $resourceDir = (& $clang '-print-resource-dir').Trim()
    $resourceIncludeLong = Join-Path $resourceDir 'include'
    $resourceInclude = (& cmd.exe /d /c "for %I in (`"$resourceIncludeLong`") do @echo %~sI").Trim()
    if (-not (Test-Path -LiteralPath (Join-Path $resourceInclude 'stddef.h') -PathType Leaf)) {
        $resourceInclude = $resourceIncludeLong
    }
    $resourceInclude = $resourceInclude.Replace('\','/')
    $llvmAr = Join-Path $llvmRoot 'llvm-ar.exe'
    if (-not (Test-Path -LiteralPath $llvmAr -PathType Leaf)) {
        throw "Target archiver is missing: $llvmAr"
    }
    $miniBuild = [IO.Path]::GetFullPath('build/kde-mini-target')
    New-Item -ItemType Directory -Force -Path $miniBuild | Out-Null
    $stage = [IO.Path]::GetFullPath($FrameworksStage)
    $prefix = $stage.Replace('\','/')
    $targetFlags = @(
        "--target=$target", '-nostdinc',
        '-isystem', $cxx.MlibcInclude, '-isystem', $cxx.UapiInclude,
        '-idirafter', $resourceInclude, '-fPIC', '-O2'
    )

    $mountSource = [IO.Path]::GetFullPath('third_party/libmount-mini/libmount.c')
    $mountHeader = [IO.Path]::GetFullPath('third_party/libmount-mini/include/libmount/libmount.h')
    $mountObject = Join-Path $miniBuild 'libmount.o'
    $mountArchive = Join-Path $miniBuild 'libmount.a'
    $mountNeedsBuild = -not (Test-Path -LiteralPath $mountArchive -PathType Leaf)
    if (-not $mountNeedsBuild) {
        $archiveTime = (Get-Item -LiteralPath $mountArchive).LastWriteTimeUtc
        if ((Get-Item -LiteralPath $mountSource).LastWriteTimeUtc -gt $archiveTime -or
            (Get-Item -LiteralPath $mountHeader).LastWriteTimeUtc -gt $archiveTime) {
            $mountNeedsBuild = $true
        }
    }
    if ($mountNeedsBuild) {
        & $clang @targetFlags '-Ithird_party/libmount-mini/include' `
            -c $mountSource -o $mountObject
        if ($LASTEXITCODE -ne 0) { throw 'Compiling the target minimal libmount failed.' }
        & $llvmAr rcs $mountArchive $mountObject
        if ($LASTEXITCODE -ne 0) { throw 'Archiving the target minimal libmount failed.' }
    }
    Copy-FileIfChanged $mountArchive (Join-Path $stage 'lib/libmount.a')
    Copy-FileIfChanged $mountHeader (Join-Path $stage 'include/libmount/libmount.h')
    Set-TextIfChanged (Join-Path $stage 'lib/pkgconfig/mount.pc') @"
prefix=$prefix
exec_prefix=$prefix
libdir=$prefix/lib
includedir=$prefix/include

Name: mount
Description: minimal libmount compatibility subset for the OS Linux ABI
Version: 2.39.0
Libs: -L$prefix/lib -lmount
Cflags: -I$prefix/include -I$prefix/include/libmount
"@

    $intlSource = [IO.Path]::GetFullPath('third_party/libintl-mini/libintl.c')
    $intlHeader = [IO.Path]::GetFullPath('third_party/libintl-mini/include/libintl.h')
    $intlObject = Join-Path $miniBuild 'libintl.o'
    $intlArchive = Join-Path $miniBuild 'libintl.a'
    $intlNeedsBuild = -not (Test-Path -LiteralPath $intlArchive -PathType Leaf)
    if (-not $intlNeedsBuild) {
        $archiveTime = (Get-Item -LiteralPath $intlArchive).LastWriteTimeUtc
        if ((Get-Item -LiteralPath $intlSource).LastWriteTimeUtc -gt $archiveTime -or
            (Get-Item -LiteralPath $intlHeader).LastWriteTimeUtc -gt $archiveTime) {
            $intlNeedsBuild = $true
        }
    }
    if ($intlNeedsBuild) {
        & $clang @targetFlags '-Ithird_party/libintl-mini/include' `
            -c $intlSource -o $intlObject
        if ($LASTEXITCODE -ne 0) { throw 'Compiling the target minimal libintl failed.' }
        & $llvmAr rcs $intlArchive $intlObject
        if ($LASTEXITCODE -ne 0) { throw 'Archiving the target minimal libintl failed.' }
    }
    Copy-FileIfChanged $intlArchive (Join-Path $stage 'lib/libintl.a')
    Copy-FileIfChanged $intlHeader (Join-Path $stage 'include/libintl.h')
    Set-TextIfChanged (Join-Path $stage 'lib/pkgconfig/libintl.pc') @"
prefix=$prefix
exec_prefix=$prefix
libdir=$prefix/lib
includedir=$prefix/include

Name: libintl
Description: minimal libintl compatibility subset for the OS Linux ABI
Version: 0.26
Libs: -L$prefix/lib -lintl
Cflags: -I$prefix/include
"@
}

function Disable-KConfigCompilerIostream {
    # The target libc++ lacks localization, so iostreams in the KConfig
    # compiler's diagnostic paths are unavailable. Convert those diagnostics
    # to QTextStream before configuring KConfig.
    $sourceRoot = 'build/kde-src/kf6/kconfig'
    $modified = 0
    foreach ($file in Get-ChildItem -LiteralPath $sourceRoot -Recurse -File -Include '*.cpp', '*.h') {
        $content = [IO.File]::ReadAllText($file.FullName)
        if (-not ($content.Contains('std::cerr') -or $content.Contains('std::cout') -or
                $content.Contains('std::endl') -or $content.Contains('#include <iostream>'))) {
            continue
        }
        $content = $content.Replace("`r`n", "`n")
        if ($content.Contains('#include <iostream>')) {
            $content = $content.Replace("#include <iostream>`n",
                "#include <QTextStream>`n#include <cstdio>`n")
        } else {
            $content = "#include <QTextStream>`n#include <cstdio>`n" + $content
        }
        $content = $content.Replace('std::cerr', 'QTextStream(stderr)')
        $content = $content.Replace('std::cout', 'QTextStream(stdout)')
        $content = $content.Replace('std::endl', 'Qt::endl')
        [IO.File]::WriteAllText($file.FullName, $content,
            (New-Object System.Text.UTF8Encoding($false)))
        ++$modified
    }
    if ($modified -gt 0) {
        Write-Output "Patched $modified KConfig source files off iostreams."
    }
}

function Disable-KPackageToolIostream {
    $path = [IO.Path]::GetFullPath(
        'build/kde-src/kf6/kpackage/src/kpackagetool/kpackagetool.cpp')
    $content = [IO.File]::ReadAllText($path)
    if (-not ($content.Contains('std::cout') -or $content.Contains('#include <iostream>'))) {
        return
    }
    $content = $content.Replace("`r`n", "`n")
    $content = $content.Replace(
        "#include <iomanip>`n#include <iostream>`n",
        "#include <QTextStream>`n#include <cstdio>`n")
    $content = $content.Replace('std::cout', '*cout')
    $content = $content.Replace('std::setw(', 'qSetFieldWidth(')
    $content = $content.Replace("std::setfill('-')", "qSetPadChar(QLatin1Char('-'))")
    $content = $content.Replace("std::setfill(' ')", "qSetPadChar(QLatin1Char(' '))")
    $content = $content.Replace('std::endl', 'Qt::endl')
    if ($content.Contains('std::cout') -or $content.Contains('std::setw') -or
        $content.Contains('std::setfill') -or $content.Contains('std::endl')) {
        throw "KPackage tool iostream conversion was incomplete: $path"
    }
    [IO.File]::WriteAllText($path, $content,
        (New-Object System.Text.UTF8Encoding($false)))
}

function Apply-KF6HolidaysPlanParserPatch {
    $source = [IO.Path]::GetFullPath('build/kde-src/kf6/kholidays')
    $patch = [IO.Path]::GetFullPath(
        'patches/kf6/kholidays-disable-plan2-parser.patch')
    if (-not (Test-Path -LiteralPath $patch -PathType Leaf)) {
        throw "KF6Holidays parser patch is missing: $patch"
    }
    $driver = Join-Path $source 'src/parsers/plan2/holidayparserdriverplan.cpp'
    $cmake = Join-Path $source 'src/CMakeLists.txt'
    $driverText = [IO.File]::ReadAllText($driver)
    $cmakeText = [IO.File]::ReadAllText($cmake)
    if ($driverText.Contains('The plan2 holiday parser is unavailable in the OS libc++ target') -and
        -not $cmakeText.Contains('bison_target(')) {
        return
    }
    & $git -C $source apply $patch
    if ($LASTEXITCODE -ne 0) {
        throw "Applying KF6Holidays parser patch failed: $patch"
    }
}

function Apply-KNightTimeCompatPatch {
    $source = [IO.Path]::GetFullPath('build/kde-src/knighttime')
    $patch = [IO.Path]::GetFullPath('patches/kde/knighttime-skip-daemon.patch')
    if (-not (Test-Path -LiteralPath $patch -PathType Leaf)) {
        throw "KNightTime compatibility patch is missing: $patch"
    }
    $cmake = Join-Path $source 'src/CMakeLists.txt'
    if ([IO.File]::ReadAllText($cmake).Contains('KDE_OS_SKIP_KNIGHTTIMED')) {
        return
    }
    & $git -C $source apply $patch
    if ($LASTEXITCODE -ne 0) {
        throw "Applying KNightTime compatibility patch failed: $patch"
    }
}

function Build-HostQtWaylandScannerKde {
    $source = Join-Path $kwinSource 'src/wayland/tools'
    $build = 'build/kde-host-tools/qtwaylandscanner-kde'
    $hostClang = Join-Path $qtHostPath 'bin/clang.exe'
    $hostClangxx = Join-Path $qtHostPath 'bin/clang++.exe'
    if (-not (Test-Path -LiteralPath $hostClangxx -PathType Leaf)) {
        throw "Host Clang++ required for qtwaylandscanner_kde is missing: $hostClangxx"
    }
    $hostPrefix = [IO.Path]::GetFullPath($qtHostPath).Replace('\', '/')
    $ecmDir = [IO.Path]::GetFullPath(
        (Join-Path $FrameworksStage 'share/ECM/cmake')).Replace('\', '/')
    New-Item -ItemType Directory -Force -Path $build | Out-Null
    $configureLog = Join-Path $build 'configure.log'
    & $cmake -S $source -B $build -G Ninja '-DCMAKE_BUILD_TYPE=Release' `
        "-DCMAKE_CXX_COMPILER=$($hostClangxx.Replace('\', '/'))" `
        "-DCMAKE_C_COMPILER=$($hostClang.Replace('\', '/'))" `
        "-DCMAKE_PREFIX_PATH=$hostPrefix" "-DECM_DIR=$ecmDir" 2>&1 |
        Tee-Object -FilePath $configureLog | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Host qtwaylandscanner_kde configure failed; see $configureLog"
    }
    $buildLog = Join-Path $build 'build.log'
    & $cmake --build $build --target qtwaylandscanner_kde --parallel $Jobs 2>&1 |
        Tee-Object -FilePath $buildLog | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Host qtwaylandscanner_kde build failed; see $buildLog"
    }
    $scanner = Get-ChildItem -LiteralPath $build -Recurse -File `
        -Filter 'qtwaylandscanner_kde.exe' | Select-Object -First 1
    if (-not $scanner) {
        throw 'Host qtwaylandscanner_kde executable was not produced'
    }
    return $scanner.FullName.Replace('\', '/')
}

function Apply-KGlobalAccelDNoKioPatch {
    $rootCmake = Join-Path $kglobalacceldSource 'CMakeLists.txt'
    $srcCmake = Join-Path $kglobalacceldSource 'src/CMakeLists.txt'
    $component = Join-Path $kglobalacceldSource 'src/kserviceactioncomponent.cpp'
    $encoding = New-Object System.Text.UTF8Encoding($false)

    $rootText = [IO.File]::ReadAllText($rootCmake).Replace("`r`n", "`n")
    $rootText = [regex]::Replace($rootText,
        '(?m)^[ \t]*find_package\(KF6KIO [^\r\n]*\r?\n', '')
    $rootText = [regex]::Replace($rootText,
        '(?m)^[ \t]*find_package\(KF6JobWidgets [^\r\n]*\r?\n', '')
    [IO.File]::WriteAllText($rootCmake, $rootText, $encoding)

    $srcText = [IO.File]::ReadAllText($srcCmake).Replace("`r`n", "`n")
    $srcText = [regex]::Replace($srcText,
        '(?m)^[ \t]*KF6::KIOGui[ \t]*\r?\n', '')
    $srcText = [regex]::Replace($srcText,
        '(?m)^[ \t]*KF6::JobWidgets[ \t]*\r?\n', '')
    [IO.File]::WriteAllText($srcCmake, $srcText, $encoding)

    $text = [IO.File]::ReadAllText($component).Replace("`r`n", "`n")
    $text = [regex]::Replace($text,
        '(?m)^#include <KIO/ApplicationLauncherJob>\r?\n', '')
    $text = [regex]::Replace($text,
        '(?m)^#include <KIO/UntrustedProgramHandlerInterface>\r?\n', '')
    $text = [regex]::Replace($text,
        '(?m)^#include <KNotificationJobUiDelegate>\r?\n', '')

    $classStart = $text.IndexOf('class UntrustedProgramHandler')
    if ($classStart -ge 0) {
        $classEnd = $text.IndexOf('QString makeUniqueName', $classStart)
        if ($classEnd -lt 0) {
            throw "KGlobalAccelD UntrustedProgramHandler block was not terminated in $component"
        }
        $text = $text.Substring(0, $classStart) + $text.Substring($classEnd)
    }

    $functionStart = $text.IndexOf('void KServiceActionComponent::emitGlobalShortcutEvent')
    $functionEnd = $text.IndexOf('bool KServiceActionComponent::cleanUp', $functionStart)
    if ($functionStart -lt 0 -or $functionEnd -lt 0) {
        throw "KGlobalAccelD KServiceActionComponent launch path was not found in $component"
    }
    $replacement = @'
void KServiceActionComponent::emitGlobalShortcutEvent(const GlobalShortcut &shortcut, ShortcutKeyState state)
{
    (void)shortcut;
    if (state != ShortcutKeyState::Pressed) {
        return;
    }
    qCWarning(KGLOBALACCELD) << "KService action launching is skipped because KIO is not available in this build";
}

'@
    $text = $text.Substring(0, $functionStart) + $replacement +
        $text.Substring($functionEnd)
    [IO.File]::WriteAllText($component, $text, $encoding)
}

function Apply-KWinOptionalLibcapPatch {
    $encoding = New-Object System.Text.UTF8Encoding($false)
    $rootCmake = Join-Path $kwinSource 'CMakeLists.txt'
    $rootText = [IO.File]::ReadAllText($rootCmake).Replace("`r`n", "`n")
    $rootText = [regex]::Replace($rootText,
        '(?m)^([ \t]*PURPOSE "Needed for setting CAP_SYS_NICE on kwin_wayland\."\n[ \t]*TYPE )REQUIRED([ \t]*\n)',
        '$1OPTIONAL$2')
    [IO.File]::WriteAllText($rootCmake, $rootText, $encoding)

    $srcCmake = Join-Path $kwinSource 'src/CMakeLists.txt'
    $srcText = [IO.File]::ReadAllText($srcCmake).Replace("`r`n", "`n")
    if ($srcText -notmatch 'CMAKE_SYSTEM_NAME MATCHES "Linux" AND Libcap_FOUND') {
        $pattern = '(?s)if\(CMAKE_SYSTEM_NAME MATCHES "Linux"\)(\s*install\(\s*CODE "execute_process\(\s*COMMAND \$\{SETCAP_EXECUTABLE\})'
        $updated = [regex]::Replace($srcText, $pattern,
            'if(CMAKE_SYSTEM_NAME MATCHES "Linux" AND Libcap_FOUND)$1', 1)
        if ($updated -eq $srcText) {
            throw "KWin Libcap install block was not found in $srcCmake"
        }
        [IO.File]::WriteAllText($srcCmake, $updated, $encoding)
    }
}

function Apply-KF6KioNoSslPatch {
    $root = 'build/kde-src/kf6/kio'
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    $coreCmake = Join-Path $root 'src/core/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($coreCmake).Replace("`r`n", "`n")
    $text = $text.Replace("  ksslcertificatemanager.cpp`n  ksslerroruidata.cpp`n",
        "  # OS build: KIO SSL sources disabled (QtNetwork built without TLS)`n")
    [IO.File]::WriteAllText($coreCmake, $text, $utf8)

    $srcCmake = Join-Path $root 'src/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($srcCmake).Replace("`r`n", "`n")
    $text = $text.Replace('add_subdirectory(kssld)',
        '# OS build: kssld disabled (QtNetwork built without TLS)')
    [IO.File]::WriteAllText($srcCmake, $text, $utf8)

    $workersCmake = Join-Path $root 'src/kioworkers/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($workersCmake).Replace("`r`n", "`n")
    $text = $text.Replace('add_subdirectory( ftp )',
        '# OS build: ftp worker disabled (QtNetwork built without TLS)')
    $text = $text.Replace('add_subdirectory( http )',
        '# OS build: http worker disabled (QtNetwork built without TLS)')
    [IO.File]::WriteAllText($workersCmake, $text, $utf8)

    $widgetsCmake = Join-Path $root 'src/widgets/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($widgetsCmake).Replace("`r`n", "`n")
    $text = $text.Replace("  ksslcertificatebox.cpp`n  ksslinfodialog.cpp`n",
        "  # OS build: KIO SSL widgets disabled (QtNetwork built without TLS)`n")
    $text = $text.Replace("  sslui.cpp`n", '')
    [IO.File]::WriteAllText($widgetsCmake, $text, $utf8)

    $handler = Join-Path $root 'src/widgets/widgetsaskuseractionhandler.cpp'
    $text = [IO.File]::ReadAllText($handler).Replace("`r`n", "`n")
    $text = $text.Replace("#include <KSslInfoDialog>`n", '')
    if (-not $text.Contains('OS build: KIO SSL details dialog disabled')) {
        $startMarker = 'void KIO::WidgetsAskUserActionHandler::showSslDetails(const QVariantMap &sslErrorData, QWidget *parentWidget)'
        $mocMarker = '#include "moc_widgetsaskuseractionhandler.cpp"'
        $start = $text.IndexOf($startMarker)
        $moc = if ($start -ge 0) { $text.IndexOf($mocMarker, $start) } else { -1 }
        if ($start -ge 0 -and $moc -gt $start) {
            $replacement = @'
void KIO::WidgetsAskUserActionHandler::showSslDetails(const QVariantMap &sslErrorData, QWidget *parentWidget)
{
    // OS build: KIO SSL details dialog disabled (QtNetwork built without TLS)
    auto *dialog = new KMessageDialog(KMessageDialog::Information,
        i18n("Detailed server certificate information is not available."),
        parentWidget);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setCaption(i18n("Server Authentication"));
    dialog->setButtons(KStandardGuiItem::ok());
    QObject::connect(dialog, &KMessageDialog::finished, this, [this, sslErrorData, parentWidget]() {
        askIgnoreSslErrors(sslErrorData, parentWidget);
    });
    dialog->show();
}

'@
            $text = $text.Substring(0, $start) + $replacement + $text.Substring($moc)
        }
    }
    [IO.File]::WriteAllText($handler, $text, $utf8)

    $jobUi = Join-Path $root 'src/widgets/jobuidelegate.cpp'
    $text = [IO.File]::ReadAllText($jobUi).Replace("`r`n", "`n")
    $text = $text.Replace("#include <ksslinfodialog.h>`n", '')
    [IO.File]::WriteAllText($jobUi, $text, $utf8)
}

function Apply-LibKSysGuardNoIostreamPatch {
    $path = 'build/kde-src/libksysguard/processcore/identifytool/main.cpp'
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    if ($text.Contains('std::cout')) {
        $text = $text.Replace('#include <iostream>',
            "#include <cstdio>`n#include <QTextStream>")
        if (-not $text.Contains('QTextStream out(stdout);')) {
            $text = $text.Replace("    QCoreApplication app(argc, argv);`n",
                "    QCoreApplication app(argc, argv);`n    QTextStream out(stdout);`n")
        }
        $text = $text.Replace('std::cout <<', 'out <<')
        $text = $text.Replace('.toStdString()', '')
        $text = $text.Replace('std::endl', 'Qt::endl')
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-LibKSysGuardOptionalDepsPatch {
    $path = 'build/kde-src/libksysguard/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    $text = $text -replace '(?s)(set_package_properties\(NL PROPERTIES\s+TYPE )REQUIRED', '${1}RECOMMENDED'
    $text = $text -replace '(?s)(set_package_properties\(Sensors PROPERTIES\s+TYPE )REQUIRED', '${1}RECOMMENDED'
    [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
}

function Apply-PlasmaIntegrationNoX11Patch {
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    $cpp = 'build/kde-src/plasma-integration/qt6/src/platformtheme/kdeplatformtheme.cpp'
    $text = [IO.File]::ReadAllText($cpp).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: X11 optional')) {
        $text = $text.Replace("#include `"x11integration.h`"`n",
            "// OS build: X11 optional`n#if WITH_X11`n#include `"x11integration.h`"`n#endif`n")
        [IO.File]::WriteAllText($cpp, $text, $utf8)
    }

    $header = 'build/kde-src/plasma-integration/qt6/src/platformtheme/kdeplatformtheme.h'
    $text = [IO.File]::ReadAllText($header).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: X11 optional')) {
        $text = $text.Replace("#include <QKeySequence>`n",
            "#include <QKeySequence>`n`n#include <config-platformtheme.h>`n// OS build: X11 optional`n")
        $text = $text.Replace("class X11Integration;`n",
            "#if WITH_X11`nclass X11Integration;`n#endif`n")
        $text = $text.Replace("    QScopedPointer<X11Integration> m_x11Integration;`n",
            "#if WITH_X11`n    QScopedPointer<X11Integration> m_x11Integration;`n#endif`n")
        [IO.File]::WriteAllText($header, $text, $utf8)
    }
}

function Apply-PlasmaWorkspaceReducedDepsPatch {
    $root = 'build/kde-src/plasma-workspace'
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    $top = Join-Path $root 'CMakeLists.txt'
    $text = [IO.File]::ReadAllText($top).Replace("`r`n", "`n")
    $text = $text -replace '(?s)(set_package_properties\(QALCULATE PROPERTIES\s+DESCRIPTION "A library for calculations, used in runners/calculator"\s+TYPE )REQUIRED', '${1}OPTIONAL'
    $text = $text -replace '(?s)(set_package_properties\(ICU\s+PROPERTIES DESCRIPTION "Unicode and Globalization support for software applications"\s+TYPE )REQUIRED', '${1}OPTIONAL'
    $text = $text.Replace('find_package(Union ${PROJECT_DEP_VERSION} CONFIG REQUIRED)',
        'find_package(Union ${PROJECT_DEP_VERSION} CONFIG)')
    if (-not $text.Contains('# OS build: skip xembed-sni-proxy without X11')) {
        $text = $text.Replace('ecm_optional_add_subdirectory(xembed-sni-proxy)',
            "# OS build: skip xembed-sni-proxy without X11`nif (WITH_X11)`n    ecm_optional_add_subdirectory(xembed-sni-proxy)`nendif()")
    }
    [IO.File]::WriteAllText($top, $text, $utf8)

    $kcms = Join-Path $root 'kcms/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($kcms).Replace("`r`n", "`n")
    if (-not $text.Contains('# OS build: style KCM requires Union')) {
        $text = $text.Replace('add_subdirectory(style)',
            "# OS build: style KCM requires Union`nif (Union_FOUND)`n    add_subdirectory(style)`nendif()")
        [IO.File]::WriteAllText($kcms, $text, $utf8)
    }
    $text = [IO.File]::ReadAllText($kcms).Replace("`r`n", "`n")
    if (-not $text.Contains('# OS build: Users KCM requires libxcrypt')) {
        $text = $text.Replace('add_subdirectory(users)',
            "# OS build: Users KCM requires libxcrypt`nif(libxcrypt_FOUND)`n    add_subdirectory(users)`nendif()")
        [IO.File]::WriteAllText($kcms, $text, $utf8)
    }

    $lookandfeelTool = Join-Path $root 'kcms/lookandfeel/tool/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($lookandfeelTool).Replace("`r`n", "`n")
    if (-not $text.Contains('# OS build: host cannot create target symlinks')) {
        $text = $text.Replace(
            "ADD_CUSTOM_TARGET(plasma-apply-lookandfeel_link ALL`n                  COMMAND `${CMAKE_COMMAND} -E create_symlink `${KDE_INSTALL_FULL_BINDIR}/plasma-apply-lookandfeel `${CMAKE_CURRENT_BINARY_DIR}/lookandfeeltool)`ninstall( FILES `${CMAKE_CURRENT_BINARY_DIR}/lookandfeeltool DESTINATION `${KDE_INSTALL_FULL_BINDIR}/ )",
            "# OS build: host cannot create target symlinks; install a binary copy alias instead.`nADD_CUSTOM_TARGET(plasma-apply-lookandfeel_link ALL`n                  COMMAND `${CMAKE_COMMAND} -E copy_if_different `$<TARGET_FILE:plasma-apply-lookandfeel> `${CMAKE_CURRENT_BINARY_DIR}/lookandfeeltool`n                  DEPENDS plasma-apply-lookandfeel)`ninstall( PROGRAMS `${CMAKE_CURRENT_BINARY_DIR}/lookandfeeltool DESTINATION `${KDE_INSTALL_FULL_BINDIR}/ )")
        [IO.File]::WriteAllText($lookandfeelTool, $text, $utf8)
    }
    $text = [IO.File]::ReadAllText($lookandfeelTool).Replace("`r`n", "`n")
    $oldAliasInstall = 'install( PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/lookandfeeltool DESTINATION ${KDE_INSTALL_FULL_BINDIR}/ )'
    $newAliasInstall = 'install( PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/lookandfeeltool DESTINATION ${KDE_INSTALL_BINDIR} )'
    if ($text.Contains($oldAliasInstall)) {
        $text = $text.Replace($oldAliasInstall, $newAliasInstall)
        [IO.File]::WriteAllText($lookandfeelTool, $text, $utf8)
    }
}

function Apply-PlasmaWorkspaceNoIostreamPatch {
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    foreach ($path in @(
        'build/kde-src/plasma-workspace/libkworkspace/sessionmanagement.cpp',
        'build/kde-src/plasma-workspace/libkworkspace/sessionmanagementbackend.cpp'
    )) {
        $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
        if ($text.Contains('std::cout')) {
            $text = $text.Replace('#include <iostream>', '#include <QDebug>')
            $text = $text.Replace('std::cout << "show logout screen " << std::endl;', 'qDebug() << "show logout screen ";')
            foreach ($word in @('shutdown', 'reboot', 'suspend', 'hybridSuspend', 'hibernate', 'suspendThenHibernate')) {
                $text = $text.Replace("std::cout << `"$word`" << std::endl;", "qDebug() << `"$word`";")
            }
            [IO.File]::WriteAllText($path, $text, $utf8)
        }
    }

    $krunner = 'build/kde-src/plasma-workspace/krunner/main.cpp'
    $text = [IO.File]::ReadAllText($krunner).Replace("`r`n", "`n")
    if ($text.Contains('std::cout')) {
        $text = $text.Replace('#include <iostream>', '#include <cstdio>')
        $text = $text.Replace('std::cout << qPrintable(headline) << std::endl << qPrintable(separator) << std::endl;',
            'std::printf("%s\n%s\n", qPrintable(headline), qPrintable(separator));')
        $text = $text.Replace('std::cout << qPrintable(data.name()) << ": " << qPrintable(data.pluginId()) << std::endl;',
            'std::printf("%s: %s\n", qPrintable(data.name()), qPrintable(data.pluginId()));')
        [IO.File]::WriteAllText($krunner, $text, $utf8)
    }

    $lnftool = 'build/kde-src/plasma-workspace/kcms/lookandfeel/tool/lnftool.cpp'
    $text = [IO.File]::ReadAllText($lnftool).Replace("`r`n", "`n")
    if ($text.Contains('std::cout')) {
        $text = $text.Replace('#include <iostream>', '#include <cstdio>')
        $text = $text.Replace('std::cout << data.pluginId().toStdString() << std::endl;',
            'std::printf("%s\n", data.pluginId().toUtf8().constData());')
        $text = $text.Replace('std::cout << "Absolute path to theme passed in, set that" << std::endl;',
            'std::printf("Absolute path to theme passed in, set that\n");')
        $text = $text.Replace('std::cout << "Unable to find the theme named " << requestedTheme.toStdString() << std::endl;',
            'std::printf("Unable to find the theme named %s\n", requestedTheme.toUtf8().constData());')
        [IO.File]::WriteAllText($lnftool, $text, $utf8)
    }

    foreach ($path in @(
        'build/kde-src/plasma-workspace/libnotificationmanager/kconf_update/plasma6.4-migrate-fullscreen-notifications-to-dnd.cpp',
        'build/kde-src/plasma-workspace/shell/kconf_update/plasmashell-6.0-keep-default-floating-setting-for-plasma-5-panels.cpp',
        'build/kde-src/plasma-workspace/shell/kconf_update/plasmashell-6.0-keep-custom-position-of-panels.cpp'
    )) {
        $lines = [IO.File]::ReadAllLines($path)
        $kept = @()
        $changed = $false
        foreach ($line in $lines) {
            $trim = $line.TrimStart()
            if ($trim.StartsWith('std::cout') -or $trim.StartsWith('std::cerr') -or
                $trim -eq '#include <iostream>') {
                $changed = $true
                continue
            }
            $kept += $line
        }
        if ($changed) {
            [IO.File]::WriteAllText($path, (($kept -join "`n") + "`n"), $utf8)
        }
    }

    $notifierHost = 'build/kde-src/plasma-workspace/applets/systemtray/statusnotifieritemhost.cpp'
    $text = [IO.File]::ReadAllText($notifierHost).Replace("`r`n", "`n")
    $text = $text.Replace("#include <iostream>`n", '')
    [IO.File]::WriteAllText($notifierHost, $text, $utf8)

    $sqlite = 'build/kde-src/plasma-workspace/runners/bookmarks/fetchsqlite.cpp'
    $text = [IO.File]::ReadAllText($sqlite).Replace("`r`n", "`n")
    if ($text.Contains('std::stringstream')) {
        $text = $text.Replace('#include <sstream>', '#include <functional>')
        $old = @'
    std::stringstream s;
    s << std::this_thread::get_id();
    connection += QString::fromStdString(s.str());
'@
        $new = @'
    connection += QString::number(static_cast<qulonglong>(std::hash<std::thread::id>{}(std::this_thread::get_id())));
'@
        $text = $text.Replace($old.Replace("`r`n", "`n"), $new.Replace("`r`n", "`n"))
        [IO.File]::WriteAllText($sqlite, $text, $utf8)
    }
}

function Apply-PlasmaWorkspaceNightLightNamespacePatch {
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    $cmake = 'build/kde-src/plasma-workspace/kcms/nightlight/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($cmake).Replace("`r`n", "`n")
    if (-not $text.Contains('NAMESPACE ColorCorrect')) {
        $text = $text.Replace("    MODULE_DATA_CLASS_NAME NightLightData`n",
            "    MODULE_DATA_CLASS_NAME NightLightData`n    NAMESPACE ColorCorrect`n")
        [IO.File]::WriteAllText($cmake, $text, $utf8)
    }

    $header = 'build/kde-src/plasma-workspace/kcms/nightlight/kcm.h'
    $text = [IO.File]::ReadAllText($header).Replace("`r`n", "`n")
    $old = "class NightLightData;`n`nnamespace ColorCorrect`n{`n"
    $new = "namespace ColorCorrect`n{`nclass NightLightData;`n"
    if ($text.Contains($old)) {
        $text = $text.Replace($old, $new)
        [IO.File]::WriteAllText($header, $text, $utf8)
    }
}

function Apply-PlasmaWorkspaceNoX11CodePatch {
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    foreach ($path in @(
        'build/kde-src/plasma-workspace/klipper/klipperpopup.cpp',
        'build/kde-src/plasma-workspace/applets/kicker/windowsystem.cpp',
        'build/kde-src/plasma-workspace/applets/kicker/dashboardwindow.cpp',
        'build/kde-src/plasma-workspace/applets/notifications/notificationwindow.cpp',
        'build/kde-src/plasma-workspace/applets/notifications/notificationapplet.cpp'
    )) {
        $lines = [IO.File]::ReadAllLines($path)
        if ($lines -match 'OS build: X11 optional') {
            continue
        }
        $out = New-Object System.Collections.Generic.List[string]
        foreach ($line in $lines) {
            if ($line.TrimStart() -eq '#include <KX11Extras>') {
                $out.Add('// OS build: X11 optional')
                $out.Add('#if defined(HAVE_X11) && HAVE_X11')
                $out.Add($line)
                $out.Add('#endif')
            } elseif ($line.Contains('KX11Extras::')) {
                $out.Add('#if defined(HAVE_X11) && HAVE_X11')
                $out.Add($line)
                $out.Add('#endif')
            } else {
                $out.Add($line)
            }
        }
        [IO.File]::WriteAllText($path, (($out -join "`n") + "`n"), $utf8)
    }

    $virtualDesktop = 'build/kde-src/plasma-workspace/libtaskmanager/virtualdesktopinfo.cpp'
    $text = [IO.File]::ReadAllText($virtualDesktop).Replace("`r`n", "`n")
    if ($text.Contains('#include <KX11Extras>') -or $text.Contains('namespace X11Info')) {
        $text = $text.Replace("#include <KX11Extras>`n", '')
        $x11Info = "namespace X11Info`n{`n[[nodiscard]] inline auto connection()`n{`n    return qGuiApp->nativeInterface<QNativeInterface::QX11Application>()->connection();`n}`n}`n`n"
        $text = $text.Replace($x11Info, '')
        [IO.File]::WriteAllText($virtualDesktop, $text, $utf8)
    }

    $menuImporter = 'build/kde-src/plasma-workspace/appmenu/menuimporter.cpp'
    $text = [IO.File]::ReadAllText($menuImporter).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: X11 optional')) {
        $text = $text.Replace("#include <KWindowInfo>`n",
            "// OS build: X11 optional`n#if defined(HAVE_X11) && HAVE_X11`n#include <KWindowInfo>`n#endif`n")
        $old = @'
    if (KWindowSystem::isPlatformX11()) {
        KWindowInfo info(id, NET::WMWindowType, NET::WM2WindowClass);
        NET::WindowTypes mask = NET::AllTypesMask;
        auto type = info.windowType(mask);

        // Menu can try to register, right click in gimp for example
        if (type != NET::Unknown && (type & (NET::Menu | NET::DropdownMenu | NET::PopupMenu))) {
            return;
        }
        m_windowClasses.insert(id, QString::fromLocal8Bit(info.windowClassClass()));
    }
'@
        $new = @'
    if (KWindowSystem::isPlatformX11()) {
#if defined(HAVE_X11) && HAVE_X11
        KWindowInfo info(id, NET::WMWindowType, NET::WM2WindowClass);
        NET::WindowTypes mask = NET::AllTypesMask;
        auto type = info.windowType(mask);

        // Menu can try to register, right click in gimp for example
        if (type != NET::Unknown && (type & (NET::Menu | NET::DropdownMenu | NET::PopupMenu))) {
            return;
        }
        m_windowClasses.insert(id, QString::fromLocal8Bit(info.windowClassClass()));
#endif
    }
'@
        $text = $text.Replace($old.Replace("`r`n", "`n"), $new.Replace("`r`n", "`n"))
        [IO.File]::WriteAllText($menuImporter, $text, $utf8)
    }

    $portal = 'build/kde-src/plasma-workspace/libnotificationmanager/portal_p.cpp'
    $text = [IO.File]::ReadAllText($portal).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: X11 optional')) {
        $text = $text.Replace("#include <KStartupInfo>`n",
            "// OS build: X11 optional`n#if defined(HAVE_X11) && HAVE_X11`n#include <KStartupInfo>`n#endif`n")
        $old = @'
    } else {
        KStartupInfoId startupId;
        startupId.initId();
        activateWithPlatformData({
            {u"desktop-startup-id"_s, QString::fromUtf8(startupId.id())},
        });
    }
'@
        $new = @'
    } else {
#if defined(HAVE_X11) && HAVE_X11
        KStartupInfoId startupId;
        startupId.initId();
        activateWithPlatformData({
            {u"desktop-startup-id"_s, QString::fromUtf8(startupId.id())},
        });
#endif
    }
'@
        $text = $text.Replace($old.Replace("`r`n", "`n"), $new.Replace("`r`n", "`n"))
        [IO.File]::WriteAllText($portal, $text, $utf8)
    }

    $server = 'build/kde-src/plasma-workspace/libnotificationmanager/server.cpp'
    $text = [IO.File]::ReadAllText($server).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: X11 optional')) {
        $text = $text.Replace("#include <KStartupInfo>`n",
            "// OS build: X11 optional`n#if defined(HAVE_X11) && HAVE_X11`n#include <KStartupInfo>`n#endif`n")
        $old = @'
    } else {
        KStartupInfoId startupId;
        startupId.initId();

        Q_EMIT d->ActivationToken(notificationId, QString::fromUtf8(startupId.id()));

        Q_EMIT d->ActionInvoked(notificationId, actionName);
        if (behavior & Notifications::Close) {
            Q_EMIT d->CloseNotification(notificationId);
        }
    }
'@
        $new = @'
    } else {
#if defined(HAVE_X11) && HAVE_X11
        KStartupInfoId startupId;
        startupId.initId();

        Q_EMIT d->ActivationToken(notificationId, QString::fromUtf8(startupId.id()));

        Q_EMIT d->ActionInvoked(notificationId, actionName);
        if (behavior & Notifications::Close) {
            Q_EMIT d->CloseNotification(notificationId);
        }
#endif
    }
'@
        $text = $text.Replace($old.Replace("`r`n", "`n"), $new.Replace("`r`n", "`n"))
        [IO.File]::WriteAllText($server, $text, $utf8)
    }

    foreach ($path in @(
        'build/kde-src/plasma-workspace/klipper/klipperpopup.cpp',
        'build/kde-src/plasma-workspace/applets/kicker/windowsystem.cpp',
        'build/kde-src/plasma-workspace/applets/kicker/dashboardwindow.cpp',
        'build/kde-src/plasma-workspace/applets/notifications/notificationwindow.cpp',
        'build/kde-src/plasma-workspace/applets/notifications/notificationapplet.cpp',
        'build/kde-src/plasma-workspace/appmenu/menuimporter.cpp',
        'build/kde-src/plasma-workspace/libnotificationmanager/portal_p.cpp',
        'build/kde-src/plasma-workspace/libnotificationmanager/server.cpp'
    )) {
        $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
        if ($text.Contains('// OS build: X11 optional')) {
            $updated = $text.Replace('#if HAVE_X11', '#if defined(HAVE_X11) && HAVE_X11')
            if ($updated -ne $text) {
                [IO.File]::WriteAllText($path, $updated, $utf8)
            }
        }
    }

    $solidUiServer = 'build/kde-src/plasma-workspace/soliduiserver/soliduiserver.cpp'
    $text = [IO.File]::ReadAllText($solidUiServer).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: X11 optional')) {
        $text = $text.Replace("#include <KUserTimestamp>`n",
            "// OS build: X11 optional`n#if defined(HAVE_X11) && HAVE_X11`n#include <KUserTimestamp>`n#endif`n")
        $text = $text.Replace("    KUserTimestamp::updateUserTimestamp();`n",
            "#if defined(HAVE_X11) && HAVE_X11`n    KUserTimestamp::updateUserTimestamp();`n#endif`n")
        [IO.File]::WriteAllText($solidUiServer, $text, $utf8)
    }

    $appmenuHeader = 'build/kde-src/plasma-workspace/appmenu/appmenu.h'
    $text = [IO.File]::ReadAllText($appmenuHeader).Replace("`r`n", "`n")
    $updated = $text.Replace('#ifdef HAVE_X11', '#if defined(HAVE_X11) && HAVE_X11')
    if ($updated -ne $text) {
        [IO.File]::WriteAllText($appmenuHeader, $updated, $utf8)
    }

    $urlgrabber = 'build/kde-src/plasma-workspace/klipper/urlgrabber.cpp'
    $text = [IO.File]::ReadAllText($urlgrabber).Replace("`r`n", "`n")
    $updated = $text.Replace("#include <netwm.h>`n", '')
    if ($updated -ne $text) {
        [IO.File]::WriteAllText($urlgrabber, $updated, $utf8)
    }

    $desktopView = 'build/kde-src/plasma-workspace/shell/desktopview.cpp'
    $text = [IO.File]::ReadAllText($desktopView).Replace("`r`n", "`n")
    $updated = $text.Replace("#include <KStartupInfo>`n", '')
    if ($updated -ne $text) {
        [IO.File]::WriteAllText($desktopView, $updated, $utf8)
    }
}

function Apply-PlasmaWorkspaceNoX11LinksPatch {
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    $logout = 'build/kde-src/plasma-workspace/logout-greeter/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($logout).Replace("`r`n", "`n")
    if (-not $text.Contains('# OS build: X11 is optional')) {
        $text = $text.Replace("    X11::X11`n", '')
        $text = $text.TrimEnd() + "`n`n# OS build: X11 is optional`nif (HAVE_X11)`n    target_link_libraries(ksmserver-logout-greeter X11::X11)`nendif()`n"
        [IO.File]::WriteAllText($logout, $text, $utf8)
    }

    $colors = 'build/kde-src/plasma-workspace/kcms/colors/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($colors).Replace("`r`n", "`n")
    if (-not $text.Contains('# OS build: X11 is optional')) {
        $text = $text.Replace("    X11::X11`n", '')
        $text = $text.TrimEnd() + "`n`n# OS build: X11 is optional`nif (HAVE_X11)`n    target_link_libraries(plasma-apply-colorscheme X11::X11)`n    target_link_libraries(plasma_accentcolor_service X11::X11)`nendif()`n"
        [IO.File]::WriteAllText($colors, $text, $utf8)
    }
}

function Apply-DigitalClockNoIcuPatch {
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    $cmake = 'build/kde-src/plasma-workspace/applets/digital-clock/plugin/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($cmake).Replace("`r`n", "`n")
    if (-not $text.Contains('# OS build: ICU is optional')) {
        $text = $text.Replace("        ICU::i18n`n        ICU::uc`n", '')
        $text = $text.TrimEnd() + "`n`n# OS build: ICU is optional`nif (ICU_FOUND)`n    target_link_libraries(digitalclockplugin PRIVATE ICU::i18n ICU::uc)`n    target_compile_definitions(digitalclockplugin PRIVATE HAVE_ICU)`nendif()`n"
        [IO.File]::WriteAllText($cmake, $text, $utf8)
    }

    $header = 'build/kde-src/plasma-workspace/applets/digital-clock/plugin/timezonesi18n.h'
    $text = [IO.File]::ReadAllText($header).Replace("`r`n", "`n")
    if (-not $text.Contains('#ifdef HAVE_ICU')) {
        $text = $text.Replace("#include <unicode/tznames.h>`n",
            "#ifdef HAVE_ICU`n#include <unicode/tznames.h>`n#endif`n")
        $text = $text.Replace("    QScopedPointer<icu::TimeZoneNames> m_tzNames;`n",
            "#ifdef HAVE_ICU`n    QScopedPointer<icu::TimeZoneNames> m_tzNames;`n#endif`n")
        [IO.File]::WriteAllText($header, $text, $utf8)
    }

    $cpp = 'build/kde-src/plasma-workspace/applets/digital-clock/plugin/timezonesi18n.cpp'
    $text = [IO.File]::ReadAllText($cpp).Replace("`r`n", "`n")
    if (-not $text.Contains('#ifdef HAVE_ICU')) {
        $text = $text.Replace("#include <unicode/localebuilder.h>`n",
            "#ifdef HAVE_ICU`n#include <unicode/localebuilder.h>`n#endif`n")
        $city = @'
    if (!m_tzNames) {
        return timezoneId;
    }

    icu::UnicodeString result;
    const auto &cityName = m_tzNames->getExemplarLocationName(icu::UnicodeString::fromUTF8(icu::StringPiece(timezoneId.toStdString())), result);

    return cityName.isBogus() ? timezoneId : QStringView(cityName.getBuffer(), cityName.length()).toString();
'@
        $cityNew = @'
#ifdef HAVE_ICU
    if (!m_tzNames) {
        return timezoneId;
    }

    icu::UnicodeString result;
    const auto &cityName = m_tzNames->getExemplarLocationName(icu::UnicodeString::fromUTF8(icu::StringPiece(timezoneId.toStdString())), result);

    return cityName.isBogus() ? timezoneId : QStringView(cityName.getBuffer(), cityName.length()).toString();
#else
    return timezoneId;
#endif
'@
        $text = $text.Replace($city.Replace("`r`n", "`n"),
            $cityNew.Replace("`r`n", "`n"))
        $init = @'
    const auto locale = icu::Locale(QLocale::system().name().toLatin1().constData());
    UErrorCode error = U_ZERO_ERROR;
    m_tzNames.reset(icu::TimeZoneNames::createInstance(locale, error));
    if (!U_SUCCESS(error)) {
        qWarning() << "failed to create timezone names:" << u_errorName(error);
    }
'@
        $initNew = @'
#ifdef HAVE_ICU
    const auto locale = icu::Locale(QLocale::system().name().toLatin1().constData());
    UErrorCode error = U_ZERO_ERROR;
    m_tzNames.reset(icu::TimeZoneNames::createInstance(locale, error));
    if (!U_SUCCESS(error)) {
        qWarning() << "failed to create timezone names:" << u_errorName(error);
    }
#endif
'@
        $text = $text.Replace($init.Replace("`r`n", "`n"),
            $initNew.Replace("`r`n", "`n"))
        [IO.File]::WriteAllText($cpp, $text, $utf8)
    }
}

function Apply-LibPlasmaNoX11HeaderPatch {
    $path = 'build/kde-src/libplasma/src/plasmaquick/dialog.cpp'
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    if ($text.Contains("#include <KWindowInfo>`n")) {
        $text = $text.Replace("#include <KWindowInfo>`n", '')
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6KTextEditorNoIostreamPatch {
    $paths = @(
        'build/kde-src/kf6/ktexteditor/src/script/katescript.cpp',
        'build/kde-src/kf6/ktexteditor/src/script/katescripthelpers.cpp'
    )
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    foreach ($path in $paths) {
        $lines = [IO.File]::ReadAllLines($path)
        $changed = $false
        for ($i = 0; $i -lt $lines.Count; ++$i) {
            $line = $lines[$i]
            $trimmed = $line.TrimStart()
            $indent = $line.Substring(0, $line.Length - $trimmed.Length)
            if ($trimmed -eq '#include <iostream>') {
                $lines[$i] = $indent + '#include <cstdio>'
                $changed = $true
            } elseif ($trimmed.StartsWith('std::cerr << "KateScript::displayBacktrace: no engine, cannot display error')) {
                $lines[$i] = $indent + 'std::fprintf(stderr, "KateScript::displayBacktrace: no engine, cannot display error\n");'
                $changed = $true
            } elseif ($trimmed.StartsWith('std::cerr << "\033[31m"')) {
                if ($path -like '*katescripthelpers.cpp') {
                    $lines[$i] = $indent + 'std::fprintf(stderr, "\033[31m%s\033[0m\n", qPrintable(message));'
                } else {
                    $lines[$i] = $indent + 'std::fprintf(stderr, "\033[31m%s\033[0m\n", qPrintable(backtrace(error, header)));'
                }
                $changed = $true
            }
        }
        if ($changed) {
            [IO.File]::WriteAllText($path, ($lines -join "`n"), $utf8)
        }
    }
}

function Apply-KF6KTextEditorNoTextToSpeechPatch {
    $root = 'build/kde-src/kf6/ktexteditor'
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    $top = Join-Path $root 'CMakeLists.txt'
    $text = [IO.File]::ReadAllText($top).Replace("`r`n", "`n")
    if (-not $text.Contains('OS build: TextToSpeech is optional')) {
        $old = 'find_package(Qt6 ${REQUIRED_QT_VERSION} NO_MODULE REQUIRED Core Widgets Qml PrintSupport TextToSpeech)'
        $new = @'
# OS build: TextToSpeech is optional
find_package(Qt6 ${REQUIRED_QT_VERSION} NO_MODULE REQUIRED Core Widgets Qml PrintSupport)
find_package(Qt6 ${REQUIRED_QT_VERSION} NO_MODULE QUIET OPTIONAL_COMPONENTS TextToSpeech)
'@
        $text = $text.Replace($old, $new.TrimEnd())
        [IO.File]::WriteAllText($top, $text, $utf8)
    }

    $src = Join-Path $root 'src/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($src).Replace("`r`n", "`n")
    if (-not $text.Contains('OS build: text-to-speech is optional')) {
        $text = $text.Replace("  Qt6::TextToSpeech`n", '')
        $insert = @'
# OS build: text-to-speech is optional
if (TARGET Qt6::TextToSpeech)
    target_link_libraries(KF6TextEditor PRIVATE Qt6::TextToSpeech)
    target_compile_definitions(KF6TextEditor PRIVATE HAVE_TEXT_TO_SPEECH)
endif()

set_target_properties(KF6TextEditor
'@
        $text = $text.Replace("set_target_properties(KF6TextEditor`n",
            $insert.Replace("`r`n", "`n").TrimEnd() + "`n")
        [IO.File]::WriteAllText($src, $text, $utf8)
    }

    $global = Join-Path $root 'src/utils/kateglobal.cpp'
    $text = [IO.File]::ReadAllText($global).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: text-to-speech is optional')) {
        $include = @'
// OS build: text-to-speech is optional
#ifdef HAVE_TEXT_TO_SPEECH
#include <QTextToSpeech>
#endif
'@
        $text = $text.Replace("#include <QTextToSpeech>`n",
            $include.Replace("`r`n", "`n"))
        $open = "QTextToSpeech *KTextEditor::EditorPrivate::speechEngine(KTextEditor::ViewPrivate *view)`n{`n    Q_ASSERT(view);"
        $openNew = "QTextToSpeech *KTextEditor::EditorPrivate::speechEngine(KTextEditor::ViewPrivate *view)`n{`n#ifdef HAVE_TEXT_TO_SPEECH`n    Q_ASSERT(view);"
        $text = $text.Replace($open, $openNew)
        $ret = @'
    return m_speechEngine;
}

void KTextEditor::EditorPrivate::speechEngineUserDestoyed()
'@
        $retNew = @'
    return m_speechEngine;
#else
    Q_UNUSED(view);
    return nullptr;
#endif
}

void KTextEditor::EditorPrivate::speechEngineUserDestoyed()
'@
        $text = $text.Replace($ret.Replace("`r`n", "`n"),
            $retNew.Replace("`r`n", "`n"))
        $text = $text.Replace("    m_speechEngine->stop();`n",
            "#ifdef HAVE_TEXT_TO_SPEECH`n    m_speechEngine->stop();`n#endif`n")
        [IO.File]::WriteAllText($global, $text, $utf8)
    }

    $view = Join-Path $root 'src/view/kateview.cpp'
    $text = [IO.File]::ReadAllText($view).Replace("`r`n", "`n")
    if (-not $text.Contains('// OS build: speech actions disabled without QtTextToSpeech')) {
        $include = @'
// OS build: speech actions disabled without QtTextToSpeech
#ifdef HAVE_TEXT_TO_SPEECH
#include <QTextToSpeech>
#endif
'@
        $text = $text.Replace("#include <QTextToSpeech>`n",
            $include.Replace("`r`n", "`n"))
        $open = "void KTextEditor::ViewPrivate::setupSpeechActions()`n{`n    KActionCollection *ac = actionCollection();"
        $openNew = "void KTextEditor::ViewPrivate::setupSpeechActions()`n{`n#ifdef HAVE_TEXT_TO_SPEECH`n    KActionCollection *ac = actionCollection();"
        $text = $text.Replace($open, $openNew)
        $tail = @'
    connect(a, &QAction::triggered, this, [this]() {
        KTextEditor::EditorPrivate::self()->speechEngine(this)->resume();
    });
}

void KTextEditor::ViewPrivate::slotFoldToplevelNodes()
'@
        $tailNew = @'
    connect(a, &QAction::triggered, this, [this]() {
        KTextEditor::EditorPrivate::self()->speechEngine(this)->resume();
    });
#else
    // OS build: speech actions disabled (QtTextToSpeech not built)
#endif
}

void KTextEditor::ViewPrivate::slotFoldToplevelNodes()
'@
        $text = $text.Replace($tail.Replace("`r`n", "`n"),
            $tailNew.Replace("`r`n", "`n"))
        [IO.File]::WriteAllText($view, $text, $utf8)
    }
}

function Apply-KF6KcmUtilsNoIostreamPatch {
    $path = 'build/kde-src/kf6/kcmutils/src/kcmshell/main.cpp'
    $lines = [IO.File]::ReadAllLines($path)
    $changed = $false
    for ($i = 0; $i -lt $lines.Count; ++$i) {
        $line = $lines[$i]
        $trimmed = $line.TrimStart()
        $indent = $line.Substring(0, $line.Length - $trimmed.Length)
        if ($trimmed.StartsWith('std::cout << i18n("The following modules are available:")')) {
            $lines[$i] = $indent + 'std::printf("%s\n", i18n("The following modules are available:").toLocal8Bit().constData());'
            $changed = $true
        } elseif ($trimmed.StartsWith('std::cout << entry.toLocal8Bit().constData()')) {
            $lines[$i] = $indent + 'std::printf("%s\n", entry.toLocal8Bit().constData());'
            $changed = $true
        } elseif ($trimmed -eq 'std::cout << std::endl;') {
            $lines[$i] = $indent + 'std::fflush(stdout);'
            $changed = $true
        } elseif ($trimmed -eq '#include <iostream>') {
            $lines[$i] = $indent + '#include <cstdio>'
            $changed = $true
        }
    }
    if ($changed) {
        [IO.File]::WriteAllText($path, ($lines -join "`n"),
            (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6KioNoIostreamPatch {
    $path = 'build/kde-src/kf6/kio/src/kioworkers/file/fdreceiver.cpp'
    $text = [IO.File]::ReadAllText($path)
    if ($text.Contains('std::cerr')) {
        $text = $text.Replace('#include <cerrno>', "#include <cerrno>`n#include <cstdio>`n#include <cstring>")
        $text = $text.Replace('std::cerr << "Invalid socket address:" << m_path << std::endl;',
            'std::fprintf(stderr, "Invalid socket address: %s\n", m_path.c_str());')
        $text = $text.Replace('std::cerr << "socket error:" << strerror(errno) << std::endl;',
            'std::fprintf(stderr, "socket error: %s\n", strerror(errno));')
        $text = $text.Replace('std::cerr << "bind/listen error:" << strerror(errno) << std::endl;',
            'std::fprintf(stderr, "bind/listen error: %s\n", strerror(errno));')
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6KioFstatatPatch {
    $path = 'build/kde-src/kf6/kio/src/kioworkers/file/file_unix.cpp'
    $text = [IO.File]::ReadAllText($path)
    if ($text.Contains('#define FSTATAT ::fstatat64')) {
        $text = $text.Replace('#define FSTATAT ::fstatat64',
            '#define FSTATAT ::fstatat')
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6KioNoGetmntinfoPatch {
    $path = 'build/kde-src/kf6/kio/src/core/ConfigureChecks.cmake'
    $text = [IO.File]::ReadAllText($path)
    if ($text.Contains('# OS build: prefer libmount over getmntinfo on Linux')) {
        return
    }
    $old = 'check_function_exists(getmntinfo  HAVE_GETMNTINFO)'
    if ($text.Contains($old)) {
        $replacement = @'
# OS build: prefer libmount over getmntinfo on Linux
if (CMAKE_SYSTEM_NAME MATCHES "Linux")
    set(HAVE_GETMNTINFO 0)
else()
    check_function_exists(getmntinfo  HAVE_GETMNTINFO)
endif()
'@
        $text = $text.Replace($old, $replacement.TrimEnd())
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6SolidNoFstabBackendPatch {
    $path = 'build/kde-src/kf6/solid/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($path)
    $old = 'add_device_backend(fstab)'
    if ($text.Contains($old)) {
        $text = $text.Replace($old,
            '# OS build: fstab backend disabled (target libmount has no libmnt_monitor)')
    }
    $oldUdisks = 'add_device_backend(udisks2)'
    if ($text.Contains($oldUdisks)) {
        $text = $text.Replace($oldUdisks,
            '# OS build: udisks2 backend disabled (requires the UDisks2 D-Bus service and full libmount iterator API)')
    }
    [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))

    $toolsCmake = 'build/kde-src/kf6/solid/src/tools/CMakeLists.txt'
    $toolsText = [IO.File]::ReadAllText($toolsCmake)
    if ($toolsText.Contains('add_subdirectory(solid-hardware)')) {
        $toolsText = $toolsText.Replace('add_subdirectory(solid-hardware)',
            '# OS build: solid-hardware diagnostic tool disabled (uses iostream formatting unavailable in target libc++)')
        [IO.File]::WriteAllText($toolsCmake, $toolsText, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6SyntaxHighlightingRccNoZstdPatch {
    $path = 'build/kde-src/kf6/syntax-highlighting/data/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($path)
    $old = 'COMMAND Qt6::rcc --name syntax_data -o'
    if ($text.Contains($old)) {
        $text = $text.Replace($old, 'COMMAND Qt6::rcc --no-zstd --name syntax_data -o')
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6NotificationsOptionalCanberraPatch {
    $path = 'build/kde-src/kf6/knotifications/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($path)
    if ($text.Contains('find_package(Canberra REQUIRED)')) {
        $text = $text.Replace('find_package(Canberra REQUIRED)', 'find_package(Canberra)')
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6CodecsCstdlibPatch {
    foreach ($name in @('nsLatin1Prober.cpp', 'nsCharSetProber.cpp',
            'nsMBCSGroupProber.cpp', 'nsSBCSGroupProber.cpp')) {
        $path = Join-Path 'build/kde-src/kf6/kcodecs/src/probers' $name
        $text = [IO.File]::ReadAllText($path)
        if ($text -match '#include\s*<(cstdlib|stdlib\.h)>') { continue }
        $match = [regex]::Match($text, '(?m)^#include[^\r\n]*')
        if (-not $match.Success) {
            throw "KCodecs prober include block was not found: $path"
        }
        $newline = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
        $text = $text.Insert($match.Index + $match.Length,
            $newline + '#include <cstdlib>')
        [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-KF6WindowSystemWaylandScannerPatch {
    $encoding = New-Object System.Text.UTF8Encoding($false)
    $path = Join-Path 'build/kde-src/kf6/kwindowsystem' 'CMakeLists.txt'
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    if (-not $text.Contains('find_package(WaylandScanner')) {
        $anchor = "    find_package(WaylandProtocols 1.46 REQUIRED)`n    find_package(PlasmaWaylandProtocols REQUIRED)"
        if (-not $text.Contains($anchor)) {
            throw 'KWindowSystem Wayland protocol package block was not found'
        }
        $text = $text.Replace($anchor,
            "    find_package(WaylandProtocols 1.46 REQUIRED)`n    find_package(WaylandScanner REQUIRED)`n    find_package(PlasmaWaylandProtocols REQUIRED)")
        [IO.File]::WriteAllText($path, $text, $encoding)
    }
}

function Normalize-KWinShaderLineEndings {
    # KWin's shader preprocessor splits on LF and matches include lines exactly.
    # Windows Git checkouts may embed CRLF in Qt resources, breaking those matches.
    $encoding = [Text.UTF8Encoding]::new($false)
    $source = Join-Path $kwinSource 'src'
    Get-ChildItem -LiteralPath $source -Recurse -File -Include '*.frag','*.vert','*.glsl','*.comp','*.geom' |
        ForEach-Object {
            $text = [IO.File]::ReadAllText($_.FullName)
            if ($text.Contains("`r`n")) {
                [IO.File]::WriteAllText($_.FullName, $text.Replace("`r`n", "`n"), $encoding)
            }
        }
}

function Apply-KWinRuntimeLinkPatch {
    $encoding = New-Object System.Text.UTF8Encoding($false)
    $srcCmake = Join-Path $kwinSource 'src/CMakeLists.txt'
    $srcText = [IO.File]::ReadAllText($srcCmake).Replace("`r`n", "`n")
    if ($srcText -notmatch 'OS_EXTRA_LINK_LIBRARIES') {
        $anchor = "        Threads::Threads`n        lcms2::lcms2`n        PkgConfig::libdisplayinfo`n)"
        if (-not $srcText.Contains($anchor)) {
            throw 'KWin target link block was not found for runtime library linking'
        }
        $replacement = $anchor + "`n`nif(DEFINED OS_EXTRA_LINK_LIBRARIES)`n    target_link_libraries(kwin PRIVATE `${OS_EXTRA_LINK_LIBRARIES})`nendif()"
        $srcText = $srcText.Replace($anchor, $replacement)
    }
    $oldLinkBlock = 'if(DEFINED OS_EXTRA_LINK_LIBRARIES)' + "`n" +
        '    target_link_libraries(kwin PRIVATE ${OS_EXTRA_LINK_LIBRARIES})' + "`n" + 'endif()'
    $newLinkBlock = @'
if(DEFINED OS_EXTRA_LINK_LIBRARIES)
    foreach(os_library IN LISTS OS_EXTRA_LINK_LIBRARIES)
        get_filename_component(os_library_dir "${os_library}" DIRECTORY)
        target_link_directories(kwin PRIVATE "${os_library_dir}")
    endforeach()
    target_link_libraries(kwin PRIVATE ${OS_EXTRA_LINK_LIBRARIES})
endif()
'@
    $newLinkBlock = $newLinkBlock.Replace("`r`n", "`n").TrimEnd()
    if ($srcText.Contains($oldLinkBlock)) {
        $srcText = $srcText.Replace($oldLinkBlock, $newLinkBlock)
    } elseif (-not $srcText.Contains('target_link_directories(kwin PRIVATE "${os_library_dir}")')) {
        throw 'KWin runtime link block was not found for library search paths'
    }
    [IO.File]::WriteAllText($srcCmake, $srcText, $encoding)
}

function Apply-KWinEffectMetadataPythonPatch {
    $encoding = New-Object System.Text.UTF8Encoding($false)
    $path = Join-Path $kwinSource 'src/plugins/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    $old = 'set(KSEM_EXE "${CMAKE_CURRENT_SOURCE_DIR}/strip-effect-metadata.py")'
    $new = @'
if(Python3_Interpreter_FOUND)
    set(KSEM_EXE "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/strip-effect-metadata.py")
else()
    set(KSEM_EXE "${CMAKE_CURRENT_SOURCE_DIR}/strip-effect-metadata.py")
endif()
'@
    if ($text.Contains($old)) {
        $text = $text.Replace($old, $new.TrimEnd())
        [IO.File]::WriteAllText($path, $text, $encoding)
    } elseif (-not $text.Contains('set(KSEM_EXE "${Python3_EXECUTABLE}"')) {
        throw 'KWin effect metadata command was not found'
    }

    $scriptPath = Join-Path $kwinSource 'src/plugins/strip-effect-metadata.py'
    $scriptText = [IO.File]::ReadAllText($scriptPath).Replace("`r`n", "`n")
    $scriptText = $scriptText.Replace('with open(args.source, "r") as src:',
        'with open(args.source, "r", encoding="utf-8") as src:')
    $scriptText = $scriptText.Replace('with open(args.output, "w") as dst:',
        'with open(args.output, "w", encoding="utf-8") as dst:')
    [IO.File]::WriteAllText($scriptPath, $scriptText, $encoding)
}

function Apply-KWinQtOpenGLPatch {
    $encoding = New-Object System.Text.UTF8Encoding($false)

    $rootCmake = Join-Path $kwinSource 'CMakeLists.txt'
    $rootText = [IO.File]::ReadAllText($rootCmake).Replace("`r`n", "`n")
    if ($rootText -notmatch '(?m)^    OpenGL\r?\n') {
        $oldComponents = "    Quick`n    UiTools"
        if (-not $rootText.Contains($oldComponents)) {
            throw 'KWin Qt6 component block was not found'
        }
        $rootText = $rootText.Replace($oldComponents,
            "    Quick`n    OpenGL`n    UiTools")
        [IO.File]::WriteAllText($rootCmake, $rootText, $encoding)
    }

    $srcCmake = Join-Path $kwinSource 'src/CMakeLists.txt'
    $srcText = [IO.File]::ReadAllText($srcCmake).Replace("`r`n", "`n")
    if ($srcText -notmatch '(?m)^        Qt::OpenGL\r?\n') {
        $oldLink = "        Qt::GuiPrivate`n        Qt::Svg"
        if (-not $srcText.Contains($oldLink)) {
            throw 'KWin Qt target link block was not found'
        }
        $srcText = $srcText.Replace($oldLink,
            "        Qt::GuiPrivate`n        Qt::OpenGL`n        Qt::Svg")
        [IO.File]::WriteAllText($srcCmake, $srcText, $encoding)
    }
}

function Apply-KWinWaylandShmPatch {
    $patch = (Resolve-Path (Join-Path $PSScriptRoot '../patches/kde/kwin-os-wayland-shm.patch')).Path
    & git -C $kwinSource apply --reverse --check --quiet $patch 2>$null
    if ($LASTEXITCODE -eq 0) { return }
    & git -C $kwinSource apply --check $patch
    if ($LASTEXITCODE) { throw 'KWin Wayland shared-memory patch does not apply.' }
    & git -C $kwinSource apply $patch
    if ($LASTEXITCODE) { throw 'Could not apply KWin Wayland shared-memory patch.' }
}

function Apply-KWinNoIostreamPatch {
    $encoding = New-Object System.Text.UTF8Encoding($false)

    $helperPath = Join-Path $kwinSource 'src/helpers/kwindowprop/main.cpp'
    $helperText = [IO.File]::ReadAllText($helperPath).Replace("`r`n", "`n")
    $helperText = $helperText.Replace('#include <iostream>', '#include <cstdio>')
    $helperText = $helperText.Replace(
        'std::cerr << qPrintable(reply.error().name()) << ":" << qPrintable(reply.error().message()) << std::endl;',
        'fprintf(stderr, "%s:%s\n", qPrintable(reply.error().name()), qPrintable(reply.error().message()));')
    $helperLines = $helperText -split "`n"
    for ($i = 0; $i -lt $helperLines.Count; $i++) {
        if ($helperLines[$i] -match '^(\s*)std::cout << qPrintable\(key\)') {
            $helperLines[$i] = $Matches[1] +
                'fprintf(stdout, "%s: %s\n", qPrintable(key), qPrintable(value.toString()));'
        }
    }
    $helperText = $helperLines -join "`n"
    if ($helperText -match 'std::(cerr|cout|endl)') {
        throw 'KWin kwindowprop still uses std::iostream after patching'
    }
    [IO.File]::WriteAllText($helperPath, $helperText, $encoding)

    $mainPath = Join-Path $kwinSource 'src/main_wayland.cpp'
    $mainText = [IO.File]::ReadAllText($mainPath).Replace("`r`n", "`n")
    if (-not $mainText.Contains('#include <cstdio>')) {
        if (-not $mainText.Contains('#include <iostream>')) {
            throw 'KWin main_wayland.cpp iostream include was not found'
        }
        $mainText = $mainText.Replace('#include <iostream>',
            "#include <cstdio>`n#include <iostream>")
    }
    $replacements = @(
        @{
            Old = 'std::cerr << "Failed to bump RLIMIT_NOFILE limit, getrlimit() failed: " << strerror(errno) << std::endl;'
            New = 'fprintf(stderr, "Failed to bump RLIMIT_NOFILE limit, getrlimit() failed: %s\n", strerror(errno));'
        },
        @{
            Old = 'std::cerr << "Failed to bump RLIMIT_NOFILE limit, setrlimit() failed: " << strerror(errno) << std::endl;'
            New = 'fprintf(stderr, "Failed to bump RLIMIT_NOFILE limit, setrlimit() failed: %s\n", strerror(errno));'
        },
        @{
            Old = 'std::cerr << "Failed to restore RLIMIT_NOFILE limit, legacy apps might be broken" << std::endl;'
            New = 'fprintf(stderr, "Failed to restore RLIMIT_NOFILE limit, legacy apps might be broken\n");'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR incorrect value for width" << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR incorrect value for width\n");'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR incorrect value for height" << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR incorrect value for height\n");'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR incorrect value for scale" << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR incorrect value for scale\n");'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR: could not acquire a session" << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR: could not acquire a session\n");'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR: could not parse socket FD" << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR: could not parse socket FD\n");'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR: could not add wayland socket " << qPrintable(socketName) << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR: could not add wayland socket %s\n", qPrintable(socketName));'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR: could not create Wayland server" << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR: could not create Wayland server\n");'
        },
        @{
            Old = 'std::cerr << "Using xwayland-fd without xwayland-display is undefined" << std::endl;'
            New = 'fprintf(stderr, "Using xwayland-fd without xwayland-display is undefined\n");'
        },
        @{
            Old = 'std::cerr << "FATAL ERROR: could not parse xwayland init FD" << std::endl;'
            New = 'fprintf(stderr, "FATAL ERROR: could not parse xwayland init FD\n");'
        },
        @{
            Old = 'std::cerr << "Using xwayland-initfd without xwayland-init-display is undefined" << std::endl;'
            New = 'fprintf(stderr, "Using xwayland-initfd without xwayland-init-display is undefined\n");'
        }
    )
    foreach ($replacement in $replacements) {
        $mainText = $mainText.Replace($replacement.Old, $replacement.New)
    }
    if ($mainText -match 'std::(cerr|cout|endl)') {
        throw 'KWin main_wayland still uses std::iostream after patching'
    }
    [IO.File]::WriteAllText($mainPath, $mainText, $encoding)

    $renderHeaderPath = Join-Path $kwinSource 'src/core/renderloop_p.h'
    $renderHeader = [IO.File]::ReadAllText($renderHeaderPath).Replace("`r`n", "`n")
    $renderHeader = $renderHeader.Replace('#include <fstream>', '#include <cstdio>')
    $renderHeader = $renderHeader.Replace('std::optional<std::fstream> m_debugOutput;',
        'std::FILE *m_debugOutput = nullptr;')
    if ($renderHeader -notmatch '~RenderLoopPrivate') {
        $renderHeader = $renderHeader.Replace(
            '    explicit RenderLoopPrivate(RenderLoop *q, BackendOutput *output);',
            "    explicit RenderLoopPrivate(RenderLoop *q, BackendOutput *output);`n    ~RenderLoopPrivate();")
    }
    if ($renderHeader -match 'std::optional<std::fstream>|#include <fstream>') {
        throw 'KWin renderloop header still references std::fstream'
    }
    [IO.File]::WriteAllText($renderHeaderPath, $renderHeader, $encoding)

    $renderSourcePath = Join-Path $kwinSource 'src/core/renderloop.cpp'
    $renderSource = [IO.File]::ReadAllText($renderSourcePath).Replace("`r`n", "`n")
    if ($renderSource -notmatch 'RenderLoopPrivate::~RenderLoopPrivate') {
        $renderSource = $renderSource.Replace(
            'void RenderLoopPrivate::scheduleNextRepaint',
            "RenderLoopPrivate::~RenderLoopPrivate()`n{`n    if (m_debugOutput) {`n        std::fclose(m_debugOutput);`n    }`n}`n`nvoid RenderLoopPrivate::scheduleNextRepaint")
    }
    $startMarker = '    if (output && s_printDebugInfo && !m_debugOutput) {'
    $endMarker = "`n    Q_ASSERT(pendingFrameCount > 0);"
    $start = $renderSource.IndexOf($startMarker)
    $end = if ($start -ge 0) {
        $renderSource.IndexOf($endMarker, $start)
    } else {
        -1
    }
    if ($start -lt 0 -or $end -le $start) {
        throw 'KWin renderloop debug output block was not found'
    }
    $debugBlock = @'
    if (output && s_printDebugInfo && !m_debugOutput) {
        m_debugOutput = std::fopen(qPrintable("kwin perf statistics " + output->name() + ".csv"), "w");
        if (m_debugOutput) {
            std::fprintf(m_debugOutput, "target pageflip timestamp,pageflip timestamp,render start,render end,safety margin,refresh duration,vrr,tearing,predicted render time\n");
        }
    }
    if (m_debugOutput) {
        auto times = renderTime.value_or(RenderTimeSpan{});
        const bool vrr = mode == PresentationMode::AdaptiveSync || mode == PresentationMode::AdaptiveAsync;
        const bool tearing = mode == PresentationMode::Async || mode == PresentationMode::AdaptiveAsync;
        std::fprintf(m_debugOutput, "%lld,%lld,%lld,%lld,%lld,%lld,%d,%d,%lld\n",
                     static_cast<long long>(frame->targetPageflipTime().time_since_epoch().count()),
                     static_cast<long long>(timestamp.count()),
                     static_cast<long long>(times.start.time_since_epoch().count()),
                     static_cast<long long>(times.end.time_since_epoch().count()),
                     static_cast<long long>(safetyMargin.count()),
                     static_cast<long long>(frame->refreshDuration().count()),
                     vrr ? 1 : 0,
                     tearing ? 1 : 0,
                     static_cast<long long>(frame->predictedRenderTime().count()));
    }
'@
    $debugBlock = $debugBlock.TrimEnd() + "`n"
    $renderSource = $renderSource.Substring(0, $start) + $debugBlock +
        $renderSource.Substring($end)
    if ($renderSource -match 'std::fstream|std::ios::out') {
        throw 'KWin renderloop still uses std::fstream after patching'
    }
    [IO.File]::WriteAllText($renderSourcePath, $renderSource, $encoding)
}

function Apply-KWinNoX11HeaderPatch {
    $encoding = New-Object System.Text.UTF8Encoding($false)
    $path = Join-Path $kwinSource 'src/effect/effecthandler.cpp'
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    $wrapped = "#if KWIN_BUILD_X11`n#include `"window_property_notify_x11_filter.h`"`n#endif"
    if (-not $text.Contains($wrapped)) {
        $include = '#include "window_property_notify_x11_filter.h"'
        if (-not $text.Contains($include)) {
            throw 'KWin effecthandler X11 filter include was not found'
        }
        $text = $text.Replace($include, $wrapped)
        [IO.File]::WriteAllText($path, $text, $encoding)
    }

    $headerPath = Join-Path $kwinSource 'src/effect/effecthandler.h'
    $headerText = [IO.File]::ReadAllText($headerPath).Replace("`r`n", "`n")
    $field = '    std::unique_ptr<WindowPropertyNotifyX11Filter> m_x11WindowPropertyNotify;'
    $wrappedField = "#if KWIN_BUILD_X11`n$field`n#endif"
    if (-not $headerText.Contains($wrappedField)) {
        if (-not $headerText.Contains($field)) {
            throw 'KWin effecthandler X11 filter member was not found'
        }
        $headerText = $headerText.Replace($field, $wrappedField)
        [IO.File]::WriteAllText($headerPath, $headerText, $encoding)
    }

    $workspacePath = Join-Path $kwinSource 'src/workspace.cpp'
    $workspaceText = [IO.File]::ReadAllText($workspacePath).Replace("`r`n", "`n")
    $workspaceInclude = '#include "syncalarmx11filter.h"'
    $wrappedWorkspaceInclude = "#if KWIN_BUILD_X11`n$workspaceInclude`n#endif"
    if (-not $workspaceText.Contains($wrappedWorkspaceInclude)) {
        if (-not $workspaceText.Contains($workspaceInclude)) {
            throw 'KWin workspace X11 sync filter include was not found'
        }
        $workspaceText = $workspaceText.Replace($workspaceInclude, $wrappedWorkspaceInclude)
        [IO.File]::WriteAllText($workspacePath, $workspaceText, $encoding)
    }
}

function Apply-KWinOptionalCanberraPatch {
    $kwinCmake = Join-Path $kwinSource 'CMakeLists.txt'
    $pluginCmake = Join-Path $kwinSource 'src/plugins/CMakeLists.txt'
    $rootText = [IO.File]::ReadAllText($kwinCmake)
    if ($rootText.Contains('find_package(Canberra REQUIRED)')) {
        $rootText = $rootText.Replace('find_package(Canberra REQUIRED)',
            'find_package(Canberra)')
        [IO.File]::WriteAllText($kwinCmake, $rootText,
            (New-Object System.Text.UTF8Encoding($false)))
    } elseif (-not $rootText.Contains('find_package(Canberra)')) {
        throw "KWin Canberra find_package call was not found in $kwinCmake"
    }
    $pluginText = [IO.File]::ReadAllText($pluginCmake)
    if (-not $pluginText.Contains('if (Canberra_FOUND)')) {
        $old = 'add_subdirectory(systembell)'
        if (-not $pluginText.Contains($old)) {
            throw "KWin systembell add_subdirectory was not found in $pluginCmake"
        }
        $new = "if (Canberra_FOUND)`n    add_subdirectory(systembell)`nendif()"
        $pluginText = $pluginText.Replace($old, $new)
        [IO.File]::WriteAllText($pluginCmake, $pluginText,
            (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Build-HostSyntaxHighlightingIndexer {
    $hostBuild = [IO.Path]::GetFullPath('build/kf6-host-syntax-highlighting')
    $hostIndexer = Join-Path $hostBuild 'bin\katehighlightingindexer.exe'
    if (Test-Path -LiteralPath $hostIndexer -PathType Leaf) {
        return $hostIndexer.Replace('\', '/')
    }
    $hostClangCxx = Join-Path $qtHostPath 'bin/clang++.exe'
    if (-not (Test-Path -LiteralPath $hostClangCxx -PathType Leaf)) {
        throw "Host Qt C++ compiler is missing: $hostClangCxx"
    }
    $hostQtPrefix = [IO.Path]::GetFullPath($qtHostPath).Replace('\', '/')
    $hostQt6Config = [IO.Path]::GetFullPath((Join-Path $qtHostPath 'lib/cmake/Qt6')).Replace('\', '/')
    $ecmDir = [IO.Path]::GetFullPath('build/kf6-kwin-x86_64-stage/usr/share/ECM/cmake').Replace('\', '/')
    $hostCoreToolsOverride = [IO.Path]::GetFullPath(
        'build/qt6-host-tools/usr/lib/cmake/Qt6CoreToolsHostOverride').Replace('\', '/')
    if (-not (Test-Path -LiteralPath (Join-Path $hostCoreToolsOverride 'Qt6CoreToolsConfig.cmake') -PathType Leaf)) {
        throw "Host Qt CoreTools override is missing: $hostCoreToolsOverride"
    }
    & $cmake -S 'build/kde-src/kf6/syntax-highlighting' -B $hostBuild -G Ninja `
        '-DCMAKE_BUILD_TYPE=Release' `
        "-DCMAKE_CXX_COMPILER=$($hostClangCxx.Replace('\', '/'))" `
        "-DCMAKE_PREFIX_PATH=$hostQtPrefix" "-DQt6_DIR=$hostQt6Config" `
        "-DQt6CoreTools_DIR=$hostCoreToolsOverride" `
        "-DECM_DIR=$ecmDir" '-DKSYNTAXHIGHLIGHTING_USE_GUI=OFF' `
        '-DBUILD_TESTING=OFF' '-DQT_MAJOR_VERSION=6' `
        '-DKDE_OS_SKIP_TRANSLATIONS=ON' `
        '-DPERL_EXECUTABLE=C:/msys64/usr/bin/perl.exe' | Out-Host
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $hostBuild --target katehighlightingindexer | Out-Host
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $found = Get-ChildItem -LiteralPath $hostBuild -Recurse -File -Filter 'katehighlightingindexer.exe' `
        -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $found) {
        throw "Host katehighlightingindexer was not built under $hostBuild"
    }
    return $found.FullName.Replace('\', '/')
}

function Build-HostBreezeIconsTools {
    $hostBuild = [IO.Path]::GetFullPath('build/kf6-host-breeze-icons-tools')
    $hostBin = Join-Path $hostBuild 'bin'
    $symbolic = Join-Path $hostBin 'generate-symbolic-dark.exe'
    $qrcAlias = Join-Path $hostBin 'qrcAlias.exe'
    if ((Test-Path -LiteralPath $symbolic -PathType Leaf) -and
        (Test-Path -LiteralPath $qrcAlias -PathType Leaf)) {
        return $hostBin.Replace('\', '/')
    }
    New-Item -ItemType Directory -Force -Path $hostBuild | Out-Null
    $hostClangCxx = Join-Path $qtHostPath 'bin/clang++.exe'
    if (-not (Test-Path -LiteralPath $hostClangCxx -PathType Leaf)) {
        throw "Host Qt C++ compiler is missing: $hostClangCxx"
    }
    $cmakeLists = @'
cmake_minimum_required(VERSION 3.16)
project(breeze_icons_host_tools LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTORCC OFF)
set(CMAKE_AUTOUIC OFF)
find_package(Qt6 6.9.0 REQUIRED COMPONENTS Core)
set(BREEZE_TOOLS_SRC "${CMAKE_CURRENT_LIST_DIR}/../kde-src/kf6/breeze-icons/tools")
add_executable(generate-symbolic-dark "${BREEZE_TOOLS_SRC}/generate-symbolic-dark.cpp")
target_link_libraries(generate-symbolic-dark PRIVATE Qt6::Core)
add_executable(qrcAlias "${BREEZE_TOOLS_SRC}/qrcAlias.cpp")
target_link_libraries(qrcAlias PRIVATE Qt6::Core)
'@
    Set-Content -LiteralPath (Join-Path $hostBuild 'CMakeLists.txt') -Value $cmakeLists -Encoding ascii
    $prefixPath = [IO.Path]::GetFullPath($qtHostPath).Replace('\', '/')
    $qt6Config = [IO.Path]::GetFullPath((Join-Path $qtHostPath 'lib/cmake/Qt6')).Replace('\', '/')
    & $cmake -S $hostBuild -B $hostBuild -G Ninja '-DCMAKE_BUILD_TYPE=Release' `
        "-DCMAKE_CXX_COMPILER=$($hostClangCxx.Replace('\', '/'))" `
        "-DCMAKE_PREFIX_PATH=$prefixPath" "-DQt6_DIR=$qt6Config" `
        "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=$($hostBin.Replace('\', '/'))" | Out-Host
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $hostBuild --target generate-symbolic-dark qrcAlias | Out-Host
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if (-not (Test-Path -LiteralPath $symbolic -PathType Leaf) -or
        -not (Test-Path -LiteralPath $qrcAlias -PathType Leaf)) {
        throw "Host BreezeIcons tools were not built in $hostBin"
    }
    return $hostBin.Replace('\', '/')
}

function Build-HostKcmDesktopFileGenerator {
    $hostBuild = [IO.Path]::GetFullPath('build/kf6-host-kcmdesktopfilegenerator')
    $hostBin = Join-Path $hostBuild 'bin'
    $generator = Join-Path $hostBin 'kcmdesktopfilegenerator.exe'
    if (Test-Path -LiteralPath $generator -PathType Leaf) {
        return $generator.Replace('\', '/')
    }
    New-Item -ItemType Directory -Force -Path $hostBuild | Out-Null
    $hostClangCxx = Join-Path $qtHostPath 'bin/clang++.exe'
    if (-not (Test-Path -LiteralPath $hostClangCxx -PathType Leaf)) {
        throw "Host Qt C++ compiler is missing: $hostClangCxx"
    }
    $cmakeLists = @'
cmake_minimum_required(VERSION 3.16)
project(kcmdesktopfilegenerator_host LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTORCC OFF)
set(CMAKE_AUTOUIC OFF)
find_package(Qt6 6.9.0 REQUIRED COMPONENTS Core)
set(KCMUTILS_GENERATOR_SRC "${CMAKE_CURRENT_LIST_DIR}/../kde-src/kf6/kcmutils/tools/kcmmetadatagenerator.cpp")
add_executable(kcmdesktopfilegenerator "${KCMUTILS_GENERATOR_SRC}")
target_link_libraries(kcmdesktopfilegenerator PRIVATE Qt6::Core)
'@
    Set-Content -LiteralPath (Join-Path $hostBuild 'CMakeLists.txt') -Value $cmakeLists -Encoding ascii
    $prefixPath = [IO.Path]::GetFullPath($qtHostPath).Replace('\', '/')
    $qt6Config = [IO.Path]::GetFullPath((Join-Path $qtHostPath 'lib/cmake/Qt6')).Replace('\', '/')
    & $cmake -S $hostBuild -B $hostBuild -G Ninja '-DCMAKE_BUILD_TYPE=Release' `
        "-DCMAKE_CXX_COMPILER=$($hostClangCxx.Replace('\', '/'))" `
        "-DCMAKE_PREFIX_PATH=$prefixPath" "-DQt6_DIR=$qt6Config" `
        "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=$($hostBin.Replace('\', '/'))" | Out-Host
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $hostBuild --target kcmdesktopfilegenerator | Out-Host
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if (-not (Test-Path -LiteralPath $generator -PathType Leaf)) {
        throw "Host kcmdesktopfilegenerator was not built in $hostBin"
    }
    return $generator.Replace('\', '/')
}

function Apply-KCMUtilsHostToolPatch([string]$HostGenerator) {
    $toolTarget = [IO.Path]::GetFullPath((Join-Path $PlasmaFrameworksStage 'lib/cmake/KF6KCMUtils/KF6KCMUtilsToolingTargets-release.cmake'))
    if (-not (Test-Path -LiteralPath $toolTarget -PathType Leaf)) {
        throw "KCMUtils tooling target file is missing: $toolTarget"
    }
    $text = [IO.File]::ReadAllText($toolTarget)
    $updated = $text.Replace('${_IMPORT_PREFIX}/lib/libexec/kf6/kcmdesktopfilegenerator', $HostGenerator)
    if ($updated -ne $text) {
        [IO.File]::WriteAllText($toolTarget, $updated, (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Build-HostKConfigCompiler {
    $source = [IO.Path]::GetFullPath('build/kde-src/kf6/kconfig/src/kconfig_compiler')
    $versionHeader = [IO.Path]::GetFullPath('build/kde-kf6-x86_64/kconfig/src/core/kconfig_version.h')
    if (-not (Test-Path -LiteralPath $source -PathType Container)) {
        throw "KConfig compiler source is missing: $source"
    }
    if (-not (Test-Path -LiteralPath $versionHeader -PathType Leaf)) {
        throw "KConfig generated version header is missing: $versionHeader. Build KConfig first."
    }
    $hostBuild = [IO.Path]::GetFullPath('build/kf6-host-kconfig-compiler')
    New-Item -ItemType Directory -Force -Path $hostBuild,
        (Join-Path $hostBuild 'src/core'),
        (Join-Path $hostBuild 'src/kconfig_compiler') | Out-Null
    Copy-Item -LiteralPath $versionHeader -Destination (Join-Path $hostBuild 'src/core/kconfig_version.h') -Force
    $hostClangCxx = Join-Path $qtHostPath 'bin/clang++.exe'
    if (-not (Test-Path -LiteralPath $hostClangCxx -PathType Leaf)) {
        throw "Host Qt C++ compiler is missing: $hostClangCxx"
    }
    $cmakeLists = @'
cmake_minimum_required(VERSION 3.16)
project(kconfig_compiler_host LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTORCC OFF)
set(CMAKE_AUTOUIC OFF)
find_package(Qt6 6.9.0 REQUIRED COMPONENTS Xml)
set(KCFG_SRC "${CMAKE_CURRENT_LIST_DIR}/../kde-src/kf6/kconfig/src/kconfig_compiler")
add_executable(kconfig_compiler
    "${KCFG_SRC}/KConfigParameters.cpp"
    "${KCFG_SRC}/KConfigCodeGeneratorBase.cpp"
    "${KCFG_SRC}/KConfigHeaderGenerator.cpp"
    "${KCFG_SRC}/KConfigSourceGenerator.cpp"
    "${KCFG_SRC}/KConfigXmlParser.cpp"
    "${KCFG_SRC}/kconfig_compiler.cpp"
)
set_target_properties(kconfig_compiler PROPERTIES OUTPUT_NAME "kconfig_compiler_kf6")
target_include_directories(kconfig_compiler PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/src/kconfig_compiler"
    "${KCFG_SRC}"
)
target_link_libraries(kconfig_compiler PRIVATE Qt6::Xml)
'@
    Set-Content -LiteralPath (Join-Path $hostBuild 'CMakeLists.txt') -Value $cmakeLists -Encoding ascii
    $prefixPath = [IO.Path]::GetFullPath($qtHostPath).Replace('\','/')
    $qt6Config = [IO.Path]::GetFullPath((Join-Path $qtHostPath 'lib/cmake/Qt6')).Replace('\','/')
    Write-Output 'Building host KConfig compiler from pinned 6.30.0 source'
    & $cmake -S $hostBuild -B $hostBuild -G Ninja '-DCMAKE_BUILD_TYPE=Release' `
        "-DCMAKE_CXX_COMPILER=$($hostClangCxx.Replace('\','/'))" `
        "-DCMAKE_PREFIX_PATH=$prefixPath" "-DQt6_DIR=$qt6Config"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $hostBuild --target kconfig_compiler
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $compiler = Join-Path $hostBuild 'kconfig_compiler_kf6.exe'
    if (-not (Test-Path -LiteralPath $compiler -PathType Leaf)) {
        throw "Host KConfig compiler was not built: $compiler"
    }
    return $compiler
}

function Set-KF6ConfigCompilerTarget {
    $compiler = [IO.Path]::GetFullPath('build/kf6-host-kconfig-compiler/kconfig_compiler_kf6.exe')
    if (-not (Test-Path -LiteralPath $compiler -PathType Leaf)) {
        throw "Build the host KConfig compiler before selecting it: $compiler"
    }
    $configDir = Join-Path $FrameworksStage 'lib/cmake/KF6Config'
    if (-not (Test-Path -LiteralPath $configDir -PathType Container)) {
        throw "Staged KF6Config package is missing: $configDir"
    }
    $replacement = $compiler.Replace('\','/')
    $rewritten = $false
    foreach ($file in Get-ChildItem -LiteralPath $configDir -File -Filter 'KF6ConfigCompilerTargets*.cmake') {
        $text = [IO.File]::ReadAllText($file.FullName)
        if ($text.Contains($replacement)) {
            $rewritten = $true
            continue
        }
        $updated = $text.Replace('${_IMPORT_PREFIX}/lib/libexec/kf6/kconfig_compiler_kf6', $replacement)
        if ($updated -ne $text) {
            [IO.File]::WriteAllText($file.FullName, $updated)
            $rewritten = $true
        }
    }
    if (-not $rewritten) {
        throw "Could not select the host KConfig compiler in $configDir"
    }
}

function Disable-StagedEcmTranslations {
    # The initial Plasma dependency build has no Qt LinguistTools host package.
    # Skip .po -> .qm processing uniformly so KDE modules can configure and
    # build with English UI resources until qttools is available.
    $poTools = Join-Path $FrameworksStage 'share/ECM/modules/ECMPoQmTools.cmake'
    if (-not (Test-Path -LiteralPath $poTools -PathType Leaf)) {
        throw "Staged ECM translation module is missing: $poTools"
    }
    $path = [IO.Path]::GetFullPath($poTools)
    $content = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    if ($content.Contains('KDE_OS_SKIP_TRANSLATIONS')) { return }
    $needle = 'function(ecm_install_po_files_as_qm podir)' + "`n"
    if (-not $content.Contains($needle)) {
        throw "Unexpected ECM translation layout in $poTools"
    }
    $replacement = $needle +
        "    if (KDE_OS_SKIP_TRANSLATIONS)`n        return()`n    endif()`n"
    $content = $content.Replace($needle, $replacement)
    [IO.File]::WriteAllText($path, $content,
        (New-Object System.Text.UTF8Encoding($false)))
}

function Apply-StagedEcmQmlQueryPatch {
    $path = Join-Path $FrameworksStage 'share/ECM/modules/ECMQueryQt.cmake'
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        return
    }
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    if ($text.Contains('OS build: use the target QML directory')) {
        return
    }
    $needle = "function(ecm_query_qt result_variable qt_variable)`n"
    if (-not $text.Contains($needle)) {
        return
    }
    $replacement = @'
function(ecm_query_qt result_variable qt_variable)
  # OS build: use the target QML directory in cross builds
  if (qt_variable STREQUAL "QT_INSTALL_QML" AND DEFINED OS_QT_TARGET_QMLDIR)
    set(${result_variable} "${OS_QT_TARGET_QMLDIR}" PARENT_SCOPE)
    return()
  endif()
'@
    $text = $text.Replace($needle, $replacement.Replace("`r`n", "`n").TrimEnd() + "`n")
    [IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
}

function Get-KdeConfigureArguments([string]$Component, [string]$Source,
                                  [string]$Build, [string]$ExtraPrefix) {
    Apply-StagedEcmQmlQueryPatch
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
    $resourceDir = (& $clang '-print-resource-dir').Trim()
    $resourceIncludeLong = Join-Path $resourceDir 'include'
    $resourceInclude = (& cmd.exe /d /c "for %I in (`"$resourceIncludeLong`") do @echo %~sI").Trim()
    if (-not (Test-Path -LiteralPath (Join-Path $resourceInclude 'stddef.h') -PathType Leaf)) {
        $resourceInclude = $resourceIncludeLong
    }
    $resourceInclude = $resourceInclude.Replace('\', '/')
    $quotedResourceInclude = $resourceInclude
    $cFlags = "--target=$target -nostdinc -isystem $($cxx.MlibcInclude) -isystem $($cxx.UapiInclude) -idirafter $quotedResourceInclude"
    $cxxFlags = "--target=$target -nostdinc -nostdinc++ -stdlib=libc++ -isystem $($cxx.CxxHeaders) -isystem $($cxx.MlibcInclude) -isystem $($cxx.UapiInclude) -idirafter $quotedResourceInclude"
    $linkFlags = "--target=$target -fuse-ld=lld -nostdlib -L$($cxx.MlibcLib) -L$([IO.Path]::GetFullPath('build/libcxx-x86_64-target/lib').Replace('\','/')) -L$([IO.Path]::GetFullPath('build/libcxxabi-x86_64-port/lib').Replace('\','/'))"
    $mlibcStartupDir = [IO.Path]::GetFullPath((Join-Path $cxx.MlibcLib 'sysdeps/linux'))
    $scrt1 = Join-Path $mlibcStartupDir 'Scrt1.o'
    $crti = Join-Path $mlibcStartupDir 'crti.o'
    $crtn = Join-Path $mlibcStartupDir 'crtn.o'
    foreach ($startup in @($scrt1, $crti, $crtn)) {
        if (-not (Test-Path -LiteralPath $startup -PathType Leaf)) {
            throw "Required target Linux startup object is missing: $startup"
        }
    }
    $scrt1 = $scrt1.Replace('\', '/')
    $crti = $crti.Replace('\', '/')
    $crtn = $crtn.Replace('\', '/')
    $executableCrtnHook = [IO.Path]::GetFullPath('scripts/kde-executable-crtn.cmake')
    if (-not (Test-Path -LiteralPath $executableCrtnHook -PathType Leaf)) {
        throw "KDE executable startup CMake hook is missing: $executableCrtnHook"
    }
    $executableCrtnHook = $executableCrtnHook.Replace('\', '/')
    # Target KDE executables use the mlibc Linux ABI startup, matching the
    # existing mlibc demo link recipe. Shared objects and plugins must not get
    # these startup objects; crtn.o is attached only to executable targets by
    # scripts/kde-executable-crtn.cmake.
    $exeLinkFlags = "$linkFlags -pie -Wl,-e,_start -Wl,--dynamic-linker,/lib/ld.so -Wl,-z,now -Wl,-rpath,/lib $scrt1 $crti"
    $compilerRtBuiltins = Get-ChildItem -LiteralPath 'build/qt6-x86_64-stage/usr/lib/clang' `
        -Recurse -File -Filter 'libclang_rt.builtins-x86_64.a' |
        Select-Object -First 1 -ExpandProperty FullName
    if (-not $compilerRtBuiltins) {
        throw 'The compiler-rt builtins archive required by KDE runtime linking was not found'
    }
    $libffiArchive = [IO.Path]::GetFullPath('build/libffi-x86_64-stage/usr/lib/libffi.a')
    if (-not (Test-Path -LiteralPath $libffiArchive -PathType Leaf)) {
        throw "The target libffi archive required by KDE runtime linking was not found: $libffiArchive"
    }
    $runtimeStandardLibraries = @($compilerRtBuiltins, $libffiArchive) |
        ForEach-Object { $_.Replace('\', '/') }
    $runtimeStandardLibraries = $runtimeStandardLibraries -join ' '
    $prefixes = @(
        [IO.Path]::GetFullPath($qtStage),
        [IO.Path]::GetFullPath($dbusStage),
        [IO.Path]::GetFullPath($FrameworksStage),
        [IO.Path]::GetFullPath($PlasmaFrameworksStage),
        [IO.Path]::GetFullPath($kdeStage),
        [IO.Path]::GetFullPath($ExtraPrefix),
        [IO.Path]::GetFullPath($waylandStage),
        [IO.Path]::GetFullPath($waylandProtocolsStage),
        [IO.Path]::GetFullPath($plasmaWaylandProtocolsStage),
        [IO.Path]::GetFullPath($eglStage)
    ) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -Unique
    $prefixPath = ($prefixes -join ';')
    $rootCandidates = @($prefixes)
    foreach ($prefix in $prefixes) {
        $parent = Split-Path -Parent $prefix
        if ($parent -and (Test-Path -LiteralPath $parent)) {
            $rootCandidates += [IO.Path]::GetFullPath($parent)
        }
    }
    $findRoots = (($rootCandidates | Select-Object -Unique) -join ';')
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

    $hostRuntimePath = [IO.Path]::GetFullPath('build/qt6-host-runtime/bin')
    $hostQtBinPath = [IO.Path]::GetFullPath((Join-Path $qtHostPath 'bin'))
    $hostGettextBin = 'C:\msys64\mingw64\bin'
    $gettextMsgfmt = Join-Path $hostGettextBin 'msgfmt.exe'
    $gettextMsgmerge = Join-Path $hostGettextBin 'msgmerge.exe'
    $gettextToolsAvailable =
        (Test-Path -LiteralPath $gettextMsgfmt -PathType Leaf) -and
        (Test-Path -LiteralPath $gettextMsgmerge -PathType Leaf)
    $currentPath = @($env:PATH -split ';' | Where-Object { $_ })
    $pathPrefix = @($hostRuntimePath, $hostQtBinPath)
    if ($gettextToolsAvailable) {
        $pathPrefix += $hostGettextBin
    }
    $pathPrefix = @($pathPrefix | Select-Object -Unique)
    $remainingPath = @($currentPath | Where-Object { $pathPrefix -notcontains $_ })
    $env:PATH = (($pathPrefix + $remainingPath) -join ';')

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
        "-DCMAKE_EXE_LINKER_FLAGS=$exeLinkFlags -lc++ -lc++abi -lc -lm -lpthread -ldl -lrt -lresolv",
        "-DCMAKE_SHARED_LINKER_FLAGS=$linkFlags -lc++ -lc++abi -lc -lm -lpthread -ldl -lrt -lresolv",
        "-DCMAKE_MODULE_LINKER_FLAGS=$linkFlags -lc++ -lc++abi -lc -lm -lpthread -ldl -lrt -lresolv",
        "-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=$executableCrtnHook",
        "-DKDE_OS_EXECUTABLE_CRTN=$crtn",
        "-DOS_QT_TARGET_QMLDIR=$([IO.Path]::GetFullPath((Join-Path $qtStage 'qml')).Replace('\','/'))",
        "-DCMAKE_CXX_STANDARD_LIBRARIES=$runtimeStandardLibraries",
        "-DCMAKE_C_STANDARD_LIBRARIES=$runtimeStandardLibraries",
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
        '-DBUILD_TESTING=OFF',
        '-DBUILD_PYTHON_BINDINGS=OFF',
        '-DKDE_OS_SKIP_TRANSLATIONS=ON',
        '-DQT_SKIP_AUTO_PLUGIN_INCLUSION=ON'
    )
    $waylandScanner = [IO.Path]::GetFullPath(
        'build/wayland-scanner/src/wayland-scanner.exe')
    if (Test-Path -LiteralPath $waylandScanner -PathType Leaf) {
        $cmakeArgs += "-DWaylandScanner_EXECUTABLE=$($waylandScanner.Replace('\','/'))"
    }
    $waylandGlobalInclude = [IO.Path]::GetFullPath('build/qt6-global-wayland-scanner.cmake')
    if (Test-Path -LiteralPath $waylandGlobalInclude -PathType Leaf) {
        $cmakeArgs += "-DCMAKE_PROJECT_INCLUDE=$($waylandGlobalInclude.Replace('\','/'))"
    }
    $hostGzip = 'C:/msys64/usr/bin/gzip.exe'
    if (Test-Path -LiteralPath $hostGzip -PathType Leaf) {
        $cmakeArgs += @("-DGZIP_EXECUTABLE=$hostGzip", "-Dgzip_EXECUTABLE=$hostGzip")
    }
    if ($gettextToolsAvailable) {
        $cmakeArgs += @(
            "-DGETTEXT_MSGFMT_EXECUTABLE=$([IO.Path]::GetFullPath($gettextMsgfmt).Replace('\','/'))",
            "-DGETTEXT_MSGMERGE_EXECUTABLE=$([IO.Path]::GetFullPath($gettextMsgmerge).Replace('\','/'))"
        )
    }
    $hostToolPrefix = [IO.Path]::GetFullPath('build/qt6-host-tools/usr')
    foreach ($hostToolPackage in @(
        @{ Variable = 'Qt6CoreTools_DIR'; Relative = 'lib/cmake/Qt6CoreToolsHostOverride' },
        @{ Variable = 'Qt6DBusTools_DIR'; Relative = 'lib/cmake/Qt6DBusToolsHostOverride' },
        @{ Variable = 'Qt6QmlTools_DIR'; Relative = 'lib/cmake/Qt6QmlTools' },
        @{ Variable = 'Qt6QuickTools_DIR'; Relative = 'lib/cmake/Qt6QuickTools' },
        @{ Variable = 'Qt6ShaderToolsTools_DIR'; Relative = 'lib/cmake/Qt6ShaderToolsTools' },
        @{ Variable = 'Qt6WaylandScannerTools_DIR'; Relative = 'lib/cmake/Qt6WaylandScannerTools' }
    )) {
        $packageDirectory = Join-Path $hostToolPrefix $hostToolPackage.Relative
        if (Test-Path -LiteralPath $packageDirectory -PathType Container) {
            $packagePath = [IO.Path]::GetFullPath($packageDirectory).Replace('\','/')
            $cmakeArgs += "-D$($hostToolPackage.Variable)=$packagePath"
        }
    }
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
    Invoke-PlasmaFrameworksFetch
    Invoke-PlasmaLibrariesFetch
    Invoke-PinnedCheckout 'KWin' $pin.repositories.kwin.url `
        $pin.repositories.kwin.commit $kwinSource
    Normalize-KWinShaderLineEndings
    Invoke-PinnedCheckout 'KDecoration3' $pin.repositories.kdecoration.url `
        $pin.repositories.kdecoration.commit $kdecorationSource
    Invoke-PinnedCheckout 'KGlobalAccelD' $pin.repositories.kglobalacceld.url `
        $pin.repositories.kglobalacceld.commit $kglobalacceldSource
    Invoke-PinnedCheckout 'QCoro' $pin.repositories.qcoro.url `
        $pin.repositories.qcoro.commit $qcoroSource
    Invoke-PinnedCheckout 'QRencode' $pin.repositories.qrencode.url `
        $pin.repositories.qrencode.commit $qrencodeSource
    Invoke-PinnedCheckout 'Plasma Workspace' $pin.repositories.'plasma-workspace'.url `
        $pin.repositories.'plasma-workspace'.commit $plasmaSource
    Invoke-PinnedCheckout 'Plasma Integration' $pin.repositories.'plasma-integration'.url `
        $pin.repositories.'plasma-integration'.commit $plasmaIntegrationSource
    Invoke-PinnedCheckout 'Breeze' $pin.repositories.breeze.url `
        $pin.repositories.breeze.commit $breezeSource
    Invoke-PinnedCheckout 'KF6 FrameworkIntegration' $pin.repositories.frameworkintegration.url `
        $pin.repositories.frameworkintegration.commit $frameworkIntegrationSource
    Invoke-PinnedCheckout 'KF6 UnitConversion' $pin.repositories.unitconversion.url `
        $pin.repositories.unitconversion.commit $unitConversionSource
    Invoke-PinnedCheckout 'Plasma5Support' $pin.repositories.plasma5support.url `
        $pin.repositories.plasma5support.commit $plasma5SupportSource
    Invoke-PinnedCheckout 'KScreen' $pin.repositories.kscreen.url `
        $pin.repositories.kscreen.commit $kscreenSource
    Invoke-PinnedCheckout 'KDE CLI Tools' $pin.repositories.'kde-cli-tools'.url `
        $pin.repositories.'kde-cli-tools'.commit $kdeCliToolsSource
    Invoke-PinnedCheckout 'KDE xdg-desktop-portal backend' $pin.repositories.'portal-kde'.url `
        $pin.repositories.'portal-kde'.commit $portalKdeSource
    Invoke-PinnedCheckout 'xdg-desktop-portal' $pin.repositories.'portal-core'.url `
        $pin.repositories.'portal-core'.commit $portalCoreSource
    Invoke-PinnedCheckout 'Xwayland' $pin.repositories.xwayland.url `
        $pin.repositories.xwayland.commit $xwaylandSource
    exit 0
}

if ($Action -eq 'BuildHostKConfigCompiler') {
    Build-HostKConfigCompiler
    Set-KF6ConfigCompilerTarget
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
            Disable-StagedEcmTranslations
            Stage-TargetMiniLibraries
            Stage-WaylandProtocols
            Build-PlasmaWaylandProtocols
            continue
        }
        if ($item.Name -eq 'kconfig') {
            Disable-KConfigCompilerIostream
        } elseif ($item.Name -eq 'kpackage') {
            Disable-KPackageToolIostream
        }
        $configure = Get-KdeConfigureArguments 'Frameworks' $item.Source $build $FrameworksStage
        Write-Output "Configuring KF6 module $($item.Name) at pinned release 6.30.0"
        $extraConfigureArgs = @()
        if ($item.Name -eq 'karchive') {
            $extraConfigureArgs = @(
                '-DWITH_BZIP2=OFF', '-DWITH_LIBLZMA=OFF',
                '-DWITH_OPENSSL=OFF', '-DWITH_LIBZSTD=OFF'
            )
        } elseif ($item.Name -eq 'kholidays') {
            Apply-KF6HolidaysPlanParserPatch
            $env:PATH = "C:\msys64\usr\bin;$env:PATH"
            $extraConfigureArgs = @(
                '-DFLEX_EXECUTABLE=C:/msys64/usr/bin/flex.exe',
                '-DBISON_EXECUTABLE=C:/msys64/usr/bin/bison.exe'
            )
        } elseif ($item.Name -eq 'kdbusaddons') {
            $extraConfigureArgs = @('-DWITH_X11=OFF')
        } elseif ($item.Name -eq 'kguiaddons') {
            $extraConfigureArgs = @('-DWITH_X11=OFF', '-DWITH_WAYLAND=OFF')
        } elseif ($item.Name -eq 'kwindowsystem') {
            Apply-KF6WindowSystemWaylandScannerPatch
            $extraConfigureArgs = @('-DKWINDOWSYSTEM_X11=OFF', '-DKWINDOWSYSTEM_WAYLAND=ON')
        } elseif ($item.Name -eq 'kirigami') {
            $hostShaderTools = [IO.Path]::GetFullPath(
                'build/qt6-host-tools/usr/lib/cmake/Qt6ShaderTools').Replace('\','/')
            $extraConfigureArgs = @(
                "-DQt6ShaderTools_DIR=$hostShaderTools", '-DBUILD_EXAMPLES=OFF',
                '-DCMAKE_DISABLE_FIND_PACKAGE_OpenMP=ON'
            )
        } elseif ($item.Name -eq 'kcrash') {
            $extraConfigureArgs = @('-DWITH_X11=OFF')
        } elseif ($item.Name -eq 'kauth') {
            $extraConfigureArgs = @(
                '-DKAUTH_BACKEND_NAME=Fake', '-DKAUTH_HELPER_BACKEND_NAME=Fake'
            )
        } elseif ($item.Name -eq 'kidletime') {
            $extraConfigureArgs = @('-DWITH_X11=OFF', '-DWITH_WAYLAND=OFF')
        } elseif ($item.Name -eq 'kglobalaccel') {
            $extraConfigureArgs = @('-DWITH_X11=OFF')
        }
        & $cmake @configure @extraConfigureArgs '-DBUILD_TESTING=OFF' '-DKDE_INSTALL_LIBDIR=lib'
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --build $build --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $build --prefix ([IO.Path]::GetFullPath($FrameworksStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        if ($item.Name -eq 'kconfig') {
            Build-HostKConfigCompiler
            Set-KF6ConfigCompilerTarget
        }
    }
    exit 0
}

if ($Action -eq 'BuildPlasmaFrameworks') {
    Invoke-PlasmaFrameworksFetch
    Stage-TargetMiniLibraries
    $driveName = [IO.Path]::GetPathRoot($root).TrimEnd('\').TrimEnd(':')
    $drive = Get-PSDrive -Name $driveName
    $reserveBytes = 8GB
    if ($drive.Free -lt ($reserveBytes + 1GB)) {
        throw "Plasma Frameworks build stopped to preserve an 8 GiB disk reserve; currently free: $([math]::Round($drive.Free / 1GB, 2)) GiB."
    }
    foreach ($module in $pin.plasmaFrameworkModules) {
        if ($drive.Free -lt ($reserveBytes + 256MB)) {
            throw "Stopping before KF6 module $($module.name) to preserve an 8 GiB disk reserve. No build artifacts were removed."
        }
        if ($module.name -eq 'kcodecs') {
            Apply-KF6CodecsCstdlibPatch
        }
        if ($module.name -eq 'knotifications') {
            Apply-KF6NotificationsOptionalCanberraPatch
        }
        $extraConfigureArgs = @()
        if ($module.name -eq 'breeze-icons') {
            $hostBreezeTools = Build-HostBreezeIconsTools
            $extraConfigureArgs = @("-DKF6_HOST_TOOLING=$hostBreezeTools",
                '-DWITH_ICON_GENERATION=OFF')
        }
        if ($module.name -eq 'syntax-highlighting') {
            Apply-KF6SyntaxHighlightingRccNoZstdPatch
            $hostSyntaxIndexer = Build-HostSyntaxHighlightingIndexer
            $extraConfigureArgs += @('-DPERL_EXECUTABLE=C:/msys64/usr/bin/perl.exe',
                "-DKATEHIGHLIGHTINGINDEXER_EXECUTABLE=$hostSyntaxIndexer")
        }
        if ($module.name -eq 'solid') {
            Apply-KF6SolidNoFstabBackendPatch
            $env:PATH = "C:\msys64\usr\bin;$env:PATH"
            $extraConfigureArgs += @('-DFLEX_EXECUTABLE=C:/msys64/usr/bin/flex.exe',
                '-DBISON_EXECUTABLE=C:/msys64/usr/bin/bison.exe')
        }
        if ($module.name -eq 'sonnet') {
            $extraConfigureArgs += @('-DSONNET_NO_BACKENDS=ON')
        }
        if ($module.name -eq 'prison') {
            Build-TargetQREncode
            $extraConfigureArgs += @('-DWITH_MULTIMEDIA=OFF', '-DWITH_DMTX=OFF', '-DWITH_ZXING=OFF')
        }
        if ($module.name -eq 'kwallet') {
            $extraConfigureArgs += @('-DBUILD_KSECRETD=OFF', '-DBUILD_KWALLETD=OFF',
                '-DBUILD_KWALLET_QUERY=OFF')
        }
        if ($module.name -eq 'kio') {
            Apply-KF6KioNoGetmntinfoPatch
            Apply-KF6KioNoSslPatch
            Apply-KF6KioFstatatPatch
            Apply-KF6KioNoIostreamPatch
        }
        if ($module.name -eq 'kcmutils') {
            Apply-KF6KcmUtilsNoIostreamPatch
        }
        if ($module.name -eq 'ktextwidgets') {
            $extraConfigureArgs += @('-DWITH_TEXT_TO_SPEECH=OFF')
        }
        if ($module.name -eq 'ktexteditor') {
            Apply-KF6KTextEditorNoTextToSpeechPatch
            Apply-KF6KTextEditorNoIostreamPatch
        }
        $source = Join-Path 'build/kde-src/kf6' $module.name
        $build = Join-Path 'build/kde-kf6-plasma-x86_64' $module.name
        $configure = Get-KdeConfigureArguments 'Frameworks' $source $build $FrameworksStage
        Write-Output "Configuring Plasma KF6 module $($module.name) at pinned release 6.30.0"
        & $cmake @configure @extraConfigureArgs '-DWITH_X11=OFF' '-DBUILD_TESTING=OFF' '-DKDE_INSTALL_LIBDIR=lib' '-DBUILD_PYTHON_BINDINGS=OFF'
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --build $build --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $build --prefix ([IO.Path]::GetFullPath($PlasmaFrameworksStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -eq 'BuildPlasmaLibraries') {
    Invoke-PlasmaLibrariesFetch
    foreach ($module in $pin.plasmaLibraryModules) {
        $source = Join-Path 'build/kde-src' $module.name
        $build = Join-Path 'build/kde-plasma-libs-x86_64' $module.name
        $configure = Get-KdeConfigureArguments 'PlasmaLibrary' $source $build $FrameworksStage
        if ($module.name -eq 'libplasma') {
            Apply-LibPlasmaNoX11HeaderPatch
        }
        if ($module.name -eq 'libksysguard') {
            Apply-LibKSysGuardOptionalDepsPatch
            Apply-LibKSysGuardNoIostreamPatch
        }
        Write-Output "Configuring Plasma library $($module.name) at pinned release 6.8.4"
        & $cmake @configure '-DBUILD_TESTING=OFF' '-DBUILD_QCH=OFF' '-DBUILD_EXAMPLES=OFF'
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --build $build --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $build --prefix ([IO.Path]::GetFullPath($kdeStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -eq 'BuildKWindowSystem') {
    Invoke-KwinFrameworksFetch
    Apply-KF6WindowSystemWaylandScannerPatch
    $source = Join-Path 'build/kde-src/kf6' 'kwindowsystem'
    $build = 'build/kde-kf6-x86_64/kwindowsystem'
    $configure = Get-KdeConfigureArguments 'Frameworks' $source $build $FrameworksStage
    & $cmake @configure '-DKWINDOWSYSTEM_X11=OFF' '-DKWINDOWSYSTEM_WAYLAND=ON' `
        '-DBUILD_TESTING=OFF' '-DKDE_INSTALL_LIBDIR=lib'
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $build --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --install $build --prefix ([IO.Path]::GetFullPath($FrameworksStage))
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    exit 0
}

if ($Action -eq 'BuildPlasmaWaylandProtocols') {
    Invoke-KwinFrameworksFetch
    $ecmConfig = Join-Path $FrameworksStage 'share/ECM/cmake/ECMConfig.cmake'
    if (-not (Test-Path -LiteralPath $ecmConfig -PathType Leaf)) {
        throw "ECM must be staged before building PlasmaWaylandProtocols; run -Action BuildKWinFrameworks."
    }
    Stage-WaylandProtocols
    Build-PlasmaWaylandProtocols
    exit 0
}

if ($Action -in @('ConfigureKWayland', 'BuildKWayland')) {
    Invoke-PinnedCheckout 'KWayland' $pin.repositories.kwayland.url `
        $pin.repositories.kwayland.commit $pin.repositories.kwayland.source
    $build = 'build/kde-kf6-x86_64/kwayland'
    $configure = Get-KdeConfigureArguments 'Frameworks' `
        $pin.repositories.kwayland.source $build $FrameworksStage
    & $cmake @configure '-DBUILD_TESTING=OFF' '-DKDE_INSTALL_LIBDIR=lib'
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildKWayland') {
        & $cmake --build $build --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $build --prefix ([IO.Path]::GetFullPath($FrameworksStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -in @('ConfigureKDecoration', 'BuildKDecoration')) {
    Invoke-PinnedCheckout 'KDecoration3' $pin.repositories.kdecoration.url `
        $pin.repositories.kdecoration.commit $kdecorationSource
    $build = 'build/kde-kwin-x86_64/kdecoration'
    $configure = Get-KdeConfigureArguments 'Frameworks' `
        $kdecorationSource $build $FrameworksStage
    & $cmake @configure '-DBUILD_TESTING=OFF' '-DKDE_INSTALL_LIBDIR=lib'
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildKDecoration') {
        & $cmake --build $build --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $build --prefix ([IO.Path]::GetFullPath($FrameworksStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -in @('ConfigureKGlobalAccelD', 'BuildKGlobalAccelD')) {
    Invoke-PinnedCheckout 'KGlobalAccelD' $pin.repositories.kglobalacceld.url `
        $pin.repositories.kglobalacceld.commit $kglobalacceldSource
    Apply-KGlobalAccelDNoKioPatch
    $build = 'build/kde-kwin-x86_64/kglobalacceld'
    $configure = Get-KdeConfigureArguments 'Frameworks' `
        $kglobalacceldSource $build $FrameworksStage
    & $cmake @configure '-DBUILD_TESTING=OFF' '-DKDE_INSTALL_LIBDIR=lib'
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildKGlobalAccelD') {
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
    Normalize-KWinShaderLineEndings
    Apply-KWinOptionalCanberraPatch
    Apply-KWinOptionalLibcapPatch
    Apply-KWinQtOpenGLPatch
    Apply-KWinRuntimeLinkPatch
    Apply-KWinEffectMetadataPythonPatch
    Apply-KWinNoIostreamPatch
    Apply-KWinWaylandShmPatch
    Apply-KWinNoX11HeaderPatch
    $waylandScannerKde = Build-HostQtWaylandScannerKde
    $configure = Get-KdeConfigureArguments 'KWin' $kwinSource $kwinBuild $FrameworksStage
    $compilerRtBuiltins = Get-ChildItem -LiteralPath 'build/qt6-x86_64-stage/usr/lib/clang' `
        -Recurse -File -Filter 'libclang_rt.builtins-x86_64.a' |
        Select-Object -First 1 -ExpandProperty FullName
    if (-not $compilerRtBuiltins) {
        throw 'The compiler-rt builtins archive required by KWin runtime linking was not found'
    }
    $libffiArchive = [IO.Path]::GetFullPath('build/libffi-x86_64-stage/usr/lib/libffi.a')
    if (-not (Test-Path -LiteralPath $libffiArchive -PathType Leaf)) {
        throw 'The target libffi archive required by KWin runtime linking was not found'
    }
    $runtimeLinkLibraries = @($compilerRtBuiltins, $libffiArchive) |
        ForEach-Object { $_.Replace('\', '/') }
    $configure += @("-DOS_EXTRA_LINK_LIBRARIES=$($runtimeLinkLibraries -join ';')",
        "-DQTWAYLANDSCANNER_KDE_EXECUTABLE=$waylandScannerKde",
        '-U', 'KF6_HOST_TOOLING')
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

if ($Action -in @('ConfigureQCoro', 'BuildQCoro')) {
    Invoke-PinnedCheckout 'QCoro' $pin.repositories.qcoro.url `
        $pin.repositories.qcoro.commit $qcoroSource
    $configure = Get-KdeConfigureArguments 'QCoro' $qcoroSource $qcoroBuild $PlasmaFrameworksStage
    $configure += @(
        '-DUSE_QT_VERSION=6',
        '-DBUILD_TESTING=OFF',
        '-DQCORO_BUILD_EXAMPLES=OFF',
        '-DQCORO_BUILD_TESTING=OFF',
        '-DQCORO_WITH_QTWEBSOCKETS=OFF',
        '-DQCORO_WITH_QTQUICK=OFF',
        '-DQCORO_WITH_QML=OFF',
        '-DQCORO_WITH_QTTEST=OFF'
    )
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildQCoro') {
        & $cmake --build $qcoroBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $cmake --install $qcoroBuild --prefix ([IO.Path]::GetFullPath($PlasmaFrameworksStage))
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    exit 0
}

if ($Action -in @('ConfigurePlasma', 'BuildPlasma')) {
    Invoke-PinnedCheckout 'Plasma Workspace' $pin.repositories.'plasma-workspace'.url `
        $pin.repositories.'plasma-workspace'.commit $plasmaSource
    Stage-ScreenSaverDBusInterface
    Apply-PlasmaWorkspaceReducedDepsPatch
    Apply-PlasmaWorkspaceNoX11LinksPatch
    Apply-DigitalClockNoIcuPatch
    Apply-PlasmaWorkspaceNoIostreamPatch
    Apply-PlasmaWorkspaceNightLightNamespacePatch
    Apply-PlasmaWorkspaceNoX11CodePatch
    $hostKcmGenerator = Build-HostKcmDesktopFileGenerator
    Apply-KCMUtilsHostToolPatch $hostKcmGenerator
    $canberra = Build-TargetCanberraMini
    $configure = Get-KdeConfigureArguments 'Plasma' $plasmaSource $plasmaBuild $FrameworksStage
    $configure += @(
        '-DGLIBC_LOCALE_GEN=OFF',
        '-DUBUNTU_PACKAGEKIT=OFF',
        '-DBUILD_GEOTIMEZONED=OFF',
        '-DWITH_X11=OFF',
        "-DCanberra_LIBRARIES=$($canberra.Library)",
        "-DCanberra_INCLUDE_DIRS=$($canberra.IncludeDir)"
    )
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildPlasma') {
        & $cmake --build $plasmaBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($kdeStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $plasmaBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

if ($Action -in @('ConfigurePlasmaIntegration', 'BuildPlasmaIntegration')) {
    Invoke-PinnedCheckout 'Plasma Integration' $pin.repositories.'plasma-integration'.url `
        $pin.repositories.'plasma-integration'.commit $plasmaIntegrationSource
    Apply-PlasmaIntegrationNoX11Patch
    $configure = Get-KdeConfigureArguments 'PlasmaIntegration' $plasmaIntegrationSource `
        $plasmaIntegrationBuild $kdeStage
    $configure += @(
        '-DBUILD_TESTING=OFF',
        '-DBUILD_QT5=OFF',
        '-DBUILD_QT6=ON',
        '-DWITH_X11=OFF',
        '-DCMAKE_DISABLE_FIND_PACKAGE_XDGDesktopPortalKDE=TRUE'
    )
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildPlasmaIntegration') {
        & $cmake --build $plasmaIntegrationBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($kdeStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $plasmaIntegrationBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

if ($Action -in @('ConfigureBreeze', 'BuildBreeze')) {
    Invoke-PinnedCheckout 'Breeze' $pin.repositories.breeze.url `
        $pin.repositories.breeze.commit $breezeSource
    $hostKcmGenerator = Build-HostKcmDesktopFileGenerator
    Apply-KCMUtilsHostToolPatch $hostKcmGenerator
    $configure = Get-KdeConfigureArguments 'Breeze' $breezeSource $breezeBuild $kdeStage
    $configure += @(
        '-DBUILD_TESTING=OFF',
        '-DBUILD_QT5=OFF',
        '-DBUILD_QT6=ON',
        '-DBUILD_CURSOR=ON',
        '-DBUILD_WITH_QTQUICK=ON',
        '-DWITH_DECORATIONS=ON',
        '-DWITH_WALLPAPERS=ON'
    )
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildBreeze') {
        & $cmake --build $breezeBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($kdeStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $breezeBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

if ($Action -in @('ConfigureFrameworkIntegration', 'BuildFrameworkIntegration')) {
    Invoke-PinnedCheckout 'KF6 FrameworkIntegration' $pin.repositories.frameworkintegration.url `
        $pin.repositories.frameworkintegration.commit $frameworkIntegrationSource
    $configure = Get-KdeConfigureArguments 'FrameworkIntegration' $frameworkIntegrationSource `
        $frameworkIntegrationBuild $PlasmaFrameworksStage
    $configure += @(
        '-DBUILD_TESTING=OFF',
        '-DBUILD_KPACKAGE_INSTALL_HANDLERS=ON'
    )
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildFrameworkIntegration') {
        & $cmake --build $frameworkIntegrationBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($PlasmaFrameworksStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $frameworkIntegrationBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

if ($Action -in @('ConfigureUnitConversion', 'BuildUnitConversion')) {
    Invoke-PinnedCheckout 'KF6 UnitConversion' $pin.repositories.unitconversion.url `
        $pin.repositories.unitconversion.commit $unitConversionSource
    $configure = Get-KdeConfigureArguments 'UnitConversion' $unitConversionSource `
        $unitConversionBuild $PlasmaFrameworksStage
    $configure += @(
        '-DBUILD_TESTING=OFF',
        '-DBUILD_PYTHON_BINDINGS=OFF'
    )
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildUnitConversion') {
        & $cmake --build $unitConversionBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($PlasmaFrameworksStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $unitConversionBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

if ($Action -in @('ConfigurePlasma5Support', 'BuildPlasma5Support')) {
    Invoke-PinnedCheckout 'Plasma5Support' $pin.repositories.plasma5support.url `
        $pin.repositories.plasma5support.commit $plasma5SupportSource
    $configure = Get-KdeConfigureArguments 'Plasma5Support' $plasma5SupportSource `
        $plasma5SupportBuild $kdeStage
    $configure += @('-DBUILD_TESTING=OFF')
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildPlasma5Support') {
        & $cmake --build $plasma5SupportBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($kdeStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $plasma5SupportBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

function Apply-KScreenNoCliPatch {
    $cmakePath = Join-Path $kscreenSource 'CMakeLists.txt'
    if (-not (Test-Path -LiteralPath $cmakePath -PathType Leaf)) {
        throw "KScreen CMakeLists.txt is missing: $cmakePath"
    }
    $text = [IO.File]::ReadAllText($cmakePath)
    $pattern = '(?m)^(\s*)add_subdirectory\(kscreenctl\)\s*$'
    if ($text -notmatch $pattern) { return }
    $replacement = '$1# add_subdirectory(kscreenctl) # skipped: target libc++ lacks iostream localization'
    $text = [regex]::Replace($text, $pattern, $replacement)
    [IO.File]::WriteAllText($cmakePath, $text, [Text.UTF8Encoding]::new($false))
}

if ($Action -in @('ConfigureKScreen', 'BuildKScreen')) {
    Invoke-PinnedCheckout 'KScreen' $pin.repositories.kscreen.url `
        $pin.repositories.kscreen.commit $kscreenSource
    Apply-KScreenNoCliPatch
    $hostKcmGenerator = Build-HostKcmDesktopFileGenerator
    Apply-KCMUtilsHostToolPatch $hostKcmGenerator
    $configure = Get-KdeConfigureArguments 'KScreen' $kscreenSource $kscreenBuild $kdeStage
    $configure += @('-DBUILD_TESTING=OFF')
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildKScreen') {
        & $cmake --build $kscreenBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($kdeStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $kscreenBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

function Apply-KdeCliToolsCompatibilityPatch {
    $source = $kdeCliToolsSource
    $patch = [IO.Path]::GetFullPath('patches/kde/kde-cli-tools-target-compat.patch')
    if (-not (Test-Path -LiteralPath $patch -PathType Leaf)) {
        throw "kde-cli-tools compatibility patch is missing: $patch"
    }
    $cmake = Join-Path $source 'CMakeLists.txt'
    if ([IO.File]::ReadAllText($cmake).Contains('copy_if_different')) {
        return
    }
    & $git -C $source apply $patch
    if ($LASTEXITCODE -ne 0) {
        throw "Applying kde-cli-tools compatibility patch failed: $patch"
    }
}

if ($Action -in @('ConfigureKdeCliTools', 'BuildKdeCliTools')) {
    Invoke-PinnedCheckout 'KDE CLI Tools' $pin.repositories.'kde-cli-tools'.url `
        $pin.repositories.'kde-cli-tools'.commit $kdeCliToolsSource
    Apply-KdeCliToolsCompatibilityPatch
    $hostKcmGenerator = Build-HostKcmDesktopFileGenerator
    Apply-KCMUtilsHostToolPatch $hostKcmGenerator
    $configure = Get-KdeConfigureArguments 'KDE CLI Tools' $kdeCliToolsSource `
        $kdeCliToolsBuild $kdeStage
    $configure += @(
        '-DBUILD_TESTING=OFF',
        '-DBUILD_DOC=OFF',
        '-DWITH_X11=OFF'
    )
    & $cmake @configure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if ($Action -eq 'BuildKdeCliTools') {
        & $cmake --build $kdeCliToolsBuild --parallel $Jobs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        $stageRoot = Split-Path -Parent ([IO.Path]::GetFullPath($kdeStage))
        $previousDestdir = $env:DESTDIR
        $installExit = 0
        $env:DESTDIR = $stageRoot
        try {
            & $cmake --install $kdeCliToolsBuild --prefix '/usr'
            $installExit = $LASTEXITCODE
        } finally {
            if ($null -eq $previousDestdir) {
                Remove-Item Env:DESTDIR -ErrorAction SilentlyContinue
            } else {
                $env:DESTDIR = $previousDestdir
            }
        }
        if ($installExit -ne 0) { exit $installExit }
    }
    exit 0
}

function Stage-KdeRuntimeFonts {
    $manifestPath = [IO.Path]::GetFullPath('config/kde-runtime-fonts.json')
    if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
        throw "KDE runtime font manifest is missing: $manifestPath"
    }
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if ($manifest.schema -ne 'os-kde-runtime-fonts-v1') {
        throw "Unexpected KDE runtime font manifest schema: $($manifest.schema)"
    }
    if (-not $manifest.fonts -or -not $manifest.licenses) {
        throw 'KDE runtime font manifest has no font or license entries.'
    }
    $qtGuiConfig = Join-Path $qtStage 'include/QtGui/qtgui-config.h'
    if (-not (Test-Path -LiteralPath $qtGuiConfig -PathType Leaf)) {
        throw "Target QtGui feature header is missing: $qtGuiConfig"
    }
    $qtFeatures = [IO.File]::ReadAllText($qtGuiConfig)
    if ($qtFeatures -notmatch '#define QT_FEATURE_freetype 1') {
        throw 'Target Qt is not built with FreeType; KDE runtime fonts require the FreeType font database.'
    }
    if ($qtFeatures -match '#define QT_FEATURE_fontconfig 1') {
        throw 'Target Qt uses fontconfig; stage fonts through the fontconfig configuration instead.'
    }

    $downloadDir = [IO.Path]::GetFullPath('build/kde-fonts-downloads')
    $fontDir = Join-Path $kdeStage 'lib/fonts'
    $licenseDir = Join-Path $kdeStage 'share/licenses/kde-fonts'
    New-Item -ItemType Directory -Force -Path $downloadDir, $fontDir, $licenseDir | Out-Null

    $previousProgress = $ProgressPreference
    $ProgressPreference = 'SilentlyContinue'
    try {
        foreach ($item in $manifest.fonts) {
            if ($item.name -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*$') {
                throw "Unsafe KDE font asset name: $($item.name)"
            }
            if ($item.sha256 -notmatch '^[0-9a-fA-F]{64}$') {
                throw "Invalid SHA-256 for KDE font asset: $($item.name)"
            }
            $cached = Join-Path $downloadDir $item.name
            $expected = $item.sha256.ToLowerInvariant()
            $valid = $false
            if (Test-Path -LiteralPath $cached -PathType Leaf) {
                $valid = ((Get-FileHash -LiteralPath $cached -Algorithm SHA256).Hash.ToLowerInvariant() -eq $expected)
            }
            if (-not $valid) {
                Invoke-WebRequest -Uri $item.url -OutFile $cached -UseBasicParsing -TimeoutSec 600
            }
            $actual = (Get-FileHash -LiteralPath $cached -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($actual -ne $expected) {
                throw "KDE font checksum mismatch for $($item.name): $actual"
            }
            Copy-Item -LiteralPath $cached -Destination (Join-Path $fontDir $item.name) -Force
        }
        foreach ($item in $manifest.licenses) {
            if ($item.name -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*$') {
                throw "Unsafe KDE font license name: $($item.name)"
            }
            if ($item.sha256 -notmatch '^[0-9a-fA-F]{64}$') {
                throw "Invalid SHA-256 for KDE font license: $($item.name)"
            }
            $cached = Join-Path $downloadDir $item.name
            $expected = $item.sha256.ToLowerInvariant()
            $valid = $false
            if (Test-Path -LiteralPath $cached -PathType Leaf) {
                $valid = ((Get-FileHash -LiteralPath $cached -Algorithm SHA256).Hash.ToLowerInvariant() -eq $expected)
            }
            if (-not $valid) {
                Invoke-WebRequest -Uri $item.url -OutFile $cached -UseBasicParsing -TimeoutSec 600
            }
            $actual = (Get-FileHash -LiteralPath $cached -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($actual -ne $expected) {
                throw "KDE font license checksum mismatch for $($item.name): $actual"
            }
            Copy-Item -LiteralPath $cached -Destination (Join-Path $licenseDir $item.name) -Force
        }
    } finally {
        $ProgressPreference = $previousProgress
    }
    Copy-Item -LiteralPath $manifestPath -Destination (Join-Path $licenseDir 'fonts-manifest.json') -Force
    $fontCount = @($manifest.fonts).Count
    $licenseCount = @($manifest.licenses).Count
    Write-Output "Staged $fontCount font files and $licenseCount license files in $fontDir"
}

if ($Action -eq 'StageKdeFonts') {
    Stage-KdeRuntimeFonts
    exit 0
}

if ($Action -eq 'CleanTargetElfRpaths') {
    $stages = @(Get-ChildItem -Path 'build' -Directory -Filter '*-stage' |
        ForEach-Object { $_.FullName })
    if ($stages.Count -eq 0) {
        throw 'No target ELF stages were found under build/*-stage.'
    }
    & python 'scripts/clean-elf-rpaths.py' @stages --apply
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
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
