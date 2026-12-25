[CmdletBinding()]
param(
    [string]$ManifestFile = 'config/aarch64-bootstrap-manifest.json'
)

# Verify that the AArch64 desktop bootstrap outputs in build/ match the pinned
# inputs and are usable AArch64 ELF artifacts. This is intentionally separate
# from the build so a gate can prove the toolchain path from a clean checkout
# without the prebuilt desktop base/kernel images.

$ErrorActionPreference = 'Stop'
$workspace = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location -LiteralPath $workspace

function Resolve-WorkspacePath {
    param([string]$RelativePath)
    if ([IO.Path]::IsPathRooted($RelativePath)) {
        return [IO.Path]::GetFullPath($RelativePath)
    }
    return [IO.Path]::GetFullPath((Join-Path $workspace $RelativePath))
}

function Get-Sha256 {
    param([string]$Path)
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Require-Path {
    param([string]$Path, [string]$Label)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Label is missing: $Path"
    }
}

function Assert-Hash {
    param([string]$Path, [string]$Expected, [string]$Label)
    Require-Path $Path $Label
    $actual = Get-Sha256 $Path
    if ($actual -ne $Expected) {
        throw "$Label SHA-256 mismatch: $Path`n  expected: $Expected`n  actual:   $actual"
    }
}

function Assert-Aarch64Elf {
    param([string]$Path)
    $stream = [IO.File]::OpenRead($Path)
    try {
        $header = New-Object byte[] 20
        if ($stream.Read($header, 0, $header.Length) -ne $header.Length -or
            $header[0] -ne 0x7f -or $header[1] -ne 0x45 -or
            $header[2] -ne 0x4c -or $header[3] -ne 0x46 -or
            $header[4] -ne 2 -or $header[5] -ne 1 -or
            ([uint16]$header[18] -bor ([uint16]$header[19] -shl 8)) -ne 183) {
            throw "Not an ELF64 little-endian AArch64 image: $Path"
        }
    } finally {
        $stream.Dispose()
    }
}

function Get-AbiBitsPlaceholderCount {
    param([string]$SourceRoot)
    $count = 0
    Get-ChildItem -LiteralPath $SourceRoot -Recurse -File -Filter '*.h' |
        Where-Object { $_.FullName -match '[\\/]abi-bits[\\/]' } |
        ForEach-Object {
            $text = ([IO.File]::ReadAllText($_.FullName)).Trim()
            if ($text -match '^(\.\./)+([^/\r\n]+/)*[^/\r\n]+\.h$') {
                $count++
            }
        }
    return $count
}

$manifestPath = Resolve-WorkspacePath $ManifestFile
Require-Path $manifestPath 'Bootstrap manifest'
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
$manifestSha = Get-Sha256 $manifestPath

$head = (& git -C $workspace rev-parse HEAD 2>$null | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $head) {
    throw 'Could not determine the current git HEAD; the bootstrap source marker cannot be verified.'
}

$cacheRoot = Join-Path $workspace 'build/aarch64-bootstrap-cache'
$checkedPackages = 0
foreach ($package in $manifest.packages) {
    Assert-Hash (Join-Path $cacheRoot "packages/$($package.filename)") $package.sha256 `
        "Cached $($package.name)"
    $root = Resolve-WorkspacePath $package.extractTo
    foreach ($leaf in $package.verifyFiles) {
        Assert-Hash (Join-Path $root $leaf.path) $leaf.sha256 `
            "$($package.name) extracted $($leaf.path)"
    }
    $checkedPackages++
}

$checkedSubprojects = 0
foreach ($subproject in $manifest.mlibc.subprojects) {
    Assert-Hash (Join-Path $cacheRoot "subprojects/$($subproject.name)-$($subproject.revision).tar.gz") `
        $subproject.sha256 "Cached subproject $($subproject.name)"
    $materialized = Join-Path $manifest.mlibc.stageDirectory "subprojects/$($subproject.name)"
    if (-not (Test-Path -LiteralPath $materialized -PathType Container)) {
        throw "Materialized mlibc subproject is missing: $materialized"
    }
    $checkedSubprojects++
}
if ($checkedSubprojects -ne @($manifest.mlibc.subprojects).Count) {
    throw 'The manifest does not list all materialized mlibc subprojects.'
}

$mlibcRoot = Resolve-WorkspacePath $manifest.mlibc.stageDirectory
$markerPath = Join-Path $mlibcRoot '.bootstrap-aarch64.json'
Require-Path $markerPath 'mlibc source bootstrap marker'
$marker = Get-Content -LiteralPath $markerPath -Raw | ConvertFrom-Json
if ($marker.manifestSha256 -ne $manifestSha) {
    throw "The materialized mlibc source was created from a different manifest: $manifestPath"
}
if ($marker.gitHead -ne $head) {
    throw "The materialized mlibc source is stale for HEAD $head (marker has $($marker.gitHead)); rerun the bootstrap."
}
if ($marker.mlibcVersion -ne $manifest.mlibc.version) {
    throw "The materialized mlibc version does not match the manifest."
}
$placeholderCount = Get-AbiBitsPlaceholderCount $mlibcRoot
if ($placeholderCount -ne 0) {
    throw "The mlibc source still contains $placeholderCount unresolved abi-bits placeholders."
}
$patchedHeader = Join-Path $mlibcRoot `
    'subprojects/freestanding-cxx-hdrs/include/__fcxx/iterator_base.h'
if (-not (Test-Path -LiteralPath $patchedHeader -PathType Leaf) -or
    -not (Select-String -LiteralPath $patchedHeader `
        -Pattern 'mlibc: <algorithm> is provided from C\+\+23 on' -Quiet)) {
    throw 'The freestanding C++23 header patch is not present in the materialized source.'
}

$resourceDirectory = Resolve-WorkspacePath $manifest.toolchain.clangResource.directory
Assert-Hash (Resolve-WorkspacePath $manifest.toolchain.clangResource.builtinsDestination) `
    $manifest.toolchain.clangResource.builtinsSha256 'AArch64 builtins overlay'
Require-Path (Join-Path $resourceDirectory 'include/stddef.h') 'Clang resource include overlay'
foreach ($wrapper in @($manifest.toolchain.wrapper.c, $manifest.toolchain.wrapper.cpp)) {
    Require-Path (Resolve-WorkspacePath $wrapper) "AArch64 clang wrapper $wrapper"
}
Require-Path (Resolve-WorkspacePath $manifest.mlibc.crossFile) 'mlibc cross file'
Require-Path (Resolve-WorkspacePath $manifest.mlibc.nativeFile) 'mlibc native file'

$buildNinja = Join-Path (Resolve-WorkspacePath $manifest.mlibc.buildDirectory) 'build.ninja'
Require-Path $buildNinja 'mlibc build.ninja'
$ninjaText = ([IO.File]::ReadAllText($buildNinja)).Replace('\', '/')
$localBuiltins = 'aarch64-clang-resource/lib/aarch64-unknown-linux-gnu/libclang_rt.builtins.a'
$msysBuiltins = 'msys64/clang64/lib/clang/22/lib/aarch64-unknown-linux-gnu'
$localReferenceCount = ([regex]::Matches($ninjaText, [regex]::Escape($localBuiltins))).Count
$msysReferenceCount = ([regex]::Matches($ninjaText, [regex]::Escape($msysBuiltins))).Count
if ($localReferenceCount -lt 1) {
    throw 'mlibc build.ninja does not reference the repository-local AArch64 builtins overlay.'
}
if ($msysReferenceCount -ne 0) {
    throw 'mlibc build.ninja references the machine-global MSYS AArch64 builtins overlay.'
}

$reportPath = Join-Path $workspace 'build/aarch64-bootstrap-report.json'
Require-Path $reportPath 'AArch64 bootstrap report'
$report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-Json
if ($report.manifestSha256 -ne $manifestSha) {
    throw 'The bootstrap report was generated from a different manifest.'
}
$reportArtifacts = @{}
foreach ($entry in @($report.artifacts)) {
    $reportArtifacts[[string]$entry.path] = $entry
}

$elfCount = 0
$checkedArtifacts = 0
$expectedArtifacts = @($manifest.expectedArtifacts)
foreach ($relative in $expectedArtifacts) {
    $artifact = Resolve-WorkspacePath $relative
    Require-Path $artifact "Expected bootstrap artifact $relative"
    if (-not $reportArtifacts.ContainsKey($relative)) {
        throw "The bootstrap report does not contain $relative"
    }
    $record = $reportArtifacts[$relative]
    $actualHash = Get-Sha256 $artifact
    $actualBytes = (Get-Item -LiteralPath $artifact).Length
    if ($actualHash -ne $record.sha256 -or $actualBytes -ne [int64]$record.bytes) {
        throw "The bootstrap artifact does not match its report: $relative"
    }
    if ($relative -match '\.(elf|so)$') {
        Assert-Aarch64Elf $artifact
        $elfCount++
    }
    $checkedArtifacts++
}

Write-Host ("AArch64 bootstrap verify: {0} packages, {1} subprojects, {2} abi-bits placeholders resolved" -f
    $checkedPackages, $checkedSubprojects, $manifest.mlibc.expectedAbiBitsPlaceholders)
Write-Host ("AArch64 bootstrap verify: local clang-resource refs={0}, MSYS overlay refs={1}" -f
    $localReferenceCount, $msysReferenceCount)
Write-Host ("AArch64 bootstrap verify: {0} artifacts matched the report, {1} ELF images are AArch64" -f
    $checkedArtifacts, $elfCount)
Write-Host 'AArch64 bootstrap verification passed.'
