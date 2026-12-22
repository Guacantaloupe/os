param(
    [ValidateSet('Fetch', 'Build')]
    [string]$Action = 'Build',
    [ValidateRange(1, 8)]
    [int]$Jobs = 2
)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$env:PYTHONUTF8 = '1'

$pin = Get-Content -LiteralPath (Join-Path $root 'config/graphics-dependencies.json') -Raw |
    ConvertFrom-Json
$git = (Get-Command git.exe -ErrorAction Stop).Source
$cmake = (Get-Command cmake -ErrorAction Stop).Source
$ninja = (Get-Command ninja -ErrorAction Stop).Source
$meson = 'C:\msys64\mingw64\bin\meson.exe'
$pkgConfig = 'C:\msys64\mingw64\bin\pkg-config.exe'
$clang = 'C:\msys64\clang64\bin\clang.exe'
$clangxx = 'C:\msys64\clang64\bin\clang++.exe'
$llvmAr = 'C:\msys64\clang64\bin\llvm-ar.exe'
$llvmStrip = 'C:\msys64\clang64\bin\llvm-strip.exe'
$toolchain = Join-Path $root 'config/os-x86_64-mlibc.cmake'
$mlibcStage = [IO.Path]::GetFullPath((Join-Path $root 'build/mlibc-x86_64-shared-stage'))
$eglStage = [IO.Path]::GetFullPath((Join-Path $root 'build/mesa-egl-x86_64-stage/usr'))
$stageParent = Split-Path -Parent $eglStage

foreach ($tool in @($git, $cmake, $ninja, $meson, $pkgConfig, $clang, $clangxx,
                     $llvmAr, $llvmStrip, $toolchain)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Required graphics dependency tool is missing: $tool"
    }
}
if (-not (Test-Path -LiteralPath (Join-Path $eglStage 'lib/pkgconfig/egl.pc') -PathType Leaf)) {
    throw "Target EGL prefix is not ready: $eglStage"
}

function ConvertTo-BuildPath([string]$Path) {
    return ([IO.Path]::GetFullPath($Path)).Replace('\', '/')
}

function Invoke-PinnedCheckout([string]$Name, [string]$Url, [string]$Commit,
                               [string]$Source) {
    $sourcePath = [IO.Path]::GetFullPath((Join-Path $root $Source))
    if (-not (Test-Path -LiteralPath (Join-Path $sourcePath '.git'))) {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $sourcePath) |
            Out-Null
        & $git clone --no-checkout $Url $sourcePath
        if ($LASTEXITCODE -ne 0) { throw "git clone failed for $Name" }
    }
    $current = & $git -C $sourcePath rev-parse HEAD 2>$null
    if ($LASTEXITCODE -ne 0 -or $current.Trim() -ne $Commit) {
        & $git -C $sourcePath fetch --tags --force origin $Commit
        if ($LASTEXITCODE -ne 0) { throw "git fetch failed for $Name" }
        & $git -C $sourcePath checkout --detach $Commit
        if ($LASTEXITCODE -ne 0) { throw "git checkout failed for $Name" }
    }
    $actual = (& $git -C $sourcePath rev-parse HEAD).Trim()
    if ($actual -ne $Commit) {
        throw "$Name checkout mismatch: $actual, expected $Commit"
    }
    Write-Output "$Name matches pin $Commit"
}

$repositories = @(
    @{ Name = 'Vulkan-Headers'; Pin = $pin.repositories.'vulkan-headers' },
    @{ Name = 'Vulkan-Loader'; Pin = $pin.repositories.'vulkan-loader' },
    @{ Name = 'libepoxy'; Pin = $pin.repositories.libepoxy },
    @{ Name = 'xkbcommon'; Pin = $pin.repositories.xkbcommon },
    @{ Name = 'libxcvt'; Pin = $pin.repositories.libxcvt },
    @{ Name = 'lcms2'; Pin = $pin.repositories.lcms2 },
    @{ Name = 'libdisplay-info'; Pin = $pin.repositories.'libdisplay-info' },
    @{ Name = 'libdrm'; Pin = $pin.repositories.libdrm },
    @{ Name = 'libudev-zero'; Pin = $pin.repositories.'libudev-zero' },
    @{ Name = 'libevdev'; Pin = $pin.repositories.libevdev },
    @{ Name = 'mtdev'; Pin = $pin.repositories.mtdev },
    @{ Name = 'libinput'; Pin = $pin.repositories.libinput },
    @{ Name = 'hwdata'; Pin = $pin.repositories.hwdata }
)

function Fetch-GraphicsDependencies {
    foreach ($repo in $repositories) {
        Invoke-PinnedCheckout $repo.Name $repo.Pin.url $repo.Pin.commit $repo.Pin.source
    }
}

function Apply-LibinputMesonPatch {
    $mesonPath = Join-Path $libinputSource 'meson.build'
    $mesonText = [IO.File]::ReadAllText($mesonPath).Replace("`r`n", "`n")
    if ($mesonText.Contains("workdir : '/tmp'")) {
        $mesonText = $mesonText.Replace("workdir : '/tmp'",
            'workdir : meson.current_build_dir()')
        [IO.File]::WriteAllText($mesonPath, $mesonText,
            (New-Object System.Text.UTF8Encoding($false)))
    }
}

function Apply-LibDisplayInfoLocalPnpPatch {
    $pnpIds = Join-Path $hwdataSource 'pnp.ids'
    if (-not (Test-Path -LiteralPath $pnpIds -PathType Leaf)) {
        throw "hwdata pnp.ids is missing: $pnpIds"
    }
    Copy-Item -LiteralPath $pnpIds -Destination (Join-Path $libdisplayInfoSource 'pnp.ids') -Force
    $mesonPath = Join-Path $libdisplayInfoSource 'meson.build'
    $mesonText = [IO.File]::ReadAllText($mesonPath).Replace("`r`n", "`n")
    if (-not $mesonText.Contains("pnp_ids = files('pnp.ids')")) {
        $pattern = '(?s)dep_hwdata = dependency\([^\r\n]*\n.*?\nendif\r?\n'
        $updated = [regex]::Replace($mesonText, $pattern,
            "pnp_ids = files('pnp.ids')`n", 1)
        if ($updated -eq $mesonText) {
            throw "libdisplay-info hwdata block was not found in $mesonPath"
        }
        [IO.File]::WriteAllText($mesonPath, $updated,
            (New-Object System.Text.UTF8Encoding($false)))
    }
}

if ($Action -eq 'Fetch') {
    Fetch-GraphicsDependencies
    exit 0
}

Fetch-GraphicsDependencies
$env:PATH = "C:\msys64\mingw64\bin;C:\msys64\clang64\bin;$env:PATH"

$eglPrefix = ConvertTo-BuildPath $eglStage
$stageParentUnix = ConvertTo-BuildPath $stageParent
$toolchainUnix = ConvertTo-BuildPath $toolchain
$pkgConfigUnix = ConvertTo-BuildPath $pkgConfig

$vulkanHeadersSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.'vulkan-headers'.source))
$vulkanLoaderSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.'vulkan-loader'.source))
$epoxySource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.libepoxy.source))
$xkbcommonSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.xkbcommon.source))
$libxcvtSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.libxcvt.source))
$lcms2Source = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.lcms2.source))
$libdisplayInfoSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.'libdisplay-info'.source))
$libdrmSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.libdrm.source))
$libudevZeroSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.'libudev-zero'.source))
$libevdevSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.libevdev.source))
$mtdevSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.mtdev.source))
$libinputSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.libinput.source))
$hwdataSource = [IO.Path]::GetFullPath(
    (Join-Path $root $pin.repositories.hwdata.source))

$graphicsBuildRoot = Join-Path $root 'build/graphics-deps'
$vulkanHeadersBuild = Join-Path $graphicsBuildRoot 'vulkan-headers'
$vulkanLoaderBuild = Join-Path $graphicsBuildRoot 'vulkan-loader'
$epoxyBuild = Join-Path $graphicsBuildRoot 'libepoxy'
$xkbcommonBuild = Join-Path $graphicsBuildRoot 'xkbcommon'
$libxcvtBuild = Join-Path $graphicsBuildRoot 'libxcvt'
$lcms2Build = Join-Path $graphicsBuildRoot 'lcms2'
$libdisplayInfoBuild = Join-Path $graphicsBuildRoot 'libdisplay-info'
$libdrmBuild = Join-Path $graphicsBuildRoot 'libdrm'
$libudevZeroBuild = Join-Path $graphicsBuildRoot 'libudev-zero'
$libevdevBuild = Join-Path $graphicsBuildRoot 'libevdev'
$mtdevBuild = Join-Path $graphicsBuildRoot 'mtdev'
$libinputBuild = Join-Path $graphicsBuildRoot 'libinput'
New-Item -ItemType Directory -Force -Path $graphicsBuildRoot | Out-Null

Write-Output 'Building and staging Vulkan-Headers'
& $cmake -S $vulkanHeadersSource -B $vulkanHeadersBuild -G Ninja `
    '-DCMAKE_BUILD_TYPE=Release' "-DCMAKE_INSTALL_PREFIX=$eglPrefix" `
    "-DCMAKE_C_COMPILER=$clang" "-DCMAKE_CXX_COMPILER=$clangxx" `
    '-DVULKAN_HEADERS_ENABLE_TESTS=OFF' '-DVULKAN_HEADERS_ENABLE_MODULE=OFF'
if ($LASTEXITCODE -ne 0) { throw 'Vulkan-Headers configure failed' }
& $cmake --build $vulkanHeadersBuild --target install --parallel $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Vulkan-Headers install failed' }

$vulkanHeadersDir = ConvertTo-BuildPath (Join-Path $eglStage 'share/cmake/VulkanHeaders')
Write-Output 'Building and staging Vulkan-Loader'
& $cmake -S $vulkanLoaderSource -B $vulkanLoaderBuild -G Ninja `
    "-DCMAKE_TOOLCHAIN_FILE=$toolchainUnix" '-DCMAKE_BUILD_TYPE=Release' `
    "-DCMAKE_INSTALL_PREFIX=$eglPrefix" '-DBUILD_TESTS=OFF' `
    '-DBUILD_WSI_XCB_SUPPORT=OFF' '-DBUILD_WSI_XLIB_SUPPORT=OFF' `
    '-DBUILD_WSI_XLIB_XRANDR_SUPPORT=OFF' '-DBUILD_WSI_WAYLAND_SUPPORT=OFF' `
    "-DVulkanHeaders_DIR=$vulkanHeadersDir" "-DCMAKE_PREFIX_PATH=$eglPrefix" `
    '-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH' `
    "-DPKG_CONFIG_EXECUTABLE=$pkgConfigUnix"
if ($LASTEXITCODE -ne 0) { throw 'Vulkan-Loader configure failed' }
& $cmake --build $vulkanLoaderBuild --target install --parallel $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Vulkan-Loader install failed' }

$resourceDir = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE -ne 0 -or -not $resourceDir) {
    throw "Could not query the Clang resource directory from $clang"
}
$resourceInclude = ConvertTo-BuildPath (Join-Path $resourceDir 'include')
$mlibcInclude = ConvertTo-BuildPath (Join-Path $mlibcStage 'include')
$uapiInclude = ConvertTo-BuildPath 'build/linux-uapi-clean/usr/include'
$mlibcLib = ConvertTo-BuildPath (Join-Path $mlibcStage 'lib')
$eglLib = ConvertTo-BuildPath (Join-Path $eglStage 'lib')
$eglPkgConfig = ConvertTo-BuildPath (Join-Path $eglStage 'lib/pkgconfig')
$clangUnix = ConvertTo-BuildPath $clang
$clangxxUnix = ConvertTo-BuildPath $clangxx
$llvmArUnix = ConvertTo-BuildPath $llvmAr
$llvmStripUnix = ConvertTo-BuildPath $llvmStrip
$mlibcStageUnix = ConvertTo-BuildPath $mlibcStage

$crossFile = Join-Path $graphicsBuildRoot 'libepoxy-x86_64-cross.ini'
$crossContent = @"
[binaries]
c = '$clangUnix'
ar = '$llvmArUnix'
strip = '$llvmStripUnix'
pkg-config = '$pkgConfigUnix'

[properties]
sys_root = '$mlibcStageUnix'
pkg_config_libdir = ['$eglPkgConfig']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'

[built-in options]
c_args = ['--target=x86_64-unknown-linux-gnu', '-nostdinc', '-idirafter', '$resourceInclude', '-isystem', '$uapiInclude', '-isystem', '$mlibcInclude', '-D_DEFAULT_SOURCE', '-D_GNU_SOURCE']
c_link_args = ['--target=x86_64-unknown-linux-gnu', '-fuse-ld=lld', '-nostdlib', '-L$mlibcLib', '-L$eglLib', '-lc', '-lm', '-lpthread', '-ldl']
default_library = 'shared'
"@
[IO.File]::WriteAllText($crossFile, $crossContent,
    (New-Object System.Text.UTF8Encoding($false)))

if (Test-Path -LiteralPath $epoxyBuild) {
    Remove-Item -LiteralPath $epoxyBuild -Recurse -Force
}
Write-Output 'Building and staging libepoxy'
& $meson setup $epoxyBuild $epoxySource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release `
    -Dglx=no -Dx11=false -Degl=yes -Dtests=false -Ddocs=false
if ($LASTEXITCODE -ne 0) { throw 'libepoxy configure failed' }
& $meson compile -C $epoxyBuild -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'libepoxy compile failed' }
foreach ($alias in @('libepoxy.so.0', 'libepoxy.so')) {
    $aliasPath = Join-Path $eglStage "lib/$alias"
    if (Test-Path -LiteralPath $aliasPath) {
        Remove-Item -LiteralPath $aliasPath -Force
    }
}
& $meson install -C $epoxyBuild --no-rebuild --destdir $stageParentUnix
if ($LASTEXITCODE -ne 0) { throw 'libepoxy install failed' }

$epoxyLibrary = Join-Path $eglStage 'lib/libepoxy.so.0.0.0'
if (-not (Test-Path -LiteralPath $epoxyLibrary -PathType Leaf)) {
    throw "libepoxy install did not produce $epoxyLibrary"
}
foreach ($alias in @('libepoxy.so.0', 'libepoxy.so')) {
    Copy-Item -LiteralPath $epoxyLibrary -Destination (Join-Path $eglStage "lib/$alias") -Force
}
$epoxyPc = Join-Path $eglStage 'lib/pkgconfig/epoxy.pc'
$pcText = [IO.File]::ReadAllText($epoxyPc)
if (-not $pcText.Contains('prefix=/usr')) {
    throw "libepoxy pkg-config prefix was not found: $epoxyPc"
}
$pcText = $pcText.Replace('prefix=/usr', "prefix=$eglPrefix")
[IO.File]::WriteAllText($epoxyPc, $pcText, (New-Object System.Text.UTF8Encoding($false)))

$env:PATH = "C:\msys64\usr\bin;$env:PATH"
if (Test-Path -LiteralPath $xkbcommonBuild) {
    Remove-Item -LiteralPath $xkbcommonBuild -Recurse -Force
}
Write-Output 'Building and staging xkbcommon'
& $meson setup $xkbcommonBuild $xkbcommonSource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release `
    -Denable-tools=false -Denable-x11=false -Denable-docs=false `
    -Denable-wayland=false -Denable-xkbregistry=false `
    -Denable-bash-completion=false
if ($LASTEXITCODE -ne 0) { throw 'xkbcommon configure failed' }
& $meson compile -C $xkbcommonBuild xkbcommon -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'xkbcommon compile failed' }
foreach ($alias in @('libxkbcommon.so.0', 'libxkbcommon.so')) {
    $aliasPath = Join-Path $eglStage "lib/$alias"
    if (Test-Path -LiteralPath $aliasPath) {
        Remove-Item -LiteralPath $aliasPath -Force
    }
}
& $meson install -C $xkbcommonBuild --no-rebuild --destdir $stageParentUnix
if ($LASTEXITCODE -ne 0) { throw 'xkbcommon install failed' }

$xcLibrary = Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') `
    -Filter 'libxkbcommon.so.0.*' -File | Select-Object -First 1
if (-not $xcLibrary) { throw 'xkbcommon install did not produce libxkbcommon.so.0.*' }
foreach ($alias in @('libxkbcommon.so.0', 'libxkbcommon.so')) {
    Copy-Item -LiteralPath $xcLibrary.FullName -Destination (Join-Path $eglStage "lib/$alias") -Force
}
$xkbcommonPc = Join-Path $eglStage 'lib/pkgconfig/xkbcommon.pc'
$xkbPcText = [IO.File]::ReadAllText($xkbcommonPc)
if (-not $xkbPcText.Contains('prefix=/usr')) {
    throw "xkbcommon pkg-config prefix was not found: $xkbcommonPc"
}
$xkbPcText = $xkbPcText.Replace('prefix=/usr', "prefix=$eglPrefix")
[IO.File]::WriteAllText($xkbcommonPc, $xkbPcText,
    (New-Object System.Text.UTF8Encoding($false)))

if (Test-Path -LiteralPath $libxcvtBuild) {
    Remove-Item -LiteralPath $libxcvtBuild -Recurse -Force
}
Write-Output 'Building and staging libxcvt'
& $meson setup $libxcvtBuild $libxcvtSource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release
if ($LASTEXITCODE -ne 0) { throw 'libxcvt configure failed' }
& $meson compile -C $libxcvtBuild xcvt -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'libxcvt compile failed' }
$xcvtLibrary = Get-ChildItem -LiteralPath $libxcvtBuild -Recurse -File `
    -Filter 'libxcvt.so.0.*' | Select-Object -First 1
if (-not $xcvtLibrary) {
    throw 'libxcvt build did not produce libxcvt.so.0.*'
}
Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') -Filter 'libxcvt.so*' `
    -File | Remove-Item -Force
Copy-Item -LiteralPath $xcvtLibrary.FullName `
    -Destination (Join-Path $eglStage "lib/$($xcvtLibrary.Name)") -Force
foreach ($alias in @('libxcvt.so.0', 'libxcvt.so')) {
    Copy-Item -LiteralPath $xcvtLibrary.FullName `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
$xcvtIncludeDir = Join-Path $eglStage 'include/libxcvt'
New-Item -ItemType Directory -Force -Path $xcvtIncludeDir | Out-Null
Copy-Item -Path (Join-Path $libxcvtSource 'include/libxcvt/*') `
    -Destination $xcvtIncludeDir -Recurse -Force
$xcvtPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: libxcvt
Description: VESA CVT standard timing modelines generator
Version: 0.1.3
Libs: -L${libdir} -lxcvt
Cflags: -I${includedir}
'@
$xcvtPcText = $xcvtPcText.Replace('__PREFIX__', $eglPrefix)
[IO.File]::WriteAllText((Join-Path $eglStage 'lib/pkgconfig/libxcvt.pc'),
    $xcvtPcText, (New-Object System.Text.UTF8Encoding($false)))

if (Test-Path -LiteralPath $lcms2Build) {
    Remove-Item -LiteralPath $lcms2Build -Recurse -Force
}
Write-Output 'Building and staging lcms2'
& $meson setup $lcms2Build $lcms2Source --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release `
    -Dtests=disabled -Djpeg=disabled -Dtiff=disabled -Dutils=false `
    -Dfastfloat=false -Dthreaded=false
if ($LASTEXITCODE -ne 0) { throw 'lcms2 configure failed' }
& $meson compile -C $lcms2Build lcms2 -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'lcms2 compile failed' }
Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') -Filter 'liblcms2.so*' `
    -File | Remove-Item -Force
& $meson install -C $lcms2Build --no-rebuild --destdir $stageParentUnix
if ($LASTEXITCODE -ne 0) { throw 'lcms2 install failed' }
$lcmsLibrary = Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') `
    -Filter 'liblcms2.so.*' -File |
    Where-Object { $_.Name -match '^liblcms2\.so\.\d+\.\d+\.\d+$' } |
    Select-Object -First 1
if (-not $lcmsLibrary) {
    throw 'lcms2 install did not produce liblcms2.so.X.Y.Z'
}
foreach ($alias in @('liblcms2.so.2', 'liblcms2.so')) {
    Copy-Item -LiteralPath $lcmsLibrary.FullName `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
$lcmsPc = Join-Path $eglStage 'lib/pkgconfig/lcms2.pc'
if (-not (Test-Path -LiteralPath $lcmsPc -PathType Leaf)) {
    throw "lcms2 pkg-config file is missing: $lcmsPc"
}
$lcmsPcText = [IO.File]::ReadAllText($lcmsPc)
if (-not $lcmsPcText.Contains('prefix=/usr')) {
    throw "lcms2 pkg-config prefix was not found: $lcmsPc"
}
$lcmsPcText = $lcmsPcText.Replace('prefix=/usr', "prefix=$eglPrefix")
[IO.File]::WriteAllText($lcmsPc, $lcmsPcText,
    (New-Object System.Text.UTF8Encoding($false)))

Apply-LibDisplayInfoLocalPnpPatch
if (Test-Path -LiteralPath $libdisplayInfoBuild) {
    Remove-Item -LiteralPath $libdisplayInfoBuild -Recurse -Force
}
Write-Output 'Building and staging libdisplay-info'
& $meson setup $libdisplayInfoBuild $libdisplayInfoSource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release
if ($LASTEXITCODE -ne 0) { throw 'libdisplay-info configure failed' }
& $meson compile -C $libdisplayInfoBuild display-info -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'libdisplay-info compile failed' }
Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') `
    -Filter 'libdisplay-info.so*' -File | Remove-Item -Force
$diLibrary = Get-ChildItem -LiteralPath $libdisplayInfoBuild -Recurse -File `
    -Filter 'libdisplay-info.so.0.*' | Select-Object -First 1
if (-not $diLibrary) {
    throw 'libdisplay-info build did not produce libdisplay-info.so.0.*'
}
Copy-Item -LiteralPath $diLibrary.FullName `
    -Destination (Join-Path $eglStage "lib/$($diLibrary.Name)") -Force
foreach ($alias in @('libdisplay-info.so.2', 'libdisplay-info.so')) {
    Copy-Item -LiteralPath $diLibrary.FullName `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
$diIncludeDir = Join-Path $eglStage 'include/libdisplay-info'
New-Item -ItemType Directory -Force -Path $diIncludeDir | Out-Null
Copy-Item -Path (Join-Path $libdisplayInfoSource 'include/libdisplay-info/*') `
    -Destination $diIncludeDir -Recurse -Force
$diPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: libdisplay-info
Description: EDID and DisplayID library
Version: 0.2.0
Libs: -L${libdir} -ldisplay-info
Cflags: -I${includedir}
'@
$diPcText = $diPcText.Replace('__PREFIX__', $eglPrefix)
[IO.File]::WriteAllText((Join-Path $eglStage 'lib/pkgconfig/libdisplay-info.pc'),
    $diPcText, (New-Object System.Text.UTF8Encoding($false)))

if (Test-Path -LiteralPath $libdrmBuild) {
    Remove-Item -LiteralPath $libdrmBuild -Recurse -Force
}
Write-Output 'Building and staging libdrm'
& $meson setup $libdrmBuild $libdrmSource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release `
    -Dintel=disabled -Dradeon=disabled -Damdgpu=disabled -Dnouveau=disabled `
    -Dvmwgfx=disabled -Domap=disabled -Dexynos=disabled -Dfreedreno=disabled `
    -Dtegra=disabled -Dvc4=disabled -Detnaviv=disabled -Dtests=false `
    -Dman-pages=disabled -Dcairo-tests=disabled -Dvalgrind=disabled `
    -Dudev=false -Dinstall-test-programs=false -Dfreedreno-kgsl=false
if ($LASTEXITCODE -ne 0) { throw 'libdrm configure failed' }
& $meson compile -C $libdrmBuild drm -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'libdrm compile failed' }
Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') `
    -Filter 'libdrm.so*' -File | Remove-Item -Force
$libdrmLibrary = Get-ChildItem -LiteralPath $libdrmBuild -Recurse -File `
    -Filter 'libdrm.so.2.*' | Select-Object -First 1
if (-not $libdrmLibrary) {
    throw 'libdrm build did not produce libdrm.so.2.*'
}
Copy-Item -LiteralPath $libdrmLibrary.FullName `
    -Destination (Join-Path $eglStage "lib/$($libdrmLibrary.Name)") -Force
foreach ($alias in @('libdrm.so.2', 'libdrm.so')) {
    Copy-Item -LiteralPath $libdrmLibrary.FullName `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
foreach ($header in @('xf86drm.h', 'xf86drmMode.h', 'libsync.h')) {
    Copy-Item -LiteralPath (Join-Path $libdrmSource $header) `
        -Destination (Join-Path $eglStage "include/$header") -Force
}
$libdrmIncludeDir = Join-Path $eglStage 'include/libdrm'
New-Item -ItemType Directory -Force -Path $libdrmIncludeDir | Out-Null
Copy-Item -Path (Join-Path $libdrmSource 'include/drm/*.h') `
    -Destination $libdrmIncludeDir -Force
$libdrmPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: libdrm
Description: Userspace interface to kernel DRM services
Version: 2.4.134
Libs: -L${libdir} -ldrm
Cflags: -I${includedir} -I${includedir}/libdrm
'@
$libdrmPcText = $libdrmPcText.Replace('__PREFIX__', $eglPrefix)
[IO.File]::WriteAllText((Join-Path $eglStage 'lib/pkgconfig/libdrm.pc'),
    $libdrmPcText, (New-Object System.Text.UTF8Encoding($false)))

$libudevMonitorSource = Join-Path $libudevZeroSource 'udev_monitor.c'
$libudevMonitorPatch = Join-Path $root 'patches/graphics/libudev-zero-netlink-monitor-fallback.patch'
if (-not (Test-Path -LiteralPath $libudevMonitorPatch -PathType Leaf)) {
    throw "libudev-zero monitor fallback patch is missing: $libudevMonitorPatch"
}
if (-not ([IO.File]::ReadAllText($libudevMonitorSource)).Contains('udev_monitor->dummy')) {
    & $git -C $libudevZeroSource apply $libudevMonitorPatch
    if ($LASTEXITCODE -ne 0) {
        throw "Applying libudev-zero monitor fallback patch failed: $libudevMonitorPatch"
    }
}
if (Test-Path -LiteralPath $libudevZeroBuild) {
    Remove-Item -LiteralPath $libudevZeroBuild -Recurse -Force
}
Write-Output 'Building and staging libudev-zero'
& $meson setup $libudevZeroBuild $libudevZeroSource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release `
    -Ddefault_library=shared
if ($LASTEXITCODE -ne 0) { throw 'libudev-zero configure failed' }
& $meson compile -C $libudevZeroBuild udev -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'libudev-zero compile failed' }
$libudevCandidates = Get-ChildItem -LiteralPath $libudevZeroBuild `
    -Recurse -File -Filter 'libudev.so*'
$libudevLibrary = $libudevCandidates |
    Where-Object { $_.Name -match '^libudev\.so\.1(\.|$)' } |
    Sort-Object Length -Descending | Select-Object -First 1
if (-not $libudevLibrary) {
    $libudevLibrary = $libudevCandidates |
        Where-Object { $_.Name -eq 'libudev.so' } |
        Select-Object -First 1
}
if (-not $libudevLibrary) {
    throw 'libudev-zero build did not produce a shared libudev library'
}
foreach ($alias in @('libudev.so.1', 'libudev.so')) {
    Copy-Item -LiteralPath $libudevLibrary.FullName `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
$libudevHeader = Join-Path $libudevZeroBuild 'libudev.h'
if (-not (Test-Path -LiteralPath $libudevHeader -PathType Leaf)) {
    $libudevHeader = Join-Path $libudevZeroSource 'udev.h'
}
Copy-Item -LiteralPath $libudevHeader `
    -Destination (Join-Path $eglStage 'include/libudev.h') -Force
$libudevPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: libudev
Description: Daemonless replacement for libudev
Version: 251
Libs: -L${libdir} -ludev
Cflags: -I${includedir}
'@
$libudevPcText = $libudevPcText.Replace('__PREFIX__', $eglPrefix)
[IO.File]::WriteAllText((Join-Path $eglStage 'lib/pkgconfig/libudev.pc'),
    $libudevPcText, (New-Object System.Text.UTF8Encoding($false)))

if (Test-Path -LiteralPath $libevdevBuild) {
    Remove-Item -LiteralPath $libevdevBuild -Recurse -Force
}
Write-Output 'Building and staging libevdev'
& $meson setup $libevdevBuild $libevdevSource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release `
    -Ddefault_library=shared -Dtests=disabled -Dtools=disabled -Ddocumentation=disabled
if ($LASTEXITCODE -ne 0) { throw 'libevdev configure failed' }
& $meson compile -C $libevdevBuild evdev -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'libevdev compile failed' }
Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') `
    -Filter 'libevdev.so*' -File | Remove-Item -Force
$libevdevLibrary = Get-ChildItem -LiteralPath $libevdevBuild -Recurse -File `
    -Filter 'libevdev.so.2.*' | Select-Object -First 1
if (-not $libevdevLibrary) {
    throw 'libevdev build did not produce libevdev.so.2.*'
}
Copy-Item -LiteralPath $libevdevLibrary.FullName `
    -Destination (Join-Path $eglStage "lib/$($libevdevLibrary.Name)") -Force
foreach ($alias in @('libevdev.so.2', 'libevdev.so')) {
    Copy-Item -LiteralPath $libevdevLibrary.FullName `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
$libevdevIncludeDir = Join-Path $eglStage 'include/libevdev-1.0/libevdev'
New-Item -ItemType Directory -Force -Path $libevdevIncludeDir | Out-Null
foreach ($header in @('libevdev/libevdev.h', 'libevdev/libevdev-uinput.h')) {
    Copy-Item -LiteralPath (Join-Path $libevdevSource $header) `
        -Destination $libevdevIncludeDir -Force
}
$libevdevPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: libevdev
Description: Handler library for evdev events
Version: 1.13.7
Libs: -L${libdir} -levdev
Cflags: -I${includedir}/libevdev-1.0
'@
$libevdevPcText = $libevdevPcText.Replace('__PREFIX__', $eglPrefix)
[IO.File]::WriteAllText((Join-Path $eglStage 'lib/pkgconfig/libevdev.pc'),
    $libevdevPcText, (New-Object System.Text.UTF8Encoding($false)))

if (Test-Path -LiteralPath $mtdevBuild) {
    Remove-Item -LiteralPath $mtdevBuild -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $mtdevBuild | Out-Null
Write-Output 'Building and staging mtdev'
$mtdevLibrary = Join-Path $mtdevBuild 'libmtdev.so.1.0.0'
$mtdevSources = @('caps.c', 'core.c', 'iobuf.c', 'match.c', 'match_four.c') |
    ForEach-Object { Join-Path $mtdevSource "src/$_" }
$mtdevInclude = ConvertTo-BuildPath (Join-Path $mtdevSource 'include')
$mtdevSourceDir = ConvertTo-BuildPath (Join-Path $mtdevSource 'src')
& $clang '--target=x86_64-unknown-linux-gnu' '-nostdinc' `
    '-idirafter' $resourceInclude '-isystem' $uapiInclude '-isystem' $mlibcInclude `
    '-I' $mtdevInclude '-I' $mtdevSourceDir '-fPIC' '-O2' '-D_GNU_SOURCE' `
    '-D_DEFAULT_SOURCE' '-std=gnu99' '-shared' '-fuse-ld=lld' '-nostdlib' `
    '-Wl,-soname,libmtdev.so.1' '-o' $mtdevLibrary @mtdevSources `
    "-L$mlibcLib" "-L$eglLib" '-lc' '-lm' '-lpthread' '-ldl'
if ($LASTEXITCODE -ne 0) { throw 'mtdev compile failed' }
foreach ($alias in @('libmtdev.so.1', 'libmtdev.so')) {
    Copy-Item -LiteralPath $mtdevLibrary `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
Copy-Item -LiteralPath $mtdevLibrary `
    -Destination (Join-Path $eglStage 'lib/libmtdev.so.1.0.0') -Force
Get-ChildItem -LiteralPath (Join-Path $mtdevSource 'include') -Filter '*.h' |
    ForEach-Object {
        Copy-Item -LiteralPath $_.FullName `
            -Destination (Join-Path $eglStage 'include') -Force
    }
$mtdevPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: mtdev
Description: Multitouch protocol translation library
Version: 1.1.7
Libs: -L${libdir} -lmtdev
Cflags: -I${includedir}
'@
$mtdevPcText = $mtdevPcText.Replace('__PREFIX__', $eglPrefix)
[IO.File]::WriteAllText((Join-Path $eglStage 'lib/pkgconfig/mtdev.pc'),
    $mtdevPcText, (New-Object System.Text.UTF8Encoding($false)))

if (Test-Path -LiteralPath $libinputBuild) {
    Remove-Item -LiteralPath $libinputBuild -Recurse -Force
}
Write-Output 'Building and staging libinput'
Apply-LibinputMesonPatch
& $meson setup $libinputBuild $libinputSource --backend=ninja `
    --cross-file $crossFile --prefix=/usr --libdir lib --buildtype release `
    -Ddefault_library=shared -Dtests=false -Ddocumentation=false `
    -Ddebug-gui=false -Dlibwacom=false -Dinstall-tests=false
if ($LASTEXITCODE -ne 0) { throw 'libinput configure failed' }
& $meson compile -C $libinputBuild input -j $Jobs
if ($LASTEXITCODE -ne 0) { throw 'libinput compile failed' }
Get-ChildItem -LiteralPath (Join-Path $eglStage 'lib') `
    -Filter 'libinput.so*' -File | Remove-Item -Force
$libinputLibrary = Get-ChildItem -LiteralPath $libinputBuild -Recurse -File `
    -Filter 'libinput.so.10.*' | Select-Object -First 1
if (-not $libinputLibrary) {
    throw 'libinput build did not produce libinput.so.10.*'
}
Copy-Item -LiteralPath $libinputLibrary.FullName `
    -Destination (Join-Path $eglStage "lib/$($libinputLibrary.Name)") -Force
foreach ($alias in @('libinput.so.10', 'libinput.so')) {
    Copy-Item -LiteralPath $libinputLibrary.FullName `
        -Destination (Join-Path $eglStage "lib/$alias") -Force
}
Copy-Item -LiteralPath (Join-Path $libinputSource 'src/libinput.h') `
    -Destination (Join-Path $eglStage 'include/libinput.h') -Force
$libinputPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: libinput
Description: Input device library
Version: 1.28.1
Libs: -L${libdir} -linput
Cflags: -I${includedir}
'@
$libinputPcText = $libinputPcText.Replace('__PREFIX__', $eglPrefix)
[IO.File]::WriteAllText((Join-Path $eglStage 'lib/pkgconfig/libinput.pc'),
    $libinputPcText, (New-Object System.Text.UTF8Encoding($false)))

foreach ($artifact in @(
        (Join-Path $eglStage 'lib/libvulkan.so.1'),
        (Join-Path $eglStage 'lib/libvulkan.so'),
        (Join-Path $eglStage 'lib/libepoxy.so'),
        (Join-Path $eglStage 'lib/libepoxy.so.0'),
        (Join-Path $eglStage 'include/epoxy/gl.h'),
        (Join-Path $eglStage 'include/vulkan/vulkan.h'),
        (Join-Path $eglStage 'lib/libxkbcommon.so'),
        (Join-Path $eglStage 'lib/libxkbcommon.so.0'),
        (Join-Path $eglStage 'include/xkbcommon/xkbcommon.h'),
        (Join-Path $eglStage 'lib/libxcvt.so'),
        (Join-Path $eglStage 'lib/libxcvt.so.0'),
        (Join-Path $eglStage 'include/libxcvt/libxcvt.h'),
        (Join-Path $eglStage 'lib/pkgconfig/libxcvt.pc'),
        (Join-Path $eglStage 'lib/liblcms2.so'),
        (Join-Path $eglStage 'lib/liblcms2.so.2'),
        (Join-Path $eglStage 'include/lcms2.h'),
        (Join-Path $eglStage 'lib/pkgconfig/lcms2.pc'),
        (Join-Path $eglStage 'lib/libdisplay-info.so'),
        (Join-Path $eglStage 'lib/libdisplay-info.so.2'),
        (Join-Path $eglStage 'include/libdisplay-info/edid.h'),
        (Join-Path $eglStage 'lib/pkgconfig/libdisplay-info.pc'),
        (Join-Path $eglStage 'lib/libdrm.so'),
        (Join-Path $eglStage 'lib/libdrm.so.2'),
        (Join-Path $eglStage 'include/xf86drm.h'),
        (Join-Path $eglStage 'include/libdrm/drm_mode.h'),
        (Join-Path $eglStage 'lib/pkgconfig/libdrm.pc'),
        (Join-Path $eglStage 'lib/libudev.so'),
        (Join-Path $eglStage 'lib/libudev.so.1'),
        (Join-Path $eglStage 'include/libudev.h'),
        (Join-Path $eglStage 'lib/pkgconfig/libudev.pc'),
        (Join-Path $eglStage 'lib/libevdev.so'),
        (Join-Path $eglStage 'lib/libevdev.so.2'),
        (Join-Path $eglStage 'include/libevdev-1.0/libevdev/libevdev.h'),
        (Join-Path $eglStage 'lib/pkgconfig/libevdev.pc'),
        (Join-Path $eglStage 'lib/libmtdev.so'),
        (Join-Path $eglStage 'lib/libmtdev.so.1'),
        (Join-Path $eglStage 'include/mtdev.h'),
        (Join-Path $eglStage 'lib/pkgconfig/mtdev.pc'),
        (Join-Path $eglStage 'lib/libinput.so'),
        (Join-Path $eglStage 'lib/libinput.so.10'),
        (Join-Path $eglStage 'include/libinput.h'),
        (Join-Path $eglStage 'lib/pkgconfig/libinput.pc'))) {
    if (-not (Test-Path -LiteralPath $artifact -PathType Leaf)) {
        throw "Graphics dependency artifact is missing: $artifact"
    }
}
Write-Output 'Graphics dependencies are staged in the EGL prefix.'
