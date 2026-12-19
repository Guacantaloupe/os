param(
    [string]$FirmwarePath,
    [string]$UcodesPath,
    [ValidatePattern('^[0-9]+\.[0-9]+(\.[0-9]+){0,2}$')]
    [string]$Release = '620.85.02',
    [string]$UcodesRelease,
    [string]$AdaBootAssetsDirectory,
    [string]$AdaBootAssetsRelease,
    [ValidateRange(1, 1024)]
    [int]$ManifestId = 25,
    [ValidateRange(0x4E000000, 0x4EFFFFFF)]
    [uint32]$FirmwareId = 0x4E00F001,
    [ValidateRange(0x4E000000, 0x4EFFFFFF)]
    [uint32]$UcodesFirmwareId = 0x4E00F002,
    [ValidateRange(0x4E000000, 0x4EFFFFFF)]
    [uint32]$BootloaderFirmwareId = 0x4E00F003,
    [ValidateRange(0x4E000000, 0x4EFFFFFF)]
    [uint32]$BooterLoadFirmwareId = 0x4E00F004,
    [ValidateRange(0x4E000000, 0x4EFFFFFF)]
    [uint32]$BooterUnloadFirmwareId = 0x4E00F005,
    [string]$OutputDirectory = 'build/nvidia-gsp-dma-stage-x86_64-v14',
    [switch]$CompileOnly
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

function ConvertTo-Sha256Initializer {
    param([string]$Value)
    if ([string]::IsNullOrEmpty($Value)) {
        return ((@('0x00') * 32) -join ', ')
    }
    if ($Value -cnotmatch '^[0-9a-f]{64}$') {
        throw "Invalid lowercase SHA-256 value: $Value"
    }
    $bytes = @()
    for ($offset = 0; $offset -lt 64; $offset += 2) {
        $bytes += '0x' + $Value.Substring($offset, 2)
    }
    return ($bytes -join ', ')
}

if (-not $CompileOnly -and
    (-not $FirmwarePath -or -not $UcodesPath -or
     -not $AdaBootAssetsDirectory -or -not $AdaBootAssetsRelease)) {
    throw 'Provide -FirmwarePath, -UcodesPath, -AdaBootAssetsDirectory, and -AdaBootAssetsRelease from one release, or use -CompileOnly.'
}
if ($CompileOnly -and ($FirmwarePath -or $UcodesPath -or
                       $AdaBootAssetsDirectory -or $AdaBootAssetsRelease)) {
    throw 'Firmware paths and -CompileOnly are mutually exclusive.'
}
if (-not $CompileOnly) {
    if ($Release -cne '620.85.02') {
        throw 'The AD107 HAL constants in this stage are audited only for NVIDIA release 620.85.02.'
    }
    if ([string]::IsNullOrWhiteSpace($UcodesRelease) -or
        $UcodesRelease -cnotmatch '^[0-9]+\.[0-9]+(\.[0-9]+){0,2}$') {
        throw 'Provide -UcodesRelease as the explicit release that supplied ucodes_ga10x.bin.'
    }
    if ($UcodesRelease -cne $Release) {
        throw "GSP release $Release does not match UCODES release $UcodesRelease."
    }
    if ([string]::IsNullOrWhiteSpace($AdaBootAssetsDirectory)) {
        throw 'Provide -AdaBootAssetsDirectory as the upstream nvidia/ad102/gsp output directory.'
    }
    if ([string]::IsNullOrWhiteSpace($AdaBootAssetsRelease) -or
        $AdaBootAssetsRelease -cnotmatch '^[0-9]+\.[0-9]+(\.[0-9]+){0,2}$') {
        throw 'Provide -AdaBootAssetsRelease as the explicit release that supplied the AD102 boot assets.'
    }
    if ($AdaBootAssetsRelease -cne $Release) {
        throw "GSP release $Release does not match AD102 boot asset release $AdaBootAssetsRelease."
    }
    $firmwareIdBindings = [ordered]@{
        'GSP' = $FirmwareId
        'UCODES' = $UcodesFirmwareId
        'AD102 bootloader' = $BootloaderFirmwareId
        'AD102 booter_load' = $BooterLoadFirmwareId
        'AD102 booter_unload' = $BooterUnloadFirmwareId
    }
    $firmwareIdSet = [System.Collections.Generic.HashSet[uint32]]::new()
    foreach ($binding in $firmwareIdBindings.GetEnumerator()) {
        if (-not $firmwareIdSet.Add([uint32]$binding.Value)) {
            throw "Firmware IDs must be distinct; $($binding.Key) duplicates another firmware ID."
        }
    }
}

$buildRoot = [IO.Path]::GetFullPath('build')
$out = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $out.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar,
                         [System.StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must remain inside the workspace build directory.'
}
if (Test-Path -LiteralPath $out) {
    throw "Refusing to overwrite existing output directory $out; review it before rebuilding."
}
New-Item -ItemType Directory -Path $out | Out-Null

$firmwareSize = [uint64]0
$imageSize = [uint64]0
$signatureSize = [uint64]0
$gspDmaPages = [uint64]0
$ucodesDmaPages = [uint64]0
$dmaPages = [uint64]0
$sourcePages = [uint64]0
$ucodesSourcePages = [uint64]0
$bootloaderSize = [uint64]0
$booterLoadSize = [uint64]0
$booterUnloadSize = [uint64]0
$bootloaderSourcePages = [uint64]0
$booterLoadSourcePages = [uint64]0
$booterUnloadSourcePages = [uint64]0
$bootloaderDmaPages = [uint64]0
$booterLoadDmaPages = [uint64]0
$booterUnloadDmaPages = [uint64]0
$adaBootAssetsDmaPages = [uint64]0
$radix3TablePages = [uint64]0
$wprMetadataPages = [uint64]0
$brokerPages = [uint64]0
$deviceDomainMaxPages = [uint64]32768
$globalPageBudget = [uint64]32768
$firmwareSha256 = ''
$ad107ExactAssetIdentityValidated = $false
$ucodesSize = [uint64]0
$ucodesSha256 = ''
$bootloaderSha256 = ''
$booterLoadSha256 = ''
$booterUnloadSha256 = ''
$booterLoadMeta = [ordered]@{
    fuse_version = 0; engine_id = 0; ucode_id = 0; signature_count = 0
    app_count = 0; patch_location = 0; os_data_offset = 0; os_data_size = 0
}
$booterUnloadMeta = [ordered]@{
    fuse_version = 0; engine_id = 0; ucode_id = 0; signature_count = 0
    app_count = 0; patch_location = 0; os_data_offset = 0; os_data_size = 0
}
$firmwareFile = 'nvidia-gsp-ga10x.bin'
$ucodesFile = 'ucodes_ga10x.bin'
$bootloaderFile = "nvidia/ad102/gsp/bootloader-$Release.bin"
$booterLoadFile = "nvidia/ad102/gsp/booter_load-$Release.bin"
$booterUnloadFile = "nvidia/ad102/gsp/booter_unload-$Release.bin"

if ($FirmwarePath) {
    $sourceFirmwarePath = (Resolve-Path -LiteralPath $FirmwarePath).Path
    $sourceFirmwareItem = Get-Item -LiteralPath $sourceFirmwarePath
    if ($sourceFirmwareItem.PSIsContainer) {
        throw 'FirmwarePath must name a regular GSP firmware file.'
    }
    if ($sourceFirmwareItem.Name -cne 'gsp_ga10x.bin') {
        throw 'FirmwarePath must name the upstream gsp_ga10x.bin image.'
    }
    $firmwareSize = [uint64]$sourceFirmwareItem.Length
    if ($firmwareSize -lt 64 -or $firmwareSize -gt 64MB) {
        throw 'GSP firmware input must be between 64 bytes and 64 MiB.'
    }
    $stagedFirmwarePath = Join-Path $out $firmwareFile
    Copy-Item -LiteralPath $sourceFirmwarePath -Destination $stagedFirmwarePath
    $firmwareSha256 = (Get-FileHash -LiteralPath $stagedFirmwarePath -Algorithm SHA256).Hash.ToLowerInvariant()
    $sourceUcodesPath = (Resolve-Path -LiteralPath $UcodesPath).Path
    $sourceUcodesItem = Get-Item -LiteralPath $sourceUcodesPath
    if ($sourceUcodesItem.PSIsContainer -or
        $sourceUcodesItem.Name -cne 'ucodes_ga10x.bin') {
        throw 'UcodesPath must name the upstream ucodes_ga10x.bin image.'
    }
    $gspSourceDirectory = [IO.Path]::GetFullPath($sourceFirmwareItem.DirectoryName)
    $ucodesSourceDirectory = [IO.Path]::GetFullPath($sourceUcodesItem.DirectoryName)
    if (-not [StringComparer]::OrdinalIgnoreCase.Equals(
            $gspSourceDirectory, $ucodesSourceDirectory)) {
        throw 'GSP and UCODES inputs must come from the same extracted firmware directory.'
    }
    $ucodesSize = [uint64]$sourceUcodesItem.Length
    if ($ucodesSize -lt 1 -or $ucodesSize -gt 64MB) {
        throw 'UCODES firmware must be between 1 byte and 64 MiB.'
    }
    $stagedUcodesPath = Join-Path $out $ucodesFile
    Copy-Item -LiteralPath $sourceUcodesPath -Destination $stagedUcodesPath
    $ucodesSha256 = (Get-FileHash -LiteralPath $stagedUcodesPath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ((Get-Item -LiteralPath $stagedUcodesPath).Length -ne $ucodesSize -or
        (Get-FileHash -LiteralPath $stagedUcodesPath -Algorithm SHA256).Hash.ToLowerInvariant() -cne $ucodesSha256) {
        throw 'Staged UCODES bytes changed while preparing the firmware profile.'
    }

    $stagedAdaBootDirectory = $null
    if ($AdaBootAssetsDirectory) {
        $sourceAdaBootPath = (Resolve-Path -LiteralPath $AdaBootAssetsDirectory).Path
        $sourceAdaBootItem = Get-Item -LiteralPath $sourceAdaBootPath
        if (-not $sourceAdaBootItem.PSIsContainer -or
            $sourceAdaBootItem.Name -cne 'gsp' -or
            $sourceAdaBootItem.Parent.Name -cne 'ad102') {
            throw 'AdaBootAssetsDirectory must be the upstream nvidia/ad102/gsp output directory.'
        }
        $stagedAdaBootDirectory = Join-Path $out 'nvidia/ad102/gsp'
        New-Item -ItemType Directory -Path $stagedAdaBootDirectory -Force | Out-Null
        foreach ($assetName in @(
            "bootloader-$AdaBootAssetsRelease.bin",
            "booter_load-$AdaBootAssetsRelease.bin",
            "booter_unload-$AdaBootAssetsRelease.bin"
        )) {
            $sourceAsset = Join-Path $sourceAdaBootPath $assetName
            if (-not (Test-Path -LiteralPath $sourceAsset -PathType Leaf)) {
                throw "Ada boot asset is missing from the AD102 profile: $sourceAsset"
            }
            $sourceAssetItem = Get-Item -LiteralPath $sourceAsset
            if ($sourceAssetItem.Length -lt 16 -or
                $sourceAssetItem.Length -gt 64MB) {
                throw "Ada boot asset is outside the 16-byte..64-MiB bound: $sourceAsset"
            }
            Copy-Item -LiteralPath $sourceAsset -Destination (Join-Path $stagedAdaBootDirectory $assetName)
        }
    }

    $validationArgs = @(
        $stagedFirmwarePath, '--release', $Release,
        '--ucodes', $stagedUcodesPath, '--ucodes-release', $UcodesRelease,
        '--json'
    )
    if ($stagedAdaBootDirectory) {
        $validationArgs += @('--ada-boot-assets', $stagedAdaBootDirectory,
            '--ada-boot-release', $AdaBootAssetsRelease)
    }
    # Capture validator JSON through files, not a stdout pipe. The sandbox
    # used for this build denies the named-pipe path PowerShell otherwise
    # selects for native stdout capture.
    $validatorStdout = Join-Path $out 'validator.json'
    $validatorStderr = Join-Path $out 'validator.err'
    $pythonArgs = @('scripts\validate-nvidia-gsp-firmware.py') + $validationArgs
    $pythonProcess = Start-Process -FilePath 'python' -ArgumentList $pythonArgs `
        -RedirectStandardOutput $validatorStdout `
        -RedirectStandardError $validatorStderr -Wait -PassThru -NoNewWindow
    $pythonProcess.WaitForExit()
    $pythonProcess.Refresh()
    $pythonExitCode = $pythonProcess.ExitCode
    $validatorErrorText = if (Test-Path -LiteralPath $validatorStderr) {
        [string](Get-Content -LiteralPath $validatorStderr -Raw)
    } else { '' }
    if ($null -eq $validatorErrorText) { $validatorErrorText = '' }
    if (($null -ne $pythonExitCode -and $pythonExitCode -ne 0) -or
        $validatorErrorText.Trim() -cne '' -or
        -not (Test-Path -LiteralPath $validatorStdout) -or
        (Get-Item -LiteralPath $validatorStdout).Length -eq 0) {
        $validatorDetail = if ($validatorErrorText.Trim() -cne '') {
            $validatorErrorText.Trim()
        } else { '(validator produced no JSON or no diagnostic)' }
        throw "NVIDIA GSP/UCODES/AD102-family firmware did not pass the bounded validator: $validatorDetail"
    }
    try {
        $validation = Get-Content -LiteralPath $validatorStdout -Raw |
            ConvertFrom-Json -ErrorAction Stop
        $imageSize = [uint64]$validation.fwimage_size_bytes
        $signatureSize = [uint64]$validation.signature_size_bytes
        if ([uint64]$validation.firmware_size_bytes -ne $firmwareSize -or
            [string]$validation.firmware_sha256 -cne $firmwareSha256 -or
            [string]$validation.release -cne $Release -or
            [uint64]$validation.ucodes_size_bytes -ne $ucodesSize -or
            [string]$validation.ucodes_sha256 -cne $ucodesSha256 -or
            [string]$validation.ucodes_source_release -cne $UcodesRelease -or
            [string]$validation.ad107_profile.exact_asset_sha256.gsp -cne $firmwareSha256 -or
            [string]$validation.ad107_profile.exact_asset_sha256.ucodes -cne $ucodesSha256) {
            throw 'validator output did not match the pinned GSP/UCODES pair'
        }
        $adaAssets = $validation.ada_boot_assets
        if (-not $adaAssets -or
            [string]$adaAssets.schema -cne 'os-nvidia-ada-gsp-boot-assets-v1' -or
            [string]$adaAssets.source_release -cne $AdaBootAssetsRelease -or
            [string]$adaAssets.target_pci.device_id -cne '0x28a0' -or
            [string]$adaAssets.target_pci.architecture -cne 'AD107' -or
            $adaAssets.exact_asset_identity -ne $true -or
            $adaAssets.gsp_boot_ready -ne $false) {
            throw 'validator output did not identify the exact 10de:28a0 / AD107 asset profile or claimed boot readiness'
        }
        $adaAssetSpecs = @(
            [ordered]@{ key = 'bootloader'; role = 'gsp_bootloader';
                file = "nvidia/ad102/gsp/bootloader-$AdaBootAssetsRelease.bin" },
            [ordered]@{ key = 'booter_load'; role = 'booter_load';
                file = "nvidia/ad102/gsp/booter_load-$AdaBootAssetsRelease.bin" },
            [ordered]@{ key = 'booter_unload'; role = 'booter_unload';
                file = "nvidia/ad102/gsp/booter_unload-$AdaBootAssetsRelease.bin" }
        )
        $adaAssetInfo = @{}
        foreach ($spec in $adaAssetSpecs) {
            $meta = $adaAssets.assets.($spec.role)
            if (-not $meta -or
                [string]$meta.file -cne $spec.file -or
                [uint64]$meta.file_size_bytes -lt 1 -or
                [uint64]$meta.file_size_bytes -gt 64MB -or
                [string]$meta.sha256 -cnotmatch '^[0-9a-f]{64}$') {
                throw "validator AD102-family $($spec.key) metadata is missing or inconsistent"
            }
            $booterMetadata = $null
            if ($spec.role -cne 'gsp_bootloader') {
                $booterMetadata = $meta.booter_metadata
                if (-not $booterMetadata) {
                    throw "validator AD107 $($spec.key) booter metadata is missing"
                }
                foreach ($field in @('fuse_version', 'engine_id', 'ucode_id',
                                     'signature_count', 'app_count', 'patch_location',
                                     'os_data_offset', 'os_data_size')) {
                    if ($null -eq $booterMetadata.$field) {
                        throw "validator AD107 $($spec.key) booter metadata lacks $field"
                    }
                }
            }
            $assetLeaf = $spec.file.Substring($spec.file.LastIndexOf('/') + 1)
            $stagedAssetPath = Join-Path $stagedAdaBootDirectory $assetLeaf
            if (-not (Test-Path -LiteralPath $stagedAssetPath -PathType Leaf)) {
                throw "staged AD102 asset is missing: $stagedAssetPath"
            }
            $stagedAssetItem = Get-Item -LiteralPath $stagedAssetPath
            $stagedAssetSha256 = (Get-FileHash -LiteralPath $stagedAssetPath `
                -Algorithm SHA256).Hash.ToLowerInvariant()
            if ([uint64]$stagedAssetItem.Length -ne [uint64]$meta.file_size_bytes -or
                $stagedAssetSha256 -cne [string]$meta.sha256) {
                throw "staged AD102 $($spec.key) bytes changed while preparing the firmware profile"
            }
            $adaAssetInfo[$spec.key] = [ordered]@{
                file = [string]$meta.file
                size = [uint64]$meta.file_size_bytes
                sha256 = [string]$meta.sha256
                booter_metadata = $booterMetadata
            }
        }
    } catch {
        throw "Cannot consume validated GSP/AD102-family metadata: $($_.Exception.Message)"
    }
    $bootloaderFile = [string]$adaAssetInfo['bootloader'].file
    $booterLoadFile = [string]$adaAssetInfo['booter_load'].file
    $booterUnloadFile = [string]$adaAssetInfo['booter_unload'].file
    $bootloaderSize = [uint64]$adaAssetInfo['bootloader'].size
    $booterLoadSize = [uint64]$adaAssetInfo['booter_load'].size
    $booterUnloadSize = [uint64]$adaAssetInfo['booter_unload'].size
    $bootloaderSha256 = [string]$adaAssetInfo['bootloader'].sha256
    $booterLoadSha256 = [string]$adaAssetInfo['booter_load'].sha256
    $booterUnloadSha256 = [string]$adaAssetInfo['booter_unload'].sha256
    $booterLoadMeta = $adaAssetInfo['booter_load'].booter_metadata
    $booterUnloadMeta = $adaAssetInfo['booter_unload'].booter_metadata
    $ad107ExactAssetIdentityValidated = $true

    $sourcePages = [uint64][Math]::Ceiling($firmwareSize / 4096.0)
    $gspDmaPages = [uint64]([Math]::Ceiling($imageSize / 4096.0) +
                            [Math]::Ceiling($signatureSize / 4096.0))
    $radix3ImagePages = [uint64][Math]::Ceiling($imageSize / 4096.0)
    $radix3Level2Pages = [uint64][Math]::Ceiling($radix3ImagePages / 512.0)
    $radix3TablePages = [uint64](2 + $radix3Level2Pages)
    # Reserve one broker-backed page for the CPU-built initial WPR metadata.
    $wprMetadataPages = [uint64]1
    $ucodesSourcePages = [uint64][Math]::Ceiling($ucodesSize / 4096.0)
    # UCODES is mapped directly from its immutable firmware MemoryObject;
    # it consumes IOMMU capacity but no duplicate broker-backed copy.
    $ucodesDmaPages = $ucodesSourcePages
    $bootloaderSourcePages = [uint64][Math]::Ceiling($bootloaderSize / 4096.0)
    $booterLoadSourcePages = [uint64][Math]::Ceiling($booterLoadSize / 4096.0)
    $booterUnloadSourcePages = [uint64][Math]::Ceiling($booterUnloadSize / 4096.0)
    $bootloaderDmaPages = $bootloaderSourcePages
    $booterLoadDmaPages = $booterLoadSourcePages
    $booterUnloadDmaPages = $booterUnloadSourcePages
    $adaBootAssetsDmaPages = $bootloaderDmaPages + $booterLoadDmaPages +
        $booterUnloadDmaPages
    $dmaPages = $gspDmaPages + $ucodesDmaPages + $adaBootAssetsDmaPages +
        $radix3TablePages + $wprMetadataPages
    $brokerPages = $gspDmaPages + $adaBootAssetsDmaPages +
        $radix3TablePages + $wprMetadataPages
    if (-not $imageSize -or -not $signatureSize -or
        $gspDmaPages -lt 1 -or $gspDmaPages -gt $deviceDomainMaxPages -or
        $radix3TablePages -lt 3 -or $radix3TablePages -gt 514) {
        throw "GSP extracted section mappings must use 1..$deviceDomainMaxPages device-domain pages."
    }
    if ($ucodesDmaPages -lt 1 -or $ucodesDmaPages -gt $deviceDomainMaxPages) {
        throw "Opaque UCODES staging must use 1..$deviceDomainMaxPages device-domain pages."
    }
    foreach ($assetPages in @($bootloaderDmaPages, $booterLoadDmaPages,
                              $booterUnloadDmaPages)) {
        if ($assetPages -lt 1 -or $assetPages -gt $deviceDomainMaxPages) {
            throw "Each AD102 boot asset must use 1..$deviceDomainMaxPages device-domain pages."
        }
    }
    if ($adaBootAssetsDmaPages -gt $deviceDomainMaxPages) {
        throw "AD102 boot asset staging alone exceeds one $deviceDomainMaxPages-page device domain."
    }
    if ($dmaPages -gt $deviceDomainMaxPages) {
        throw "GSP sections, opaque UCODES, and AD102 boot assets exceed one $deviceDomainMaxPages-page device domain."
    }
    $totalSourcePages = $sourcePages + $ucodesSourcePages +
        $bootloaderSourcePages + $booterLoadSourcePages +
        $booterUnloadSourcePages
    if ($totalSourcePages + $brokerPages -gt $globalPageBudget) {
        throw "Firmware source objects plus broker-backed DMA copies exceed the system $globalPageBudget-page MemoryObject budget."
    }

    $manifestIdsInUse = [System.Collections.Generic.HashSet[uint64]]::new()
    $firmwareIdsInUse = [System.Collections.Generic.HashSet[uint32]]::new()
    foreach ($configFile in Get-ChildItem -LiteralPath 'config' -Filter 'driver-*.json' -File) {
        try {
            $existing = Get-Content -LiteralPath $configFile.FullName -Raw |
                ConvertFrom-Json -ErrorAction Stop
            $null = $manifestIdsInUse.Add([uint64]$existing.id)
            foreach ($resource in $existing.resources) {
                if ($resource.type -eq 'firmware_blob') {
                    $null = $firmwareIdsInUse.Add([uint32]$resource.firmware_id)
                }
            }
        } catch {
            throw "Cannot read driver manifest ID from $($configFile.FullName): $($_.Exception.Message)"
        }
    }
    if ($manifestIdsInUse.Contains([uint64]$ManifestId)) {
        throw "Manifest ID $ManifestId is already used by a checked-in driver config."
    }
    foreach ($binding in $firmwareIdBindings.GetEnumerator()) {
        if ($firmwareIdsInUse.Contains([uint32]$binding.Value)) {
            throw ('Firmware ID 0x{0:x8} for {1} is already used by a checked-in driver config.' -f
                $binding.Value, $binding.Key)
        }
    }
}

$firmwareSha256Initializer = ConvertTo-Sha256Initializer $firmwareSha256
$ucodesSha256Initializer = ConvertTo-Sha256Initializer $ucodesSha256
$bootloaderSha256Initializer = ConvertTo-Sha256Initializer $bootloaderSha256
$booterLoadSha256Initializer = ConvertTo-Sha256Initializer $booterLoadSha256
$booterUnloadSha256Initializer = ConvertTo-Sha256Initializer $booterUnloadSha256
$ad107HalProfileRelease = ''
$ad107GspNonWprHeapPortionBytes = [uint64]0
$ad107PmuNonWprReservedBytes = [uint64]0
$ad107PrescrubbedTopFbBytes = [uint64]0
$ad107ScrubberUcodeSupported = [uint32]0
$ad107FwHeapBaseBytes = [uint64]0
$ad107UcodeReclaimBytes = [uint64]0
$ad107FwHeapOsCarveoutBytes = [uint64]0
$ad107FwHeapPerGbBytes = [uint64]0
$ad107FwHeapClientAllocBytes = [uint64]0
$ad107FwHeapMinimumMb = [uint32]0
$ad107FwHeapOverrideMb = [uint32]0
if ($ad107ExactAssetIdentityValidated -and -not $CompileOnly -and
    $Release -ceq '620.85.02' -and
    $UcodesRelease -ceq '620.85.02' -and
    $AdaBootAssetsRelease -ceq '620.85.02') {
    $ad107HalProfileRelease = '620.85.02'
    $ad107GspNonWprHeapPortionBytes = [uint64]1048576
    $ad107PmuNonWprReservedBytes = [uint64]0
    $ad107PrescrubbedTopFbBytes = [uint64]268435456
    $ad107ScrubberUcodeSupported = [uint32]1
    $ad107FwHeapBaseBytes = [uint64]8388608
    $ad107UcodeReclaimBytes = [uint64]57671680
    $ad107FwHeapOsCarveoutBytes = [uint64]7340032
    $ad107FwHeapPerGbBytes = [uint64]98304
    $ad107FwHeapClientAllocBytes = [uint64]100663296
    $ad107FwHeapMinimumMb = [uint32]37
    $ad107FwHeapOverrideMb = [uint32]0
}

$profileHeader = @"
#ifndef NVIDIA_GSP_DMA_STAGE_PROFILE_H
#define NVIDIA_GSP_DMA_STAGE_PROFILE_H
#define NVIDIA_GSP_PROFILE_FIRMWARE_ID ${FirmwareId}U
#define NVIDIA_GSP_PROFILE_FIRMWARE_SIZE_BYTES ${firmwareSize}ULL
#define NVIDIA_GSP_PROFILE_FWIMAGE_SIZE_BYTES ${imageSize}ULL
#define NVIDIA_GSP_PROFILE_SIGNATURE_SIZE_BYTES ${signatureSize}ULL
#define NVIDIA_GSP_PROFILE_DMA_PAGES ${gspDmaPages}ULL /* .fwimage + signature */
#define NVIDIA_RADIX3_PROFILE_TABLE_PAGES ${radix3TablePages}ULL /* CPU-built GPU page table */
#define NVIDIA_GSP_PROFILE_FIRMWARE_SHA256_BYTES { $firmwareSha256Initializer }
#define NVIDIA_GSP_PROFILE_RELEASE "$Release"
/* Source-derived AD107 ChipHal defaults. Nonzero only when GSP, UCODES, and
 * AD102 boot assets all match the audited 620.85.02 profile. */
#define NVIDIA_AD107_HAL_PROFILE_RELEASE "$ad107HalProfileRelease"
#define NVIDIA_AD107_GSP_NON_WPR_HEAP_PORTION_BYTES ${ad107GspNonWprHeapPortionBytes}ULL
#define NVIDIA_AD107_PMU_NON_WPR_RESERVED_BYTES ${ad107PmuNonWprReservedBytes}ULL
#define NVIDIA_AD107_PRESCRUBBED_TOP_FB_BYTES ${ad107PrescrubbedTopFbBytes}ULL
#define NVIDIA_AD107_SCRUBBER_UCODE_SUPPORTED ${ad107ScrubberUcodeSupported}U
#define NVIDIA_AD107_FW_HEAP_BASE_BYTES ${ad107FwHeapBaseBytes}ULL
#define NVIDIA_AD107_UCODE_RECLAIM_BYTES ${ad107UcodeReclaimBytes}ULL
#define NVIDIA_AD107_FW_HEAP_OS_CARVEOUT_BYTES ${ad107FwHeapOsCarveoutBytes}ULL
#define NVIDIA_AD107_FW_HEAP_PER_GB_BYTES ${ad107FwHeapPerGbBytes}ULL
#define NVIDIA_AD107_FW_HEAP_CLIENT_ALLOC_BYTES ${ad107FwHeapClientAllocBytes}ULL
#define NVIDIA_AD107_FW_HEAP_MINIMUM_MB ${ad107FwHeapMinimumMb}U
#define NVIDIA_AD107_FW_HEAP_OVERRIDE_MB ${ad107FwHeapOverrideMb}U
#define NVIDIA_UCODES_PROFILE_FIRMWARE_ID ${UcodesFirmwareId}U
#define NVIDIA_UCODES_PROFILE_FIRMWARE_SIZE_BYTES ${ucodesSize}ULL
#define NVIDIA_UCODES_PROFILE_DMA_PAGES ${ucodesDmaPages}ULL /* direct read-only firmware-object DMA mapping */
#define NVIDIA_UCODES_PROFILE_FIRMWARE_SHA256_BYTES { $ucodesSha256Initializer }
#define NVIDIA_UCODES_PROFILE_RELEASE "$(if ($UcodesRelease) { $UcodesRelease } else { '' })"
#define NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_ID ${BootloaderFirmwareId}U
#define NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SIZE_BYTES ${bootloaderSize}ULL
#define NVIDIA_BOOTLOADER_PROFILE_DMA_PAGES ${bootloaderDmaPages}ULL /* exact copy */
#define NVIDIA_BOOTLOADER_PROFILE_FIRMWARE_SHA256_BYTES { $bootloaderSha256Initializer }
#define NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_ID ${BooterLoadFirmwareId}U
#define NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SIZE_BYTES ${booterLoadSize}ULL
#define NVIDIA_BOOTER_LOAD_PROFILE_DMA_PAGES ${booterLoadDmaPages}ULL /* exact copy */
#define NVIDIA_BOOTER_LOAD_PROFILE_FIRMWARE_SHA256_BYTES { $booterLoadSha256Initializer }
#define NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_ID ${BooterUnloadFirmwareId}U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SIZE_BYTES ${booterUnloadSize}ULL
#define NVIDIA_BOOTER_UNLOAD_PROFILE_DMA_PAGES ${booterUnloadDmaPages}ULL /* exact copy */
#define NVIDIA_BOOTER_UNLOAD_PROFILE_FIRMWARE_SHA256_BYTES { $booterUnloadSha256Initializer }
#define NVIDIA_BOOTER_LOAD_PROFILE_FUSE_VERSION $($booterLoadMeta.fuse_version)U
#define NVIDIA_BOOTER_LOAD_PROFILE_ENGINE_ID $($booterLoadMeta.engine_id)U
#define NVIDIA_BOOTER_LOAD_PROFILE_UCODE_ID $($booterLoadMeta.ucode_id)U
#define NVIDIA_BOOTER_LOAD_PROFILE_SIGNATURE_COUNT $($booterLoadMeta.signature_count)U
#define NVIDIA_BOOTER_LOAD_PROFILE_APP_COUNT $($booterLoadMeta.app_count)U
#define NVIDIA_BOOTER_LOAD_PROFILE_PATCH_LOCATION $($booterLoadMeta.patch_location)U
#define NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_OFFSET $($booterLoadMeta.os_data_offset)U
#define NVIDIA_BOOTER_LOAD_PROFILE_OS_DATA_SIZE $($booterLoadMeta.os_data_size)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_FUSE_VERSION $($booterUnloadMeta.fuse_version)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_ENGINE_ID $($booterUnloadMeta.engine_id)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_UCODE_ID $($booterUnloadMeta.ucode_id)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_SIGNATURE_COUNT $($booterUnloadMeta.signature_count)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_APP_COUNT $($booterUnloadMeta.app_count)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_PATCH_LOCATION $($booterUnloadMeta.patch_location)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_OFFSET $($booterUnloadMeta.os_data_offset)U
#define NVIDIA_BOOTER_UNLOAD_PROFILE_OS_DATA_SIZE $($booterUnloadMeta.os_data_size)U
#define NVIDIA_ADA_BOOT_ASSETS_PROFILE_RELEASE "$(if ($AdaBootAssetsRelease) { $AdaBootAssetsRelease } else { '' })"
#define NVIDIA_ADA_BOOT_ASSETS_PROFILE_DMA_PAGES ${adaBootAssetsDmaPages}ULL
#define NVIDIA_WPR_METADATA_PROFILE_PAGES ${wprMetadataPages}ULL /* optional trusted WPR payload */
#define NVIDIA_STAGE_PROFILE_DMA_PAGES ${dmaPages}ULL /* total IOMMU mapping pages */
#define NVIDIA_STAGE_PROFILE_BROKER_PAGES ${brokerPages}ULL /* broker-backed DMA objects only */
#endif
"@
Set-Content -LiteralPath (Join-Path $out 'nvidia_gsp_dma_stage_profile.h') `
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

$stem = 'nvidia-gsp-dma-stage'
$object = Join-Path $out "$stem.o"
$elf = Join-Path $out "$stem.elf"
$binary = Join-Path $out "$stem.bin"
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-stack-protector',
    '-fno-pic', '-mcmodel=small', '-mno-red-zone', '-mno-mmx', '-mno-avx',
    '-nostdlib', '-Ikernel/include', '-Ikernel/user', "-I$out", '-c')
& $clang @flags '-o' $object 'kernel/user/nvidia_gsp_dma_stage.c'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($FirmwarePath) {
    $manifestConfig = [ordered]@{
        id = $ManifestId
        name = $stem
        image_module = "driver:$stem-x86_64"
        entry = 4194304
        user_stack = 2147483648
        # Resource order is load-bearing: 0 PCI, 1 GSP, 2 UCODES,
        # 3 bootloader, 4 booter_load, 5 booter_unload, 6 broker.
        resources = @(
            [ordered]@{
                type = 'pci_match'
                # This preparation service only reads PCI config and maps
                # device-read firmware buffers. Do not give it CAP_WRITE:
                # that would also authorize enabling PCI Bus Master.
                rights = @('read', 'dma')
                arg0 = 0x10DE
                arg1 = 0x28A0
                arg2 = 0x030000
            },
            [ordered]@{
                type = 'firmware_blob'
                rights = @('read')
                firmware_id = $FirmwareId
                size_bytes = $firmwareSize
            },
            [ordered]@{
                type = 'firmware_blob'
                rights = @('read')
                firmware_id = $UcodesFirmwareId
                size_bytes = $ucodesSize
            },
            [ordered]@{
                type = 'firmware_blob'
                rights = @('read')
                firmware_id = $BootloaderFirmwareId
                size_bytes = $bootloaderSize
            },
            [ordered]@{
                type = 'firmware_blob'
                rights = @('read')
                firmware_id = $BooterLoadFirmwareId
                size_bytes = $booterLoadSize
            },
            [ordered]@{
                type = 'firmware_blob'
                rights = @('read')
                firmware_id = $BooterUnloadFirmwareId
                size_bytes = $booterUnloadSize
            },
            [ordered]@{
                type = 'mem_broker'
                rights = @('write')
            arg0 = $brokerPages
            }
        )
    }
    $configPath = Join-Path $out "$stem.manifest.json"
    $manifestPath = Join-Path $out "$stem.manifest"
    $manifestConfig | ConvertTo-Json -Depth 8 |
        Set-Content -LiteralPath $configPath -Encoding ascii
    & node 'scripts/make-driver-manifest.js' $configPath $manifestPath
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $driverTag = "driver:$stem-x86_64"
    $manifestTag = "manifest:$driverTag"
    $firmwareTag = 'firmware:{0:x8}:{1}' -f $FirmwareId, $firmwareSha256
    $ucodesTag = 'firmware:{0:x8}:{1}' -f $UcodesFirmwareId, $ucodesSha256
    $bootloaderTag = 'firmware:{0:x8}:{1}' -f $BootloaderFirmwareId, $bootloaderSha256
    $booterLoadTag = 'firmware:{0:x8}:{1}' -f $BooterLoadFirmwareId, $booterLoadSha256
    $booterUnloadTag = 'firmware:{0:x8}:{1}' -f $BooterUnloadFirmwareId, $booterUnloadSha256
    $snippet = @(
        "    module_path: boot():/$stem.bin",
        "    module_string: $driverTag",
        "    module_path: boot():/$stem.manifest",
        "    module_string: $manifestTag",
        "    module_path: boot():/$firmwareFile",
        "    module_string: $firmwareTag",
        "    module_path: boot():/$ucodesFile",
        "    module_string: $ucodesTag",
        "    module_path: boot():/$bootloaderFile",
        "    module_string: $bootloaderTag",
        "    module_path: boot():/$booterLoadFile",
        "    module_string: $booterLoadTag",
        "    module_path: boot():/$booterUnloadFile",
        "    module_string: $booterUnloadTag"
    ) -join "`n"
    Set-Content -LiteralPath (Join-Path $out 'limine-snippet.txt') `
        -Value ($snippet + "`n") -Encoding ascii
    $staging = [ordered]@{
        schema = 'os-nvidia-gsp-dma-stage-x86_64-v6'
        pci = [ordered]@{ vendor_id = 0x10DE; device_id = 0x28A0; class_code = 0x030000 }
        nvidia_release = $Release
        firmware_id = $FirmwareId
        firmware_file = $firmwareFile
        firmware_size_bytes = $firmwareSize
        firmware_sha256 = $firmwareSha256
        firmware_release = $Release
        gsp_source = [ordered]@{
            name = 'nvidia/ga102/gsp/gsp-' + $Release + '.bin'
            extracted_name = 'gsp_ga10x.bin'
            file = $firmwareFile
            firmware_id = $FirmwareId
            source_release = $Release
            size_bytes = $firmwareSize
            sha256 = $firmwareSha256
        }
        ucodes = [ordered]@{
            name = 'nvidia/ga102/gsp/ucodes-' + $UcodesRelease + '.bin'
            extracted_name = 'ucodes_ga10x.bin'
            file = $ucodesFile
            firmware_id = $UcodesFirmwareId
            source_release = $UcodesRelease
            size_bytes = $ucodesSize
            sha256 = $ucodesSha256
        }
        ucodes_format = 'opaque-unparsed-upstream-external-bindata'
        ada_boot_asset_firmware = [ordered]@{
            bootloader = [ordered]@{
                role = 'gsp_bootloader'
                file = $bootloaderFile
                firmware_id = $BootloaderFirmwareId
                source_release = $AdaBootAssetsRelease
                size_bytes = $bootloaderSize
                sha256 = $bootloaderSha256
                dma_pages = $bootloaderDmaPages
            }
            booter_load = [ordered]@{
                role = 'booter_load'
                file = $booterLoadFile
                firmware_id = $BooterLoadFirmwareId
                source_release = $AdaBootAssetsRelease
                size_bytes = $booterLoadSize
                sha256 = $booterLoadSha256
                dma_pages = $booterLoadDmaPages
                booter_metadata = $booterLoadMeta
            }
            booter_unload = [ordered]@{
                role = 'booter_unload'
                file = $booterUnloadFile
                firmware_id = $BooterUnloadFirmwareId
                source_release = $AdaBootAssetsRelease
                size_bytes = $booterUnloadSize
                sha256 = $booterUnloadSha256
                dma_pages = $booterUnloadDmaPages
                booter_metadata = $booterUnloadMeta
            }
        }
        gsp_sections = $validation.gsp_sections
        ada_boot_assets = $validation.ada_boot_assets
        ad107_profile = $validation.ad107_profile
        target_pci = $validation.ad107_profile.target_pci
        exact_asset_identity = $true
        gsp_boot_ready = $false
        fwimage_size_bytes = $imageSize
        signature_size_bytes = $signatureSize
        gsp_source_pages = $sourcePages
        ucodes_source_pages = $ucodesSourcePages
        bootloader_source_pages = $bootloaderSourcePages
        booter_load_source_pages = $booterLoadSourcePages
        booter_unload_source_pages = $booterUnloadSourcePages
        source_pages_total = $totalSourcePages
        gsp_dma_pages = $gspDmaPages
        radix3_table_pages = $radix3TablePages
        ucodes_dma_pages = $ucodesDmaPages
        ada_boot_assets_dma_pages = $adaBootAssetsDmaPages
        dma_pages = $dmaPages
        mem_broker_pages = $brokerPages
        source_plus_broker_pages = $totalSourcePages + $brokerPages
        device_domain_max_mapped_pages = $deviceDomainMaxPages
        global_page_budget = $globalPageBudget
        manifest_id = $ManifestId
        no_gpu_mmio = $true
        pci_device_rights = @('read', 'dma')
        bus_master_enable_authority = $false
        bus_master_enabled_by_service = $false
        bus_master_observed_on_policy = 'fail-closed; owner teardown performs kernel quiesce'
        sec2_ucode_fuse = [ordered]@{
            schema = 'os-nvidia-sec2-ucode-fuse-source-v1'
            upstream_release = $Release
            upstream_commit = 'f6913565e860631c94879f463d0f3e0a7e7da9e2'
            hal_source = 'src/nvidia/src/kernel/gpu/sec2/arch/ampere/kernel_sec2_ga100.c'
            register_source = 'src/common/inc/swref/published/ampere/ga100/dev_fuse.h'
            register_base = '0x00824140'
            register_symbol = 'NV_FUSE_OPT_FPF_SEC2_UCODE1_VERSION'
            register_stride_bytes = 4
            ucode_id_min = 1
            ucode_id_max = 16
            conversion = 'raw == 0 ? 0 : highest_set_bit_index(raw) + 1'
            access = 'SYS_DEVICE_SEC2_UCODE_FUSE_VERSION derived value only'
            query_after_sealed_read_only_lease = $true
            query_requires_live_dma_device_read = $true
            kernel_may_set_mse_only_if_clear = $true
            kernel_pci_write_scope = 'MSE only, after exact BAR0/MSI-X and BME checks'
            user_pci_write_authority = $false
            mmio_write_api = $false
            raw_mmio_exposed = $false
            signature_authentication = $false
            builder_read_hardware = $false
        }
        sec2_boot_handoff = [ordered]@{
            schema = 'os-nvidia-sec2-booter-handoff-descriptor-v1'
            source_release = $Release
            cpu_descriptor_generated_by_service = $true
            execution_ready = $false
            descriptor_target = 'SEC2 BOOT_FROM_HS for booter_load and booter_unload'
            signature_patch_plan = 'runtime kernel-derived fuse selects the full-signature copy before write seal'
            signature_authentication = $false
            execution_gates = @(
                'trusted-wpr-fb-layout',
                'device-readable-wpr-metadata',
                'booter-signature-patch',
                'sec2-mmio-authority',
                'reset-ownership',
                'gpu-ownership'
            )
            sec2_booter_executed = $false
            gsp_booted = $false
        }
        gsp_booted = $false
        ucodes_booted = $false
        ada_boot_assets_executed = $false
    }
    $staging | ConvertTo-Json -Depth 8 |
        Set-Content -LiteralPath (Join-Path $out 'staging.json') -Encoding ascii
    Write-Output "Built opt-in native NVIDIA Ada GSP/UCODES/AD102 boot asset DMA staging artifact under $out."
    Write-Output 'Boot snippet and staging.json are artifacts only; review and append the snippet manually.'
} else {
    Write-Output "Built compile-only fail-closed NVIDIA GSP/UCODES/AD102 boot asset DMA service under $out."
    Write-Output 'No firmware pair or AD102 assets were supplied; no runnable manifest or Limine snippet was generated.'
}
