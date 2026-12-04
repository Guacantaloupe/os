param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64',
    [string]$BuildDirectory
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$meson = if ($env:DPDK_MESON) { $env:DPDK_MESON } else {
    @(
        'C:\msys64\mingw64\bin\meson.exe',
        'C:\msys64\clang64\bin\meson.exe'
    ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
        Select-Object -First 1
}
if (-not $meson -or -not (Test-Path -LiteralPath $meson -PathType Leaf)) {
    throw 'Meson is required; set DPDK_MESON to its executable.'
}

$crossFile = "build/dpdk-codexos-$Architecture.cross"
if ($Architecture -eq 'x86_64' -and (Test-Path -LiteralPath $crossFile)) {
    $crossContents = Get-Content -Raw $crossFile
    $crossContents = $crossContents -replace "(?m)^cpu\s*=\s*'[^']*'", "cpu = 'corei7'"
    Set-Content -LiteralPath $crossFile -Value $crossContents -NoNewline
}
if (-not $BuildDirectory) {
    $BuildDirectory = "build/dpdk-os-meson-$Architecture"
}
$buildPath = [IO.Path]::GetFullPath($BuildDirectory)
$buildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))
if (-not $buildPath.StartsWith(
        $buildRoot + [IO.Path]::DirectorySeparatorChar,
        [StringComparison]::OrdinalIgnoreCase)) {
    throw "DPDK build directory must stay under build/: $buildPath"
}

$env:PATH = "C:\msys64\usr\bin;$env:PATH"
$setupArgs = @(
    'setup', '--wipe', $buildPath,
    [IO.Path]::GetFullPath('third_party/spdk/dpdk'),
    "--cross-file=$([IO.Path]::GetFullPath($crossFile))",
    '-Dos=true',
    '-Ddefault_library=static',
    '-Ddisable_apps=*',
    '-Denable_docs=false',
    '-Denable_drivers=bus/pci,bus/vdev,mempool/ring,net/ring',
    '-Dtests=false'
)
& $meson @setupArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& ninja '-C' $buildPath
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built DPDK OS static and shared libraries for ${Architecture}: $buildPath"


