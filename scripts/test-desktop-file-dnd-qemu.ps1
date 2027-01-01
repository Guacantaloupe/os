param(
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$DesktopBuild,
    [int]$WaitSeconds = 360,
    [switch]$StageOnly
)

# Desktop free-position persistence and File Manager <-> desktop drag-and-drop
# acceptance.  A fresh /data volume seeds:
#   /data/home/notes.txt            - dragged out of File Manager onto the desktop
#   /data/home/Desktop/outbox.txt   - dragged from the desktop into a folder
#   /data/home/Archive/             - the File Manager drop target
# Four QMP phases reuse the same disk:
#   DesktopIconFreeTest       move the Settings icon to a free position
#   DesktopIconFreeResumeTest restart and right-click the saved position
#   DesktopFileDndTest        FM -> desktop and desktop -> FM moves
#   DesktopFileDndResumeTest  restart, verify the moved state persisted, then
#                             verify desktop/File Manager/Dock right-click menus
# With -StageOnly the ESP is staged and the exact QEMU runs are printed, but no
# QEMU process is started (another validation may own the single QEMU slot).
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/desktop-file-dnd-qemu/$label"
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
Set-Content -LiteralPath (Join-Path $seedFiles 'notes.txt') -Value "Move me to the desktop`n" -Encoding ascii -NoNewline
Set-Content -LiteralPath (Join-Path $seedFiles 'outbox.txt') -Value "Move me into Archive`n" -Encoding ascii -NoNewline
$manifest = Join-Path $run 'volume.txt'
@(
    'D|0755|system',
    'D|0755|home',
    'D|0755|home/Desktop',
    'D|0755|home/Archive',
    "F|0644|$(Join-Path $seedFiles 'notes.txt')|home/notes.txt",
    "F|0644|$(Join-Path $seedFiles 'outbox.txt')|home/Desktop/outbox.txt"
) | Set-Content -LiteralPath $manifest -Encoding ascii
$seed = Join-Path $run 'seed.img'
$disk = Join-Path $run 'data-gpt.img'
& $tool $seed --manifest $manifest --size-mib 16 --clean --skip-readme
if ($LASTEXITCODE) { throw 'Seed creation failed.' }
& python scripts/make-os-data-gpt-image.py --seed $seed --output $disk
if ($LASTEXITCODE) { throw 'GPT creation failed.' }

# The free-position test writes its saved slot/x/y to this host file so the
# resume phase can right-click the persisted icon position.
$stateFile = Join-Path $run 'desktop-free-state.txt'
$env:OS_DESKTOP_FREE_STATE = $stateFile

$common = @{
    BaseEsp = $BaseEsp
    KernelImage = $KernelImage
    DataDisk = $disk
    CompositorImage = (Join-Path $DesktopBuild 'os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $DesktopBuild 'os-wayland-welcome.elf')
    InputMethodImage = (Join-Path $DesktopBuild 'os-wayland-input-method.elf')
    FileManagerOnly = $true
    DesktopShellBootTest = $true
    WaitSeconds = $WaitSeconds
}
$phases = @('DesktopIconFreeTest', 'DesktopIconFreeResumeTest',
            'DesktopFileDndTest', 'DesktopFileDndResumeTest')
foreach ($phase in $phases) {
    $options = $common.Clone()
    $options.StageLabel = "desktop-file-dnd-$label-$phase"
    $options[$phase] = $true
    if ($StageOnly) { $options.StageOnly = $true }
    & ./scripts/run-wayland-qemu.ps1 @options
    if ($LASTEXITCODE) { throw "QEMU phase $phase failed." }
}
if ($StageOnly) {
    Write-Output "Desktop free-position/file drag ESPs staged for $($phases.Count) phases."
    Write-Output "Fresh data disk: $disk"
    Write-Output "QMP host state file: $stateFile"
    Write-Output "Artifacts: $run"
    Write-Output "No QEMU was started. QMP acceptance still needs a free QEMU slot."
} else {
    Write-Output "Desktop free-position persistence, desktop <-> File Manager drag move and right-click menu checks PASS."
    Write-Output "Artifacts: $run"
}
