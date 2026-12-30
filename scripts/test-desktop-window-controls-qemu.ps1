param(
    [string]$BaseEsp = 'build/native-home-base',
    [string]$KernelImage,
    [switch]$Snap,
    [switch]$SnapPicker,
    [switch]$SplitResize,
    [switch]$SettingsShortcut,
    [switch]$SettingsCompactUi,
    [switch]$NotificationShortcut,
    [switch]$FileManagerSearch,
    [switch]$AltTab
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/window-controls-qemu/$label"
New-Item -ItemType Directory -Path $run | Out-Null
if (-not $KernelImage) {
    & .\scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $run 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed' }
    $KernelImage = Join-Path $run 'kernel/kernel.elf'
}
& .\scripts\build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory (Join-Path $run 'desktop')
if ($LASTEXITCODE) { throw 'Desktop build failed' }
$manifest = Join-Path $run 'volume.txt'
$fixtureSmall = Join-Path $run 'fixture-small.bin'
$fixtureMedium = Join-Path $run 'fixture-medium.bin'
$fixtureLarge = Join-Path $run 'fixture-large.bin'
[IO.File]::WriteAllText($fixtureSmall, ('a' * 10), [Text.Encoding]::ASCII)
[IO.File]::WriteAllText($fixtureMedium, ('b' * 20), [Text.Encoding]::ASCII)
[IO.File]::WriteAllText($fixtureLarge, ('c' * 30), [Text.Encoding]::ASCII)
$manifestLines = @(
    'D|0755|system',
    'D|0755|home',
    "F|0644|$fixtureSmall|.fixtures/small-10.txt|1000000000",
    "F|0644|$fixtureMedium|.fixtures/medium-20.log|1000000100",
    "F|0644|$fixtureLarge|.fixtures/large-30.bin|1000000200"
)
$manifestLines | Set-Content -LiteralPath $manifest -Encoding ascii
$tool = Join-Path $root 'build/lwext4-journal-image/lwext4-journal-image.exe'
if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
    & cmake -S scripts/lwext4-journal-image -B build/lwext4-journal-image -G Ninja '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
    if ($LASTEXITCODE) { throw 'Image tool configuration failed' }
    & cmake --build build/lwext4-journal-image --target lwext4-journal-image
    if ($LASTEXITCODE) { throw 'Image tool build failed' }
}
$seed = Join-Path $run 'seed.img'
$disk = Join-Path $run 'data-gpt.img'
& $tool $seed --manifest $manifest --size-mib 16 --clean --skip-readme
if ($LASTEXITCODE) { throw 'Seed creation failed' }
& python scripts/make-os-data-gpt-image.py --seed $seed --output $disk
if ($LASTEXITCODE) { throw 'GPT creation failed' }
if (@([bool]$Snap, [bool]$SnapPicker, [bool]$SplitResize,
        [bool]$SettingsShortcut, [bool]$NotificationShortcut,
        [bool]$FileManagerSearch, [bool]$AltTab).Where({ $_ }).Count -gt 1) {
    throw 'Choose one window test.'
}
if ($SettingsCompactUi -and -not $SettingsShortcut) {
    throw '-SettingsCompactUi requires -SettingsShortcut.'
}
$testMode = if ($AltTab) { @{} } `
    elseif ($FileManagerSearch) { @{ FileManagerSearchTest = $true } } `
    elseif ($NotificationShortcut) { @{ NotificationShortcutTest = $true } } `
    elseif ($SettingsShortcut) { @{ SettingsShortcutTest = $true } } `
    elseif ($SplitResize) { @{ SplitResizeTest = $true } } `
    elseif ($SnapPicker) { @{ SnapPickerTest = $true } } `
    elseif ($Snap) { @{ WindowSnapTest = $true } } else { @{ NativeWindowControlsTest = $true } }
$modeSwitch = if ($AltTab) { @{ AltTabOnly = $true } } else { @{ FileManagerOnly = $true } }
& .\scripts\run-wayland-qemu.ps1 -BaseEsp $base -KernelImage $KernelImage `
    -CompositorImage (Join-Path $run 'desktop/os-wayland-framebuffer-demo.elf') `
    -WelcomeImage (Join-Path $run 'desktop/os-wayland-welcome.elf') `
    -InputMethodImage (Join-Path $run 'desktop/os-wayland-input-method.elf') `
    -DataDisk $disk @modeSwitch @testMode -SettingsCompactUi:$SettingsCompactUi `
    -StageLabel "controls-$label" -WaitSeconds 240
if ($LASTEXITCODE) { throw 'Desktop window/shortcut QEMU test failed' }
if ($AltTab) {
    Write-Output "Alt+Tab/Meta+Tab task switcher test passed. Artifacts: $run"
} elseif ($FileManagerSearch) {
    Write-Output "File Manager search, sorting, hidden-files and properties test passed. Artifacts: $run"
} elseif ($NotificationShortcut) {
    Write-Output "Notification Center shortcut test passed. Artifacts: $run"
} elseif ($SettingsShortcut) {
    $settingsKind = if ($SettingsCompactUi) { 'compact' } else { 'modern' }
    Write-Output "Settings shortcut ($settingsKind) test passed. Artifacts: $run"
} else {
    Write-Output "Native window controls test passed. Artifacts: $run"
}
