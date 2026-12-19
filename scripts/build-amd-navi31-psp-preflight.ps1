param(
    [string]$FirmwarePath,
    [ValidateRange(1, 1024)]
    [int]$ManifestId = 28,
    [ValidateRange(0x4A000000, 0x4AFFFFFF)]
    [uint32]$FirmwareId = 0x4A003100,
    [string]$OutputDirectory = 'build/amd-navi31-psp-preflight-x86_64',
    [switch]$CompileOnly
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
. $PSScriptRoot/amd-navi31-psp-layout.ps1

if ($CompileOnly -and $FirmwarePath) {
    throw 'FirmwarePath and -CompileOnly are mutually exclusive.'
}
if (-not $CompileOnly -and -not $FirmwarePath) {
    throw 'Provide -FirmwarePath with psp_13_0_0_sos.bin, or use -CompileOnly.'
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

$firmwareFile = 'amdgpu/psp_13_0_0_sos.bin'
$firmwareSize = [uint64]0
$firmwareSha256 = ''
if (-not $CompileOnly) {
    $sourcePath = (Resolve-Path -LiteralPath $FirmwarePath).Path
    $source = Get-Item -LiteralPath $sourcePath
    if ($source.PSIsContainer -or
        $source.Name -cne 'psp_13_0_0_sos.bin') {
        throw 'FirmwarePath must name the upstream Navi 31 PSP SOS image psp_13_0_0_sos.bin.'
    }
    $firmwareSize = [uint64]$source.Length
    $firmwareLayout = Get-AmdNavi31PspV2Layout -Path $sourcePath

    # ID 27 belongs to the opt-in Intel GuC stage; 29/30/34 are the paired
    # CPU-staging, DMA-staging, and boot-stage profiles; 31-33 are the
    # historical NVIDIA GSP/first boot-stage IDs checked by the shared build
    # tree.
    $reservedManifestIds = [Collections.Generic.HashSet[uint64]]::new()
    $null = $reservedManifestIds.Add([uint64]27)
    $null = $reservedManifestIds.Add([uint64]29)
    $null = $reservedManifestIds.Add([uint64]30)
    $null = $reservedManifestIds.Add([uint64]31)
    $null = $reservedManifestIds.Add([uint64]32)
    $null = $reservedManifestIds.Add([uint64]33)
    $null = $reservedManifestIds.Add([uint64]34)
    if ($reservedManifestIds.Contains([uint64]$ManifestId)) {
        throw "Manifest ID $ManifestId is reserved by another opt-in firmware profile."
    }

    $reservedFirmwareIds = [Collections.Generic.HashSet[uint32]]::new()
    $null = $reservedFirmwareIds.Add([uint32]0x4A003101)
    $null = $reservedFirmwareIds.Add([uint32]0x4A003102)
    $null = $reservedFirmwareIds.Add([uint32]0x4A003103)
    $null = $reservedFirmwareIds.Add([uint32]0x4A003104)
    $null = $reservedFirmwareIds.Add([uint32]0x4A003105)
    if ($reservedFirmwareIds.Contains([uint32]$FirmwareId)) {
        throw ('Firmware ID 0x{0:x8} is reserved by another AMD PSP profile.' -f $FirmwareId)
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
    if (Test-Path -LiteralPath 'build') {
        foreach ($profileFile in Get-ChildItem -LiteralPath 'build' -Filter '*.manifest.json' -File -Recurse -ErrorAction SilentlyContinue) {
            try {
                $existing = Get-Content -LiteralPath $profileFile.FullName -Raw |
                    ConvertFrom-Json -ErrorAction Stop
                $null = $manifestIds.Add([uint64]$existing.id)
                foreach ($resource in $existing.resources) {
                    if ($resource.type -eq 'firmware_blob') {
                        $null = $firmwareIds.Add([uint32]$resource.firmware_id)
                    }
                }
            } catch {
                throw "Cannot inspect $($profileFile.FullName): $($_.Exception.Message)"
            }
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
if (-not $CompileOnly) {
    $stagedFirmware = Join-Path $out $firmwareFile
    New-Item -ItemType Directory -Path (Split-Path -Parent $stagedFirmware) -Force | Out-Null
    Copy-Item -LiteralPath $sourcePath -Destination $stagedFirmware
    $stagedSize = [uint64](Get-Item -LiteralPath $stagedFirmware).Length
    $firmwareSha256 = (Get-FileHash -LiteralPath $stagedFirmware -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($stagedSize -ne $firmwareSize -or
        $firmwareSha256 -ne (Get-FileHash -LiteralPath $sourcePath -Algorithm SHA256).Hash.ToLowerInvariant()) {
        throw 'Staged PSP SOS firmware differs from its source file.'
    }
}

if ($firmwareSha256) {
    $hashBytes = [byte[]]::new(32)
    for ($index = 0; $index -lt 32; $index++) {
        $hashBytes[$index] = [Convert]::ToByte($firmwareSha256.Substring($index * 2, 2), 16)
    }
    $shaInitializer = (($hashBytes | ForEach-Object { '0x{0:x2}' -f $_ }) -join ', ')
} else {
    $shaInitializer = ((@('0x00') * 32) -join ', ')
}

$header = @"
#ifndef AMD_NAVI31_PSP_PROFILE_H
#define AMD_NAVI31_PSP_PROFILE_H
#define AMD_NAVI31_PSP_PROFILE_FIRMWARE_ID ${FirmwareId}U
#define AMD_NAVI31_PSP_PROFILE_SIZE_BYTES ${firmwareSize}ULL
#define AMD_NAVI31_PSP_PROFILE_PAGE_COUNT $([uint64][Math]::Ceiling($firmwareSize / 4096.0))ULL
#define AMD_NAVI31_PSP_PROFILE_SHA256_BYTES { $shaInitializer }
#endif
"@
Set-Content -LiteralPath (Join-Path $out 'amd_navi31_psp_profile.h') `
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

$stem = 'amd-navi31-psp-preflight'
$object = Join-Path $out "$stem.o"
$elf = Join-Path $out "$stem.elf"
$binary = Join-Path $out "$stem.bin"
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-stack-protector',
    '-fno-pic', '-mcmodel=small', '-mno-red-zone', '-mno-mmx', '-mno-avx',
    '-nostdlib', '-Ikernel/include', '-Ikernel/user', "-I$out", '-c')
& $clang @flags '-o' $object 'kernel/user/amd_navi31_psp_preflight.c'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (-not $CompileOnly) {
    $firmwareTag = 'firmware:{0:x8}:{1}' -f $FirmwareId, $firmwareSha256
    $driverTag = 'amd-psp-preflight'
    $manifestTag = "manifest:$driverTag"
    $manifestConfig = [ordered]@{
        id = $ManifestId
        name = $driverTag
        image_module = $driverTag
        entry = 4194304
        user_stack = 2147483648
        resources = @(
            [ordered]@{
                type = 'pci_match'
                rights = @('read')
                arg0 = 0x1002
                arg1 = 0x744C
                arg2 = 0x030000
            },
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
    $profile = [ordered]@{
        schema = 'os-amd-navi31-psp-sos-preflight-x86_64-v2'
        upstream = 'https://github.com/ROCm/amdgpu/tree/f818e1c3fa05eb652ece8680f63a5eae22daadba'
        pci = [ordered]@{ vendor_id = '0x1002'; device_id = '0x744c'; class = '0x03xxxx' }
        firmware_file = $firmwareFile
        firmware_id = ('0x{0:x8}' -f $FirmwareId)
        firmware_size_bytes = $firmwareSize
        firmware_sha256 = $firmwareSha256
        psp_container_header = 'v2.0'
        firmware_components = $firmwareLayout
        manifest_id = $ManifestId
        firmware_uploaded = $false
        psp_started = $false
        bus_master_enabled = $false
        mmio_mapped = $false
        dma_mapped = $false
    }
    $profile | ConvertTo-Json -Depth 6 |
        Set-Content -LiteralPath (Join-Path $out 'profile.json') -Encoding ascii
    Write-Output "Built opt-in Navi 31 PSP SOS read-only preflight under $out."
    Write-Output 'Review limine-snippet.txt and add the modules explicitly; this does not stage firmware to the GPU or start PSP.'
} else {
    Write-Output "Built compile-only fail-closed Navi 31 PSP preflight under $out."
    Write-Output 'No firmware or runtime manifest was generated.'
}
