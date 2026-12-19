param(
    [string]$OutputDirectory = 'build/amdgpu-navi31-firmware'
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot $OutputDirectory))
if (-not $outputRoot.StartsWith(
        $buildRoot + [IO.Path]::DirectorySeparatorChar,
        [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must remain inside the workspace build directory.'
}

$firmwareName = 'psp_13_0_0_sos.bin'
$expectedSize = 272400
$expectedSha256 =
    '4a51299f6d0a15bbba9694419f7891e6accc01dbd2dd67c06add7bfd75a45ac6'
$sourceCommit = 'f567178d07c4873df35be4c7ae6bf2f3d289e860'
$sourceUri = 'https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware.git/+/f567178d07c4873df35be4c7ae6bf2f3d289e860/amdgpu/psp_13_0_0_sos.bin?format=TEXT'

New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$destination = Join-Path $outputRoot $firmwareName
if (Test-Path -LiteralPath $destination) {
    $existing = Get-Item -LiteralPath $destination
    $existingHash = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($existing.Length -ne $expectedSize -or $existingHash -ne $expectedSha256) {
        throw "Refusing to overwrite a non-matching firmware file: $destination"
    }
    Write-Output "Verified existing AMD firmware $destination ($expectedSize bytes, SHA-256 $expectedSha256)."
    exit 0
}

$response = Invoke-WebRequest -Uri $sourceUri -UseBasicParsing
$encoded = $response.Content -replace '\s', ''
try {
    $bytes = [Convert]::FromBase64String($encoded)
} catch {
    throw "The pinned linux-firmware response is not valid base64: $($_.Exception.Message)"
}
if ($bytes.Length -ne $expectedSize) {
    throw "Pinned firmware size mismatch: expected $expectedSize, received $($bytes.Length)."
}
$actualHash = [Convert]::ToHexString(
    [Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
if ($actualHash -ne $expectedSha256) {
    throw "Pinned firmware SHA-256 mismatch: received $actualHash."
}

[IO.File]::WriteAllBytes($destination, $bytes)
Write-Output "Fetched pinned AMD PSP SOS firmware from linux-firmware commit $sourceCommit."
Write-Output "Output: $destination ($expectedSize bytes, SHA-256 $expectedSha256)."
Write-Output 'The firmware is stored under build/ and is not added to the default boot image.'
