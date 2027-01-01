param(
    [ValidateSet('login-power', 'restart', 'recovery', 'update-rollback', 'app-install')]
    [string]$Case = 'login-power',
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$CompositorImage,
    [string]$WelcomeImage,
    [switch]$StageOnly,
    [int]$WaitSeconds = 300
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $root "build/daily-lifecycle-qemu/$label"
New-Item -ItemType Directory -Path $run | Out-Null

if ($Case -eq 'app-install') {
    # The existing three-boot install/launch/remove test already covers the
    # App Manager flows; this wrapper adds the account and boot-health cases.
    & ./scripts/test-desktop-installed-catalog-qemu.ps1 -BaseEsp $BaseEsp `
        -KernelImage $KernelImage
    if ($LASTEXITCODE) { throw 'App install/remove acceptance failed.' }
    return
}

if (-not $KernelImage) {
    & ./scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $run 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed' }
    $KernelImage = Join-Path $run 'kernel/kernel.elf'
}
if (-not $CompositorImage -or -not $WelcomeImage) {
    & ./scripts/build-wayland-framebuffer-demo.ps1 -Architecture x86_64 `
        -OutputDirectory (Join-Path $run 'desktop')
    if ($LASTEXITCODE) { throw 'Desktop build failed' }
    $CompositorImage = Join-Path $run 'desktop/os-wayland-framebuffer-demo.elf'
    $WelcomeImage = Join-Path $run 'desktop/os-wayland-welcome.elf'
}

$seedMode = switch ($Case) {
    'login-power' { 'login-power' }
    'restart' { 'login-power' }
    'recovery' { 'recovery' }
    default { 'update-fail' }
}
$preseed = Join-Path $run 'preseed'
$manifest = (& python scripts/make-daily-lifecycle-seed.py `
    --output-dir $preseed --mode $seedMode | Select-Object -Last 1).Trim()
if ($LASTEXITCODE) { throw 'Daily lifecycle preseed generation failed' }
$tool = Join-Path $root 'build/lwext4-journal-image/lwext4-journal-image.exe'
if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
    & cmake -S scripts/lwext4-journal-image -B build/lwext4-journal-image `
        -G Ninja '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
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
    BaseEsp = $BaseEsp; KernelImage = $KernelImage; DataDisk = $disk
    CompositorImage = $CompositorImage; WelcomeImage = $WelcomeImage
    FileManagerOnly = $true; WaitSeconds = $WaitSeconds
}
# Each case intentionally starts from this fresh /data image.  The update
# rollback case boots the SAME image twice; the first boot leaves the pending
# update unverified, the second boot must raise recovery and roll it back.
$phases = switch ($Case) {
    'login-power' { @('DailyLifecycleLoginPowerTest') }
    'restart' { @('DailyLifecycleRestartTest') }
    'recovery' { @('DailyLifecycleRecoveryTest') }
    default { @('DailyLifecycleUpdateFailTest', 'DailyLifecycleRecoverySignInTest') }
}
foreach ($phase in $phases) {
    $options = $common.Clone()
    $options.StageLabel = "daily-$label-$phase"
    $options[$phase] = $true
    if ($StageOnly) { $options.StageOnly = $true }
    & ./scripts/run-wayland-qemu.ps1 @options
    if ($LASTEXITCODE) { throw "QMP phase $phase failed" }
    if ($Case -ne 'update-rollback') { break }
}
Write-Output "Daily lifecycle QMP case '$Case' finished. Artifacts: $run"
