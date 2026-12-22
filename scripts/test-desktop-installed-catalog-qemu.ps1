param(
    [string]$BaseEsp = 'build/native-home-base',
    [string]$KernelImage,
    [string]$AppImage
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
if (-not $AppImage) { $AppImage = Join-Path $base 'osapp-hello.elf' }
$app = (Resolve-Path -LiteralPath $AppImage).Path
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/installed-catalog-qemu/$label"
New-Item -ItemType Directory -Path $run | Out-Null
if (-not $KernelImage) {
    & .\scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $run 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed' }
    $KernelImage = Join-Path $run 'kernel/kernel.elf'
}
& .\scripts\build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory (Join-Path $run 'desktop')
if ($LASTEXITCODE) { throw 'Desktop build failed' }
$capsule = Join-Path $run 'catalogprobe.osbin'
& python scripts/osapp_package.py sideload-elf $app --id org.example.catalogprobe `
    --display-name 'Catalog Probe' --isa x86_64 --output $capsule
if ($LASTEXITCODE) { throw 'Capsule creation failed' }
$manifest = Join-Path $run 'volume.txt'
@('D|0755|system', 'D|0755|home', "F|0644|$capsule|system/sideload.osbin") |
    Set-Content -LiteralPath $manifest -Encoding ascii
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
$common = @{
    BaseEsp = $base; KernelImage = $KernelImage; DataDisk = $disk
    CompositorImage = (Join-Path $run 'desktop/os-wayland-framebuffer-demo.elf')
    WelcomeImage = (Join-Path $run 'desktop/os-wayland-welcome.elf')
    FileManagerOnly = $true; WaitSeconds = 240
}
foreach ($phase in @('InstalledCatalogTest', 'InstalledCatalogRemoveTest', 'InstalledCatalogEmptyTest')) {
    $options = $common.Clone()
    $options.StageLabel = "catalog-$label-$phase"
    $options[$phase] = $true
    & .\scripts\run-wayland-qemu.ps1 @options
    if ($LASTEXITCODE) { throw "QEMU phase $phase failed" }
}
Write-Output "Installed catalog three-boot test passed. Artifacts: $run"
