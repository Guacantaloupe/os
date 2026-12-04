param(
    [string]$XkbcommonSource = "",
    [string]$BuildDirectory = ""
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $XkbcommonSource) {
    $XkbcommonSource = Join-Path $repoRoot 'build/xkbcommon-host-src'
}
if (-not $BuildDirectory) {
    $BuildDirectory = Join-Path $repoRoot 'build/xkbcommon-host-build'
}
$XkbcommonSource = [IO.Path]::GetFullPath($XkbcommonSource)
$BuildDirectory = [IO.Path]::GetFullPath($BuildDirectory)

$mingwBin = 'C:\msys64\mingw64\bin'
$msysUsrBin = 'C:\msys64\usr\bin'
if (-not (Test-Path (Join-Path $mingwBin 'gcc.exe'))) {
    throw "MSYS2 MinGW GCC not found at $mingwBin; install MSYS2 MinGW-w64 GCC first."
}
if (-not (Test-Path (Join-Path $mingwBin 'meson.exe'))) {
    throw "MSYS2 Meson not found at $mingwBin; install Meson first."
}
if (-not (Test-Path (Join-Path $msysUsrBin 'bison.exe'))) {
    throw "MSYS2 Bison not found at $msysUsrBin; install Bison first."
}

$env:PATH = "$msysUsrBin;$mingwBin;$env:PATH"
$meson = Join-Path $mingwBin 'meson.exe'
$gcc = Join-Path $mingwBin 'gcc.exe'
$git = Get-Command git -ErrorAction Stop
$xkbcommonTag = 'xkbcommon-1.13.2'
$xkbcommonUrl = 'https://github.com/xkbcommon/libxkbcommon.git'

if (-not (Test-Path (Join-Path $XkbcommonSource 'meson.build'))) {
    $sourceParent = Split-Path -Parent $XkbcommonSource
    New-Item -ItemType Directory -Force -Path $sourceParent | Out-Null
    & $git.Source clone --depth 1 --branch $xkbcommonTag $xkbcommonUrl $XkbcommonSource
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to fetch libxkbcommon tag $xkbcommonTag."
    }
}

$actualTag = (& $git.Source -C $XkbcommonSource describe --tags --exact-match 2>$null).Trim()
if ($actualTag -ne $xkbcommonTag) {
    throw "Expected libxkbcommon $xkbcommonTag at $XkbcommonSource; found '$actualTag'."
}

if (-not (Test-Path (Join-Path $BuildDirectory 'meson-private/coredata.dat'))) {
    $buildParent = Split-Path -Parent $BuildDirectory
    New-Item -ItemType Directory -Force -Path $buildParent | Out-Null
    & $meson setup $BuildDirectory $XkbcommonSource `
        --prefix $mingwBin/.. `
        -Denable-x11=false `
        -Denable-xkbregistry=false `
        -Denable-tools=false `
        -Denable-wayland=false `
        -Denable-docs=false `
        -Denable-bash-completion=false
    if ($LASTEXITCODE -ne 0) {
        throw 'Meson configuration of libxkbcommon failed.'
    }
}

$library = Join-Path $BuildDirectory 'libxkbcommon-0.dll'
$importLibrary = Join-Path $BuildDirectory 'libxkbcommon.dll.a'
if (-not (Test-Path $library) -or -not (Test-Path $importLibrary)) {
    & $meson compile -C $BuildDirectory 'libxkbcommon-0.dll'
    if ($LASTEXITCODE -ne 0) {
        throw 'Building libxkbcommon failed.'
    }
}

$checker = Join-Path $repoRoot 'scripts/wayland-keymap-xkbcommon-check.c'
$checkerExe = Join-Path $BuildDirectory 'wayland-keymap-xkbcommon-check.exe'
& $gcc -std=c11 $checker "-I$(Join-Path $XkbcommonSource 'include')" `
    $importLibrary -o $checkerExe
if ($LASTEXITCODE -ne 0) {
    throw 'Building the Wayland keymap checker failed.'
}

$env:PATH = "$BuildDirectory;$mingwBin;$env:PATH"
& $checkerExe
if ($LASTEXITCODE -ne 0) {
    throw 'libxkbcommon did not accept the Wayland keymap or its key behavior.'
}
