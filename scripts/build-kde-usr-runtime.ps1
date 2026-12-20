param(
    [string]$Output = 'build/kde-usr-runtime-gpt.img',
    [string]$Seed = 'build/kde-usr-runtime.ext4',
    [string]$Manifest = 'build/kde-usr-runtime-manifest.txt',
    [ValidateRange(32, 1024)][int]$SizeMiB = 64,
    [ValidateSet(1024, 4096)][int]$BlockSize = 4096
)
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot
$buildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))

function Remove-BuildFile([string]$path) {
    $resolved = [IO.Path]::GetFullPath($path)
    if (-not $resolved.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar,
                                 [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove a path outside build/: $resolved"
    }
    if (Test-Path -LiteralPath $resolved) {
        Remove-Item -LiteralPath $resolved -Force
    }
}

$runtimeFiles = @(
    @{ Source = 'build/qt6-x86_64-stage/usr/lib/libQt6Core.so.6'; Target = 'lib/libQt6Core.so.6' },
    @{ Source = 'build/qt6-x86_64-stage/usr/lib/libQt6DBus.so.6'; Target = 'lib/libQt6DBus.so.6' },
    @{ Source = 'build/kf6-kwin-x86_64-stage/usr/lib/libKF6CoreAddons.so.6'; Target = 'lib/libKF6CoreAddons.so.6' },
    @{ Source = 'build/kf6-kwin-x86_64-stage/usr/lib/libKF6I18n.so.6'; Target = 'lib/libKF6I18n.so.6' },
    @{ Source = 'build/mlibc-x86_64-shared-stage/lib/libresolv.so'; Target = 'lib/libresolv.so' }
)
foreach ($file in $runtimeFiles) {
    if (-not (Test-Path -LiteralPath $file.Source -PathType Leaf)) {
        throw "Missing KDE runtime library: $($file.Source)"
    }
}

$manifestLines = [Collections.Generic.List[string]]::new()
$manifestLines.Add('D|0755|lib')
foreach ($file in $runtimeFiles) {
    $sourcePath = [IO.Path]::GetFullPath((Join-Path $repoRoot $file.Source))
    if ($sourcePath.Contains('|') -or $file.Target.Contains('|')) {
        throw 'Runtime manifest paths must not contain |'
    }
    $manifestLines.Add('F|0755|' + $sourcePath + '|' + $file.Target)
}
Set-Content -LiteralPath $Manifest -Value $manifestLines -Encoding ascii

$hostToolDir = Join-Path $repoRoot 'build/lwext4-journal-image'
cmake -S 'scripts/lwext4-journal-image' -B $hostToolDir -G Ninja `
    '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
if ($LASTEXITCODE) { throw 'Could not configure the host lwext4 image generator.' }
cmake --build $hostToolDir --target lwext4-journal-image
if ($LASTEXITCODE) { throw 'Could not build the host lwext4 image generator.' }
$hostTool = Join-Path $hostToolDir 'lwext4-journal-image.exe'
if (-not (Test-Path -LiteralPath $hostTool -PathType Leaf)) {
    throw "Host lwext4 image generator was not produced: $hostTool"
}

Remove-BuildFile $Seed
& $hostTool $Seed --manifest $Manifest --size-mib $SizeMiB --block-size $BlockSize --clean --skip-readme
if ($LASTEXITCODE) { throw 'Could not create the KDE ext4 runtime seed.' }
if (-not (Test-Path -LiteralPath $Seed -PathType Leaf)) {
    throw "KDE runtime seed was not created: $Seed"
}

Remove-BuildFile $Output
python 'scripts/make-os-data-gpt-image.py' --seed $Seed --output $Output
if ($LASTEXITCODE) { throw 'Could not wrap the KDE runtime seed in a GPT disk.' }
if (-not (Test-Path -LiteralPath $Output -PathType Leaf)) {
    throw "KDE runtime GPT disk was not created: $Output"
}
Write-Output "KDE /usr runtime seed: $Seed ($((Get-Item -LiteralPath $Seed).Length) bytes, ${BlockSize}-byte blocks)"
Write-Output "KDE /usr runtime GPT disk: $Output ($((Get-Item -LiteralPath $Output).Length) bytes)"
Write-Output "KDE /usr runtime manifest: $Manifest"
