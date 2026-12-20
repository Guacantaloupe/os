$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root

$mesaBuild = 'build/mesa-x86_64'
$mesaSource = 'third_party/mesa-26.3.1'
$stage = 'build/mesa-egl-x86_64-stage/usr'

$projectInfo = Get-Content (Join-Path $mesaBuild 'meson-info/intro-projectinfo.json') -Raw |
    ConvertFrom-Json
$version = $projectInfo.version
if (-not $version) {
    throw 'Could not determine the built Mesa version.'
}

$eglLibrary = Join-Path $mesaBuild 'src/egl/libEGL.so.1.0.0'
$gbmLibrary = Join-Path $mesaBuild 'src/gbm/libgbm.so.1.0.0'
$gbmBackend = Join-Path $mesaBuild 'src/gbm/backends/dri/dri_gbm.so'
$galliumLibrary = Join-Path $mesaBuild "src/gallium/targets/dri/libgallium-$version.so"
$glesLibrary = Get-ChildItem -LiteralPath $mesaBuild -Recurse -File `
    -Filter 'libGLESv2.so.2.*' -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $glesLibrary) {
    throw "Mesa libGLESv2 was not built under $mesaBuild (run scripts/build-mesa.ps1 -EnableEgl -EnableGbm)"
}
foreach ($input in @($eglLibrary, $gbmLibrary, $gbmBackend, $galliumLibrary, $glesLibrary.FullName)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) {
        throw "Mesa output is missing: $input (run scripts/build-mesa.ps1 -EnableEgl -EnableGbm)"
    }
}

$stageLib = Join-Path $stage 'lib'
$stageInclude = Join-Path $stage 'include'
$stagePkgConfig = Join-Path $stageLib 'pkgconfig'
$stageGbmBackends = Join-Path $stageLib 'gbm'
foreach ($directory in @($stageLib, $stageInclude, $stagePkgConfig, $stageGbmBackends)) {
    New-Item -ItemType Directory -Force -Path $directory | Out-Null
}

Copy-Item -LiteralPath $eglLibrary -Destination (Join-Path $stageLib 'libEGL.so.1.0.0') -Force
foreach ($alias in @('libEGL.so.1', 'libEGL.so')) {
    Copy-Item -LiteralPath $eglLibrary -Destination (Join-Path $stageLib $alias) -Force
}

Copy-Item -LiteralPath $galliumLibrary -Destination (Join-Path $stageLib "libgallium-$version.so") -Force

Copy-Item -LiteralPath $glesLibrary.FullName `
    -Destination (Join-Path $stageLib "libGLESv2.so.2.0.0") -Force
foreach ($alias in @('libGLESv2.so.2', 'libGLESv2.so')) {
    Copy-Item -LiteralPath $glesLibrary.FullName -Destination (Join-Path $stageLib $alias) -Force
}
foreach ($glesHeaderDir in @('GLES2', 'GLES3')) {
    $targetDir = Join-Path $stageInclude $glesHeaderDir
    New-Item -ItemType Directory -Force -Path $targetDir | Out-Null
    Copy-Item -Path (Join-Path $mesaSource "include/$glesHeaderDir/*") `
        -Destination $targetDir -Force
}
$glesPcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib

Name: glesv2
Description: Mesa OpenGL ES 2.0 library
Version: __VERSION__
Libs: -L${libdir} -lGLESv2
Cflags: -I${includedir}
'@
$glesPcText = $glesPcText.Replace('__PREFIX__', $prefix).Replace('__VERSION__', $version)
[IO.File]::WriteAllText((Join-Path $stagePkgConfig 'glesv2.pc'), $glesPcText,
    (New-Object System.Text.UTF8Encoding($false)))

Copy-Item -LiteralPath $gbmLibrary -Destination (Join-Path $stageLib 'libgbm.so.1.0.0') -Force
foreach ($alias in @('libgbm.so.1', 'libgbm.so')) {
    Copy-Item -LiteralPath $gbmLibrary -Destination (Join-Path $stageLib $alias) -Force
}
Copy-Item -LiteralPath $gbmBackend -Destination (Join-Path $stageGbmBackends 'dri_gbm.so') -Force

foreach ($header in @('gbm.h', 'gbm_backend_abi.h')) {
    Copy-Item -LiteralPath (Join-Path $mesaSource "src/gbm/main/$header") `
        -Destination (Join-Path $stageInclude $header) -Force
}

$prefix = [IO.Path]::GetFullPath((Join-Path $root $stage)).Replace('\', '/')
$pcText = @'
prefix=__PREFIX__
includedir=${prefix}/include
libdir=${prefix}/lib
gbmbackendspath=/usr/lib/gbm

Name: gbm
Description: Mesa gbm library
Version: __VERSION__
Libs: -L${libdir} -lgbm
Cflags: -I${includedir}
'@
$pcText = $pcText.Replace('__PREFIX__', $prefix).Replace('__VERSION__', $version)
[IO.File]::WriteAllText((Join-Path $stagePkgConfig 'gbm.pc'), $pcText,
    (New-Object System.Text.UTF8Encoding($false)))

Write-Output "Staged Mesa $version EGL, GBM, and GBM backend into $stage"
