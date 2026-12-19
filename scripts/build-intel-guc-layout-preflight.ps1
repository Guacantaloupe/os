param(
    [string]$FirmwarePath,
    [string]$WopcmSnapshotPath,
    [ValidateRange(0x49000000, 0x49FFFFFF)]
    [uint32]$FirmwareId = 0x4900F003,
    [string]$OutputDirectory = 'build/intel-guc-layout-preflight-adlp-guc-70',
    [switch]$CompileOnly
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

if ($CompileOnly -and ($FirmwarePath -or $WopcmSnapshotPath)) {
    throw 'FirmwarePath/WopcmSnapshotPath cannot be combined with -CompileOnly.'
}
if (-not $CompileOnly -and -not $FirmwarePath) {
    throw 'Provide -FirmwarePath for offline CSS analysis, or use -CompileOnly.'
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

$expectedBytes = [uint64]341696
$expectedSha256 = '451ee39d1dcd0c8169dfb6af7b585e4873e8bf5ca72e7625e4d79b9cc66c2f4c'
$fileName = 'adlp_guc_70.bin'
$firmwareSize = [uint64]0
$firmwareSha256 = ''
$pages = [uint64]0
$uploadBytes = [uint64]0
$rsaOffset = [uint64]0
$rsaBytes = [uint64]0
$snapshotPresent = 0
$snapshotVendor = [uint32]0
$snapshotDevice = [uint32]0
$snapshotGeneration = [uint32]0
$snapshotBdf = ''
$offsetRaw = [uint32]0
$sizeRaw = [uint32]0
$hucUploadBytes = [uint64]0
$plannedWopcmBase = [uint64]0
$plannedWopcmSize = [uint64]0
$snapshotCapture = $null
$reportStatus = 'compile-only-no-profile'
$sourcePath = ''
$firmwareBlob = $null

if (-not $CompileOnly) {
    $sourcePath = (Resolve-Path -LiteralPath $FirmwarePath).Path
    $source = Get-Item -LiteralPath $sourcePath
    if ($source.PSIsContainer -or $source.Name -cne $fileName -or
        [uint64]$source.Length -ne $expectedBytes) {
        throw 'Firmware must be the pinned 341696-byte ADLP GuC 70.44.1 image.'
    }
    $firmwareSha256 = (Get-FileHash -LiteralPath $sourcePath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($firmwareSha256 -cne $expectedSha256) {
        throw 'Firmware SHA-256 does not match the pinned upstream linux-firmware artifact.'
    }
    $firmwareBlob = [IO.File]::ReadAllBytes($sourcePath)
    $headerDw = [uint64][BitConverter]::ToUInt32($firmwareBlob, 4)
    $imageDw = [uint64][BitConverter]::ToUInt32($firmwareBlob, 24)
    $keyDw = [uint64][BitConverter]::ToUInt32($firmwareBlob, 28)
    $modulusDw = [uint64][BitConverter]::ToUInt32($firmwareBlob, 32)
    $exponentDw = [uint64][BitConverter]::ToUInt32($firmwareBlob, 36)
    $version = [uint32][BitConverter]::ToUInt32($firmwareBlob, 64)
    $submission = [uint32][BitConverter]::ToUInt32($firmwareBlob, 68)
    $privateData = [uint32][BitConverter]::ToUInt32($firmwareBlob, 120)
    $nonFixedHeaderDw = $keyDw + $modulusDw + $exponentDw
    if ($nonFixedHeaderDw -gt $headerDw -or
        ($headerDw - $nonFixedHeaderDw) -ne 32 -or
        $imageDw -lt $headerDw -or $keyDw -ne 64 -or
        $version -ne 0x00462C01 -or $submission -ne 0x00011401) {
        throw 'CSS header is not the expected 70.44.1 / submission ABI 0x00011401 profile.'
    }
    $ucodeBytes = ($imageDw - $headerDw) * 4
    $uploadBytes = 128 + $ucodeBytes
    $rsaBytes = $keyDw * 4
    $rsaOffset = $uploadBytes
    if ($ucodeBytes -eq 0 -or $rsaOffset + $rsaBytes -ne $expectedBytes) {
        throw 'CSS, uKernel and RSA spans do not exactly cover the pinned firmware.'
    }
    $firmwareSize = $expectedBytes
    $pages = [uint64][Math]::Ceiling($firmwareSize / 4096.0)

    # Mirror intel_wopcm_init() for this single- GT Gen12 profile. With no
    # HuC image selected, the GuC starts after the mandatory 16 KiB reserve;
    # upstream programs/locks the resulting values later during GT init.
    $wopcmTotal = [uint64](2MB)
    $contextReserved = [uint64](36KB)
    $usableWopcm = $wopcmTotal - $contextReserved
    $plannedWopcmBase = [uint64][Math]::Ceiling(
        ($hucUploadBytes + [uint64](16KB)) / [double](16KB)) * [uint64](16KB)
    if ($plannedWopcmBase -gt $usableWopcm) {
        $plannedWopcmBase = $usableWopcm
    }
    $plannedWopcmSize = $usableWopcm - $plannedWopcmBase
    $plannedWopcmSize -= $plannedWopcmSize % [uint64]4096
    $minimumGucRegion = $uploadBytes + [uint64](16KB) + [uint64](8KB)
    if ($plannedWopcmBase -lt ($hucUploadBytes + [uint64](16KB)) -or
        $plannedWopcmSize -lt $minimumGucRegion) {
        throw 'Computed ADLP WOPCM cannot hold the selected GuC/HuC firmware and reserved regions.'
    }
    $reportStatus = 'CSS-pass-WOPCM-layout-planned-not-programmed'

    if ($WopcmSnapshotPath) {
        $snapshotPath = (Resolve-Path -LiteralPath $WopcmSnapshotPath).Path
        $snapshot = Get-Content -LiteralPath $snapshotPath -Raw | ConvertFrom-Json -ErrorAction Stop
        if ($snapshot.schema -cne 'os-intel-i915-wopcm-readonly-snapshot-v1' -or
            [uint32]$snapshot.vendor_id -ne 0x8086 -or
            [uint32]$snapshot.device_id -ne 0xA7A8 -or
            [uint32]$snapshot.gt_generation -ne 12 -or
            [string]$snapshot.firmware_sha256 -cne $expectedSha256 -or
            [string]::IsNullOrWhiteSpace([string]$snapshot.bdf) -or
            [string]::IsNullOrWhiteSpace([string]$snapshot.capture.source) -or
            [string]::IsNullOrWhiteSpace([string]$snapshot.capture.timestamp_utc) -or
            $null -eq $snapshot.registers -or
            [string]::IsNullOrWhiteSpace([string]$snapshot.registers.dma_guc_wopcm_offset_raw) -or
            [string]::IsNullOrWhiteSpace([string]$snapshot.registers.guc_wopcm_size_raw) -or
            $null -eq $snapshot.huc_upload_bytes) {
            throw 'WOPCM snapshot is incomplete or is not bound to this exact RPL-P firmware/device profile.'
        }
        $offsetRaw = [Convert]::ToUInt32(([string]$snapshot.registers.dma_guc_wopcm_offset_raw).Replace('0x',''), 16)
        $sizeRaw = [Convert]::ToUInt32(([string]$snapshot.registers.guc_wopcm_size_raw).Replace('0x',''), 16)
        $hucUploadBytes = [uint64]$snapshot.huc_upload_bytes
        $snapshotVendor = [uint32]$snapshot.vendor_id
        $snapshotDevice = [uint32]$snapshot.device_id
        $snapshotGeneration = [uint32]$snapshot.gt_generation
        $snapshotBdf = [string]$snapshot.bdf
        $snapshotCapture = $snapshot.capture

        $offsetMask = [uint32]0xFFFFC000
        $offsetAllowed = [uint32]($offsetMask -bor 0x3)
        $sizeMask = [uint32]0xFFFFF000
        $sizeAllowed = [uint32]($sizeMask -bor 0x1)
        if (($offsetRaw -band 0x1) -eq 0 -or ($offsetRaw -band (-bnot $offsetAllowed)) -ne 0 -or
            ($sizeRaw -band 0x1) -eq 0 -or ($sizeRaw -band (-bnot $sizeAllowed)) -ne 0) {
            throw 'WOPCM snapshot lacks upstream VALID/LOCKED bits or sets unrecognized register fields.'
        }
        $wopcmBase = [uint64]($offsetRaw -band $offsetMask)
        $gucWopcmSize = [uint64]($sizeRaw -band $sizeMask)
        $usableTotal = $wopcmTotal - $contextReserved
        $minimumGucRegion = $uploadBytes + 16KB + 8KB
        if ($wopcmBase -eq 0 -or $gucWopcmSize -eq 0 -or
            ($wopcmBase % 16KB) -ne 0 -or
            $wopcmBase -gt $usableTotal -or
            $gucWopcmSize -gt ($usableTotal - $wopcmBase) -or
            $hucUploadBytes -ge $wopcmTotal -or
            $uploadBytes -ge $wopcmTotal -or
            $wopcmBase -lt ($hucUploadBytes + 16KB) -or
            $gucWopcmSize -lt $minimumGucRegion) {
            throw 'The explicit WOPCM snapshot does not satisfy the upstream i915 layout inequalities.'
        }
        $snapshotPresent = 1
        $reportStatus = 'CSS-pass-offline-snapshot-layout-match-registers-not-read-live'
    }
}

New-Item -ItemType Directory -Path $out | Out-Null
if ($firmwareSha256) {
    $hashBytes = [byte[]]::new(32)
    for ($index = 0; $index -lt 32; $index++) {
        $hashBytes[$index] = [Convert]::ToByte($firmwareSha256.Substring($index * 2, 2), 16)
    }
    $shaInitializer = (($hashBytes | ForEach-Object { '0x{0:x2}' -f $_ }) -join ', ')
} else {
    $shaInitializer = ((@('0x00') * 32) -join ', ')
}

$profileHeader = @"
#ifndef INTEL_GUC_LAYOUT_PROFILE_H
#define INTEL_GUC_LAYOUT_PROFILE_H
#define I915_GUC_LAYOUT_PROFILE_FIRMWARE_ID ${FirmwareId}U
#define I915_GUC_LAYOUT_PROFILE_SIZE_BYTES ${firmwareSize}ULL
#define I915_GUC_LAYOUT_PROFILE_PAGES ${pages}ULL
#define I915_GUC_LAYOUT_PROFILE_SHA256_BYTES { $shaInitializer }
#define I915_GUC_LAYOUT_WOPCM_SNAPSHOT_PRESENT ${snapshotPresent}U
#define I915_GUC_LAYOUT_SNAPSHOT_VENDOR ${snapshotVendor}U
#define I915_GUC_LAYOUT_SNAPSHOT_DEVICE ${snapshotDevice}U
#define I915_GUC_LAYOUT_SNAPSHOT_GENERATION ${snapshotGeneration}U
#define I915_GUC_LAYOUT_WOPCM_TOTAL_BYTES 2097152ULL
#define I915_GUC_LAYOUT_CONTEXT_RESERVED_BYTES 36864ULL
#define I915_GUC_LAYOUT_HUC_UPLOAD_BYTES ${hucUploadBytes}ULL
#define I915_GUC_LAYOUT_DMA_GUC_WOPCM_OFFSET_RAW 0x$('{0:x8}' -f $offsetRaw)U
#define I915_GUC_LAYOUT_GUC_WOPCM_SIZE_RAW 0x$('{0:x8}' -f $sizeRaw)U
#endif
"@
Set-Content -LiteralPath (Join-Path $out 'intel_guc_layout_profile.h') -Value $profileHeader -Encoding ascii

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
foreach ($tool in @($clang, $linker, $objcopy)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) { throw "Required LLVM tool is missing: $tool" }
}

$stem = 'intel-guc-layout-preflight'
$object = Join-Path $out "$stem.o"
$elf = Join-Path $out "$stem.elf"
$binary = Join-Path $out "$stem.bin"
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-fno-pic', '-mcmodel=small',
    '-mno-red-zone', '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include',
    '-Ikernel/user', "-I$out", '-c')
& $clang @flags '-o' $object 'kernel/user/intel_guc_layout_preflight.c'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (-not $CompileOnly) {
    $report = [ordered]@{
        schema = 'os-intel-adlp-guc-css-wopcm-preflight-v1'
        status = $reportStatus
        pci_profile = [ordered]@{ vendor_id = 0x8086; device_id = 0xA7A8; platform = 'Raptor Lake-P / ADLP' }
        firmware = [ordered]@{ path = 'i915/adlp_guc_70.bin'; size_bytes = $firmwareSize; sha256 = $firmwareSha256; version = '70.44.1'; submission_abi = '0x00011401'; css_header_bytes = 128; ucode_bytes = $uploadBytes - 128; upload_bytes = $uploadBytes; rsa_offset_bytes = $rsaOffset; rsa_bytes = $rsaBytes }
        wopcm_layout_plan = [ordered]@{ planned_guc_base_bytes = $plannedWopcmBase; planned_guc_size_bytes = $plannedWopcmSize; total_bytes = 2MB; context_reserved_bytes = 36KB; huc_upload_bytes = $hucUploadBytes; computed_from_upstream_i915_rules = $true; programmed_to_hardware = $false }
        wopcm_snapshot = [ordered]@{ present = [bool]$snapshotPresent; bdf = $snapshotBdf; generation = $snapshotGeneration; raw_dma_guc_wopcm_offset = ('0x{0:x8}' -f $offsetRaw); raw_guc_wopcm_size = ('0x{0:x8}' -f $sizeRaw); huc_upload_bytes = $hucUploadBytes; source = if ($snapshotCapture) { $snapshotCapture.source } else { $null }; timestamp_utc = if ($snapshotCapture) { $snapshotCapture.timestamp_utc } else { $null }; live_registers_read_by_service = $false }
        gt_mmio_accessed = $false
        ggtt_accessed = $false
        iommu_dma_mapping_created = $false
        bus_master_enabled = $false
        guc_uploaded = $false
        guc_executed = $false
        runtime_manifest_generated = $false
    }
    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $out 'layout-preflight.json') -Encoding ascii
    if ($firmwareBlob) {
        $staged = Join-Path $out 'i915/adlp_guc_70.bin'
        New-Item -ItemType Directory -Path (Split-Path -Parent $staged) -Force | Out-Null
        Copy-Item -LiteralPath $sourcePath -Destination $staged
    }
    Write-Output "Built Intel GuC CSS/WOPCM CPU-only preflight under $out ($reportStatus)."
    if (-not $snapshotPresent) { Write-Output 'WOPCM layout was computed from the upstream i915 rules; no hardware registers were written and no runtime manifest was generated.' }
} else {
    Write-Output "Built compile-only fail-closed Intel GuC CSS/WOPCM preflight under $out."
    Write-Output 'No firmware, WOPCM snapshot, runtime manifest, or default-image entry was generated.'
}
