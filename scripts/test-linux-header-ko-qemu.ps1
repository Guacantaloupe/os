param(
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [ValidateRange(30, 600)][int]$WaitSeconds = 180,
    [string]$KernelImage = 'esp/kernel.elf',
    [int]$DriverId = 65020,
    [ValidatePattern('^[A-Za-z0-9_-]{1,32}$')][string]$RunLabel
)

# Build a genuine ELF64 relocatable .ko against explicit Ubuntu 6.8.0-31
# headers, package it into the existing Ring 3 DBT runner, boot the OS in
# QEMU, and require deterministic serial markers from the module's init and
# exit callbacks. No Linux VM or Linux kernel is the runtime evidence.

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$moduleName = 'linux_header_ko_probe'
$fixtureDirectory = if ($RunLabel) {
    "build/linux-ko-header-test-$RunLabel"
} else {
    'build/linux-ko-header-test'
}

& (Join-Path $PSScriptRoot 'build-linux-header-ko.ps1') `
    -OutputDirectory $fixtureDirectory -ModuleName $moduleName
& (Join-Path $PSScriptRoot 'run-linux-ko-qemu.ps1') `
    -FixtureDirectory $fixtureDirectory `
    -KoFile "$moduleName.ko" -AllowlistFile 'allowlist.txt' `
    -ModuleName 'linux-ko-header' -DriverId $DriverId `
    -RunnerFile 'linux-header-ko-runner.elf' `
    -KernelImage $KernelImage -Accel $Accel -WaitSeconds $WaitSeconds `
    -TestAutoStopTicks 250

$serialPath = Join-Path $fixtureDirectory 'os-qemu/serial.log'
if (-not (Test-Path -LiteralPath $serialPath -PathType Leaf)) {
    throw "Linux header module serial log is missing: $serialPath"
}
$serial = [IO.File]::ReadAllText((Resolve-Path -LiteralPath $serialPath).Path)
$prefix = '[user:linux-ko-header] '
$markers = @(
    ($prefix + 'linux-header-ko: init marker'),
    ($prefix + 'linux-header-ko: heap marker linux-header-ko'),
    ($prefix + 'driver-compat: guest init completed'),
    ($prefix + 'linux-header-ko: exit marker'),
    ($prefix + 'driver-compat: orderly stop completed'),
    ($prefix + 'driver-compat runner exit status = 0')
)
$positions = @()
foreach ($marker in $markers) {
    $position = $serial.IndexOf($marker, [StringComparison]::Ordinal)
    if ($position -lt 0) {
        throw "Deterministic serial marker missing: $marker (serial: $serialPath)"
    }
    $positions += $position
}
for ($i = 1; $i -lt $positions.Count; ++$i) {
    if ($positions[$i] -le $positions[$i - 1]) {
        throw "Linux header module serial markers are out of order: $($markers[$i])"
    }
}
foreach ($bad in @(
    'linux-ko: rejected shim',
    'driver-compat: guest hostcall rejected',
    'driver-compat: module rejected',
    'driver-compat: init could not start',
    'KERNEL PANIC'
)) {
    if ($serial.Contains($bad)) {
        throw "Linux header module serial log contains failure marker '$bad'."
    }
}

$koPath = Join-Path $fixtureDirectory "$moduleName.ko"
$result = [ordered]@{
    schema = 'os-linux-header-ko-qemu-test-v1'
    result = 'PASS'
    module = $moduleName
    module_sha256 = (Get-FileHash -LiteralPath $koPath -Algorithm SHA256).Hash.ToLowerInvariant()
    serial_sha256 = (Get-FileHash -LiteralPath $serialPath -Algorithm SHA256).Hash.ToLowerInvariant()
    created_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    accel = $Accel
    driver_id = $DriverId
    kernel_image = $KernelImage
    markers_in_order = $markers
    note = 'Runtime evidence is the OS QEMU guest serial log; headers and Module.symvers are host build inputs.'
}
[IO.File]::WriteAllText(
    (Join-Path $fixtureDirectory 'test-result.json'),
    ($result | ConvertTo-Json -Depth 6) + "`n",
    [Text.UTF8Encoding]::new($false))

Write-Output "PASS $moduleName.ko loaded and executed in the OS Ring 3 DBT runner."
Write-Output "Serial evidence: $serialPath"
Write-Output "Test result: $(Join-Path $fixtureDirectory 'test-result.json')"
