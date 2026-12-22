param([string]$BaseEsp = 'build/native-home-base', [string]$KernelImage,
      [string]$LinuxSmokeImage, [switch]$CrossWindow)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/file-transfer-qemu/$label"
New-Item -ItemType Directory -Path $run | Out-Null
& .\scripts\build-mlibc-linux-app.ps1 -Source tests/desktop_file_transfer_smoke.c `
    -Output (Join-Path $run 'transfer-smoke.elf')
if ($LASTEXITCODE) { throw 'Transfer smoke build failed.' }
if (-not $KernelImage) {
    & .\scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $run 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed.' }
    $KernelImage = Join-Path $run 'kernel/kernel.elf'
}
& .\scripts\build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory (Join-Path $run 'desktop')
if ($LASTEXITCODE) { throw 'Desktop build failed.' }
$bmp = Join-Path $run 'sample.bmp'
& python tests/bmp_preview_fixture.py create $bmp
if ($LASTEXITCODE) { throw 'BMP fixture creation failed.' }
$manifest = Join-Path $run 'volume.txt'
@('D|0755|system', 'D|0755|home', 'D|0755|home/source',
  'D|0755|home/source/nested', 'D|0755|home/dest',
  "F|0644|$bmp|home/source/nested/sample.bmp") | Set-Content -LiteralPath $manifest -Encoding ascii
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
$test = if ($CrossWindow) { @{ FileClipboardTest = $true } } else { @{ FileTransferTest = $true } }
$smoke = if ($LinuxSmokeImage) { @{ LinuxSmokeImage = $LinuxSmokeImage } } else { @{} }
& .\scripts\run-wayland-qemu.ps1 -BaseEsp $BaseEsp -KernelImage $KernelImage @smoke `
    -MlibcAppImage (Join-Path $run 'transfer-smoke.elf') -PostPassSeconds 5 `
    -CompositorImage (Join-Path $run 'desktop/os-wayland-framebuffer-demo.elf') `
    -WelcomeImage (Join-Path $run 'desktop/os-wayland-welcome.elf') `
    -DataDisk $disk -FileManagerOnly @test -StageLabel "transfer-$label" -WaitSeconds 240
if ($LASTEXITCODE) { throw 'File transfer QEMU test failed.' }
$log = Join-Path $root "build/qemu-x86-wayland-file-manager-transfer-$label.log"
$text = Get-Content -LiteralPath $log -Raw
if (-not $text.Contains('Desktop file transfer cancellation PASS') -or
    -not $text.Contains('Desktop cross-volume move verification PASS') -or
    $text.Contains('Desktop file transfer cancellation FAIL')) {
    throw "Transfer cancellation smoke failed; inspect $log"
}
Write-Output "File transfer test passed. Artifacts: $run"
