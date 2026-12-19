param(
    [string]$FirmwarePath = 'build/intel-guc-source-397a1b97/adlp_guc_70.bin',
    [ValidateRange(1, 1024)]
    [int]$ManifestId = 27,
    [ValidateRange(0x49000000, 0x49FFFFFF)]
    [uint32]$FirmwareId = 0x4900F002,
    [string]$OutputDirectory = 'build/intel-guc-upload-stage-adlp-guc-70-r397a1b97',
    [switch]$CompileOnly
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

if ($CompileOnly -and $FirmwarePath) {
    # The default value is ignored for compile-only builds; rejecting a
    # non-default explicit value avoids silently mixing runtime and empty
    # profiles while keeping `-CompileOnly` convenient for the default case.
    if ($FirmwarePath -cne 'build/intel-guc-source-397a1b97/adlp_guc_70.bin') {
        throw 'FirmwarePath and -CompileOnly are mutually exclusive.'
    }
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

$firmwareName = 'adlp_guc_70.bin'
$expectedBytes = [uint64]341696
$expectedSha256 = '451ee39d1dcd0c8169dfb6af7b585e4873e8bf5ca72e7625e4d79b9cc66c2f4c'
$cssVersion = '70.44.1'
$submissionAbi = '0x00011401'
$headerBytes = [uint64]128
$ucodeBytes = [uint64]0
$uploadBytes = [uint64]0
$rsaBytes = [uint64]0
$rsaOffset = [uint64]0
$firmwareSha256 = ''
$pages = [uint64]0
$sourcePath = ''

if (-not $CompileOnly) {
    $sourcePath = (Resolve-Path -LiteralPath $FirmwarePath).Path
    $source = Get-Item -LiteralPath $sourcePath
    if ($source.PSIsContainer -or $source.Name -cne $firmwareName -or
        [uint64]$source.Length -ne $expectedBytes) {
        throw 'Firmware must be the pinned 341696-byte upstream adlp_guc_70.bin.'
    }
    $firmwareSha256 = (Get-FileHash -LiteralPath $sourcePath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($firmwareSha256 -cne $expectedSha256) {
        throw 'Firmware SHA-256 does not match the pinned linux-firmware source artifact.'
    }

    $blob = [IO.File]::ReadAllBytes($sourcePath)
    $headerDwords = [uint64][BitConverter]::ToUInt32($blob, 4)
    $imageDwords = [uint64][BitConverter]::ToUInt32($blob, 24)
    $keyDwords = [uint64][BitConverter]::ToUInt32($blob, 28)
    $modulusDwords = [uint64][BitConverter]::ToUInt32($blob, 32)
    $exponentDwords = [uint64][BitConverter]::ToUInt32($blob, 36)
    $version = [uint32][BitConverter]::ToUInt32($blob, 64)
    $submission = [uint32][BitConverter]::ToUInt32($blob, 68)
    $nonHeaderDwords = $keyDwords + $modulusDwords + $exponentDwords
    if ($headerDwords -lt $nonHeaderDwords -or
        ($headerDwords - $nonHeaderDwords) -ne 32 -or
        $keyDwords -ne 64 -or $imageDwords -lt $headerDwords -or
        (($version -shr 16) -band 0xFF) -ne 70 -or
        $version -ne 0x00462C01 -or $submission -ne 0x00011401) {
        throw 'CSS header is not the pinned ADLP GuC 70.44.1 / submission ABI 0x00011401 profile.'
    }
    $ucodeBytes = ($imageDwords - $headerDwords) * 4
    $rsaBytes = $keyDwords * 4
    $uploadBytes = $headerBytes + $ucodeBytes
    $rsaOffset = $uploadBytes
    if ($ucodeBytes -eq 0 -or $uploadBytes + $rsaBytes -ne $expectedBytes) {
        throw 'CSS upload and RSA spans do not exactly cover the pinned firmware file.'
    }
    $pages = [uint64][Math]::Ceiling($expectedBytes / 4096.0)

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
} else {
    $expectedBytes = [uint64]0
}

New-Item -ItemType Directory -Path $out | Out-Null
if ($CompileOnly) {
    $shaInitializer = ((@('0x00') * 32) -join ', ')
} else {
    $hashBytes = [byte[]]::new(32)
    for ($index = 0; $index -lt 32; $index++) {
        $hashBytes[$index] = [Convert]::ToByte($firmwareSha256.Substring($index * 2, 2), 16)
    }
    $shaInitializer = (($hashBytes | ForEach-Object { '0x{0:x2}' -f $_ }) -join ', ')
}

$profileHeader = @"
#ifndef INTEL_GUC_UPLOAD_STAGE_PROFILE_H
#define INTEL_GUC_UPLOAD_STAGE_PROFILE_H
#define I915_STAGE_PROFILE_FIRMWARE_ID ${FirmwareId}U
#define I915_STAGE_PROFILE_SIZE_BYTES ${expectedBytes}ULL
#define I915_STAGE_PROFILE_PAGES ${pages}ULL
#define I915_STAGE_PROFILE_SHA256_BYTES { $shaInitializer }
#endif
"@
Set-Content -LiteralPath (Join-Path $out 'intel_guc_upload_stage_profile.h') `
    -Value $profileHeader -Encoding ascii

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
foreach ($tool in @($clang, $linker, $objcopy)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Required LLVM tool is missing: $tool"
    }
}

$stem = 'intel-guc-upload-stage'
$object = Join-Path $out "$stem.o"
$elf = Join-Path $out "$stem.elf"
$binary = Join-Path $out "$stem.bin"
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin',
    '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone',
    '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include',
    '-Ikernel/user', "-I$out", '-c')
& $clang @flags '-o' $object 'kernel/user/intel_guc_upload_stage.c'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($CompileOnly) {
    Write-Output "Built compile-only fail-closed Intel GuC upload-preparation service under $out."
    Write-Output 'No runtime manifest or firmware was generated.'
    exit 0
}

$driverTag = "driver:$stem-x86_64"
$manifestTag = "manifest:$driverTag"
$firmwareFile = "i915/$firmwareName"
$firmwareTag = 'firmware:{0:x8}:{1}' -f $FirmwareId, $firmwareSha256
$manifestConfig = [ordered]@{
    id = $ManifestId
    name = "$stem-x86_64"
    image_module = $driverTag
    entry = 4194304
    user_stack = 2147483648
    resources = @(
        [ordered]@{ type = 'pci_match'; rights = @('read'); arg0 = 0x8086; arg1 = 0xA7A8; arg2 = 0x030000 },
        [ordered]@{ type = 'mem_broker'; rights = @('write'); arg0 = $pages },
        [ordered]@{ type = 'firmware_blob'; rights = @('read'); firmware_id = $FirmwareId; size_bytes = $expectedBytes },
        [ordered]@{ type = 'endpoint_private'; rights = @('read', 'write'); arg0 = 1; arg1 = 0 }
    )
}
$configPath = Join-Path $out "$stem.manifest.json"
$manifestPath = Join-Path $out "$stem.manifest"
$manifestConfig | ConvertTo-Json -Depth 6 |
    Set-Content -LiteralPath $configPath -Encoding ascii
& node 'scripts/make-driver-manifest.js' $configPath $manifestPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$stagedFirmware = Join-Path $out $firmwareFile
New-Item -ItemType Directory -Path (Split-Path -Parent $stagedFirmware) -Force | Out-Null
Copy-Item -LiteralPath $sourcePath -Destination $stagedFirmware
if ([uint64](Get-Item -LiteralPath $stagedFirmware).Length -ne $expectedBytes -or
    (Get-FileHash -LiteralPath $stagedFirmware -Algorithm SHA256).Hash.ToLowerInvariant() -cne $expectedSha256) {
    throw 'Staged firmware changed size or hash while building the opt-in profile.'
}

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
    schema = 'os-intel-adlp-guc-upload-stage-x86_64-v1'
    pci_profile = [ordered]@{ vendor_id = 0x8086; device_id = 0xA7A8; class_code = 0x030000; platform = 'Raptor Lake-P / upstream ADLP' }
    firmware_file = $firmwareFile
    firmware_id = $FirmwareId
    firmware_size_bytes = $expectedBytes
    firmware_sha256 = $firmwareSha256
    firmware_version = $cssVersion
    submission_abi = $submissionAbi
    css_header_bytes = $headerBytes
    ucode_bytes = $ucodeBytes
    upstream_css_plus_ucode_dma_span_bytes = $uploadBytes
    rsa_offset_bytes = $rsaOffset
    rsa_scratch_bytes = $rsaBytes
    broker_quota_pages = $pages
    stage_object_cpu_write_revoked = $true
    stage_object_cpu_read_only = $true
    stage_object_export_rights = @('read')
    iommu_mapping_created = $false
    bus_master_enabled = $false
    gpu_mmio_accessed = $false
    guc_uploaded = $false
    guc_executed = $false
    display_touched = $false
}
$staging | ConvertTo-Json -Depth 6 |
    Set-Content -LiteralPath (Join-Path $out 'staging.json') -Encoding ascii

$provenance = [ordered]@{
    schema = 'os-firmware-provenance-v1'
    component = 'Intel i915 GuC upload-preparation stage'
    firmware_source_repository = 'https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware.git'
    firmware_source_revision = '397a1b97fc3659ced2f46c7db9ad36c7dbc5ce37'
    firmware_source_path = 'i915/adlp_guc_70.bin'
    firmware_source_url = 'https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware.git/+/397a1b97fc3659ced2f46c7db9ad36c7dbc5ce37/i915/adlp_guc_70.bin?format=TEXT'
    local_source_path = $sourcePath
    artifact_firmware_path = $firmwareFile
    size_bytes = $expectedBytes
    sha256 = $firmwareSha256
    css_version = $cssVersion
    submission_abi = $submissionAbi
    profile = '8086:A7A8 Raptor Lake-P -> upstream ADLP GuC 70.44.1'
    profile_selection_source = 'https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c'
    upload_path_source = 'https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_guc_fw.c'
    css_upload_layout_source = 'https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_uc_fw.c'
    manifest_id = $ManifestId
    firmware_id = $FirmwareId
    runtime_stage = 'Ring 3 CPU copy to broker-backed MemObject; CPU write authority revoked; read-only capability export'
    mmio_accessed = $false
    dma_mapping_created = $false
    bus_master_enabled = $false
    guc_uploaded = $false
    device_executed = $false
}
$provenance | ConvertTo-Json -Depth 6 |
    Set-Content -LiteralPath (Join-Path $out 'firmware-provenance.json') -Encoding ascii

Write-Output "Built opt-in Intel 8086:A7A8 GuC upload-preparation service under $out."
Write-Output 'The artifact stages and exports a read-only CSS image only; it does not access GPU MMIO, map DMA, enable Bus Master, or upload/execute GuC.'
Write-Output 'Review limine-snippet.txt and add it explicitly; this builder does not modify the default boot image.'
