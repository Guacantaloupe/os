param(
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$DesktopBuild,
    [int]$WaitSeconds = 300,
    [switch]$StageOnly
)

# Windows-style Start menu acceptance: fresh /data (default Dock pins are
# created on first boot), bare Windows key, Start-button clicks, search,
# Pinned keyboard launch, All apps page, Recommended keyboard selection,
# Escape close, screenshots and no legacy Start / File Manager / Settings
# markers. Use -StageOnly to stage the ESP and print the exact QEMU command
# without starting QEMU.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/windows-start-menu-qemu/$label"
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

$stageLabel = "windows-start-menu-$label"
$options = @{
    BaseEsp = $BaseEsp
    KernelImage = $KernelImage
    DataDisk = $disk
    CompositorImage = (Join-Path $DesktopBuild 'os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $DesktopBuild 'os-wayland-welcome.elf')
    InputMethodImage = (Join-Path $DesktopBuild 'os-wayland-input-method.elf')
    FileManagerOnly = $true
    DesktopShellBootTest = $true
    WindowsStartMenuTest = $true
    StageLabel = $stageLabel
    WaitSeconds = $WaitSeconds
}
if ($StageOnly) { $options.StageOnly = $true }
& ./scripts/run-wayland-qemu.ps1 @options
if ($LASTEXITCODE) { throw 'Windows-style Start menu QEMU acceptance failed.' }
$serial = Join-Path $root "build/qemu-x86-wayland-file-manager-$stageLabel.log"
$stageRoot = Join-Path $root "build/wayland-file-manager-$stageLabel-esp"
if ($StageOnly) {
    Write-Output "Windows Start menu ESP staged: $stageRoot"
    Write-Output "Fresh data disk: $disk"
    Write-Output "Artifacts: $run"
    Write-Output 'Expected markers when run: Windows Start menu opened page=home, Windows Start menu Acrylic applied, Windows Start menu selection section=pinned app=org.os.system.file-manager, Wayland Dock launched org.os.system.file-manager, Windows Start menu selection section=recommended, Windows Start menu page=all-apps, Wayland Dock launched org.os.system.clock, Wayland Dock launched org.os.system.welcome, Windows-style Start menu QMP acceptance passed'
    Write-Output "Expected screenshots: $serial.windows-start-home.ppm, $serial.windows-start-search.ppm, $serial.windows-start-all-apps.ppm, $serial.windows-start-recommended.ppm"
} else {
    Write-Output "Windows-style Start menu QMP acceptance PASS. Serial log: $serial"
    Write-Output "ESP: $stageRoot"
    Write-Output "Screenshots: $serial.windows-start-home.ppm, $serial.windows-start-search.ppm, $serial.windows-start-all-apps.ppm, $serial.windows-start-recommended.ppm"
    Write-Output "Artifacts: $run"
}
