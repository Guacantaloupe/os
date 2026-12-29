param(
    [ValidateSet('console-only', 'xwayland-gui', 'wayland-gui', 'wayland-gui-gl')]
    [string]$Profile = 'console-only',
    [string]$OutputDirectory = 'build/wine-wow64',
    [switch]$RunWslBuild,
    [string]$WslDistribution
)

# Pin, verify and stage Wine 11.0 for the G3 Linux/glibc runtime.
#
# The actual Wine compile must run on a Linux x86_64 builder. This Windows
# host currently has no usable Linux build environment, so the default action
# is truthful staging only: verify the pinned source and write the exact
# configure arguments. -RunWslBuild is the explicit opt-in path for a machine
# with a working WSL2 distribution. A failed WSL preflight stops with an error;
# nothing is installed or repaired automatically.

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$configPath = Join-Path $root 'config/wine-profile-11.0-wow64.json'
if (-not (Test-Path -LiteralPath $configPath -PathType Leaf)) {
    throw "Wine profile config not found: $configPath"
}
$config = Get-Content -LiteralPath $configPath -Raw | ConvertFrom-Json
$version = $config.upstream.version
$output = if ([IO.Path]::IsPathRooted($OutputDirectory)) {
    [IO.Path]::GetFullPath($OutputDirectory)
} else {
    [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
}
New-Item -ItemType Directory -Force -Path $output | Out-Null
$cache = Join-Path $root 'build/wine-wow64-cache'
New-Item -ItemType Directory -Force -Path $cache | Out-Null
$archive = Join-Path $cache "wine-$version.tar.xz"
$sourceTree = Join-Path $cache "wine-$version"

if (-not (Test-Path -LiteralPath $archive -PathType Leaf)) {
    Write-Output "Downloading pinned Wine $version source."
    Invoke-WebRequest -Uri $config.upstream.sourceArchive -OutFile $archive -UseBasicParsing -TimeoutSec 300
}
$sha256 = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash
$sha512 = (Get-FileHash -LiteralPath $archive -Algorithm SHA512).Hash
if ($sha256 -ne $config.upstream.sourceSha256) {
    throw "Wine tarball SHA-256 mismatch: $sha256"
}
if ($sha512 -ne $config.upstream.sourceSha512) {
    throw "Wine tarball SHA-512 mismatch: $sha512"
}
Write-Output "Wine $version tarball SHA-256 verified: $sha256"
Write-Output "Wine $version tarball SHA-512 verified against the pinned upstream listing."

if (-not (Test-Path -LiteralPath $sourceTree -PathType Container)) {
    Write-Output "Extracting $archive."
    & "$env:SystemRoot\System32\tar.exe" -xf $archive -C $cache
    if ($LASTEXITCODE -ne 0) { throw 'Could not extract the Wine source archive.' }
}

$profileConfig = $config.build.profiles.$Profile
if (-not $profileConfig) { throw "Unknown profile: $Profile" }
$configureArguments = @($config.build.configureCoreArguments) +
    @($profileConfig.extraConfigureArguments)
$argsFile = Join-Path $output "configure-$Profile.args"
$configureArguments | Set-Content -LiteralPath $argsFile -Encoding ascii

$stage = [ordered]@{
    schemaVersion = 1
    status = 'staged-not-built'
    profile = $Profile
    sourceVersion = $version
    sourceArchive = $archive
    sourceSha256 = $sha256
    sourceSha512 = $sha512
    extractedSource = $sourceTree
    configureArgsFile = $argsFile
    configureArguments = $configureArguments
    requiredBuilder = 'Linux x86_64, glibc 2.39 (Ubuntu 24.04 noble)'
    buildScript = 'scripts/build-wine-wow64.sh'
    built = $false
    note = 'No Wine binary was produced by this host script. Run the Linux build script inside the G3 builder.'
}
$stagePath = Join-Path $output "stage-$Profile.json"
$stage | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $stagePath -Encoding ascii
Write-Output "Wrote $stagePath"

if (-not $RunWslBuild) {
    Write-Output 'Staging only: this host did not compile Wine.'
    Write-Output 'Next step on a Linux x86_64 G3 builder:'
    Write-Output "  bash scripts/build-wine-wow64.sh --source-archive <wine-$version.tar.xz> --sha256 $sha256 --configure-args-file <configure-$Profile.args> --output <output-dir>"
    Write-Output 'No Wine runtime or SteamSetup claim is made by this staging result.'
    exit 0
}

if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) {
    throw 'WSL is not available; a Linux x86_64 builder is required.'
}
$wslArguments = @()
if ($WslDistribution) { $wslArguments += @('-d', $WslDistribution) }
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$preflight = & wsl.exe @wslArguments -- bash -lc 'uname -m' 2>&1 | Out-String
$preflightResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($preflightResult -ne 0) {
    throw "WSL preflight failed (exit $preflightResult). This host cannot build Wine until a Linux builder is available. Output: $($preflight.Trim())"
}
if ($preflight.Trim() -ne 'x86_64') {
    throw "WSL builder architecture is '$($preflight.Trim())', expected x86_64."
}

function Convert-ToWslPath {
    param([Parameter(Mandatory = $true)][string]$WindowsPath)
    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $converted = & wsl.exe @wslArguments -- wslpath -a $WindowsPath 2>&1 | Out-String
    $result = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($result -ne 0) { throw "wslpath failed for ${WindowsPath}: $($converted.Trim())" }
    return $converted.Trim()
}

$linuxRoot = Convert-ToWslPath $root
$linuxArchive = Convert-ToWslPath $archive
$linuxArgs = Convert-ToWslPath $argsFile
$linuxOutput = Convert-ToWslPath $output
$command = "cd '$linuxRoot' && bash scripts/build-wine-wow64.sh --source-archive '$linuxArchive' " +
    "--sha256 $sha256 --configure-args-file '$linuxArgs' --profile $Profile --output '$linuxOutput'"
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& wsl.exe @wslArguments -- bash -lc $command
$buildResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($buildResult -ne 0) {
    throw "Wine Linux build failed with exit code $buildResult. This is not a pass."
}
Write-Output 'Wine Linux build script completed. Inspect the generated manifest and package before claiming any runtime support.'
