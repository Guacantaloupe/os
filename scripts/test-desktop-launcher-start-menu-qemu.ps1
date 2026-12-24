param(
    [string]$BaseEsp,
    [string]$KernelImage
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
if (-not $BaseEsp) {
    $BaseEsp = if (Test-Path -LiteralPath 'build/native-home-base/limine.conf') {
        'build/native-home-base'
    } else { 'esp' }
}
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/launcher-start-menu-qemu/$label"
New-Item -ItemType Directory -Path $run | Out-Null
if (-not $KernelImage) {
    & .\scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $run 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed' }
    $KernelImage = Join-Path $run 'kernel/kernel.elf'
}
& .\scripts\build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory (Join-Path $run 'desktop')
if ($LASTEXITCODE) { throw 'Desktop build failed' }
$manifest = Join-Path $run 'volume.txt'
@('D|0755|system', 'D|0755|home') | Set-Content -LiteralPath $manifest -Encoding ascii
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
# The app manager verifies the boot module against /ext before launching it.
# Stage a matching volume so an older base ESP cannot supply a stale fixture.
$fixture = Join-Path $run 'esp'
New-Item -ItemType Directory -Path $fixture | Out-Null
Get-ChildItem -LiteralPath $base -Force | Copy-Item -Destination $fixture -Recurse -Force
$hello = Join-Path $fixture 'osapp-hello.elf'
$linuxChild = Join-Path $root 'build/x86_64/user/linux_exec_child.elf'
if (-not (Test-Path -LiteralPath $hello -PathType Leaf) -or
    -not (Test-Path -LiteralPath $linuxChild -PathType Leaf)) {
    throw 'The Hello OS module and Linux child fixture are required.'
}
& node scripts/make-ext2-image.js (Join-Path $fixture 'boot-ext2.img') $linuxChild $hello
if ($LASTEXITCODE) { throw 'Verified application volume creation failed.' }
$common = @{
    BaseEsp = $fixture; KernelImage = $KernelImage; DataDisk = $disk
    CompositorImage = (Join-Path $run 'desktop/os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $run 'desktop/os-wayland-welcome.elf')
    FileManagerOnly = $true; WaitSeconds = 240
}
foreach ($phase in @('LauncherStartMenuTest', 'LauncherStartMenuResumeTest')) {
    $options = $common.Clone()
    $options.StageLabel = "start-menu-$label-$phase"
    $options[$phase] = $true
    & .\scripts\run-wayland-qemu.ps1 @options
    if ($LASTEXITCODE) { throw "QEMU phase $phase failed" }
}
Write-Output "Start menu pinned/recent apps and persistence passed. Artifacts: $run"
