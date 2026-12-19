param(
    [ValidateRange(0, 65535)]
    [int]$DeviceId = 0x744C,
    [ValidateRange(1, 32768)]
    [int]$BrokerPages = 16,
    [ValidateRange(1, 1024)]
    [int]$ManifestId = 24
)
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

# Refuse to generate a second manifest with an ID already used by a checked-in
# driver config. The formal x86-64 build repeats this against staged manifests.
$manifestIdsInUse = [System.Collections.Generic.HashSet[uint64]]::new()
foreach ($configFile in Get-ChildItem -LiteralPath 'config' -Filter 'driver-*.json' -File) {
    try {
        $existingConfig = Get-Content -LiteralPath $configFile.FullName -Raw |
            ConvertFrom-Json -ErrorAction Stop
        $existingId = [Convert]::ToUInt64($existingConfig.id)
    } catch {
        throw "Cannot read existing driver manifest ID from $($configFile.FullName): $($_.Exception.Message)"
    }
    $null = $manifestIdsInUse.Add($existingId)
}
if ($manifestIdsInUse.Contains([uint64]$ManifestId)) {
    throw ('ManifestId {0} is already used by a config/driver-*.json manifest.' -f
        $ManifestId)
}

switch ($DeviceId) {
    0x73BF { $profileName = 'Navi21'; $rmmioBar = 5; break }
    0x744C { $profileName = 'Navi31'; $rmmioBar = 5; break }
    default {
        throw ('Unsupported exact AMD profile 1002:{0:X4}; supported IDs are 73BF (Navi 21) and 744C (Navi 31).' -f $DeviceId)
    }
}
if ($BrokerPages -lt 1) {
    throw 'BrokerPages must be nonzero'
}

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$out = 'build/amd-gpu-lease-x86_64'
New-Item -ItemType Directory -Force -Path $out | Out-Null

$stem = 'amd-gpu-lease'
$object = Join-Path $out "$stem.o"
$elf = Join-Path $out "$stem.elf"
$binary = Join-Path $out "$stem.bin"
$config = Join-Path $out "$stem.json"
$manifest = Join-Path $out "$stem.manifest"

$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-stack-protector',
    '-fno-pic', '-mcmodel=small', '-mno-red-zone', '-mno-mmx', '-mno-avx',
    '-nostdlib', '-Ikernel/include', '-Ikernel/user', '-c')
& $clang @flags "-DAMD_GPU_EXPECTED_DEVICE=$DeviceId" `
    '-o' $object 'kernel/user/amd_gpu_lease.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# Exact AMD display identity, two one-page read-only BAR5 register apertures,
# and a broker-backed DMA object. There is no IRQ resource: this slice does not
# claim or acknowledge GPU interrupts. The driver temporarily masks INTx and
# restores the exact Memory Enable / INTx Disable bits on teardown. It does not
# write a BAR5 register. ROCm's mm* constants are dword register indices and
# RREG32 accesses rmmio + reg*4: IP discovery index 0x16A00 is byte offset
# 0x5A800 (page 0x5A), and RCC memory-size index 0xDE3 is byte offset 0x378C
# (page 0x3).
$manifestConfig = [ordered]@{
    id = $ManifestId
    name = $stem
    image_module = "driver:$stem-x86_64"
    entry = 4194304
    user_stack = 2147483648
    resources = @(
        [ordered]@{
            type = 'pci_match'
            rights = @('read', 'write', 'dma')
            arg0 = 0x1002
            arg1 = $DeviceId
            arg2 = 0x030000
        },
        [ordered]@{
            type = 'mmio_bar'
            rights = @('read')
            parent_resource = 0
            arg0 = $rmmioBar
            arg1 = 0x5A
            # The mmIP_DISCOVERY_VERSION dword index 0x16A00 maps to byte
            # offset 0x5A800 under ROCm's RREG32 reg*4 access path.
            arg2 = 1
        },
        [ordered]@{
            type = 'mmio_bar'
            rights = @('read')
            parent_resource = 0
            arg0 = $rmmioBar
            arg1 = 0x3
            # mmRCC_CONFIG_MEMSIZE index 0xDE3 maps to byte offset 0x378C.
            arg2 = 1
        },
        [ordered]@{
            type = 'mem_broker'
            rights = @('write')
            arg0 = $BrokerPages
        }
    )
}
$manifestConfig | ConvertTo-Json -Depth 8 | Set-Content -Encoding ascii $config
& node 'scripts/make-driver-manifest.js' $config $manifest
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built $stem profile $profileName for AMD 1002:$('{0:X4}' -f $DeviceId) under $out."
Write-Output "Boot module pair (not added to shared Limine files):"
Write-Output "  module_path: boot():/$stem.bin"
Write-Output "  module_string: driver:$stem-x86_64"
Write-Output "  module_path: boot():/$stem.manifest"
Write-Output "  module_string: manifest:driver:$stem-x86_64"
