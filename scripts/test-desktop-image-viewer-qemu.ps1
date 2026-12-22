param([string]$BaseEsp = 'build/native-home-base', [string]$KernelImage)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/image-viewer-qemu/$label"
New-Item -ItemType Directory -Path $run | Out-Null
if (-not $KernelImage) {
    & .\scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $run 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed.' }
    $KernelImage = Join-Path $run 'kernel/kernel.elf'
}
& .\scripts\build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory (Join-Path $run 'desktop')
if ($LASTEXITCODE) { throw 'Desktop build failed.' }
$bmp = Join-Path $run 'sample.bmp'
& python tests/bmp_preview_fixture.py create-large $bmp
if ($LASTEXITCODE) { throw 'BMP fixture creation failed.' }
$text = Join-Path $run 'sample.txt'
[System.IO.File]::WriteAllText($text, 'Native text handler acceptance.', [System.Text.Encoding]::ASCII)
$manifest = Join-Path $run 'volume.txt'
@('D|0755|system', 'D|0755|home', "F|0644|$bmp|home/sample.bmp", "F|0644|$text|home/sample.txt") |
    Set-Content -LiteralPath $manifest -Encoding ascii
$tool = Join-Path $root 'build/lwext4-journal-image/lwext4-journal-image.exe'
if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
    & cmake -S scripts/lwext4-journal-image -B build/lwext4-journal-image -G Ninja '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
    if ($LASTEXITCODE) { throw 'Image tool configuration failed.' }
    & cmake --build build/lwext4-journal-image --target lwext4-journal-image
    if ($LASTEXITCODE) { throw 'Image tool build failed.' }
}
$seed = Join-Path $run 'seed.img'
$disk = Join-Path $run 'data-gpt.img'
& $tool $seed --manifest $manifest --size-mib 16 --clean --skip-readme
if ($LASTEXITCODE) { throw 'Seed creation failed.' }
& python scripts/make-os-data-gpt-image.py --seed $seed --output $disk
if ($LASTEXITCODE) { throw 'GPT creation failed.' }
& .\scripts\run-wayland-qemu.ps1 -BaseEsp $BaseEsp -KernelImage $KernelImage `
    -CompositorImage (Join-Path $run 'desktop/os-wayland-framebuffer-demo.elf') `
    -WelcomeImage (Join-Path $run 'desktop/os-wayland-welcome.elf') `
    -InputMethodImage (Join-Path $run 'desktop/os-wayland-input-method.elf') `
    -DataDisk $disk -FileManagerOnly -ImageViewerTest -StageLabel "viewer-$label" -WaitSeconds 240
if ($LASTEXITCODE) { throw 'Image Viewer QEMU test failed.' }
Write-Output "Image Viewer test passed. Artifacts: $run"
