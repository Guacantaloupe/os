param(
    [string]$BaseEsp = 'build/native-home-base',
    [string]$KernelImage
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/file-history-qemu/$label"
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
& .\scripts\run-wayland-qemu.ps1 -BaseEsp $base -KernelImage $KernelImage `
    -CompositorImage (Join-Path $run 'desktop/os-wayland-framebuffer-demo.elf') `
    -WelcomeImage (Join-Path $run 'desktop/os-wayland-welcome.elf') `
    -DataDisk $disk -FileManagerOnly -FileHistoryTest -StageLabel "history-$label" -WaitSeconds 240
if ($LASTEXITCODE) { throw 'File history QEMU test failed' }
$serial = Join-Path $root "build/qemu-x86-wayland-file-manager-history-$label.log"
if (-not (Select-String -LiteralPath $serial -SimpleMatch 'Wayland firmware damage present PASS' -Quiet)) {
    throw "Firmware damage presentation was not observed. Inspect $serial"
}
Write-Output "File history test passed. Artifacts: $run"
