param(
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$DesktopBuild,
    [int]$WaitSeconds = 300,
    [switch]$Complete,
    [switch]$StageOnly
)

# Input-language acceptance: fresh /data volume, the reserved Ctrl+Alt+Space
# switch, Settings search across the 43-language catalog, explicit Apply, a
# Pinyin commit in the Welcome text field and a Start menu indicator
# screenshot.  With -Complete this also stages the open IME dictionaries, runs
# the full candidate-paging/learning/multilingual phase and then boots the
# same /data image again to verify reboot persistence.
# Use -StageOnly to stage the ESP and print the exact QEMU command without
# starting QEMU.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/desktop-language-qemu/$label"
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
# Open lexical data for the IME engines.  The generated compact files are
# staged into /data/system/ime so the input-method service (which has a
# narrowly scoped VFS under its immutable launch policy) can load them.
$dictRoot = Join-Path $root 'build/ime-dicts'
if (-not (Test-Path -LiteralPath (Join-Path $dictRoot 'pinyin.dict'))) {
    & ./scripts/build-ime-dictionaries.ps1
    if ($LASTEXITCODE) { throw 'IME dictionary build failed.' }
}
$manifest = Join-Path $run 'volume.txt'
$manifestLines = @('D|0755|system', 'D|0755|system/ime', 'D|0755|home')
foreach ($name in @('pinyin.dict', 'zhuyin.dict', 'japanese.dict', 'korean.dict',
                    'vietnamese.dict', 'font.bin', 'summary.json')) {
    $manifestLines += "F|0644|$(Join-Path $dictRoot $name)|system/ime/$name"
}
if (Test-Path -LiteralPath 'LICENSES/ime') {
    $manifestLines += 'D|0755|system/ime/licenses'
    foreach ($license in Get-ChildItem -LiteralPath 'LICENSES/ime' -File) {
        $manifestLines += "F|0644|$($license.FullName)|system/ime/licenses/$($license.Name)"
    }
}
$manifestLines | Set-Content -LiteralPath $manifest -Encoding ascii
$seed = Join-Path $run 'seed.img'
$disk = Join-Path $run 'data-gpt.img'
& $tool $seed --manifest $manifest --size-mib 64 --clean --skip-readme
if ($LASTEXITCODE) { throw 'Seed creation failed.' }
& python scripts/make-os-data-gpt-image.py --seed $seed --output $disk
if ($LASTEXITCODE) { throw 'GPT creation failed.' }

$stagePrefix = if ($Complete) { 'input-method-complete' } else { 'input-language' }
$stageLabel = "$stagePrefix-$label"
$options = @{
    BaseEsp = $BaseEsp
    KernelImage = $KernelImage
    DataDisk = $disk
    CompositorImage = (Join-Path $DesktopBuild 'os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $DesktopBuild 'os-wayland-welcome.elf')
    InputMethodImage = (Join-Path $DesktopBuild 'os-wayland-input-method.elf')
    FileManagerOnly = $true
    DesktopShellBootTest = $true
    StageLabel = $stageLabel
    WaitSeconds = $WaitSeconds
}
if ($Complete) {
    $options.InputMethodCompleteTest = $true
} else {
    $options.InputLanguageTest = $true
}
if ($StageOnly) { $options.StageOnly = $true }
& ./scripts/run-wayland-qemu.ps1 @options
if ($LASTEXITCODE) {
    if ($Complete) { throw 'Input method complete QMP acceptance failed.' }
    throw 'Input language QMP acceptance failed.'
}
$serial = Join-Path $root "build/qemu-x86-wayland-file-manager-$stageLabel.log"
$stageRoot = Join-Path $root "build/wayland-file-manager-$stageLabel-esp"
if ($StageOnly) {
    Write-Output "Input language ESP staged: $stageRoot"
    Write-Output "Fresh data disk: $disk"
    Write-Output "Artifacts: $run"
    Write-Output "Expected serial log when run: $serial"
    if ($Complete) {
        Write-Output 'The complete phase must run before the resume phase on the same data disk.'
    }
} elseif ($Complete) {
    Write-Output "Input method complete QMP phase PASS. Serial log: $serial"
    $resumeLabel = "input-method-resume-$label"
    $resumeOptions = @{
        BaseEsp = $BaseEsp
        KernelImage = $KernelImage
        DataDisk = $disk
        CompositorImage = (Join-Path $DesktopBuild 'os-wayland-framebuffer-demo.elf')
        WelcomeImage = (Join-Path $DesktopBuild 'os-wayland-welcome.elf')
        InputMethodImage = (Join-Path $DesktopBuild 'os-wayland-input-method.elf')
        FileManagerOnly = $true
        DesktopShellBootTest = $true
        InputMethodCompleteResumeTest = $true
        StageLabel = $resumeLabel
        WaitSeconds = $WaitSeconds
    }
    & ./scripts/run-wayland-qemu.ps1 @resumeOptions
    if ($LASTEXITCODE) { throw 'Input method resume QMP acceptance failed.' }
    $resumeSerial = Join-Path $root "build/qemu-x86-wayland-file-manager-$resumeLabel.log"
    $resumeStageRoot = Join-Path $root "build/wayland-file-manager-$resumeLabel-esp"
    Write-Output "Input method resume QMP phase PASS. Serial log: $resumeSerial"
    Write-Output "Complete serial log: $serial"
    Write-Output "Resume serial log: $resumeSerial"
    Write-Output "Complete ESP: $stageRoot"
    Write-Output "Resume ESP: $resumeStageRoot"
    Write-Output "Shared data disk: $disk"
    Write-Output "Artifacts: $run"
    Write-Output "Screenshots: $serial.input-method-settings-options.ppm, $serial.input-method-candidates.ppm, $serial.input-method-long-pinyin.ppm, $serial.input-method-dead-key.ppm, $serial.input-method-settings-final.ppm, $serial.input-method-start-menu.ppm, $resumeSerial.input-method-resume-settings.ppm"
} else {
    Write-Output "Input language QMP acceptance PASS. Serial log: $serial"
    Write-Output "ESP: $stageRoot"
    Write-Output "Screenshots: $serial.input-language-start-menu-launch.ppm, $serial.input-language-desktop.ppm, $serial.input-language-settings-launch.ppm, $serial.input-language-settings-page.ppm, $serial.input-language-settings-selected.ppm, $serial.input-language-welcome-pinyin.ppm, $serial.input-language-start-menu.ppm"
    Write-Output "Artifacts: $run"
}
