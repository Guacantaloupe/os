[CmdletBinding()]
param(
    [string]$BaseEsp = 'build/aarch64-desktop-current-base',
    [string]$OutputEsp = 'build/aarch64-desktop-bootstrap-base',
    [string]$MlibcBuildDir = 'build/mlibc-aarch64-shared'
)

# The desktop-aarch64 QEMU gate uses a host-staged AArch64 base ESP as the
# boot/root/module template. Refresh its mlibc runtime from the tree produced
# by scripts/bootstrap-aarch64.ps1 so the gate exercises the bootstrapped
# loader and libc instead of whatever mlibc binaries happened to be staged in
# the template. The template itself is not modified.

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location -LiteralPath $repoRoot
$buildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))

function Resolve-WorkspacePath {
    param([string]$RelativePath)
    if ([IO.Path]::IsPathRooted($RelativePath)) {
        return [IO.Path]::GetFullPath($RelativePath)
    }
    return [IO.Path]::GetFullPath((Join-Path $repoRoot $RelativePath))
}

function Get-Sha256 {
    param([string]$Path)
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Assert-UnderBuild {
    param([string]$Path)
    $resolved = [IO.Path]::GetFullPath($Path)
    $prefix = $buildRoot.TrimEnd('\') + '\'
    if (-not $resolved.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to modify a path outside the workspace build directory: $resolved"
    }
    $resolved
}

$source = Resolve-WorkspacePath $BaseEsp
$output = Resolve-WorkspacePath $OutputEsp
$mlibc = Resolve-WorkspacePath $MlibcBuildDir

if (-not (Test-Path -LiteralPath (Join-Path $source 'limine.conf') -PathType Leaf)) {
    throw "AArch64 desktop base template is missing: $source. The gate still requires the host-staged base ESP; stage it before this step (build-aarch64.ps1 creates esp_aarch64, not this template path)."
}
if ($source.Equals($output, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'BaseEsp and OutputEsp must be different directories; this script never edits the base template in place.'
}
$null = Assert-UnderBuild $output
if (Test-Path -LiteralPath $output) {
    Remove-Item -LiteralPath $output -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $output | Out-Null
Get-ChildItem -LiteralPath $source -Force |
    Copy-Item -Destination $output -Recurse -Force

$runtimeMap = [ordered]@{
    'ld.so' = 'mlibc-ld-aarch64.so'
    'libc.so' = 'mlibc-libc-aarch64.so'
    'libpthread.so' = 'mlibc-libpthread-aarch64.so'
    'libm.so' = 'mlibc-libm-aarch64.so'
    'libdl.so' = 'mlibc-libdl-aarch64.so'
    'librt.so' = 'mlibc-librt-aarch64.so'
}
$staged = 0
foreach ($name in $runtimeMap.Keys) {
    $sourceLibrary = Join-Path $mlibc $name
    if (-not (Test-Path -LiteralPath $sourceLibrary -PathType Leaf)) {
        throw "The bootstrapped mlibc runtime is missing $name`: $sourceLibrary"
    }
    $destination = Join-Path $output $runtimeMap[$name]
    Copy-Item -LiteralPath $sourceLibrary -Destination $destination -Force
    if ((Get-Sha256 $sourceLibrary) -ne (Get-Sha256 $destination)) {
        throw "Failed to stage the bootstrapped mlibc runtime file $name into $destination"
    }
    $staged++
}

if (-not (Test-Path -LiteralPath (Join-Path $output 'os-wayland-framebuffer-demo.elf') -PathType Leaf)) {
    throw "The staged desktop base is missing the Wayland compositor template file."
}

Write-Output ("Staged AArch64 desktop base with {0} current mlibc runtime files: {1}" -f $staged, $output)
Write-Output "AArch64 desktop base staging completed."
