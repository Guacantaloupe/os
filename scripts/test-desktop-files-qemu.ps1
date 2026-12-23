param(
    [string]$BaseEsp = 'build/native-home-base',
    [string]$KernelImage,
    [string]$DesktopBuild
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/desktop-files-qemu/$label"
New-Item -ItemType Directory -Path $run | Out-Null
if (-not $KernelImage) {
    & ./scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $run 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed.' }
    $KernelImage = Join-Path $run 'kernel/kernel.elf'
}
if (-not $DesktopBuild) {
    $DesktopBuild = Join-Path $run 'desktop'
    & ./scripts/build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory $DesktopBuild
    if ($LASTEXITCODE) { throw 'Desktop build failed.' }
}
$tool = Join-Path $root 'build/lwext4-journal-image/lwext4-journal-image.exe'
if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
    & cmake -S scripts/lwext4-journal-image -B build/lwext4-journal-image -G Ninja '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
    if ($LASTEXITCODE) { throw 'Image tool configuration failed.' }
    & cmake --build build/lwext4-journal-image --target lwext4-journal-image
    if ($LASTEXITCODE) { throw 'Image tool build failed.' }
}
$fixture = Join-Path $run 'notes.txt'
[IO.File]::WriteAllText($fixture, 'Desktop file acceptance.', [Text.Encoding]::ASCII)
$manifest = Join-Path $run 'volume.txt'
@('D|0755|system', 'D|0755|home', 'D|0755|home/Desktop',
  'D|0755|home/Desktop/Projects', "F|0644|$fixture|home/Desktop/notes.txt") |
    Set-Content -LiteralPath $manifest -Encoding ascii
$seed = Join-Path $run 'seed.img'
$disk = Join-Path $run 'data-gpt.img'
& $tool $seed --manifest $manifest --size-mib 16 --clean --skip-readme
if ($LASTEXITCODE) { throw 'Seed creation failed.' }
& python scripts/make-os-data-gpt-image.py --seed $seed --output $disk
if ($LASTEXITCODE) { throw 'GPT creation failed.' }
$common = @{
    BaseEsp = $BaseEsp; KernelImage = $KernelImage; DataDisk = $disk
    CompositorImage = (Join-Path $DesktopBuild 'os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $DesktopBuild 'os-wayland-welcome.elf')
    InputMethodImage = (Join-Path $DesktopBuild 'os-wayland-input-method.elf')
    FileManagerOnly = $true; DesktopShellBootTest = $true; WaitSeconds = 240
}
foreach ($phase in @('DesktopFilesTest', 'DesktopFilesResumeTest', 'DesktopFilesRemovedTest')) {
    $options = $common.Clone()
    $options.StageLabel = "desktop-files-$label-$phase"
    $options[$phase] = $true
    & ./scripts/run-wayland-qemu.ps1 @options
    if ($LASTEXITCODE) { throw "QEMU phase $phase failed." }
}
Write-Output "Desktop file icons, opening, movement, trash and reboot recovery PASS. Artifacts $run"
