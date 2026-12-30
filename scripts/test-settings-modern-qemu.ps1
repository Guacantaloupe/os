param(
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$DesktopBuild,
    [int]$WaitSeconds = 300,
    [switch]$StageOnly
)

# Modern Settings acceptance: a fresh /data volume (so the first-run Settings
# desktop shortcut marker is observable), no compact Settings marker, Meta+I
# launch, wheel/search/nav/page checks, Alt+F4 plus desktop-shortcut reopen, and
# a 960x620 client-window QMP capture. Use -StageOnly to stage the ESP and print
# the exact QEMU command without starting QEMU.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/settings-modern-qemu/$label"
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
$manifest = Join-Path $run 'volume.txt'
@('D|0755|system', 'D|0755|home') | Set-Content -LiteralPath $manifest -Encoding ascii
$seed = Join-Path $run 'seed.img'
$disk = Join-Path $run 'data-gpt.img'
& $tool $seed --manifest $manifest --size-mib 16 --clean --skip-readme
if ($LASTEXITCODE) { throw 'Seed creation failed.' }
& python scripts/make-os-data-gpt-image.py --seed $seed --output $disk
if ($LASTEXITCODE) { throw 'GPT creation failed.' }

$stageLabel = "settings-modern-$label"
$options = @{
    BaseEsp = $BaseEsp
    KernelImage = $KernelImage
    DataDisk = $disk
    CompositorImage = (Join-Path $DesktopBuild 'os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $DesktopBuild 'os-wayland-welcome.elf')
    InputMethodImage = (Join-Path $DesktopBuild 'os-wayland-input-method.elf')
    FileManagerOnly = $true
    DesktopShellBootTest = $true
    SettingsModernTest = $true
    StageLabel = $stageLabel
    WaitSeconds = $WaitSeconds
}
if ($StageOnly) { $options.StageOnly = $true }
& ./scripts/run-wayland-qemu.ps1 @options
if ($LASTEXITCODE) { throw 'Modern Settings QEMU acceptance failed.' }
$serial = Join-Path $root "build/qemu-x86-wayland-file-manager-$stageLabel.log"
$stageRoot = Join-Path $root "build/wayland-file-manager-$stageLabel-esp"
if ($StageOnly) {
    Write-Output "Modern Settings ESP staged: $stageRoot"
    Write-Output "Fresh data disk: $disk"
    Write-Output "Artifacts: $run"
} else {
    Write-Output "Modern Settings QMP acceptance PASS. Serial log: $serial"
    Write-Output "ESP: $stageRoot"
    Write-Output "Screenshots: $serial.settings-modern-desktop.ppm, $serial.settings-modern-launch.ppm, $serial.settings-modern-launch-window.ppm, $serial.settings-modern-theme-window.ppm, $serial.settings-modern-display-window.ppm, $serial.settings-modern-reopen-window.ppm"
    Write-Output "Artifacts: $run"
}
