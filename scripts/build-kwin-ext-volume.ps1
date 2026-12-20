param(
    [string]$Output = 'build/kwin-ext-volume.img',
    [string]$Manifest = 'build/kwin-ext-volume-manifest.txt',
    [ValidateRange(8, 64)][int]$SizeMiB = 64,
    [ValidateSet(1024, 4096)][int]$BlockSize = 4096
)
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$linuxChild = Join-Path $repoRoot 'build/x86_64/user/linux_exec_child.elf'
$helloElf = Join-Path $repoRoot 'build/x86_64/user/hello.elf'
foreach ($input in @($linuxChild, $helloElf)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) {
        throw "Missing KDE /ext demo input: $input"
    }
}

$manifestLines = [Collections.Generic.List[string]]::new()
$manifestLines.Add('D|0755|system')
$manifestLines.Add('D|0755|system/apps')
$manifestLines.Add('F|0755|' + $linuxChild + '|linux-exec-child')
$manifestLines.Add('F|0755|' + $helloElf + '|system/apps/hello.elf')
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

$resolvedOutput = [IO.Path]::GetFullPath((Join-Path $repoRoot $Output))
$resolvedBuildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))
if (-not $resolvedOutput.StartsWith($resolvedBuildRoot + [IO.Path]::DirectorySeparatorChar,
                                      [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to write the /ext volume outside build/: $resolvedOutput"
}
if (Test-Path -LiteralPath $resolvedOutput) {
    Remove-Item -LiteralPath $resolvedOutput -Force
}

& $hostTool $resolvedOutput --manifest $Manifest --size-mib $SizeMiB `
    --block-size $BlockSize --clean
if ($LASTEXITCODE) { throw 'Could not create the KDE /ext volume.' }
if (-not (Test-Path -LiteralPath $resolvedOutput -PathType Leaf)) {
    throw "KDE /ext volume was not created: $resolvedOutput"
}
$imageBytes = (Get-Item -LiteralPath $resolvedOutput).Length
if ($imageBytes -gt 64MB) {
    throw "KDE /ext volume exceeds the bootdisk 64 MiB limit: $imageBytes bytes"
}
Write-Output "KDE /ext volume: $resolvedOutput ($imageBytes bytes, ${BlockSize}-byte blocks)"
Write-Output "KDE /ext manifest: $Manifest"
