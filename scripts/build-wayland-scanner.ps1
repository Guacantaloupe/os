$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$source = 'third_party/wayland-1.26.0'
$build = 'build/wayland-scanner'
$meson = 'C:\msys64\mingw64\bin\meson.exe'
$ninja = 'C:\msys64\mingw64\bin\ninja.exe'
$compiler = 'C:\mingw64\bin\gcc.exe'
$pkgConfig = 'C:\msys64\mingw64\bin\pkg-config.exe'
$msysBin = 'C:\msys64\mingw64\bin'

foreach ($path in @($source, $meson, $ninja, $compiler, $pkgConfig)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Wayland host-scanner build input is missing: $path"
    }
}

$env:CC = $compiler
$env:PKG_CONFIG = $pkgConfig
$env:PKG_CONFIG_PATH = 'C:\msys64\mingw64\lib\pkgconfig'
$env:PATH = "$msysBin;C:\mingw64\bin;$env:PATH"

$coreData = Join-Path $build 'meson-private/coredata.dat'
if (Test-Path -LiteralPath $coreData) {
    & $meson setup --reconfigure $build $source --backend=ninja `
        -Dscanner=true -Dlibraries=false -Dtests=false `
        -Ddocumentation=false -Ddtd_validation=false -Dc_args=-D_GNU_SOURCE
} else {
    & $meson setup $build $source --backend=ninja `
        -Dscanner=true -Dlibraries=false -Dtests=false `
        -Ddocumentation=false -Ddtd_validation=false -Dc_args=-D_GNU_SOURCE
}
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $meson compile -C $build
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$scanner = Join-Path $build 'src/wayland-scanner.exe'
$protocol = Join-Path $source 'protocol/wayland.xml'
$generated = 'build/wayland-protocol-generated'
New-Item -ItemType Directory -Force -Path $generated | Out-Null
$generatedFiles = @(
    @{ Args = @('-s', 'client-header'); Name = 'wayland-client-protocol.h' },
    @{ Args = @('-s', '-c', 'client-header'); Name = 'wayland-client-protocol-core.h' },
    @{ Args = @('-s', 'server-header'); Name = 'wayland-server-protocol.h' },
    @{ Args = @('-s', '-c', 'server-header'); Name = 'wayland-server-protocol-core.h' },
    @{ Args = @('-s', 'public-code'); Name = 'wayland-protocol.c' }
)
foreach ($generatedFile in $generatedFiles) {
    $output = Join-Path $generated $generatedFile.Name
    & $scanner @($generatedFile.Args) $protocol $output
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "Built host tool: $scanner"
Get-ChildItem -LiteralPath $generated -File | Select-Object Name, Length
Write-Host 'Generated protocol artifacts are build inputs, not installed OS components.'
