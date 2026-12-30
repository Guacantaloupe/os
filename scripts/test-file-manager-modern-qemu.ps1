param(
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$DesktopBuild,
    [int]$WaitSeconds = 360,
    [switch]$StageOnly
)

# Modern File Manager acceptance: a fresh /data volume with a small Android
# Files-like home tree, no compact File Manager marker, Meta+E launch, category
# and storage navigation, search, list/grid toggles, the real context menu,
# Alt+F4 plus desktop-shortcut reopen, and 960x620 client-window QMP captures.
# Use -StageOnly to stage the ESP and print the exact QEMU command without
# starting QEMU (QEMU may be occupied by another long-running validation).
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/file-manager-modern-qemu/$label"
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
$seedFiles = Join-Path $run 'seed-files'
New-Item -ItemType Directory -Path $seedFiles | Out-Null
@{
    'notes.txt' = "Meeting notes`n"
    'Photo.bmp' = "BMP placeholder for the Images category`n"
    'clip.mp4' = "Video placeholder`n"
    'report.pdf' = "PDF placeholder`n"
    'archive.zip' = "ZIP placeholder`n"
}.GetEnumerator() | ForEach-Object {
    Set-Content -LiteralPath (Join-Path $seedFiles $_.Key) -Value $_.Value -Encoding ascii -NoNewline
}
$manifest = Join-Path $run 'volume.txt'
@(
    'D|0755|system',
    'D|0755|home',
    'D|0755|home/Desktop',
    'D|0755|home/Documents',
    'D|0755|home/Pictures',
    'D|0755|home/Downloads',
    "F|0644|$(Join-Path $seedFiles 'notes.txt')|home/notes.txt",
    "F|0644|$(Join-Path $seedFiles 'Photo.bmp')|home/Photo.bmp",
    "F|0644|$(Join-Path $seedFiles 'clip.mp4')|home/clip.mp4",
    "F|0644|$(Join-Path $seedFiles 'report.pdf')|home/report.pdf",
    "F|0644|$(Join-Path $seedFiles 'archive.zip')|home/archive.zip"
) | Set-Content -LiteralPath $manifest -Encoding ascii
$seed = Join-Path $run 'seed.img'
$disk = Join-Path $run 'data-gpt.img'
& $tool $seed --manifest $manifest --size-mib 16 --clean --skip-readme
if ($LASTEXITCODE) { throw 'Seed creation failed.' }
& python scripts/make-os-data-gpt-image.py --seed $seed --output $disk
if ($LASTEXITCODE) { throw 'GPT creation failed.' }

$stageLabel = "file-manager-modern-$label"
$options = @{
    BaseEsp = $BaseEsp
    KernelImage = $KernelImage
    DataDisk = $disk
    CompositorImage = (Join-Path $DesktopBuild 'os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $DesktopBuild 'os-wayland-welcome.elf')
    InputMethodImage = (Join-Path $DesktopBuild 'os-wayland-input-method.elf')
    FileManagerOnly = $true
    DesktopShellBootTest = $true
    FileManagerModernTest = $true
    StageLabel = $stageLabel
    WaitSeconds = $WaitSeconds
}
if ($StageOnly) { $options.StageOnly = $true }
& ./scripts/run-wayland-qemu.ps1 @options
if ($LASTEXITCODE) { throw 'Modern File Manager QEMU acceptance failed.' }
$serial = Join-Path $root "build/qemu-x86-wayland-file-manager-$stageLabel.log"
$stageRoot = Join-Path $root "build/wayland-file-manager-$stageLabel-esp"
if ($StageOnly) {
    Write-Output "Modern File Manager ESP staged: $stageRoot"
    Write-Output "Fresh data disk: $disk"
    Write-Output "Artifacts: $run"
    Write-Output "No QEMU was started. QMP acceptance still needs a free QEMU slot."
} else {
    Write-Output "Modern File Manager QMP acceptance PASS. Serial log: $serial"
    Write-Output "ESP: $stageRoot"
    Write-Output "Screenshots: $serial.file-manager-modern-desktop.ppm, $serial.file-manager-modern-launch-window.ppm, $serial.file-manager-modern-images-window.ppm, $serial.file-manager-modern-search-window.ppm, $serial.file-manager-modern-list-window.ppm, $serial.file-manager-modern-context-window.ppm, $serial.file-manager-modern-storage-window.ppm, $serial.file-manager-modern-reopen-window.ppm"
    Write-Output "Artifacts: $run"
}
