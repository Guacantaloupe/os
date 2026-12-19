param(
    [string]$FirmwarePath,
    [ValidateRange(1, 1024)]
    [int]$ManifestId = 26,
    [ValidateRange(0x49000000, 0x49FFFFFF)]
    [uint32]$FirmwareId = 0x4900F001,
    [string]$OutputDirectory = 'build/intel-guc-firmware-preflight-x86_64',
    [switch]$CompileOnly
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

if ($CompileOnly -and $FirmwarePath) {
    throw 'FirmwarePath and -CompileOnly are mutually exclusive.'
}
if (-not $CompileOnly -and -not $FirmwarePath) {
    throw 'Provide -FirmwarePath for a runtime firmware-capability artifact, or use -CompileOnly.'
}

$buildRoot = [IO.Path]::GetFullPath('build')
$out = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $out.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar,
                         [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must remain inside the workspace build directory.'
}
if (Test-Path -LiteralPath $out) {
    throw "Refusing to overwrite existing output directory $out. Choose a new OutputDirectory."
}

$firmwareSize = [uint64]0
$firmwareSha256 = ''
$firmwareFile = 'i915/adlp_guc_70.bin'
$expectedFirmwareId = [uint32]$FirmwareId
if (-not $CompileOnly) {
    $sourcePath = (Resolve-Path -LiteralPath $FirmwarePath).Path
    $source = Get-Item -LiteralPath $sourcePath
    if ($source.PSIsContainer -or $source.Name -cne 'adlp_guc_70.bin') {
        throw 'FirmwarePath must name the upstream Raptor Lake-P firmware adlp_guc_70.bin.'
    }
    $firmwareSize = [uint64]$source.Length
    if ($firmwareSize -lt 128 -or $firmwareSize -gt 8MB) {
        throw 'GuC firmware must be between 128 bytes and 8 MiB.'
    }

    $manifestIds = [Collections.Generic.HashSet[uint64]]::new()
    $firmwareIds = [Collections.Generic.HashSet[uint32]]::new()
    foreach ($configFile in Get-ChildItem -LiteralPath 'config' -Filter 'driver-*.json' -File) {
        try {
            $existing = Get-Content -LiteralPath $configFile.FullName -Raw |
                ConvertFrom-Json -ErrorAction Stop
            $null = $manifestIds.Add([uint64]$existing.id)
            foreach ($resource in $existing.resources) {
                if ($resource.type -eq 'firmware_blob') {
                    $null = $firmwareIds.Add([uint32]$resource.firmware_id)
                }
            }
        } catch {
            throw "Cannot inspect $($configFile.FullName): $($_.Exception.Message)"
        }
    }
    if ($manifestIds.Contains([uint64]$ManifestId)) {
        throw "Manifest ID $ManifestId is already used by a checked-in driver manifest."
    }
    if ($firmwareIds.Contains([uint32]$FirmwareId)) {
        throw ('Firmware ID 0x{0:x8} is already used by a checked-in driver manifest.' -f $FirmwareId)
    }
}

New-Item -ItemType Directory -Path $out | Out-Null
if (-not [string]::IsNullOrEmpty($firmwareSha256)) {
    $hashBytes = [byte[]]::new(32)
    for ($index = 0; $index -lt 32; $index++) {
        $hashBytes[$index] = [Convert]::ToByte($firmwareSha256.Substring($index * 2, 2), 16)
    }
    $shaInitializer = (($hashBytes | ForEach-Object { '0x{0:x2}' -f $_ }) -join ', ')
} else {
    $shaInitializer = ((@('0x00') * 32) -join ', ')
}

$header = @"
#ifndef INTEL_GUC_FIRMWARE_PROFILE_H
#define INTEL_GUC_FIRMWARE_PROFILE_H
#define INTEL_GUC_PROFILE_FIRMWARE_ID ${FirmwareId}U
#define INTEL_GUC_PROFILE_SIZE_BYTES ${firmwareSize}ULL
#define INTEL_GUC_PROFILE_DMA_PAGES $([uint64][Math]::Ceiling($firmwareSize / 4096.0))ULL
#define INTEL_GUC_PROFILE_SHA256_BYTES { $shaInitializer }
#endif
"@
Set-Content -LiteralPath (Join-Path $out 'intel_guc_firmware_profile.h') `
    -Value $header -Encoding ascii

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
foreach ($tool in @($clang, $linker, $objcopy)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Required LLVM tool is missing: $tool"
    }
}

$stem = 'intel-guc-fw-preflight'
$object = Join-Path $out "$stem.o"
$elf = Join-Path $out "$stem.elf"
$binary = Join-Path $out "$stem.bin"
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-stack-protector',
    '-fno-pic', '-mcmodel=small', '-mno-red-zone', '-mno-mmx', '-mno-avx',
    '-nostdlib', '-Ikernel/include', '-Ikernel/user', "-I$out", '-c')
& $clang @flags '-o' $object 'kernel/user/intel_guc_firmware_preflight.c'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (-not $CompileOnly) {
    $stagedFirmware = Join-Path $out $firmwareFile
    New-Item -ItemType Directory -Path (Split-Path -Parent $stagedFirmware) -Force | Out-Null
    Copy-Item -LiteralPath $sourcePath -Destination $stagedFirmware
    $stagedSize = [uint64](Get-Item -LiteralPath $stagedFirmware).Length
    $firmwareSha256 = (Get-FileHash -LiteralPath $stagedFirmware -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($stagedSize -ne $firmwareSize) {
        throw 'Staged GuC firmware size changed while creating the profile.'
    }
    $hashBytes = [byte[]]::new(32)
    for ($index = 0; $index -lt 32; $index++) {
        $hashBytes[$index] = [Convert]::ToByte($firmwareSha256.Substring($index * 2, 2), 16)
    }
    $shaInitializer = (($hashBytes | ForEach-Object { '0x{0:x2}' -f $_ }) -join ', ')
    $header = @"
#ifndef INTEL_GUC_FIRMWARE_PROFILE_H
#define INTEL_GUC_FIRMWARE_PROFILE_H
#define INTEL_GUC_PROFILE_FIRMWARE_ID ${FirmwareId}U
#define INTEL_GUC_PROFILE_SIZE_BYTES ${firmwareSize}ULL
#define INTEL_GUC_PROFILE_DMA_PAGES $([uint64][Math]::Ceiling($firmwareSize / 4096.0))ULL
#define INTEL_GUC_PROFILE_SHA256_BYTES { $shaInitializer }
#endif
"@
    Set-Content -LiteralPath (Join-Path $out 'intel_guc_firmware_profile.h') `
        -Value $header -Encoding ascii

    # The first compilation used the zero profile only in CompileOnly mode.
    # For runtime, rebuild with the now-bound firmware size and digest.
    & $clang @flags '-o' $object 'kernel/user/intel_guc_firmware_preflight.c'
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $objcopy '-O' 'binary' $elf $binary
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $driverTag = "driver:$stem-x86_64"
    $manifestTag = "manifest:$driverTag"
    $firmwareTag = 'firmware:{0:x8}:{1}' -f $FirmwareId, $firmwareSha256
    $manifestConfig = [ordered]@{
        id = $ManifestId
        name = "$stem-x86_64"
        image_module = $driverTag
        entry = 4194304
        user_stack = 2147483648
        resources = @(
            [ordered]@{
                type = 'firmware_blob'
                rights = @('read')
                firmware_id = $FirmwareId
                size_bytes = $firmwareSize
            }
        )
    }
    $configPath = Join-Path $out "$stem.manifest.json"
    $manifestPath = Join-Path $out "$stem.manifest"
    $manifestConfig | ConvertTo-Json -Depth 6 |
        Set-Content -LiteralPath $configPath -Encoding ascii
    & node 'scripts/make-driver-manifest.js' $configPath $manifestPath
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $snippet = @(
        "    module_path: boot():/$stem.bin",
        "    module_string: $driverTag",
        "    module_path: boot():/$stem.manifest",
        "    module_string: $manifestTag",
        "    module_path: boot():/$firmwareFile",
        "    module_string: $firmwareTag"
    ) -join "`n"
    Set-Content -LiteralPath (Join-Path $out 'limine-snippet.txt') `
        -Value ($snippet + "`n") -Encoding ascii
    $staging = [ordered]@{
        schema = 'os-intel-adlp-guc-css-preflight-x86_64-v1'
        pci_profile = [ordered]@{ vendor_id = 0x8086; device_id = 0xA7A8; platform = 'Raptor Lake-P / upstream ADLP' }
        firmware_file = $firmwareFile
        firmware_id = $FirmwareId
        firmware_size_bytes = $firmwareSize
        firmware_sha256 = $firmwareSha256
        firmware_major_required = 70
        manifest_id = $ManifestId
        css_validated_at_runtime = $true
        guc_uploaded = $false
        gpu_initialized = $false
        bus_master_enabled = $false
    }
    $staging | ConvertTo-Json -Depth 6 |
        Set-Content -LiteralPath (Join-Path $out 'staging.json') -Encoding ascii
    Write-Output "Built opt-in Intel ADLP GuC CSS firmware preflight artifact under $out."
    Write-Output 'Review limine-snippet.txt and add it explicitly; firmware is not uploaded and the GPU is not initialized.'
} else {
    Write-Output "Built compile-only fail-closed Intel GuC firmware preflight under $out."
    Write-Output 'No GuC firmware or runtime manifest was generated.'
}
