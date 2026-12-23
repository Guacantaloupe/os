param(
    [string]$BaseEsp,
    [string]$DataDisk,
    [ValidateRange(512, 4096)][int]$MemoryMiB = 1024,
    [switch]$ReuseBuild,
    [switch]$Headless
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$work = Join-Path $root 'build/desktop-session'
New-Item -ItemType Directory -Force $work | Out-Null
if (-not $BaseEsp) {
    $BaseEsp = if (Test-Path -LiteralPath 'build/native-home-base/limine.conf') {
        'build/native-home-base'
    } else { 'esp' }
}
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$fixture = Join-Path $work 'esp'
if ($base.Equals($work, [StringComparison]::OrdinalIgnoreCase) -or
    $base.StartsWith($work + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
    $work.StartsWith($base + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The base ESP must be outside the desktop session staging directory.'
}
if ($DataDisk) {
    $disk = (Resolve-Path -LiteralPath $DataDisk).Path
    if (-not (Test-Path -LiteralPath $disk -PathType Leaf)) { throw 'DataDisk must be an existing image.' }
} else {
    $disk = Join-Path $work 'data-gpt.img'
}

if (-not $ReuseBuild) {
    & ./scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory (Join-Path $work 'kernel')
    if ($LASTEXITCODE) { throw 'Kernel build failed.' }
    & ./scripts/build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory (Join-Path $work 'desktop')
    if ($LASTEXITCODE) { throw 'Desktop build failed.' }
}
$kernel = Join-Path $work 'kernel/kernel.elf'
$compositor = Join-Path $work 'desktop/os-wayland-framebuffer-demo.elf'
$welcome = Join-Path $work 'desktop/os-wayland-welcome.elf'
$inputMethod = Join-Path $work 'desktop/os-wayland-input-method.elf'
foreach ($file in @($kernel, $compositor, $welcome, $inputMethod)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing build output $file" }
}

New-Item -ItemType Directory -Force $fixture | Out-Null
Get-ChildItem -LiteralPath $base -Force | Copy-Item -Destination $fixture -Recurse -Force
$hello = Join-Path $fixture 'osapp-hello.elf'
$linuxChild = Join-Path $root 'build/x86_64/user/linux_exec_child.elf'
foreach ($file in @($hello, $linuxChild)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing application fixture $file" }
}
& node scripts/make-ext2-image.js (Join-Path $fixture 'boot-ext2.img') $linuxChild $hello
if ($LASTEXITCODE) { throw 'Verified application volume creation failed.' }

if (-not (Test-Path -LiteralPath $disk -PathType Leaf)) {
    $tool = Join-Path $root 'build/lwext4-journal-image/lwext4-journal-image.exe'
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        & cmake -S scripts/lwext4-journal-image -B build/lwext4-journal-image -G Ninja '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
        if ($LASTEXITCODE) { throw 'Image tool configuration failed.' }
        & cmake --build build/lwext4-journal-image --target lwext4-journal-image
        if ($LASTEXITCODE) { throw 'Image tool build failed.' }
    }
    $manifest = Join-Path $work 'volume.txt'
    @('D|0755|system', 'D|0755|home') | Set-Content -LiteralPath $manifest -Encoding ascii
    $seed = Join-Path $work 'seed.img'
    $temporaryDisk = Join-Path $work ('data-' + [Guid]::NewGuid().ToString('N') + '.img')
    & $tool $seed --manifest $manifest --size-mib 16 --clean --skip-readme
    if ($LASTEXITCODE) { throw 'Seed creation failed.' }
    & python scripts/make-os-data-gpt-image.py --seed $seed --output $temporaryDisk
    if ($LASTEXITCODE) { throw 'GPT image creation failed.' }
    [IO.File]::Move($temporaryDisk, $disk)
}
Write-Output "Desktop data image: $disk"
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
& ./scripts/run-wayland-qemu.ps1 -DesktopSession -BaseEsp $fixture -KernelImage $kernel `
    -CompositorImage $compositor -WelcomeImage $welcome -InputMethodImage $inputMethod `
    -DataDisk $disk -MemoryMiB $MemoryMiB -StageLabel $label -ShowDisplay:(-not $Headless)
