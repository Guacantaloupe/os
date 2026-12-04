param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$mesonCommand = Get-Command 'meson.exe' -ErrorAction SilentlyContinue
if ($mesonCommand) {
    $meson = $mesonCommand.Source
} else {
    $candidates = @(
        'C:\msys64\mingw64\bin\meson.exe',
        'C:\msys64\clang64\bin\meson.exe'
    )
    $meson = $candidates | Where-Object { Test-Path -LiteralPath $_ } |
        Select-Object -First 1
}
if (-not $meson) {
    throw 'Meson was not found. Install Meson or add meson.exe to PATH.'
}

$sourceDir = [IO.Path]::GetFullPath('third_party/mlibc')
$buildDir = [IO.Path]::GetFullPath("build/mlibc-$Architecture-headers")
$stageDir = [IO.Path]::GetFullPath("build/mlibc-$Architecture-stage")
$crossFile = [IO.Path]::GetFullPath("build/mlibc-$Architecture.cross")
New-Item -ItemType Directory -Force -Path 'build' | Out-Null
@"
[host_machine]
system = 'linux'
cpu_family = '$Architecture'
cpu = '$Architecture'
endian = 'little'
"@ | Set-Content -LiteralPath $crossFile -Encoding ascii

if (Test-Path -LiteralPath (Join-Path $buildDir 'meson-private/coredata.dat')) {
    & $meson setup --reconfigure $buildDir $sourceDir `
        --cross-file $crossFile `
        -Dheaders_only=true -Ddefault_library=static `
        -Dlinux_option=enabled -Dposix_option=enabled `
        -Dglibc_option=enabled
} else {
    & $meson setup $buildDir $sourceDir --cross-file $crossFile `
        -Dheaders_only=true -Ddefault_library=static `
        -Dlinux_option=enabled -Dposix_option=enabled `
        -Dglibc_option=enabled
}
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $meson install -C $buildDir --destdir $stageDir
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$headerCount = (Get-ChildItem -LiteralPath (Join-Path $stageDir 'include') `
    -File -Recurse | Measure-Object).Count
Write-Output "Staged $headerCount mlibc $Architecture Linux headers at $stageDir/include"
