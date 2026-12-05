[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('x86_64', 'aarch64')]
    [string] $Architecture,

    [Parameter(Mandatory = $true)]
    [string] $LimineTool,

    [Parameter(Mandatory = $true)]
    [string] $Sbsign,

    [Parameter(Mandatory = $true)]
    [string] $Sbverify,

    [Parameter(Mandatory = $true)]
    [string] $PrivateKey,

    [Parameter(Mandatory = $true)]
    [string] $Certificate,

    [Parameter(Mandatory = $true)]
    [string] $OutputDirectory
)

$ErrorActionPreference = 'Stop'
$stagePath = $null
$outputParent = $null

function Resolve-RequiredFile([string] $Path, [string] $Label) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Label does not exist: $Path"
    }
    return (Resolve-Path -LiteralPath $Path).Path
}

function Test-PathContains([string] $Parent, [string] $Child) {
    $separator = [IO.Path]::DirectorySeparatorChar
    $parentPath = [IO.Path]::GetFullPath($Parent).TrimEnd([char[]]@(
        [IO.Path]::DirectorySeparatorChar, [IO.Path]::AltDirectorySeparatorChar))
    $childPath = [IO.Path]::GetFullPath($Child).TrimEnd([char[]]@(
        [IO.Path]::DirectorySeparatorChar, [IO.Path]::AltDirectorySeparatorChar))
    $parentPrefix = $parentPath + $separator
    return $childPath.Equals($parentPath, [StringComparison]::OrdinalIgnoreCase) -or
        $childPath.StartsWith($parentPrefix, [StringComparison]::OrdinalIgnoreCase)
}

try {
    $repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
    $sourceName = if ($Architecture -eq 'x86_64') { 'esp' } else { 'esp_aarch64' }
    $sourcePath = (Resolve-Path -LiteralPath (Join-Path $repoRoot $sourceName)).Path
    if (-not (Test-Path -LiteralPath $sourcePath -PathType Container)) {
        throw "Built image directory does not exist: $sourcePath"
    }

    $outputPath = [IO.Path]::GetFullPath($OutputDirectory)
    $outputParentInput = Split-Path -Parent $outputPath
    $outputLeaf = Split-Path -Leaf $outputPath
    if ([string]::IsNullOrWhiteSpace($outputParentInput) -or
        [string]::IsNullOrWhiteSpace($outputLeaf) -or
        -not (Test-Path -LiteralPath $outputParentInput -PathType Container)) {
        throw "Output parent directory must already exist: $outputParentInput"
    }
    $outputParent = (Resolve-Path -LiteralPath $outputParentInput).Path
    $outputPath = Join-Path $outputParent $outputLeaf
    if (Test-Path -LiteralPath $outputPath) {
        throw "Refusing to overwrite existing output: $outputPath"
    }
    if ((Test-PathContains $sourcePath $outputPath) -or
        (Test-PathContains $outputPath $sourcePath)) {
        throw 'Output directory must not overlap the source image directory.'
    }

    foreach ($item in (Get-ChildItem -LiteralPath $sourcePath -Force -Recurse)) {
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "Source image contains a reparse point: $($item.FullName)"
        }
    }

    $limineToolPath = Resolve-RequiredFile $LimineTool 'Limine tool'
    $sbsignPath = Resolve-RequiredFile $Sbsign 'sbsign'
    $sbverifyPath = Resolve-RequiredFile $Sbverify 'sbverify'
    $keyPath = Resolve-RequiredFile $PrivateKey 'Private key'
    $certificatePath = Resolve-RequiredFile $Certificate 'Certificate'
    $node = Get-Command node -CommandType Application -ErrorAction SilentlyContinue
    if ($null -eq $node) {
        throw 'Node.js is required to validate the image and sign Limine.'
    }

    $stagePath = Join-Path $outputParent ('.secure-release-' + [guid]::NewGuid().ToString('N'))
    if ((Split-Path -Parent ([IO.Path]::GetFullPath($stagePath))) -ne
        ([IO.Path]::GetFullPath($outputParent))) {
        throw 'Temporary release directory escaped its output parent.'
    }

    New-Item -ItemType Directory -Path $stagePath | Out-Null
    Get-ChildItem -LiteralPath $sourcePath -Force |
        Copy-Item -Destination $stagePath -Recurse -Force

    $efiName = if ($Architecture -eq 'x86_64') { 'BOOTX64.EFI' } else { 'BOOTAA64.EFI' }
    $signedEfi = Join-Path (Join-Path (Join-Path $stagePath 'EFI') 'BOOT') $efiName
    $signingOutput = Join-Path $stagePath ('.' + $efiName + '.signed')
    $secureBootScript = Join-Path $PSScriptRoot 'package-secure-boot.js'
    $verifyScript = Join-Path $PSScriptRoot 'verify-limine-config.js'

    & $node.Source $verifyScript $stagePath
    if ($LASTEXITCODE -ne 0) { throw 'Limine module digest validation failed.' }

    & $node.Source $secureBootScript $Architecture $stagePath $limineToolPath `
        $sbsignPath $sbverifyPath $keyPath $certificatePath $signingOutput
    if ($LASTEXITCODE -ne 0) { throw 'Limine EFI signing or signature verification failed.' }

    $unsignedEfi = $signedEfi + '.unsigned'
    if (Test-Path -LiteralPath $unsignedEfi) {
        throw "Unexpected unsigned EFI backup path already exists: $unsignedEfi"
    }
    Move-Item -LiteralPath $signedEfi -Destination $unsignedEfi
    Move-Item -LiteralPath $signingOutput -Destination $signedEfi
    Remove-Item -LiteralPath $unsignedEfi -Force

    & $node.Source $verifyScript $stagePath
    if ($LASTEXITCODE -ne 0) { throw 'Final Limine module digest validation failed.' }

    if (Test-Path -LiteralPath $outputPath) {
        throw "Refusing to overwrite output created during packaging: $outputPath"
    }
    [IO.Directory]::Move([IO.Path]::GetFullPath($stagePath), $outputPath)
    $stagePath = $null

    Write-Output "Created authenticated release image: $outputPath"
    Write-Output "Enroll the signing certificate in UEFI db before enabling Secure Boot."
}
finally {
    if ($stagePath -and (Test-Path -LiteralPath $stagePath -PathType Container)) {
        $resolvedParent = [IO.Path]::GetFullPath($outputParent)
        $resolvedStage = [IO.Path]::GetFullPath($stagePath)
        if ((Split-Path -Parent $resolvedStage) -eq $resolvedParent -and
            (Split-Path -Leaf $resolvedStage).StartsWith('.secure-release-')) {
            Remove-Item -LiteralPath $resolvedStage -Recurse -Force
        }
    }
}
