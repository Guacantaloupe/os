param(
    [switch]$VirtioSound,
    [switch]$VirtioInput
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$out = 'build/x86_64'
$gpuPciProbes = $env:OS_GPU_PCI_PROBES -eq '1'
$amdGpuLease = $env:OS_AMD_GPU_LEASE -eq '1'
$intelI915GtService = $env:OS_INTEL_I915_GT_SERVICE -eq '1'
$intelI915GtServiceManifestId = 23
$intelI915GtServiceStageDirectory = 'build/intel-i915-gt-service-x86_64'
$intelI915GtServiceElf = Join-Path $intelI915GtServiceStageDirectory `
    'intel-i915-gt-service.elf'
$intelI915GtServiceBinary = Join-Path $intelI915GtServiceStageDirectory `
    'intel-i915-gt-service.bin'
$intelI915GtServiceManifestFile = 'intel-i915-gt-service.manifest'
$intelI915GtServiceManifestPath = Join-Path `
    $intelI915GtServiceStageDirectory $intelI915GtServiceManifestFile
$intelI915GtServiceConfigPath = `
    'config/driver-intel-i915-gt-service-x86_64.json'
$intelI915GtServiceManifestConfig = $null
$amdGpuLeaseManifestId = 24
$amdGpuLeaseStageDirectory = 'build/amd-gpu-lease-x86_64'
$amdGpuLeaseBinary = Join-Path $amdGpuLeaseStageDirectory 'amd-gpu-lease.bin'
$amdGpuLeaseManifestFile = 'amd-gpu-lease.manifest'
$amdGpuLeaseManifestPath = Join-Path $amdGpuLeaseStageDirectory $amdGpuLeaseManifestFile
$amdGpuLeaseConfigPath = Join-Path $amdGpuLeaseStageDirectory 'amd-gpu-lease.json'
$amdGpuLeaseManifestConfig = $null
$nvmeQemuTest = $env:OS_NVME_QEMU_TEST -eq '1'
$windowsStorAhciQemuTest = $env:OS_WINDOWS_STORAHCI_QEMU_TEST -eq '1'
$windowsStorAhciQemuRwTest = $env:OS_WINDOWS_STORAHCI_QEMU_RW_TEST -eq '1'
$linuxKoKernelStage1 = $env:OS_LINUX_KO_KERNEL_STAGE1 -eq '1'
$preserveExt2DemoImage = $env:OS_PRESERVE_EXT2_DEMO_IMAGE -eq '1'
$baseLimineConfig = Get-Content 'bootloader/limine.conf' -Raw
if ($windowsStorAhciQemuTest) {
    if ($nvmeQemuTest) {
        throw 'Windows StorAHCI and NVMe QEMU test profiles cannot share a boot image.'
    }
    $withoutNativeAhciTest = [regex]::Replace(
        $baseLimineConfig,
        '(?m)^\s*module_path:\s*boot\(\):/driver-ahci-dma-test\.bin\r?\n\s*module_string:\s*driver:ahci-dma-test\r?\n\s*module_path:\s*boot\(\):/driver-ahci-dma-test\.manifest\r?\n\s*module_string:\s*manifest:driver:ahci-dma-test\r?\n',
        '')
    if ($withoutNativeAhciTest -ceq $baseLimineConfig) {
        throw 'Windows StorAHCI QEMU profile could not find the native AHCI test entries to remove.'
    }
    $withoutUsbHost = [regex]::Replace(
        $withoutNativeAhciTest,
        '(?m)^\s*module_path:\s*boot\(\):/driver-cherryusb-host\.elf\r?\n\s*module_string:\s*driver:cherryusb-host\r?\n\s*module_path:\s*boot\(\):/driver-cherryusb-host\.manifest\r?\n\s*module_string:\s*manifest:driver:cherryusb-host\r?\n',
        '')
    if ($withoutUsbHost -ceq $withoutNativeAhciTest) {
        throw 'Windows StorAHCI QEMU profile could not find the optional CherryUSB host entries to remove.'
    }
    $baseLimineConfig = $withoutUsbHost
}
if ($env:OS_NVME_QEMU_TEST -eq '1') {
    $baseLimineConfig = [regex]::Replace(
        $baseLimineConfig,
        '(?m)^\s*module_path: boot\(\):/driver-ahci-dma-test\.bin\r?\n\s*module_string: driver:ahci-dma-test\r?\n\s*module_path: boot\(\):/driver-ahci-dma-test\.manifest\r?\n\s*module_string: manifest:driver:ahci-dma-test\r?\n',
        '')
}
if ($gpuPciProbes) {
    & 'scripts/build-gpu-pci-probes.ps1'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $gpuPciProbeModuleText = @'
    module_path: boot():/intel-gpu-pci-probe.bin
    module_string: driver:intel-gpu-pci-probe-x86_64
    module_path: boot():/intel-gpu-pci-probe.manifest
    module_string: manifest:driver:intel-gpu-pci-probe-x86_64
    module_path: boot():/nvidia-gpu-pci-probe.bin
    module_string: driver:nvidia-gpu-pci-probe-x86_64
    module_path: boot():/nvidia-gpu-pci-probe.manifest
    module_string: manifest:driver:nvidia-gpu-pci-probe-x86_64
'@
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + `
        $gpuPciProbeModuleText.Trim()
}
if ($amdGpuLease) {
    if ($baseLimineConfig -match '(?m)^\s*module_string:\s*driver:amd-gpu-lease-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_string:\s*manifest:driver:amd-gpu-lease-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_path:\s*boot\(\):/amd-gpu-lease\.(bin|manifest)\s*$') {
        throw 'AMD GPU lease Limine module tags or paths are already present in the base config.'
    }
    & 'scripts/build-amd-gpu-lease.ps1' -ManifestId $amdGpuLeaseManifestId
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    foreach ($artifact in @($amdGpuLeaseBinary, $amdGpuLeaseManifestPath,
                           $amdGpuLeaseConfigPath)) {
        if (-not (Test-Path -LiteralPath $artifact -PathType Leaf) -or
            (Get-Item -LiteralPath $artifact).Length -le 0) {
            throw "AMD GPU lease build did not produce a nonempty artifact: $artifact"
        }
    }
    $amdGpuLeaseModuleLines = @(
        '    module_path: boot():/amd-gpu-lease.bin',
        '    module_string: driver:amd-gpu-lease-x86_64',
        '    module_path: boot():/amd-gpu-lease.manifest',
        '    module_string: manifest:driver:amd-gpu-lease-x86_64'
    )
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + `
        ($amdGpuLeaseModuleLines -join "`n")
}
if ($intelI915GtService) {
    if ($baseLimineConfig -match '(?m)^\s*module_string:\s*driver:intel-i915-gt-service-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_string:\s*manifest:driver:intel-i915-gt-service-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_path:\s*boot\(\):/intel-i915-gt-service\.(elf|bin|manifest)\s*$') {
        throw 'Intel i915 GT service Limine tags or paths are already present in the base config.'
    }
    & 'scripts/build-intel-i915-gt-service.ps1'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    foreach ($artifact in @($intelI915GtServiceElf,
                            $intelI915GtServiceBinary,
                            $intelI915GtServiceManifestPath,
                            $intelI915GtServiceConfigPath)) {
        if (-not (Test-Path -LiteralPath $artifact -PathType Leaf) -or
            (Get-Item -LiteralPath $artifact).Length -le 0) {
            throw "Intel i915 GT service build did not produce a nonempty artifact: $artifact"
        }
    }
    $intelI915GtServiceModuleLines = @(
        '    module_path: boot():/intel-i915-gt-service.bin',
        '    module_string: driver:intel-i915-gt-service-x86_64',
        '    module_path: boot():/intel-i915-gt-service.manifest',
        '    module_string: manifest:driver:intel-i915-gt-service-x86_64'
    )
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + `
        ($intelI915GtServiceModuleLines -join "`n")
}
if ($VirtioSound) {
    & 'scripts/build-virtio-sound-driver.ps1'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    if ($baseLimineConfig -match '(?m)^\s*module_string:\s*driver:virtio-sound-output-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_string:\s*manifest:driver:virtio-sound-output-x86_64\s*$') {
        throw 'VirtIO-Sound Limine module tags are already present in the base config.'
    }
    $virtioSoundModuleText = @'
    module_path: boot():/driver-virtio-sound-output.elf
    module_string: driver:virtio-sound-output-x86_64
    module_path: boot():/driver-virtio-sound-output.manifest
    module_string: manifest:driver:virtio-sound-output-x86_64
'@
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + `
        $virtioSoundModuleText.Trim()
}
if ($VirtioInput) {
    & 'scripts/build-virtio-input-driver.ps1' -Architecture x86_64
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    if ($baseLimineConfig -match '(?m)^\s*module_string:\s*driver:virtio-input-pointer-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_string:\s*manifest:driver:virtio-input-pointer-x86_64\s*$') {
        throw 'VirtIO-input Limine module tags are already present in the base config.'
    }
    $virtioInputModuleText = @'
    module_path: boot():/driver-virtio-input-pointer.elf
    module_string: driver:virtio-input-pointer-x86_64
    module_path: boot():/driver-virtio-input-pointer.manifest
    module_string: manifest:driver:virtio-input-pointer-x86_64
'@
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + `
        $virtioInputModuleText.Trim()
}
$firmwareIds = [System.Collections.Generic.HashSet[uint32]]::new()
foreach ($firmwareTag in [regex]::Matches(
    $baseLimineConfig,
    '(?m)^\s*module_string:\s*firmware:([^\s]+)\s*$')) {
    if ($firmwareTag.Groups[1].Value -cnotmatch '^([0-9a-f]{8}):([0-9a-f]{64})$') {
        throw "Base Limine config has a malformed firmware module tag: $($firmwareTag.Value.Trim())"
    }
    $firmwareId = [Convert]::ToUInt32($firmwareTag.Groups[1].Value, 16)
    if (-not $firmwareIds.Add($firmwareId)) {
        throw ('Base Limine config reuses global firmware ID 0x{0:x8}.' -f $firmwareId)
    }
}
$driverModuleIds = [System.Collections.Generic.HashSet[uint32]]::new()
$driverModuleTags = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::Ordinal)
$driverModuleTagFiles = @{}
function Get-StagedDriverModuleImage {
    param(
        [string]$Directory,
        [object]$Staging,
        [string]$Label
    )
    $moduleImage = $Staging.module_image
    if (-not $moduleImage) {
        throw "$Label staging descriptor is missing module_image."
    }
    try {
        $moduleId = [Convert]::ToUInt32($moduleImage.module_id)
        $driverId = [Convert]::ToUInt32($Staging.driver_id)
        $moduleSize = [Convert]::ToUInt64($moduleImage.size)
    } catch {
        throw "$Label staging descriptor has an invalid module ID or size."
    }
    $sha256 = [string]$moduleImage.sha256
    $extension = [IO.Path]::GetExtension([string]$moduleImage.file)
    if ($extension -ceq '.kog') {
        throw "$Label staged Linux module-group image is rejected: .kog packaging is disabled until shared guest address-space and ownership-scoped accounting exist."
    }
    if ($extension -cne '.ko' -and $extension -cne '.sys') {
        throw "$Label staging descriptor has an unsupported module image extension."
    }
    $expectedFile = 'driver-module-{0:x8}-{1}{2}' -f $moduleId, $sha256, $extension
    $expectedTag = 'driver-module:{0:x8}:{1}' -f $moduleId, $sha256
    if ($moduleId -eq 0 -or $moduleId -ne $driverId -or
        $moduleSize -lt 64 -or $moduleSize -gt 64MB -or
        $sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        [string]$moduleImage.file -cne $expectedFile -or
        [string]$Staging.module_image_tag -cne $expectedTag) {
        throw "$Label staging descriptor has an invalid module image identity."
    }
    $modulePath = Join-Path $Directory $expectedFile
    if (-not (Test-Path -LiteralPath $modulePath -PathType Leaf)) {
        throw "Staged $Label driver module image is missing: $modulePath"
    }
    $actualSize = (Get-Item -LiteralPath $modulePath).Length
    $actualDigest = (Get-FileHash -LiteralPath $modulePath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actualSize -ne $moduleSize -or $actualDigest -cne $sha256) {
        throw "Staged $Label driver module image size or digest mismatch: $modulePath"
    }
    [pscustomobject]@{
        Path = $modulePath
        File = $expectedFile
        Tag = $expectedTag
        ModuleId = $moduleId
        Size = $moduleSize
        Sha256 = $sha256
    }
}

function Resolve-StagedDriverArtifact {
    param(
        [string]$Directory,
        [string]$RelativePath,
        [string]$Label,
        [string]$BaseDirectory = $Directory
    )
    if ([string]::IsNullOrWhiteSpace($RelativePath) -or
        [IO.Path]::IsPathRooted($RelativePath)) {
        throw "$Label staging descriptor has an empty or rooted artifact path."
    }
    $directoryPath = [IO.Path]::GetFullPath($Directory).TrimEnd([char[]]@('\', '/'))
    $basePath = [IO.Path]::GetFullPath($BaseDirectory).TrimEnd([char[]]@('\', '/'))
    $artifactPath = [IO.Path]::GetFullPath((Join-Path $basePath $RelativePath))
    $directoryPrefix = $directoryPath + [IO.Path]::DirectorySeparatorChar
    if (-not $artifactPath.StartsWith(
            $directoryPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "$Label artifact path escapes its staging directory: $RelativePath"
    }
    if (-not (Test-Path -LiteralPath $artifactPath -PathType Leaf)) {
        throw "$Label staged artifact is missing: $artifactPath"
    }
    Assert-NoReparsePointsThroughStagePath `
        -Path $artifactPath -StopDirectory $directoryPath -Label $Label
    return $artifactPath
}

function Assert-NoReparsePointsThroughStagePath {
    param(
        [string]$Path,
        [string]$StopDirectory,
        [string]$Label
    )
    $stopPath = [IO.Path]::GetFullPath($StopDirectory).TrimEnd([char[]]@('\', '/'))
    $currentPath = [IO.Path]::GetFullPath($Path).TrimEnd([char[]]@('\', '/'))
    $stopPrefix = $stopPath + [IO.Path]::DirectorySeparatorChar
    if ($currentPath -cne $stopPath -and
        -not $currentPath.StartsWith($stopPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "$Label path is outside its required staging boundary: $Path"
    }
    while ($true) {
        if (-not (Test-Path -LiteralPath $currentPath)) {
            throw "$Label staging path disappeared during validation: $currentPath"
        }
        $item = Get-Item -LiteralPath $currentPath -Force
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "$Label staging path contains a reparse point: $currentPath"
        }
        if ($currentPath.Equals($stopPath, [StringComparison]::OrdinalIgnoreCase)) {
            break
        }
        $parentPath = Split-Path -Parent $currentPath
        if ([string]::IsNullOrEmpty($parentPath) -or $parentPath -ceq $currentPath) {
            throw "$Label staging path does not reach its required boundary: $currentPath"
        }
        $currentPath = [IO.Path]::GetFullPath($parentPath).TrimEnd([char[]]@('\', '/'))
    }
}

function Assert-StagedManifestMatchesConfig {
    param(
        [string]$Directory,
        [string]$ConfigPath,
        [string]$ManifestFile,
        [string]$Label,
        [object]$Staging = $null
    )
    if ([string]::IsNullOrWhiteSpace($ManifestFile) -or
        [IO.Path]::IsPathRooted($ManifestFile)) {
        throw "$Label staging descriptor has an invalid manifest file."
    }
    $manifestPath = Join-Path $Directory $ManifestFile
    if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
        throw "$Label staged manifest is missing: $manifestPath"
    }
    $recompiled = Join-Path 'build' `
        ('.manifest-recompile-' + [guid]::NewGuid().ToString('N') + '.bin')
    try {
        & node 'scripts/make-driver-manifest.js' $ConfigPath $recompiled
        if ($LASTEXITCODE) {
            throw "$Label staged manifest config failed to recompile (exit $LASTEXITCODE)."
        }
        if (-not (Test-Path -LiteralPath $recompiled -PathType Leaf)) {
            throw "$Label staged manifest config recompiled without an output manifest."
        }
        $configDigest = (Get-FileHash -LiteralPath $recompiled `
            -Algorithm SHA256).Hash.ToLowerInvariant()
        $stagedDigest = (Get-FileHash -LiteralPath $manifestPath `
            -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($configDigest -cne $stagedDigest) {
            throw "$Label staged manifest does not match its manifest config: $manifestPath"
        }
    } finally {
        if (Test-Path -LiteralPath $recompiled) {
            Remove-Item -LiteralPath $recompiled -Force -ErrorAction SilentlyContinue
        }
    }
}
function Assert-StagedGpuIrqDescriptor {
    param(
        [object]$Staging,
        [string]$Label
    )
    if ([string]$Staging.schema -ceq 'os-i915-linux-driver-staging-v2' -or
        [string]$Staging.schema -ceq 'os-nvidia-linux-driver-staging-v2') {
        return $null
    }
    $irq = $Staging.irq
    if (-not $irq) {
        throw "$Label staging descriptor is missing its IRQ mode."
    }
    $mode = [string]$irq.mode
    if (($mode -cne 'legacy_intx' -and $mode -cne 'optional' -and
         $mode -cne 'optional_msi_msi_x') -or
        [int]$irq.cap_slot -ne 2) {
        throw "$Label staging descriptor has an invalid IRQ mode or capability slot."
    }
    if ($mode -ceq 'legacy_intx') {
        try {
            $irqLine = [Convert]::ToUInt32($irq.pci_irq_line)
            $irqNumber = [Convert]::ToUInt32($irq.linux_irq_number)
        } catch {
            throw "$Label staging descriptor has an invalid legacy IRQ mapping."
        }
        if ($irqLine -lt 1 -or $irqLine -gt 15 -or
            $irqNumber -gt 0x7fffffff) {
            throw "$Label staging descriptor has an invalid legacy IRQ mapping."
        }
    } elseif ($null -ne $irq.pci_irq_line -or
              $null -ne $irq.linux_irq_number) {
        throw "$Label optional-IRQ staging descriptor must not name an IRQ line or number."
    }
    return $irq
}
$i915StageDirectory = 'build/i915-linux-compat-x86_64'
$i915StageDescriptor = Join-Path $i915StageDirectory 'staging.json'
$i915Staging = $null
$i915ModuleImage = $null
$i915Irq = $null
$i915FirmwareFiles = @()
if (Test-Path -LiteralPath $i915StageDirectory -PathType Container) {
    if (-not (Test-Path -LiteralPath $i915StageDescriptor -PathType Leaf)) {
        throw "i915 staging directory exists without staging.json: $i915StageDirectory"
    }
    try {
        $i915Staging = Get-Content -LiteralPath $i915StageDescriptor -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read i915 staging descriptor: $($_.Exception.Message)"
    }
    if ($i915Staging.schema -notin @(
            'os-i915-linux-driver-staging-v2',
            'os-i915-linux-driver-staging-v3') -or
        $i915Staging.driver_name -ne 'i915-linux-compat' -or
        $i915Staging.module_tag -ne 'driver:i915-linux-compat-x86_64' -or
        $i915Staging.manifest_tag -ne 'manifest:driver:i915-linux-compat-x86_64' -or
        $i915Staging.runner_file -ne 'i915-linux-compat.elf' -or
        $i915Staging.manifest_file -ne 'i915-linux-compat.manifest' -or
        $i915Staging.input_module_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $i915Staging.runner_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $i915Staging.manifest_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        -not $i915Staging.firmware -or $i915Staging.firmware.Count -eq 0 -or
        $i915Staging.firmware.Count -gt 16) {
        throw 'i915 staging descriptor has an unsupported schema or module set.'
    }
    $i915Irq = Assert-StagedGpuIrqDescriptor -Staging $i915Staging -Label 'i915'
    $i915Pci = $i915Staging.pci
    if (-not $i915Pci) {
        throw 'i915 staging descriptor is missing its selected PCI identity.'
    }
    try {
        $i915PciVendor = [Convert]::ToUInt32($i915Pci.vendor_id)
        $i915PciDevice = [Convert]::ToUInt32($i915Pci.device_id)
        $i915PciBus = [Convert]::ToUInt32($i915Pci.bus)
        $i915PciDeviceNumber = [Convert]::ToUInt32($i915Pci.device)
        $i915PciFunction = [Convert]::ToUInt32($i915Pci.function)
    } catch {
        throw 'i915 staging descriptor has an invalid PCI identity.'
    }
    if ($i915PciVendor -ne 0x8086 -or
        $i915PciDevice -lt 1 -or $i915PciDevice -ge 0xffff -or
        $i915PciBus -gt 255 -or $i915PciDeviceNumber -gt 31 -or
        $i915PciFunction -ne 0) {
        throw 'i915 staging descriptor PCI identity is not a valid Intel display function 0.'
    }
    $i915ModuleImage = Get-StagedDriverModuleImage `
        -Directory $i915StageDirectory -Staging $i915Staging -Label 'i915'
    if ([IO.Path]::GetExtension($i915ModuleImage.File) -cne '.ko') {
        throw 'i915 staging descriptor must reference a .ko module image.'
    }
    if ($i915Staging.input_module_sha256 -cne $i915ModuleImage.Sha256) {
        throw 'i915 staging descriptor module hash does not match module_image.'
    }
    foreach ($artifact in @(
        [pscustomobject]@{ File = $i915Staging.runner_file; Digest = $i915Staging.runner_sha256 },
        [pscustomobject]@{ File = $i915Staging.manifest_file; Digest = $i915Staging.manifest_sha256 }
    )) {
        $artifactPath = Join-Path $i915StageDirectory $artifact.File
        if (-not (Test-Path -LiteralPath $artifactPath -PathType Leaf)) {
            throw "Staged i915 artifact is missing: $artifactPath"
        }
        $artifactDigest = (Get-FileHash -LiteralPath $artifactPath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($artifactDigest -cne $artifact.Digest) {
            throw "Staged i915 artifact digest mismatch: $artifactPath"
        }
    }
    $i915FirmwareTotal = 0
    foreach ($firmware in $i915Staging.firmware) {
        try {
            $firmwareId = [Convert]::ToUInt32($firmware.id)
            $firmwareSize = [Convert]::ToUInt64($firmware.size)
        } catch {
            throw 'i915 staging descriptor contains an invalid firmware identity.'
        }
        if ($firmwareId -lt 0x49000000 -or $firmwareId -gt 0x49ffffff -or
            -not $firmwareIds.Add($firmwareId) -or
            $firmware.name -notmatch '^[A-Za-z0-9][A-Za-z0-9._/-]{0,126}$' -or
            $firmware.sha256 -cnotmatch '^[0-9a-f]{64}$' -or
            $firmwareSize -lt 1 -or $firmwareSize -gt 16MB -or
            $firmware.file -cne ('firmware-{0:x8}-{1}.bin' -f $firmwareId, $firmware.sha256)) {
            throw 'i915 staging descriptor contains an invalid firmware identity.'
        }
        $firmwarePath = Join-Path $i915StageDirectory $firmware.file
        if (-not (Test-Path -LiteralPath $firmwarePath -PathType Leaf)) {
            throw "Staged i915 firmware file is missing: $firmwarePath"
        }
        $actualFirmwareSize = (Get-Item -LiteralPath $firmwarePath).Length
        if ($actualFirmwareSize -ne $firmwareSize) {
            throw "Staged i915 firmware size mismatch: $firmwarePath"
        }
        $firmwareDigest = (Get-FileHash -LiteralPath $firmwarePath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($firmwareDigest -cne $firmware.sha256) {
            throw "Staged i915 firmware digest mismatch: $firmwarePath"
        }
        $i915FirmwareTotal += $firmwareSize
        $i915FirmwareFiles += [pscustomobject]@{
            Path = $firmwarePath
            File = $firmware.file
            Tag = ('firmware:{0:x8}:{1}' -f $firmwareId, $firmware.sha256)
        }
    }
    if ($i915FirmwareTotal -gt 16MB) {
        throw 'i915 staging descriptor combined firmware exceeds 16 MiB.'
    }
    if ($baseLimineConfig -match '(?m)^\s*module_string:\s*driver:i915-linux-compat-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_string:\s*manifest:driver:i915-linux-compat-x86_64\s*$') {
        throw 'i915 Limine module tags are already present in the base config.'
    }
    $i915ModuleLines = @(
        '    module_path: boot():/i915-linux-compat.elf',
        '    module_string: driver:i915-linux-compat-x86_64',
        '    module_path: boot():/i915-linux-compat.manifest',
        '    module_string: manifest:driver:i915-linux-compat-x86_64',
        "    module_path: boot():/$($i915ModuleImage.File)",
        "    module_string: $($i915ModuleImage.Tag)"
    )
    foreach ($firmware in $i915FirmwareFiles) {
        $i915ModuleLines += "    module_path: boot():/$($firmware.File)"
        $i915ModuleLines += "    module_string: $($firmware.Tag)"
    }
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + ($i915ModuleLines -join "`n")
}
$nvidiaStageDirectory = 'build/nvidia-linux-compat-x86_64'
$nvidiaStageDescriptor = Join-Path $nvidiaStageDirectory 'staging.json'
$nvidiaStaging = $null
$nvidiaModuleImage = $null
$nvidiaIrq = $null
$nvidiaFirmwareFiles = @()
if (Test-Path -LiteralPath $nvidiaStageDirectory -PathType Container) {
    $nvidiaAdaDeviceTablePath = 'config/nvidia-ada-pci-device-ids.json'
    try {
        $nvidiaAdaDeviceTable = Get-Content -LiteralPath $nvidiaAdaDeviceTablePath -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read NVIDIA Ada PCI ID table: $($_.Exception.Message)"
    }
    if ($nvidiaAdaDeviceTable.schema -cne 'os-nvidia-ada-pci-device-ids-v1' -or
        -not $nvidiaAdaDeviceTable.device_ids -or
        $nvidiaAdaDeviceTable.source -cne 'https://github.com/NVIDIA/open-gpu-kernel-modules' -or
        $nvidiaAdaDeviceTable.source_release -cne '620.85.02') {
        throw 'NVIDIA Ada PCI ID table has unsupported provenance or schema.'
    }
    $nvidiaAdaDeviceIds = [System.Collections.Generic.HashSet[uint32]]::new()
    foreach ($deviceIdText in $nvidiaAdaDeviceTable.device_ids) {
        if ([string]$deviceIdText -cnotmatch '^0x[0-9a-f]{4}$') {
            throw "NVIDIA Ada PCI ID table contains an invalid ID: $deviceIdText"
        }
        $adaDeviceId = [Convert]::ToUInt32(([string]$deviceIdText).Substring(2), 16)
        if ($adaDeviceId -eq 0 -or -not $nvidiaAdaDeviceIds.Add($adaDeviceId)) {
            throw "NVIDIA Ada PCI ID table contains a duplicate or zero ID: $deviceIdText"
        }
    }
    if (-not (Test-Path -LiteralPath $nvidiaStageDescriptor -PathType Leaf)) {
        throw "NVIDIA staging directory exists without staging.json: $nvidiaStageDirectory"
    }
    try {
        $nvidiaStaging = Get-Content -LiteralPath $nvidiaStageDescriptor -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read NVIDIA staging descriptor: $($_.Exception.Message)"
    }
    try {
        $nvidiaDeviceId = [Convert]::ToUInt32($nvidiaStaging.pci.device_id)
        $nvidiaPciBus = [Convert]::ToUInt32($nvidiaStaging.pci.bus)
        $nvidiaPciDeviceNumber = [Convert]::ToUInt32($nvidiaStaging.pci.device)
        $nvidiaPciFunction = [Convert]::ToUInt32($nvidiaStaging.pci.function)
    } catch {
        throw 'NVIDIA staging descriptor has an invalid PCI identity.'
    }
    if ($nvidiaStaging.schema -notin @(
            'os-nvidia-linux-driver-staging-v2',
            'os-nvidia-linux-driver-staging-v3') -or
        $nvidiaStaging.driver_name -ne 'nvidia-linux-compat' -or
        $nvidiaStaging.module_tag -ne 'driver:nvidia-linux-compat-x86_64' -or
        $nvidiaStaging.manifest_tag -ne 'manifest:driver:nvidia-linux-compat-x86_64' -or
        $nvidiaStaging.runner_file -ne 'nvidia-linux-compat.elf' -or
        $nvidiaStaging.manifest_file -ne 'nvidia-linux-compat.manifest' -or
        $nvidiaStaging.nvidia_release -notmatch '^[0-9]+\.[0-9]+(\.[0-9]+){0,2}$' -or
        $nvidiaStaging.firmware_release -ne $nvidiaStaging.nvidia_release -or
        $nvidiaStaging.input_module_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $nvidiaStaging.runner_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $nvidiaStaging.manifest_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $nvidiaStaging.pci.vendor_id -ne 0x10de -or
        $nvidiaPciBus -gt 255 -or $nvidiaPciDeviceNumber -gt 31 -or
        $nvidiaPciFunction -gt 7 -or
        -not $nvidiaAdaDeviceIds.Contains($nvidiaDeviceId) -or
        -not $nvidiaStaging.firmware -or $nvidiaStaging.firmware.Count -eq 0 -or
        $nvidiaStaging.firmware.Count -gt 16) {
        throw 'NVIDIA staging descriptor has an unsupported schema, target, or module release.'
    }
    $nvidiaIrq = Assert-StagedGpuIrqDescriptor -Staging $nvidiaStaging -Label 'NVIDIA'
    $nvidiaModuleImage = Get-StagedDriverModuleImage `
        -Directory $nvidiaStageDirectory -Staging $nvidiaStaging -Label 'NVIDIA'
    $nvidiaModuleExtension = [IO.Path]::GetExtension($nvidiaModuleImage.File)
    if ($nvidiaModuleExtension -ceq '.kog') {
        throw 'NVIDIA .kog module-group staging is rejected: Linux .ko module groups are disabled until shared guest address-space and ownership-scoped accounting exist.'
    }
    if ($nvidiaStaging.module_group) {
        throw 'NVIDIA module-group staging metadata is rejected: Linux .ko module groups are disabled; stage a single .ko image.'
    }
    if ($nvidiaModuleExtension -cne '.ko') {
        throw 'NVIDIA staging descriptor must reference a single .ko module image.'
    }
    if ($nvidiaStaging.input_module_sha256 -cne $nvidiaModuleImage.Sha256) {
        throw 'NVIDIA staging descriptor module hash does not match module_image.'
    }
    foreach ($artifact in @(
        [pscustomobject]@{ File = $nvidiaStaging.runner_file; Digest = $nvidiaStaging.runner_sha256 },
        [pscustomobject]@{ File = $nvidiaStaging.manifest_file; Digest = $nvidiaStaging.manifest_sha256 },
        [pscustomobject]@{ File = $nvidiaModuleImage.File; Digest = $nvidiaModuleImage.Sha256 }
    )) {
        $artifactPath = Join-Path $nvidiaStageDirectory $artifact.File
        if (-not (Test-Path -LiteralPath $artifactPath -PathType Leaf)) {
            throw "Staged NVIDIA artifact is missing: $artifactPath"
        }
        $artifactDigest = (Get-FileHash -LiteralPath $artifactPath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($artifactDigest -cne $artifact.Digest) {
            throw "Staged NVIDIA artifact digest mismatch: $artifactPath"
        }
    }
    $nvidiaGspName = "nvidia/$($nvidiaStaging.nvidia_release)/gsp_ga10x.bin"
    $nvidiaUcodesName = "nvidia/$($nvidiaStaging.nvidia_release)/ucodes_ga10x.bin"
    $nvidiaFirmwareTotal = 0
    foreach ($firmware in $nvidiaStaging.firmware) {
        try {
            $firmwareId = [Convert]::ToUInt32($firmware.id)
            $firmwareSize = [Convert]::ToUInt64($firmware.size)
        } catch {
            throw 'NVIDIA staging descriptor contains an invalid firmware identity.'
        }
        if ($firmwareId -lt 0x4e000000 -or $firmwareId -gt 0x4effffff -or
            -not $firmwareIds.Add($firmwareId) -or
            $firmware.name -notmatch '^[A-Za-z0-9][A-Za-z0-9._/-]{0,126}$' -or
            $firmware.sha256 -cnotmatch '^[0-9a-f]{64}$' -or
            $firmwareSize -lt 1 -or $firmwareSize -gt 64MB -or
            $firmware.file -cne ('firmware-{0:x8}-{1}.bin' -f $firmwareId, $firmware.sha256)) {
            throw 'NVIDIA staging descriptor contains an invalid firmware identity.'
        }
        $firmwarePath = Join-Path $nvidiaStageDirectory $firmware.file
        if (-not (Test-Path -LiteralPath $firmwarePath -PathType Leaf)) {
            throw "Staged NVIDIA firmware file is missing: $firmwarePath"
        }
        $actualFirmwareSize = (Get-Item -LiteralPath $firmwarePath).Length
        if ($actualFirmwareSize -ne $firmwareSize) {
            throw "Staged NVIDIA firmware size mismatch: $firmwarePath"
        }
        $firmwareDigest = (Get-FileHash -LiteralPath $firmwarePath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($firmwareDigest -cne $firmware.sha256) {
            throw "Staged NVIDIA firmware digest mismatch: $firmwarePath"
        }
        $nvidiaFirmwareTotal += $firmwareSize
        $nvidiaFirmwareFiles += [pscustomobject]@{
            Path = $firmwarePath
            File = $firmware.file
            Tag = ('firmware:{0:x8}:{1}' -f $firmwareId, $firmware.sha256)
            Name = $firmware.name
        }
    }
    if ($nvidiaFirmwareTotal -gt 64MB) {
        throw 'NVIDIA staging descriptor combined firmware exceeds 64 MiB.'
    }
    if (-not ($nvidiaFirmwareFiles | Where-Object { $_.Name -ceq $nvidiaGspName })) {
        throw "NVIDIA Ada staging bundle is missing exact GSP firmware $nvidiaGspName"
    }
    if (-not ($nvidiaFirmwareFiles | Where-Object { $_.Name -ceq $nvidiaUcodesName })) {
        throw "NVIDIA Ada staging bundle is missing exact UCODES firmware $nvidiaUcodesName"
    }
    $nvidiaGspFirmware = $nvidiaFirmwareFiles |
        Where-Object { $_.Name -ceq $nvidiaGspName } |
        Select-Object -First 1
    & python 'scripts/validate-nvidia-gsp-firmware.py' $nvidiaGspFirmware.Path `
        --release $nvidiaStaging.nvidia_release
    if ($LASTEXITCODE -ne 0) {
        throw 'Staged NVIDIA Ada GSP firmware failed structural validation.'
    }
    if ($baseLimineConfig -match '(?m)^\s*module_string:\s*driver:nvidia-linux-compat-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_string:\s*manifest:driver:nvidia-linux-compat-x86_64\s*$') {
        throw 'NVIDIA Limine module tags are already present in the base config.'
    }
    $nvidiaModuleLines = @(
        '    module_path: boot():/nvidia-linux-compat.elf',
        '    module_string: driver:nvidia-linux-compat-x86_64',
        '    module_path: boot():/nvidia-linux-compat.manifest',
        '    module_string: manifest:driver:nvidia-linux-compat-x86_64',
        "    module_path: boot():/$($nvidiaModuleImage.File)",
        "    module_string: $($nvidiaModuleImage.Tag)"
    )
    foreach ($firmware in $nvidiaFirmwareFiles) {
        $nvidiaModuleLines += "    module_path: boot():/$($firmware.File)"
        $nvidiaModuleLines += "    module_string: $($firmware.Tag)"
    }
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + ($nvidiaModuleLines -join "`n")
}
$amdStageDirectory = 'build/amdgpu-linux-compat-x86_64'
$amdStageDescriptor = Join-Path $amdStageDirectory 'staging.json'
$amdStaging = $null
$amdModuleImage = $null
$amdIrq = $null
$amdFirmwareFiles = @()
if (Test-Path -LiteralPath $amdStageDirectory -PathType Container) {
    if (-not (Test-Path -LiteralPath $amdStageDescriptor -PathType Leaf)) {
        throw "AMD staging directory exists without staging.json: $amdStageDirectory"
    }
    try {
        $amdStaging = Get-Content -LiteralPath $amdStageDescriptor -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read AMD staging descriptor: $($_.Exception.Message)"
    }
    if ($amdStaging.schema -cne 'os-amdgpu-linux-driver-staging-v1' -or
        $amdStaging.profile -cne 'amdgpu-navi31-1002-744c-v1' -or
        $amdStaging.driver_name -cne 'amdgpu-linux-compat' -or
        $amdStaging.module_tag -cne 'driver:amdgpu-linux-compat-x86_64' -or
        $amdStaging.manifest_tag -cne 'manifest:driver:amdgpu-linux-compat-x86_64' -or
        $amdStaging.runner_file -cne 'amdgpu-linux-compat.elf' -or
        $amdStaging.manifest_file -cne 'amdgpu-linux-compat.manifest' -or
        $amdStaging.profile_file -cne 'amdgpu-navi31-linux-profile.json' -or
        $amdStaging.profile_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $amdStaging.input_module_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $amdStaging.runner_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        $amdStaging.manifest_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
        -not $amdStaging.firmware -or $amdStaging.firmware.Count -eq 0 -or
        $amdStaging.firmware.Count -gt 16 -or
        -not $amdStaging.mmio_grants -or $amdStaging.mmio_grants.Count -eq 0 -or
        $amdStaging.mmio_grants.Count -gt 6) {
        throw 'AMD staging descriptor has an unsupported schema or module set.'
    }
    $amdIrq = Assert-StagedGpuIrqDescriptor -Staging $amdStaging -Label 'AMD'
    $amdPci = $amdStaging.pci
    if (-not $amdPci) {
        throw 'AMD staging descriptor is missing its selected PCI identity.'
    }
    try {
        $amdPciVendor = [Convert]::ToUInt32($amdPci.vendor_id)
        $amdPciDevice = [Convert]::ToUInt32($amdPci.device_id)
        $amdPciClass = [Convert]::ToUInt32($amdPci.class_code)
        $amdPciBus = [Convert]::ToUInt32($amdPci.bus)
        $amdPciDeviceNumber = [Convert]::ToUInt32($amdPci.device)
        $amdPciFunction = [Convert]::ToUInt32($amdPci.function)
    } catch {
        throw 'AMD staging descriptor has an invalid PCI identity.'
    }
    if ($amdPciVendor -ne 0x1002 -or $amdPciDevice -ne 0x744c -or
        $amdPciClass -ne 0x030000 -or
        $amdPciBus -gt 255 -or $amdPciDeviceNumber -gt 31 -or
        $amdPciFunction -gt 7) {
        throw 'AMD staging descriptor PCI identity is not the exact Navi31 1002:744c display function.'
    }
    $amdPrimaryGrant = $amdStaging.mmio_grants[0]
    try {
        $amdPrimaryGrantSlot = [int]$amdPrimaryGrant.slot
        $amdPrimaryGrantBar = [int]$amdPrimaryGrant.bar_index
        $amdPrimaryGrantPages = [Convert]::ToUInt64($amdPrimaryGrant.pages)
    } catch {
        throw 'AMD staging descriptor has an invalid primary MMIO grant.'
    }
    if ($amdPrimaryGrantSlot -ne 1 -or $amdPrimaryGrantBar -ne 5 -or
        $amdPrimaryGrantPages -lt 1 -or $amdPrimaryGrantPages -gt 4096) {
        throw 'AMD staging descriptor must use capability slot 1 for a BAR5 primary MMIO grant.'
    }
    $amdModuleImage = Get-StagedDriverModuleImage `
        -Directory $amdStageDirectory -Staging $amdStaging -Label 'AMD'
    if ([IO.Path]::GetExtension($amdModuleImage.File) -cne '.ko') {
        throw 'AMD staging descriptor must reference a .ko module image.'
    }
    if ($amdStaging.input_module_sha256 -cne $amdModuleImage.Sha256) {
        throw 'AMD staging descriptor module hash does not match module_image.'
    }
    foreach ($artifact in @(
        [pscustomobject]@{ File = $amdStaging.runner_file; Digest = $amdStaging.runner_sha256 },
        [pscustomobject]@{ File = $amdStaging.manifest_file; Digest = $amdStaging.manifest_sha256 },
        [pscustomobject]@{ File = $amdStaging.profile_file; Digest = $amdStaging.profile_sha256 }
    )) {
        $artifactPath = Join-Path $amdStageDirectory $artifact.File
        if (-not (Test-Path -LiteralPath $artifactPath -PathType Leaf)) {
            throw "Staged AMD artifact is missing: $artifactPath"
        }
        $artifactDigest = (Get-FileHash -LiteralPath $artifactPath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($artifactDigest -cne $artifact.Digest) {
            throw "Staged AMD artifact digest mismatch: $artifactPath"
        }
    }
    $amdDeclaredFirmware = @($amdStaging.declared_firmware_names)
    if ($amdDeclaredFirmware.Count -ne $amdStaging.firmware.Count) {
        throw 'AMD staging descriptor firmware inventory does not match declared_firmware_names.'
    }
    $amdFirmwareTotal = 0
    for ($amdFirmwareIndex = 0;
         $amdFirmwareIndex -lt $amdStaging.firmware.Count;
         $amdFirmwareIndex++) {
        $firmware = $amdStaging.firmware[$amdFirmwareIndex]
        try {
            $firmwareId = [Convert]::ToUInt32($firmware.id)
            $firmwareSize = [Convert]::ToUInt64($firmware.size)
            $firmwareSlot = [int]$firmware.slot
        } catch {
            throw 'AMD staging descriptor contains an invalid firmware identity.'
        }
        if ($firmwareId -lt 0x4a000000 -or $firmwareId -gt 0x4affffff -or
            -not $firmwareIds.Add($firmwareId) -or
            [string]$amdDeclaredFirmware[$amdFirmwareIndex] -cne [string]$firmware.name -or
            $firmware.name -notmatch '^[A-Za-z0-9][A-Za-z0-9._/-]{0,126}$' -or
            $firmware.sha256 -cnotmatch '^[0-9a-f]{64}$' -or
            $firmwareSize -lt 1 -or $firmwareSize -gt 64MB -or
            $firmwareSlot -ne (6 + $amdFirmwareIndex) -or
            $firmware.file -cne ('firmware-{0:x8}-{1}.bin' -f $firmwareId, $firmware.sha256)) {
            throw 'AMD staging descriptor contains an invalid, duplicate, or misordered firmware identity.'
        }
        $firmwarePath = Join-Path $amdStageDirectory $firmware.file
        if (-not (Test-Path -LiteralPath $firmwarePath -PathType Leaf)) {
            throw "Staged AMD firmware file is missing: $firmwarePath"
        }
        $actualFirmwareSize = (Get-Item -LiteralPath $firmwarePath).Length
        if ($actualFirmwareSize -ne $firmwareSize) {
            throw "Staged AMD firmware size mismatch: $firmwarePath"
        }
        $firmwareDigest = (Get-FileHash -LiteralPath $firmwarePath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($firmwareDigest -cne $firmware.sha256) {
            throw "Staged AMD firmware digest mismatch: $firmwarePath"
        }
        $amdFirmwareTotal += $firmwareSize
        $amdFirmwareFiles += [pscustomobject]@{
            Path = $firmwarePath
            File = $firmware.file
            Tag = ('firmware:{0:x8}:{1}' -f $firmwareId, $firmware.sha256)
            Name = $firmware.name
            Slot = $firmwareSlot
        }
    }
    if ($amdFirmwareTotal -gt 64MB) {
        throw 'AMD staging descriptor combined firmware exceeds 64 MiB.'
    }
    if ($baseLimineConfig -match '(?m)^\s*module_string:\s*driver:amdgpu-linux-compat-x86_64\s*$' -or
        $baseLimineConfig -match '(?m)^\s*module_string:\s*manifest:driver:amdgpu-linux-compat-x86_64\s*$') {
        throw 'AMD Limine module tags are already present in the base config.'
    }
    $amdModuleLines = @(
        '    module_path: boot():/amdgpu-linux-compat.elf',
        '    module_string: driver:amdgpu-linux-compat-x86_64',
        '    module_path: boot():/amdgpu-linux-compat.manifest',
        '    module_string: manifest:driver:amdgpu-linux-compat-x86_64',
        "    module_path: boot():/$($amdModuleImage.File)",
        "    module_string: $($amdModuleImage.Tag)"
    )
    foreach ($firmware in $amdFirmwareFiles) {
        $amdModuleLines += "    module_path: boot():/$($firmware.File)"
        $amdModuleLines += "    module_string: $($firmware.Tag)"
    }
    $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + ($amdModuleLines -join "`n")
}

$windowsStageWorkspaceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$windowsNativeStageRoot = 'build/windows-native-drivers-x86_64'
$windowsDriverStages = @()
$windowsDriverIds = [System.Collections.Generic.HashSet[uint32]]::new()
$windowsEspFileNames = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)
foreach ($modulePathMatch in [regex]::Matches(
    $baseLimineConfig,
    '(?m)^\s*module_path:\s*boot\(\):/([^\s]+)\s*$')) {
    $null = $windowsEspFileNames.Add([IO.Path]::GetFileName($modulePathMatch.Groups[1].Value))
}
if (Test-Path -LiteralPath $windowsNativeStageRoot -PathType Container) {
    $windowsStageWorkspaceFull = $windowsStageWorkspaceRoot.TrimEnd([char[]]@('\', '/'))
    $windowsStageRootItem = Get-Item -LiteralPath $windowsNativeStageRoot -Force
    if (($windowsStageRootItem.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "Windows driver stage root cannot be a reparse point: $windowsNativeStageRoot"
    }
    $windowsStageRootFull = [IO.Path]::GetFullPath($windowsNativeStageRoot).TrimEnd([char[]]@('\', '/'))
    Assert-NoReparsePointsThroughStagePath `
        -Path $windowsStageRootFull -StopDirectory $windowsStageWorkspaceFull `
        -Label 'Windows driver stage root'
    $windowsStageDescriptors = @(
        Get-ChildItem -LiteralPath $windowsNativeStageRoot `
            -Filter '*.staging.json' -File -Recurse
    )
    foreach ($descriptor in $windowsStageDescriptors) {
        $stageDirectory = [IO.Path]::GetFullPath($descriptor.DirectoryName).TrimEnd([char[]]@('\', '/'))
        $stageRootPrefix = $windowsStageRootFull + [IO.Path]::DirectorySeparatorChar
        if (-not $stageDirectory.StartsWith(
                $stageRootPrefix, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Windows driver staging descriptor is outside its stage root: $($descriptor.FullName)"
        }
        $stageLabel = "Windows driver $($descriptor.BaseName)"
        Assert-NoReparsePointsThroughStagePath `
            -Path $stageDirectory -StopDirectory $windowsStageRootFull `
            -Label "$stageLabel descriptor directory"
        Assert-NoReparsePointsThroughStagePath `
            -Path $descriptor.FullName -StopDirectory $stageDirectory `
            -Label "$stageLabel descriptor"
        try {
            $staging = Get-Content -LiteralPath $descriptor.FullName -Raw |
                ConvertFrom-Json -ErrorAction Stop
        } catch {
            throw "Cannot read $stageLabel descriptor: $($_.Exception.Message)"
        }
        if ($staging.schema -cne 'os-windows-native-driver-staging-v1') {
            throw "$stageLabel descriptor has an unsupported schema."
        }
        if ($staging.target_isa -ceq 'aarch64') { continue }
        if ($staging.target_isa -cne 'x86_64') {
            throw "$stageLabel descriptor has a missing or unsupported target ISA."
        }
        try {
            $driverId = [Convert]::ToUInt32($staging.driver_id)
            $moduleId = [Convert]::ToUInt32($staging.module_image.module_id)
            $moduleSize = [Convert]::ToUInt64($staging.module_image.size)
        } catch {
            throw "$stageLabel descriptor has an invalid driver ID or module image size."
        }
        $moduleImage = $staging.module_image
        $moduleSha256 = [string]$moduleImage.sha256
        $moduleFile = [string]$moduleImage.file
        $moduleImageTag = 'driver-module:{0:x8}:{1}' -f $moduleId, $moduleSha256
        $expectedModuleFile = 'driver-module-{0:x8}-{1}.sys' -f $moduleId, $moduleSha256
        $moduleTag = [string]$staging.module_tag
        $manifestTag = [string]$staging.manifest_tag
        if ($driverId -eq 0 -or $moduleId -ne $driverId -or
            -not $windowsDriverIds.Add($driverId) -or
            $moduleSize -lt 256 -or $moduleSize -gt 64MB -or
            $moduleSha256 -cnotmatch '^[0-9a-f]{64}$' -or
            $moduleFile -cne $expectedModuleFile -or
            [string]$staging.module_image_tag -cne $moduleImageTag -or
            $moduleTag -cnotmatch '^driver:[A-Za-z0-9._-]{1,56}$' -or
            $manifestTag -cne "manifest:$moduleTag") {
            throw "$stageLabel descriptor has an invalid or duplicate driver/module identity."
        }
        foreach ($tag in @($moduleTag, $manifestTag, $moduleImageTag)) {
            $escapedTag = [regex]::Escape($tag)
            if ($baseLimineConfig -match "(?m)^\s*module_string:\s*$escapedTag\s*$") {
                throw "$stageLabel reuses a Limine tag already present in the active config: $tag"
            }
        }
        foreach ($existingModuleTag in [regex]::Matches(
            $baseLimineConfig,
            '(?m)^\s*module_string:\s*driver-module:([0-9a-f]{8}):[0-9a-f]{64}\s*$')) {
            if ([Convert]::ToUInt32($existingModuleTag.Groups[1].Value, 16) -eq $moduleId) {
                throw "$stageLabel reuses driver module ID 0x$('{0:x8}' -f $moduleId) already in the active config."
            }
        }

        $runnerPath = Resolve-StagedDriverArtifact `
            -Directory $stageDirectory -RelativePath ([string]$staging.runner_file) `
            -Label "$stageLabel runner"
        $manifestPath = Resolve-StagedDriverArtifact `
            -Directory $stageDirectory -RelativePath ([string]$staging.manifest_file) `
            -Label "$stageLabel manifest"
        $manifestConfigPath = Resolve-StagedDriverArtifact `
            -Directory $stageDirectory -RelativePath ([string]$staging.manifest_config_file) `
            -Label "$stageLabel manifest config"
        $modulePath = Resolve-StagedDriverArtifact `
            -Directory $stageDirectory -RelativePath $moduleFile -Label "$stageLabel module image"
        $moduleImage = Get-StagedDriverModuleImage `
            -Directory $stageDirectory -Staging $staging -Label $stageLabel
        if ([IO.Path]::GetFullPath($moduleImage.Path) -cne $modulePath) {
            throw "$stageLabel module image path is inconsistent with its staging descriptor."
        }
        $stagingModulePath = Resolve-StagedDriverArtifact `
            -Directory $stageDirectory -RelativePath ([string]$staging.module_image_source) `
            -Label "$stageLabel staging module source"
        if ([IO.Path]::GetFullPath($stagingModulePath) -cne $modulePath) {
            throw "$stageLabel staging module source does not match its .sys artifact."
        }
        foreach ($artifact in @(
            [pscustomobject]@{
                Path = $runnerPath
                Digest = [string]$staging.runner_sha256
                Label = 'runner'
            },
            [pscustomobject]@{
                Path = $manifestPath
                Digest = [string]$staging.manifest_sha256
                Label = 'manifest'
            },
            [pscustomobject]@{
                Path = $manifestConfigPath
                Digest = [string]$staging.manifest_config_sha256
                Label = 'manifest config'
            }
        )) {
            if ($artifact.Digest -cnotmatch '^[0-9a-f]{64}$') {
                throw "$stageLabel $($artifact.Label) digest is missing or malformed."
            }
            $actualDigest = (Get-FileHash -LiteralPath $artifact.Path `
                -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($actualDigest -cne $artifact.Digest) {
                throw "$stageLabel $($artifact.Label) digest mismatch: $($artifact.Path)"
            }
        }
        try {
            $manifestConfig = Get-Content -LiteralPath $manifestConfigPath -Raw |
                ConvertFrom-Json -ErrorAction Stop
        } catch {
            throw "Cannot read $stageLabel manifest config: $($_.Exception.Message)"
        }
        $configModuleSource = [string]$manifestConfig.module_image_source
        $configModulePath = Resolve-StagedDriverArtifact `
            -Directory $stageDirectory -BaseDirectory (Split-Path -Parent $manifestConfigPath) `
            -RelativePath $configModuleSource -Label "$stageLabel manifest module source"
        if ([IO.Path]::GetFullPath($configModulePath) -cne $modulePath -or
            [string]$manifestConfig.module_image_tag -cne $moduleImageTag -or
            [Convert]::ToUInt32($manifestConfig.id) -ne $driverId -or
            [string]$manifestConfig.image_module -cne $moduleTag) {
            throw "$stageLabel manifest config does not match its staged module identity."
        }
        $moduleResources = @($manifestConfig.resources | Where-Object {
            $_.type -eq 'driver_module_image'
        })
        if ($moduleResources.Count -ne 1 -or
            @($moduleResources[0].rights).Count -ne 1 -or
            [string]$moduleResources[0].rights[0] -cne 'read' -or
            [Convert]::ToUInt32($moduleResources[0].module_id) -ne $driverId -or
            [Convert]::ToUInt64($moduleResources[0].size) -ne $moduleSize -or
            [string]$moduleResources[0].sha256 -cne $moduleSha256 -or
            [string]$moduleResources[0].file -cne $moduleFile) {
            throw "$stageLabel manifest resource does not match its external .sys module."
        }
        $runnerFileName = [IO.Path]::GetFileName([string]$staging.runner_file)
        $manifestFileName = [IO.Path]::GetFileName([string]$staging.manifest_file)
        foreach ($fileName in @($runnerFileName, $manifestFileName, $moduleFile)) {
            if ($fileName -cnotmatch '^[A-Za-z0-9._-]+$' -or
                $fileName -in @('.', '..') -or
                -not $windowsEspFileNames.Add($fileName)) {
                throw "$stageLabel contains an invalid or colliding ESP filename: $fileName"
            }
        }
        $moduleLines = @(
            "    module_path: boot():/$runnerFileName",
            "    module_string: $moduleTag",
            "    module_path: boot():/$manifestFileName",
            "    module_string: $manifestTag",
            "    module_path: boot():/$moduleFile",
            "    module_string: $moduleImageTag"
        )
        $baseLimineConfig = $baseLimineConfig.TrimEnd() + "`n" + ($moduleLines -join "`n")
        $windowsDriverStages += [pscustomobject]@{
            Id = $driverId
            ModuleTag = $moduleTag
            ManifestTag = $manifestTag
            ModuleImageTag = $moduleImageTag
            RunnerPath = $runnerPath
            RunnerFileName = $runnerFileName
            ManifestPath = $manifestPath
            ManifestFileName = $manifestFileName
            ManifestConfigPath = $manifestConfigPath
            ManifestConfig = $manifestConfig
            ModulePath = $modulePath
            ModuleFileName = $moduleFile
            ModuleImage = $moduleImage
        }
    }
}

$manifestConfigByImageModule = @{}
$i915ManifestPci = $null
$i915ManifestFirmware = $null
if ($i915Staging) {
    $i915ManifestPci = $i915Staging.pci
    $i915ManifestFirmware = $i915Staging.firmware
}
$nvidiaManifestPci = $null
$nvidiaManifestFirmware = $null
if ($nvidiaStaging) {
    $nvidiaManifestPci = $nvidiaStaging.pci
    $nvidiaManifestFirmware = $nvidiaStaging.firmware
}
$amdManifestPci = $null
$amdManifestFirmware = $null
if ($amdStaging) {
    $amdManifestPci = $amdStaging.pci
    $amdManifestFirmware = $amdStaging.firmware
}
foreach ($configPath in Get-ChildItem -LiteralPath 'config' -Filter 'driver-*.json' -File) {
    try {
        $manifestConfig = Get-Content -LiteralPath $configPath.FullName -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read driver manifest config $($configPath.FullName): $($_.Exception.Message)"
    }
    if (-not $manifestConfig.image_module -or
        $manifestConfigByImageModule.ContainsKey($manifestConfig.image_module)) {
        throw "Driver manifest config has a missing or duplicate image_module: $($configPath.FullName)"
    }
    $manifestConfigByImageModule[$manifestConfig.image_module] = $manifestConfig
}
if ($amdGpuLease) {
    try {
        $amdGpuLeaseManifestConfig = Get-Content -LiteralPath $amdGpuLeaseConfigPath -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read AMD GPU lease manifest config: $($_.Exception.Message)"
    }
    $amdResources = @($amdGpuLeaseManifestConfig.resources)
    if ($amdResources.Count -ne 4) {
        throw 'AMD GPU lease manifest does not contain exactly four resources.'
    }
    $amdPciRights = (@($amdResources[0].rights) | Sort-Object) -join ','
    $amdIpMmioRights = (@($amdResources[1].rights) | Sort-Object) -join ','
    $amdRccMmioRights = (@($amdResources[2].rights) | Sort-Object) -join ','
    $amdBrokerRights = (@($amdResources[3].rights) | Sort-Object) -join ','
    if ([Convert]::ToUInt64($amdGpuLeaseManifestConfig.id) -ne
            [uint64]$amdGpuLeaseManifestId -or
        [string]$amdGpuLeaseManifestConfig.name -cne 'amd-gpu-lease' -or
        [string]$amdGpuLeaseManifestConfig.image_module -cne
            'driver:amd-gpu-lease-x86_64' -or
        [Convert]::ToUInt64($amdGpuLeaseManifestConfig.entry) -ne 4194304 -or
        [Convert]::ToUInt64($amdGpuLeaseManifestConfig.user_stack) -ne 2147483648 -or
        [string]$amdResources[0].type -cne 'pci_match' -or
        $amdPciRights -cne 'dma,read,write' -or
        [Convert]::ToUInt32($amdResources[0].arg0) -ne 0x1002 -or
        ([Convert]::ToUInt32($amdResources[0].arg1) -ne 0x73BF -and
         [Convert]::ToUInt32($amdResources[0].arg1) -ne 0x744C) -or
        [Convert]::ToUInt32($amdResources[0].arg2) -ne 0x030000 -or
        [string]$amdResources[1].type -cne 'mmio_bar' -or
        $amdIpMmioRights -cne 'read' -or
        [Convert]::ToUInt32($amdResources[1].parent_resource) -ne 0 -or
        [Convert]::ToUInt32($amdResources[1].arg0) -ne 5 -or
        [Convert]::ToUInt64($amdResources[1].arg1) -ne 0x5A -or
        [Convert]::ToUInt64($amdResources[1].arg2) -ne 1 -or
        [string]$amdResources[2].type -cne 'mmio_bar' -or
        $amdRccMmioRights -cne 'read' -or
        [Convert]::ToUInt32($amdResources[2].parent_resource) -ne 0 -or
        [Convert]::ToUInt32($amdResources[2].arg0) -ne 5 -or
        [Convert]::ToUInt64($amdResources[2].arg1) -ne 0x3 -or
        [Convert]::ToUInt64($amdResources[2].arg2) -ne 1 -or
        [string]$amdResources[3].type -cne 'mem_broker' -or
        $amdBrokerRights -cne 'write' -or
        [Convert]::ToUInt32($amdResources[3].arg0) -lt 1 -or
        [Convert]::ToUInt32($amdResources[3].arg0) -gt 32768) {
        throw 'AMD GPU lease manifest does not match the audited lease resource shape.'
    }
    Assert-StagedManifestMatchesConfig `
        -Directory $amdGpuLeaseStageDirectory `
        -ConfigPath $amdGpuLeaseConfigPath `
        -ManifestFile $amdGpuLeaseManifestFile `
        -Label 'AMD GPU lease'
    if ($manifestConfigByImageModule.ContainsKey(
            [string]$amdGpuLeaseManifestConfig.image_module)) {
        throw 'AMD GPU lease image_module conflicts with another manifest config.'
    }
    $manifestConfigByImageModule[
        [string]$amdGpuLeaseManifestConfig.image_module] =
        $amdGpuLeaseManifestConfig
}
if ($intelI915GtService) {
    try {
        $intelI915GtServiceManifestConfig = Get-Content `
            -LiteralPath $intelI915GtServiceConfigPath -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read Intel i915 GT service manifest config: $($_.Exception.Message)"
    }
    $intelResources = @($intelI915GtServiceManifestConfig.resources)
    if ($intelResources.Count -ne 4) {
        throw 'Intel i915 GT service manifest must contain exactly four resource slots.'
    }
    $intelPciRights = (@($intelResources[0].rights) | Sort-Object) -join ','
    $intelAckRights = (@($intelResources[1].rights) | Sort-Object) -join ','
    $intelStatusRights = (@($intelResources[2].rights) | Sort-Object) -join ','
    $intelEndpointRights = (@($intelResources[3].rights) | Sort-Object) -join ','
    if ([Convert]::ToUInt64($intelI915GtServiceManifestConfig.id) -ne
            [uint64]$intelI915GtServiceManifestId -or
        [string]$intelI915GtServiceManifestConfig.name -cne
            'intel-i915-gt-service-x86_64' -or
        [string]$intelI915GtServiceManifestConfig.image_module -cne
            'driver:intel-i915-gt-service-x86_64' -or
        [Convert]::ToUInt64($intelI915GtServiceManifestConfig.entry) -ne 4194304 -or
        [Convert]::ToUInt64($intelI915GtServiceManifestConfig.user_stack) -ne 2147483648 -or
        [string]$intelResources[0].type -cne 'pci_match' -or
        $intelPciRights -cne 'read,write' -or
        [Convert]::ToUInt32($intelResources[0].arg0) -ne 0x8086 -or
        [Convert]::ToUInt32($intelResources[0].arg1) -ne 0xA7A8 -or
        [Convert]::ToUInt32($intelResources[0].arg2) -ne 0x030000 -or
        [string]$intelResources[1].type -cne 'mmio_bar' -or
        $intelAckRights -cne 'read' -or
        [Convert]::ToUInt32($intelResources[1].parent_resource) -ne 0 -or
        [Convert]::ToUInt32($intelResources[1].arg0) -ne 0 -or
        [Convert]::ToUInt64($intelResources[1].arg1) -ne 0 -or
        [Convert]::ToUInt64($intelResources[1].arg2) -ne 1 -or
        [string]$intelResources[2].type -cne 'mmio_bar' -or
        $intelStatusRights -cne 'read' -or
        [Convert]::ToUInt32($intelResources[2].parent_resource) -ne 0 -or
        [Convert]::ToUInt32($intelResources[2].arg0) -ne 0 -or
        [Convert]::ToUInt64($intelResources[2].arg1) -ne 2 -or
        [Convert]::ToUInt64($intelResources[2].arg2) -ne 1 -or
        [string]$intelResources[3].type -cne 'endpoint_private' -or
        $intelEndpointRights -cne 'read,write' -or
        [Convert]::ToUInt32($intelResources[3].arg0) -ne 1 -or
        [Convert]::ToUInt32($intelResources[3].arg1) -ne 1) {
        throw 'Intel i915 GT service manifest does not match the exact A7A8 identity, BAR0 page grants, rights, or capability slots.'
    }
    Assert-StagedManifestMatchesConfig `
        -Directory $intelI915GtServiceStageDirectory `
        -ConfigPath $intelI915GtServiceConfigPath `
        -ManifestFile $intelI915GtServiceManifestFile `
        -Label 'Intel i915 GT service'
    if (-not $manifestConfigByImageModule.ContainsKey(
            [string]$intelI915GtServiceManifestConfig.image_module)) {
        throw 'Intel i915 GT service manifest config was not included in the image manifest inventory.'
    }
    foreach ($existingManifest in $manifestConfigByImageModule.Values) {
        if ([string]$existingManifest.image_module -ceq
                [string]$intelI915GtServiceManifestConfig.image_module) {
            continue
        }
        if ([Convert]::ToUInt64($existingManifest.id) -eq
                [uint64]$intelI915GtServiceManifestId) {
            throw ('Intel i915 GT service manifest ID {0} is already used by {1}.' -f
                $intelI915GtServiceManifestId,
                [string]$existingManifest.image_module)
        }
    }
}
foreach ($staged in @(
    [pscustomobject]@{
        Directory = $i915StageDirectory
        Staging = $i915Staging
        ConfigFile = 'i915-linux-compat.manifest.json'
        Label = 'i915'
        Pci = $i915ManifestPci
        Firmware = $i915ManifestFirmware
        Irq = $i915Irq
    },
    [pscustomobject]@{
        Directory = $nvidiaStageDirectory
        Staging = $nvidiaStaging
        ConfigFile = 'nvidia-linux-compat.manifest.json'
        Label = 'NVIDIA'
        Pci = $nvidiaManifestPci
        Firmware = $nvidiaManifestFirmware
        Irq = $nvidiaIrq
    },
    [pscustomobject]@{
        Directory = $amdStageDirectory
        Staging = $amdStaging
        ConfigFile = 'amdgpu-linux-compat.manifest.json'
        Label = 'AMD'
        Pci = $amdManifestPci
        Firmware = $amdManifestFirmware
        Irq = $amdIrq
    }
)) {
    if (-not $staged.Staging) { continue }
    $stageConfigPath = Join-Path $staged.Directory $staged.ConfigFile
    if (-not (Test-Path -LiteralPath $stageConfigPath -PathType Leaf)) {
        throw "Staged manifest configuration is missing: $stageConfigPath"
    }
    try {
        $manifestConfig = Get-Content -LiteralPath $stageConfigPath -Raw |
            ConvertFrom-Json -ErrorAction Stop
    } catch {
        throw "Cannot read staged manifest config: $($_.Exception.Message)"
    }
    Assert-StagedManifestMatchesConfig `
        -Directory $staged.Directory `
        -ConfigPath $stageConfigPath `
        -ManifestFile ([string]$staged.Staging.manifest_file) `
        -Label $staged.Label `
        -Staging $staged.Staging
    if ($manifestConfig.id -ne $staged.Staging.driver_id -or
        $manifestConfig.image_module -ne $staged.Staging.module_tag -or
        $manifestConfigByImageModule.ContainsKey($manifestConfig.image_module)) {
        throw "Staged manifest ID/image tag conflicts with another source: $stageConfigPath"
    }
    $moduleResources = @($manifestConfig.resources | Where-Object {
        $_.type -eq 'driver_module_image'
    })
    if ($moduleResources.Count -ne 1 -or
        [Convert]::ToUInt32($moduleResources[0].module_id) -ne
            [Convert]::ToUInt32($staged.Staging.module_image.module_id) -or
        [Convert]::ToUInt64($moduleResources[0].size) -ne
            [Convert]::ToUInt64($staged.Staging.module_image.size) -or
        [string]$moduleResources[0].sha256 -cne
            [string]$staged.Staging.module_image.sha256 -or
        [string]$moduleResources[0].file -cne
            [string]$staged.Staging.module_image.file) {
        throw "Staged manifest/module image mismatch: $stageConfigPath"
    }
    if (-not $staged.Pci) {
        throw "$($staged.Label) staged descriptor is missing its PCI identity: $stageConfigPath"
    }
    $pciResources = @($manifestConfig.resources | Where-Object {
        $_.type -eq 'pci_match'
    })
    $pciRights = @()
    if ($pciResources.Count -eq 1) {
        $pciRights = @($pciResources[0].rights)
    }
    if ($pciResources.Count -ne 1 -or
        [Convert]::ToUInt32($pciResources[0].arg0) -ne
            [Convert]::ToUInt32($staged.Pci.vendor_id) -or
        [Convert]::ToUInt32($pciResources[0].arg1) -ne
            [Convert]::ToUInt32($staged.Pci.device_id) -or
        [Convert]::ToUInt32($pciResources[0].arg2) -ne 0x030000 -or
        $pciRights.Count -ne 3 -or
        $pciRights -cnotcontains 'read' -or
        $pciRights -cnotcontains 'write' -or
        $pciRights -cnotcontains 'dma') {
        throw "$($staged.Label) staged manifest does not match its selected PCI display device: $stageConfigPath"
    }
    $manifestResources = @($manifestConfig.resources)
    $manifestFirmwareResources = @($manifestResources | Where-Object {
        $_.type -eq 'firmware_blob'
    })
    $stagedFirmware = @($staged.Firmware)
    $stagedGrants = @()
    if ($null -ne $staged.Staging -and $null -ne $staged.Staging.mmio_grants) {
        $stagedGrants = @($staged.Staging.mmio_grants)
    }
    if ($stagedGrants.Count -gt 6) {
        throw "$($staged.Label) staging descriptor declares more than six MMIO grants: $stageConfigPath"
    }
    $grantSlots = [System.Collections.Generic.HashSet[int]]::new()
    $grantBarOffsets = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::Ordinal)
    $grantRanges = @()
    $grantBarRanges = @()
    $grantBarBases = @{}
    for ($grantIndex = 0; $grantIndex -lt $stagedGrants.Count; $grantIndex++) {
        $grant = $stagedGrants[$grantIndex]
        try {
            $grantSlot = [int]$grant.slot
            $grantBar = [int]$grant.bar_index
            $grantOffset = [Convert]::ToUInt64($grant.bar_offset_pages)
            $grantBase = [Convert]::ToUInt64($grant.physical_base)
            $grantPages = [Convert]::ToUInt64($grant.pages)
        } catch {
            throw "$($staged.Label) staging descriptor has an invalid MMIO grant identity: $stageConfigPath"
        }
        $grantBarKey = "$grantBar`:$grantOffset"
        if ($grantSlot -lt 0 -or $grantSlot -ge 32 -or
            $grantBar -lt 0 -or $grantBar -gt 5 -or
            $grantOffset -gt ([UInt64]::MaxValue / 4096) -or
            $grantOffset -gt ([UInt64]::MaxValue - $grantPages) -or
            $grantPages -lt 1 -or $grantPages -gt 4096 -or
            ($grantBase -band 4095) -ne 0 -or
            $grantBase -lt ($grantOffset * 4096) -or
            $grantBase -gt ([UInt64]::MaxValue - $grantPages * 4096) -or
            -not $grantSlots.Add($grantSlot) -or
            -not $grantBarOffsets.Add($grantBarKey)) {
            throw "$($staged.Label) staging descriptor MMIO grants are invalid, duplicate, or aliased: $stageConfigPath"
        }
        $grantBarBase = $grantBase - $grantOffset * 4096
        if ($grantBarBases.ContainsKey($grantBar) -and
            $grantBarBases[$grantBar] -ne $grantBarBase) {
            throw "$($staged.Label) staging descriptor grants for one BAR disagree on the absolute BAR base: $stageConfigPath"
        }
        $grantBarBases[$grantBar] = $grantBarBase
        $grantEnd = $grantBase + $grantPages * 4096
        foreach ($previousRange in $grantRanges) {
            if ($grantBase -lt $previousRange.End -and
                $previousRange.Start -lt $grantEnd) {
                throw "$($staged.Label) staging descriptor MMIO grants overlap: $stageConfigPath"
            }
        }
        $grantBarEnd = $grantOffset + $grantPages
        foreach ($previousBarRange in $grantBarRanges) {
            if ($previousBarRange.Bar -eq $grantBar -and
                $grantOffset -lt $previousBarRange.End -and
                $previousBarRange.Start -lt $grantBarEnd) {
                throw "$($staged.Label) staging descriptor grants for one BAR overlap: $stageConfigPath"
            }
        }
        $grantRanges += [pscustomobject]@{
            Start = $grantBase
            End = $grantEnd
        }
        $grantBarRanges += [pscustomobject]@{
            Bar = $grantBar
            Start = $grantOffset
            End = $grantBarEnd
        }
    }
    $extraGrantCount = [Math]::Max(0, $stagedGrants.Count - 1)
    for ($grantIndex = 0; $grantIndex -lt $stagedGrants.Count; $grantIndex++) {
        $expectedGrantSlot = if ($grantIndex -eq 0) { 1 } else {
            6 + $stagedFirmware.Count + ($grantIndex - 1)
        }
        if ([int]$stagedGrants[$grantIndex].slot -ne $expectedGrantSlot) {
            throw "$($staged.Label) staging descriptor MMIO grant slots do not match the manifest layout: $stageConfigPath"
        }
    }
    # The runner imports fixed resource indices 0..5, firmware starting at 6,
    # and optional additional MMIO grants after the firmware resources. Slot 2
    # is either a legacy INTx capability or an irq_optional no-cap sentinel;
    # both preserve the later capability indices.
    $fixedResourceTypes = @(
        'pci_match',
        'mmio_bar',
        $null,
        'mem_broker',
        'endpoint_private',
        'driver_module_image'
    )
    if ($manifestResources.Count -ne
            (6 + $stagedFirmware.Count + $extraGrantCount)) {
        throw "$($staged.Label) staged manifest must contain six fixed resource slots, one firmware_blob per staged image, and one mmio_bar per additional grant: $stageConfigPath"
    }
    for ($resourceIndex = 0; $resourceIndex -lt $fixedResourceTypes.Count; $resourceIndex++) {
        if ($resourceIndex -eq 2) {
            if ($manifestResources[$resourceIndex].type -notin @(
                    'irq', 'irq_optional')) {
                throw "$($staged.Label) staged manifest resource slot 2 must be irq or irq_optional: $stageConfigPath"
            }
            continue
        }
        if ($manifestResources[$resourceIndex].type -cne $fixedResourceTypes[$resourceIndex]) {
            throw "$($staged.Label) staged manifest resource slot $resourceIndex must be $($fixedResourceTypes[$resourceIndex]): $stageConfigPath"
        }
    }
    $fixedResourceRights = @(
        @('read', 'write', 'dma'),
        @('read', 'write'),
        $null,
        @('write'),
        @('read', 'write'),
        @('read')
    )
    for ($resourceIndex = 0; $resourceIndex -lt $fixedResourceRights.Count; $resourceIndex++) {
        if ($resourceIndex -eq 2) { continue }
        $actualRights = (@($manifestResources[$resourceIndex].rights) |
            Sort-Object) -join ','
        $expectedRights = (@($fixedResourceRights[$resourceIndex]) |
            Sort-Object) -join ','
        if ($actualRights -cne $expectedRights) {
            throw "$($staged.Label) staged manifest resource slot $resourceIndex has unexpected rights: $stageConfigPath"
        }
    }
    $irqResource = $manifestResources[2]
    $irqResourceType = [string]$irqResource.type
    if ($staged.Irq) {
        $expectedIrqType = if ([string]$staged.Irq.mode -ceq 'legacy_intx') {
            'irq'
        } else {
            'irq_optional'
        }
        if ($irqResourceType -cne $expectedIrqType) {
            throw "$($staged.Label) staging IRQ mode does not match manifest resource slot 2: $stageConfigPath"
        }
    }
    if ($irqResourceType -ceq 'irq_optional') {
        $optionalIrqRights = @($irqResource.rights)
        if (($null -ne $irqResource.rights -and
             $optionalIrqRights.Count -ne 0) -or
            [Convert]::ToUInt32($irqResource.parent_resource) -ne 0 -or
            [Convert]::ToUInt64($irqResource.arg0) -ne 0 -or
            [Convert]::ToUInt64($irqResource.arg1) -ne 0 -or
            [Convert]::ToUInt64($irqResource.arg2) -ne 0) {
            throw "$($staged.Label) optional IRQ slot must have zero rights, arguments, and parent: $stageConfigPath"
        }
    } else {
        $actualIrqRights = (@($irqResource.rights) | Sort-Object) -join ','
        if ($actualIrqRights -cne 'write' -or
            [Convert]::ToUInt32($irqResource.parent_resource) -ne 0 -or
            [Convert]::ToUInt64($irqResource.arg1) -ne 0 -or
            [Convert]::ToUInt64($irqResource.arg2) -ne 0) {
            throw "$($staged.Label) legacy IRQ slot has unexpected rights or fields: $stageConfigPath"
        }
        if ($staged.Irq) {
            if ([Convert]::ToUInt32($irqResource.arg0) -ne
                    [Convert]::ToUInt32($staged.Irq.pci_irq_line)) {
                throw "$($staged.Label) staged legacy IRQ line does not match manifest resource slot 2: $stageConfigPath"
            }
        }
    }
    $endpointResource = $manifestResources[4]
    if ([Convert]::ToUInt32($endpointResource.arg0) -ne 1 -or
        [Convert]::ToUInt32($endpointResource.arg1) -ne 3) {
        throw "$($staged.Label) staged manifest endpoint slot must be the orderly-stop/group-exit endpoint: $stageConfigPath"
    }
    if ($stagedGrants.Count -gt 0) {
        $primaryGrant = $stagedGrants[0]
        if ([int]$primaryGrant.slot -ne 1 -or
            [Convert]::ToUInt32($manifestResources[1].arg0) -ne
                [Convert]::ToUInt32($primaryGrant.bar_index) -or
            [Convert]::ToUInt64($manifestResources[1].arg1) -ne
                [Convert]::ToUInt64($primaryGrant.bar_offset_pages) -or
            [Convert]::ToUInt64($manifestResources[1].arg2) -ne
                [Convert]::ToUInt64($primaryGrant.pages)) {
            throw "$($staged.Label) primary MMIO grant does not match manifest slot 1: $stageConfigPath"
        }
    }
    # The staged firmware rows and the manifest's firmware_blob slots must
    # describe the same capability indices; otherwise a stale descriptor can
    # deliver a different payload than the one the runner was built to name.
    if ($stagedFirmware.Count -ne $manifestFirmwareResources.Count) {
        throw "$($staged.Label) staged firmware count does not match the manifest: $stageConfigPath"
    }
    # GPU profiles start firmware capability handles at slot 6. The staged
    # rows must name those exact handles, not merely any firmware_blob
    # resource index, so a stale descriptor cannot silently shift the binding.
    $firmwareSlots = [System.Collections.Generic.HashSet[int]]::new()
    $firmwareIndex = 0
    foreach ($firmware in $stagedFirmware) {
        try {
            $slot = [int]$firmware.slot
            $firmwareId = [Convert]::ToUInt32($firmware.id)
            $firmwareSize = [Convert]::ToUInt64($firmware.size)
        } catch {
            throw "$($staged.Label) staged firmware descriptor has an invalid slot, ID, or size."
        }
        if ($slot -lt 0 -or $slot -ge $manifestResources.Count -or
            $slot -ne (6 + $firmwareIndex) -or
            -not $firmwareSlots.Add($slot)) {
            throw "$($staged.Label) staged firmware slot is out of range, duplicated, or not its manifest resource slot: $stageConfigPath"
        }
        $resource = $manifestResources[$slot]
        if ($resource.type -ne 'firmware_blob' -or
            [Convert]::ToUInt32($resource.firmware_id) -ne $firmwareId -or
            [Convert]::ToUInt64($resource.size_bytes) -ne $firmwareSize) {
            throw "$($staged.Label) staged firmware does not match manifest resource slot ${slot}: $stageConfigPath"
        }
        $firmwareIndex += 1
    }
    for ($extraIndex = 0; $extraIndex -lt $extraGrantCount; $extraIndex++) {
        $grant = $stagedGrants[1 + $extraIndex]
        $resourceIndex = 6 + $stagedFirmware.Count + $extraIndex
        $resource = $manifestResources[$resourceIndex]
        $actualRights = (@($resource.rights) | Sort-Object) -join ','
        if ($resource.type -ne 'mmio_bar' -or
            [Convert]::ToUInt32($resource.parent_resource) -ne 0 -or
            $actualRights -cne 'read,write' -or
            [Convert]::ToUInt32($resource.arg0) -ne
                [Convert]::ToUInt32($grant.bar_index) -or
            [Convert]::ToUInt64($resource.arg1) -ne
                [Convert]::ToUInt64($grant.bar_offset_pages) -or
            [Convert]::ToUInt64($resource.arg2) -ne
                [Convert]::ToUInt64($grant.pages)) {
            throw "$($staged.Label) additional MMIO grant does not match manifest slot ${resourceIndex}: $stageConfigPath"
        }
    }
    $manifestConfigByImageModule[$manifestConfig.image_module] = $manifestConfig
}
foreach ($windowsStage in $windowsDriverStages) {
    $manifestConfig = $windowsStage.ManifestConfig
    if ($manifestConfigByImageModule.ContainsKey($windowsStage.ModuleTag)) {
        throw "Windows driver manifest tag conflicts with another source: $($windowsStage.ModuleTag)"
    }
    $manifestConfigByImageModule[$windowsStage.ModuleTag] = $manifestConfig
}
$driverModuleTagMatches = [regex]::Matches(
    $baseLimineConfig,
    '(?m)^\s*module_string:\s*(driver-module:[^\s]+)\s*$')
foreach ($moduleTagMatch in $driverModuleTagMatches) {
    $moduleTag = $moduleTagMatch.Groups[1].Value
    $parsedModuleTag = [regex]::Match(
        $moduleTag, '^driver-module:([0-9a-f]{8}):([0-9a-f]{64})$')
    if (-not $parsedModuleTag.Success) {
        throw "Limine config has a malformed driver module tag: $moduleTag"
    }
    $moduleId = [Convert]::ToUInt32($parsedModuleTag.Groups[1].Value, 16)
    if ($moduleId -eq 0 -or -not $driverModuleIds.Add($moduleId) -or
        -not $driverModuleTags.Add($moduleTag)) {
        throw "Limine config reuses a driver module ID or tag: $moduleTag"
    }
}
foreach ($modulePathMatch in [regex]::Matches(
    $baseLimineConfig,
    '(?m)^\s*module_path:\s*boot\(\):/([^\s]+)\s*\r?\n\s*module_string:\s*(driver-module:[^\s]+)\s*$')) {
    $moduleFile = $modulePathMatch.Groups[1].Value
    $moduleTag = $modulePathMatch.Groups[2].Value
    if ($driverModuleTagFiles.ContainsKey($moduleTag)) {
        throw "Limine config repeats driver module path tag $moduleTag"
    }
    $driverModuleTagFiles[$moduleTag] = $moduleFile
}
if ($driverModuleTagFiles.Count -ne $driverModuleTags.Count) {
    throw 'Every driver-module tag must have exactly one preceding module_path.'
}
if ($amdGpuLease) {
    $amdManifestId = [Convert]::ToUInt64($amdGpuLeaseManifestConfig.id)
    foreach ($existingManifest in $manifestConfigByImageModule.Values) {
        if ([string]$existingManifest.image_module -ceq
                [string]$amdGpuLeaseManifestConfig.image_module) {
            continue
        }
        if ([Convert]::ToUInt64($existingManifest.id) -eq $amdManifestId) {
            throw ('AMD GPU lease manifest ID {0} is already used by {1}.' -f
                $amdManifestId, [string]$existingManifest.image_module)
        }
    }
}
$manifestIds = [System.Collections.Generic.HashSet[uint64]]::new()
$activeDriverModuleIds = [System.Collections.Generic.HashSet[uint32]]::new()
$activeFirmwareResourceIds = [System.Collections.Generic.HashSet[uint32]]::new()
$activeManifestTags = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::Ordinal)
$manifestConfigScanText = $baseLimineConfig
if ($nvmeQemuTest) {
    $manifestConfigScanText += "`n    module_string: manifest:driver:nvme-read-test`n"
}
foreach ($manifestTag in [regex]::Matches(
    $manifestConfigScanText,
    '(?m)^\s*module_string:\s*manifest:(driver:[A-Za-z0-9._-]{1,56})\s*$')) {
    $imageModule = $manifestTag.Groups[1].Value
    if (-not $activeManifestTags.Add($imageModule)) {
        throw "Limine config repeats driver manifest tag $imageModule"
    }
    if (-not $manifestConfigByImageModule.ContainsKey($imageModule)) {
        throw "No config/staging record provides manifest identity for $imageModule"
    }
    $manifestConfig = $manifestConfigByImageModule[$imageModule]
    $manifestId = [Convert]::ToUInt64($manifestConfig.id)
    if ($manifestId -eq 0 -or -not $manifestIds.Add($manifestId)) {
        throw ('Active driver manifests reuse or invalidate global ID {0} ({1}).' -f $manifestId, $imageModule)
    }
    $moduleResources = @($manifestConfig.resources | Where-Object {
        $_.type -eq 'driver_module_image'
    })
    if ($moduleResources.Count -gt 1) {
        throw "Manifest $imageModule contains multiple driver module image resources."
    }
    foreach ($moduleResource in $moduleResources) {
        $moduleId = [Convert]::ToUInt32($moduleResource.module_id)
        $moduleSize = [Convert]::ToUInt64($moduleResource.size)
        $moduleSha256 = [string]$moduleResource.sha256
        $moduleFile = [string]$moduleResource.file
        $expectedModuleTag = 'driver-module:{0:x8}:{1}' -f $moduleId, $moduleSha256
        $expectedModuleStem = 'driver-module-{0:x8}-{1}' -f $moduleId, $moduleSha256
        if ($moduleId -eq 0 -or $moduleId -ne $manifestId -or
            -not $activeDriverModuleIds.Add($moduleId) -or
            $moduleSize -lt 64 -or $moduleSize -gt 64MB -or
            $moduleSha256 -cnotmatch '^[0-9a-f]{64}$' -or
            ($moduleFile -cne ($expectedModuleStem + '.ko') -and
             $moduleFile -cne ($expectedModuleStem + '.sys')) -or
            -not $driverModuleTags.Contains($expectedModuleTag) -or
            -not $driverModuleTagFiles.ContainsKey($expectedModuleTag) -or
            [string]$driverModuleTagFiles[$expectedModuleTag] -cne $moduleFile) {
            throw "Manifest $imageModule references an invalid or missing driver-module artifact."
        }
    }
    foreach ($resource in $manifestConfig.resources) {
        if ($resource.type -ne 'firmware_blob') { continue }
        $firmwareId = [Convert]::ToUInt32($resource.firmware_id)
        if (-not $activeFirmwareResourceIds.Add($firmwareId)) {
            throw ('Active driver manifests reuse global firmware resource ID 0x{0:x8} ({1}).' -f $firmwareId, $imageModule)
        }
        if (-not $firmwareIds.Contains($firmwareId)) {
            throw ('Manifest {0} requests firmware ID 0x{1:x8} absent from the boot module set.' -f $imageModule, $firmwareId)
        }
    }
}
New-Item -ItemType Directory -Force -Path "$out/user", 'esp/EFI/BOOT' | Out-Null
& node 'scripts/make-fat12-image.js' 'build/fat12-demo.img'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' 'config/driver-uart.json' `
    'build/driver-uart.manifest'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' 'config/driver-ahci-dma-test.json' `
    'build/driver-ahci-dma-test.manifest'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' 'config/driver-cherryusb-host.json' `
    'build/driver-cherryusb-host.manifest'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& 'scripts/build-cherryusb-ring3.ps1'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ($nvmeQemuTest) {
    & node 'scripts/make-driver-manifest.js' 'config/driver-nvme-read-test.json' `
        'build/driver-nvme-read-test.manifest'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

$userFlags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-ffreestanding', '-fno-stack-protector', '-fno-pic',
    '-mcmodel=small', '-mno-red-zone', '-mstackrealign', '-mno-mmx', '-mno-avx',
    '-nostdlib', '-Ikernel/include', '-c')
$userPrograms = @(
    @{ Source = 'kernel/user/user.c'; Name = 'user' },
    @{ Source = 'kernel/user/driver.c'; Name = 'driver' },
    @{ Source = 'kernel/user/ahci_dma_test.c'; Name = 'ahci_dma_test' },
    @{ Source = 'kernel/user/supervisor.c'; Name = 'supervisor' },
    @{ Source = 'kernel/user/driver_control_service.c'; Name = 'driver_control_service' },
    @{ Source = 'kernel/user/linux_smoke.c'; Name = 'linux_smoke' },
    @{ Source = 'kernel/user/linux_exec_child.S'; Name = 'linux_exec_child' }
)
if ($nvmeQemuTest) {
    $userPrograms += @{ Source = 'kernel/user/nvme_read_test.c'; Name = 'nvme_read_test' }
}
foreach ($program in $userPrograms) {
    $object = "$out/user/$($program.Name).o"
    $elf = "$out/user/$($program.Name).elf"
    $binary = "$out/user/$($program.Name).bin"
    $programFlags = $userFlags
    if ($program.Name -eq 'ahci_dma_test' -and
        $env:OS_AHCI_DMA_FAULT_PROBE -eq '1') {
        $programFlags += '-DAHCI_DMA_FAULT_PROBE=1'
    }
    if ($program.Name -eq 'ahci_dma_test' -and
        $env:OS_IO_DIAG -eq '1') {
        $programFlags += '-DAHCI_IO_DIAG=1'
    }
    & $clang @programFlags '-o' $object $program.Source
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $objcopy '-O' 'binary' $elf $binary
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

# Build the restricted driver DBT/SFI, W^X cache, and ELF64 input layer as a
# userland archive. These objects are not loaded at boot or granted authority.
$compatDbtObject = "$out/user/driver_compat_dbt.o"
$compatCacheObject = "$out/user/driver_compat_code_cache.o"
$compatElfLoaderObject = "$out/user/driver_compat_elf64_loader.o"
$compatLinuxShimsObject = "$out/user/driver_compat_linux_shims.o"
$compatLinuxWeakAbsenceObject = "$out/user/driver_compat_linux_weak_absence.o"
$compatSha256Object = "$out/user/driver_compat_sha256.o"
$compatLinuxGroupObject = "$out/user/driver_compat_linux_group.o"
$compatWindowsPeObject = "$out/user/driver_compat_windows_pe.o"
$compatWindowsShimsObject = "$out/user/driver_compat_windows_shims.o"
$compatWindowsModuleObject = "$out/user/driver_compat_windows_module.o"
$compatPeFormatObject = "$out/user/pe_format.o"
$compatStringObject = "$out/user/driver_compat_string.o"
$compatDbtArchive = "$out/driver-compat-dbt.a"
$compatDbtFlags = @('--target=x86_64-unknown-none', '-std=c11', '-O2',
    '-Wall', '-Wextra', '-ffreestanding', '-fno-stack-protector', '-fno-pic',
    '-mno-red-zone', '-mno-mmx', '-mno-avx', '-nostdlib',
    '-Ikernel/include', '-c')
& $clang @compatDbtFlags '-o' $compatDbtObject `
    'kernel/user/driver_compat_dbt.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatCacheObject `
    'kernel/user/driver_compat_code_cache.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatElfLoaderObject `
    'kernel/user/driver_compat_elf64_loader.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatLinuxShimsObject `
    'kernel/user/driver_compat_linux_shims.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatLinuxWeakAbsenceObject `
    'kernel/user/driver_compat_linux_weak_absence.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatSha256Object `
    'kernel/user/driver_compat_sha256.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatLinuxGroupObject `
    'kernel/user/driver_compat_linux_group.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatWindowsPeObject `
    'kernel/user/driver_compat_windows_pe.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatWindowsShimsObject `
    'kernel/user/driver_compat_windows_shims.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatWindowsModuleObject `
    'kernel/user/driver_compat_windows_module.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatPeFormatObject `
    'kernel/src/arch/x86_64/pe_format.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @compatDbtFlags '-o' $compatStringObject 'kernel/src/string.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if (Test-Path -LiteralPath $compatDbtArchive) {
    Remove-Item -LiteralPath $compatDbtArchive
}
& $archiver 'rcs' $compatDbtArchive $compatDbtObject $compatCacheObject `
    $compatElfLoaderObject $compatLinuxShimsObject `
    $compatLinuxWeakAbsenceObject $compatSha256Object $compatLinuxGroupObject `
    $compatWindowsPeObject $compatWindowsShimsObject `
    $compatWindowsModuleObject $compatPeFormatObject $compatStringObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Host 'Built x86-64 driver DBT/SFI, Linux ELF and Windows Native PE image-preparation prototype archive (not boot-loaded).'

$appSetPath = 'build/osapp-image-set-x86_64.json'
& python 'scripts/build-osapp-set.py' --target-isa 'x86_64' `
    --clang $clang --linker $linker --output-dir "$out/user" `
    --catalog 'kernel/include/abi/os_app_catalog_generated.h' `
    --set $appSetPath
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$appSet = Get-Content -LiteralPath $appSetPath -Raw | ConvertFrom-Json

if ($preserveExt2DemoImage) {
    if (-not (Test-Path -LiteralPath 'build/ext2-demo.img' -PathType Leaf)) {
        throw 'OS_PRESERVE_EXT2_DEMO_IMAGE requires an existing source image.'
    }
    Write-Host 'Reusing build/ext2-demo.img without rewriting the source image.'
} else {
    & node 'scripts/make-ext2-image.js' 'build/ext2-demo.img' `
        "$out/user/linux_exec_child.elf" --app-set $appSetPath
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

$peTarget = '--target=x86_64-pc-windows-msvc'
$peSmokeObject = "$out/user/windows_pe_exe_smoke.obj"
$peSmokeImage = "$out/user/windows-pe-smoke.exe"
$peSmokeDllObject = "$out/user/windows_pe_dll_smoke.obj"
$peSmokeDll = "$out/user/windows-pe-smoke-dll.dll"
$peSmokeImportLibrary = "$out/user/windows-pe-smoke-dll.lib"
$kernel32Dll = "$out/user/kernel32.dll"
$kernel32ImportLibrary = "$out/user/kernel32.lib"
$peWin32SmokeObject = "$out/user/windows_pe_win32_smoke.obj"
$peWin32SmokeImage = "$out/user/windows-pe-win32-smoke.exe"
$peMsvcrtSmokeObject = "$out/user/windows_pe_msvcrt_smoke.obj"
$peMsvcrtSmokeImage = "$out/user/windows-pe-msvcrt-smoke.exe"
$peFlags = @($peTarget, '-O2', '-ffreestanding', '-fno-stack-protector',
    '-Ikernel/include', '-c')
& $clang @peFlags '-o' $peSmokeObject 'kernel/user/windows_pe_exe_smoke.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @peFlags '-o' $peWin32SmokeObject `
    'kernel/user/windows_pe_win32_smoke.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @peFlags '-o' $peMsvcrtSmokeObject `
    'kernel/user/windows_pe_msvcrt_smoke.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @peFlags '-o' $peSmokeDllObject 'kernel/user/windows_pe_dll_smoke.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& (Join-Path $llvm 'lld-link.exe') '/dll' '/noentry' '/nodefaultlib' `
    '/machine:x64' '/dynamicbase' '/base:0x1A0000000' `
    '/export:pe_smoke_dll_export_ordinal,@7,NONAME' `
    "/implib:$peSmokeImportLibrary" "/out:$peSmokeDll" $peSmokeDllObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& (Join-Path $llvm 'lld-link.exe') '/dll' '/noentry' '/nodefaultlib' `
    '/machine:x64' '/dynamicbase' '/base:0x1D0000000' `
    "/implib:$kernel32ImportLibrary" "/out:$kernel32Dll" $peSmokeDllObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& 'scripts/build-windows-msvcrt-dll.ps1'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& (Join-Path $llvm 'lld-link.exe') '/entry:pe_msvcrt_smoke_entry' `
    '/subsystem:console' '/nodefaultlib' '/machine:x64' '/dynamicbase' `
    '/base:0x1C0000000' "/out:$peMsvcrtSmokeImage" `
    $peMsvcrtSmokeObject 'build/windows-dll/msvcrt.lib' `
    $kernel32ImportLibrary
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& (Join-Path $llvm 'lld-link.exe') '/entry:pe_win32_smoke_entry' `
    '/subsystem:console' '/nodefaultlib' '/machine:x64' '/dynamicbase' `
    '/base:0x1B0000000' "/out:$peWin32SmokeImage" `
    $peWin32SmokeObject $kernel32ImportLibrary
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& (Join-Path $llvm 'lld-link.exe') '/entry:pe_smoke_entry' `
    '/subsystem:console' '/nodefaultlib' '/machine:x64' '/dynamicbase' `
    '/base:0x180000000' "/out:$peSmokeImage" $peSmokeObject `
    $peSmokeImportLibrary
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$kernelFlags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Wno-missing-braces', '-ffreestanding',
    '-fstack-protector-strong', '-fno-pic', '-mcmodel=kernel', '-mno-red-zone',
    '-mno-mmx', '-mno-sse', '-mno-sse2', '-mno-avx', '-msoft-float',
    '-mgeneral-regs-only', '-nostdlib', '-Ikernel/include', '-Ikernel/src',
    '-Ithird_party/lwip/src/include',
    '-Ikernel/src/net/lwip', '-c')
if ($env:OS_IO_DIAG -eq '1') { $kernelFlags += '-DBLOCK_IO_DIAG=1' }
if ($linuxKoKernelStage1) { $kernelFlags += '-DOS_LINUX_KO_KERNEL_STAGE1=1' }
$sources = @(
    'kernel/src/main.c', 'kernel/src/app_manager.c',
    'kernel/src/process_metrics.c',
    'kernel/src/rng.c', 'kernel/src/stack_guard.c', 'kernel/src/string.c',
    'kernel/src/kprintf.c', 'kernel/src/smp.c'
)
$kernelSourceRoot = [IO.Path]::GetFullPath('kernel/src') + [IO.Path]::DirectorySeparatorChar
foreach ($directory in @('mm', 'sched', 'storage', 'syscall', 'obj', 'iommu',
                         'drivers', 'display', 'input', 'time', 'drm',
                         'arch/x86_64')) {
    $sources += Get-ChildItem "kernel/src/$directory" -File |
        Where-Object { $_.Extension -eq '.c' -or
                       ($directory -eq 'arch/x86_64' -and $_.Extension -eq '.S') } |
        Where-Object { $_.Name -notlike 'lwext4_*.c' -and
                       -not ($directory -eq 'iommu' -and
                             $_.Name -eq 'smmuv3.c') } |
        ForEach-Object FullName
}
$sources += 'kernel/src/net/netdev_endpoint.c'

$kernelObjects = @()
foreach ($source in $sources) {
    $sourcePath = [IO.Path]::GetFullPath($source)
    $relative = $sourcePath.Substring($kernelSourceRoot.Length) -replace '\\', '/'
    $base = [IO.Path]::ChangeExtension($relative, '') -replace '[\\/]', '_'
    $object = Join-Path $out "$base.o"
    $flags = $kernelFlags
    if ($relative -eq 'arch/x86_64/acpica_osl.c' -or
        $relative -eq 'arch/x86_64/acpica_init.c') {
        $flags = $kernelFlags + @('-DACPI_OS_OS', '-DACPI_MACHINE_WIDTH=64',
            '-Ithird_party/acpica/upstream/source/include')
    }
    if ($relative -eq 'arch/x86_64/context.S') {
        $flags = @($kernelFlags | Where-Object {
            $_ -ne '-mno-sse' -and $_ -ne '-mno-sse2' -and
            $_ -ne '-msoft-float' -and $_ -ne '-mgeneral-regs-only'
        }) + '-msse2'
    }
    if ($relative -eq 'main.c' -and $nvmeQemuTest) {
        $flags += '-DOS_NVME_QEMU_TEST=1'
    }
    if (($relative -eq 'main.c' -or $relative -eq 'obj/device.c' -or
         $relative -eq 'iommu/vtd.c') -and
        $windowsStorAhciQemuTest) {
        $flags += '-DOS_WINDOWS_STORAHCI_QEMU_TEST=1'
    }
    if ($relative -eq 'main.c' -and $windowsStorAhciQemuRwTest) {
        $flags += '-DOS_WINDOWS_STORAHCI_QEMU_RW_TEST=1'
    }
    & $clang @flags '-o' $object $source
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $kernelObjects += $object
}

$libfdtFlags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-Wall',
    '-Wextra', '-ffreestanding', '-fno-stack-protector', '-fno-pic',
    '-mcmodel=small', '-mno-mmx', '-mno-avx', '-nostdlib',
    '-DLIBFDT_FREESTANDING', '-Ithird_party/libfdt', '-c')
$libfdtObjects = @()
New-Item -ItemType Directory -Force -Path "$out/libfdt" | Out-Null
foreach ($source in Get-ChildItem 'third_party/libfdt' -Filter '*.c' -File) {
    $object = Join-Path "$out/libfdt" ($source.BaseName + '.o')
    & $clang @libfdtFlags '-o' $object $source.FullName
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $libfdtObjects += $object
}
$libfdtArchive = "$out/libfdt.a"
if (Test-Path $libfdtArchive) { Remove-Item -LiteralPath $libfdtArchive }
& $archiver 'rcs' $libfdtArchive @libfdtObjects
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$fatfsFlags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-Wall',
    '-Wextra', '-ffreestanding', '-fno-stack-protector', '-fno-pic',
    '-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse', '-mno-sse2',
    '-mno-avx', '-msoft-float', '-mgeneral-regs-only', '-nostdlib',
    '-Ithird_party/fatfs/port/include', '-Ithird_party/fatfs/include', '-c')
New-Item -ItemType Directory -Force -Path "$out/fatfs" | Out-Null
$fatfsObject = "$out/fatfs/ff.o"
& $clang @fatfsFlags '-o' $fatfsObject 'third_party/fatfs/ff.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$fatfsUnicodeObject = "$out/fatfs/ffunicode.o"
& $clang @fatfsFlags '-o' $fatfsUnicodeObject 'third_party/fatfs/ffunicode.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$fatfsArchive = "$out/fatfs.a"
if (Test-Path $fatfsArchive) { Remove-Item -LiteralPath $fatfsArchive }
& $archiver 'rcs' $fatfsArchive $fatfsObject $fatfsUnicodeObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$lwipArchive = & 'scripts/build-lwip.ps1' -Arch 'x86_64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$lwext4Archive = & 'scripts/build-lwext4.ps1' -Arch 'x86_64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$cherryusbArchive = & 'scripts/build-cherryusb.ps1' -Arch 'x86_64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& 'scripts/build-acpica.ps1' -Arch 'x86_64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& 'scripts/build-ntoskrnl-round1.ps1'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $linker '-T' 'kernel/linker.ld' '-o' 'esp/kernel.elf' `
    @kernelObjects 'build/x86_64/ntoskrnl-round1-native.o' `
    $libfdtArchive $fatfsArchive $lwipArchive $lwext4Archive `
    $cherryusbArchive 'build/x86_64/acpica.a'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Copy-Item 'bootloader/BOOTX64.EFI' 'esp/EFI/BOOT/BOOTX64.EFI' -Force
Copy-Item 'bootloader/limine.conf' 'esp/limine.conf' -Force
Copy-Item "$out/user/user.elf" 'esp/root.elf' -Force
Copy-Item "$out/user/supervisor.elf" 'esp/supervisor.elf' -Force
Copy-Item "$out/user/driver_control_service.elf" `
    'esp/driver-control-service.elf' -Force
Copy-Item "$out/user/linux_smoke.elf" 'esp/linux-smoke.elf' -Force
foreach ($app in $appSet.applications) {
    Copy-Item -LiteralPath $app.elfPath `
        -Destination (Join-Path 'esp' $app.bootFilename) -Force
}
Copy-Item 'build/fat12-demo.img' 'esp/boot-fat12.img' -Force
Copy-Item 'build/ext2-demo.img' 'esp/boot-ext2.img' -Force
Copy-Item $peSmokeImage 'esp/windows-pe-smoke.exe' -Force
Copy-Item $peSmokeDll 'esp/windows-pe-smoke-dll.dll' -Force
Copy-Item $peWin32SmokeImage 'esp/windows-pe-win32-smoke.exe' -Force
Copy-Item $peMsvcrtSmokeImage 'esp/windows-pe-msvcrt-smoke.exe' -Force
Copy-Item $kernel32Dll 'esp/kernel32.dll' -Force
Copy-Item 'build/windows-dll/msvcrt.dll' 'esp/msvcrt.dll' -Force
Copy-Item "$out/user/driver.elf" 'esp/driver-uart.bin' -Force
Copy-Item 'build/driver-uart.manifest' 'esp/driver-uart.manifest' -Force
Copy-Item "$out/user/ahci_dma_test.elf" 'esp/driver-ahci-dma-test.bin' -Force
Copy-Item 'build/driver-ahci-dma-test.manifest' `
    'esp/driver-ahci-dma-test.manifest' -Force
Copy-Item 'build/cherryusb-ring3-x86_64/driver-cherryusb-host.elf' `
    'esp/driver-cherryusb-host.elf' -Force
Copy-Item 'build/driver-cherryusb-host.manifest' `
    'esp/driver-cherryusb-host.manifest' -Force
if ($gpuPciProbes) {
    Copy-Item 'build/gpu-pci-probes-x86_64/intel-gpu-pci-probe.bin' `
        'esp/intel-gpu-pci-probe.bin' -Force
    Copy-Item 'build/gpu-pci-probes-x86_64/intel-gpu-pci-probe.manifest' `
        'esp/intel-gpu-pci-probe.manifest' -Force
    Copy-Item 'build/gpu-pci-probes-x86_64/nvidia-gpu-pci-probe.bin' `
        'esp/nvidia-gpu-pci-probe.bin' -Force
    Copy-Item 'build/gpu-pci-probes-x86_64/nvidia-gpu-pci-probe.manifest' `
        'esp/nvidia-gpu-pci-probe.manifest' -Force
}
if ($amdGpuLease) {
    Copy-Item -LiteralPath $amdGpuLeaseBinary `
        -Destination 'esp/amd-gpu-lease.bin' -Force
    Copy-Item -LiteralPath $amdGpuLeaseManifestPath `
        -Destination 'esp/amd-gpu-lease.manifest' -Force
}
if ($intelI915GtService) {
    Copy-Item -LiteralPath $intelI915GtServiceElf `
        -Destination 'esp/intel-i915-gt-service.elf' -Force
    Copy-Item -LiteralPath $intelI915GtServiceBinary `
        -Destination 'esp/intel-i915-gt-service.bin' -Force
    Copy-Item -LiteralPath $intelI915GtServiceManifestPath `
        -Destination 'esp/intel-i915-gt-service.manifest' -Force
}
if ($VirtioSound) {
    Copy-Item 'build/virtio-sound-x86_64/virtio-sound-output.elf' `
        'esp/driver-virtio-sound-output.elf' -Force
    Copy-Item 'build/virtio-sound-x86_64/virtio-sound-output.manifest' `
        'esp/driver-virtio-sound-output.manifest' -Force
}
if ($VirtioInput) {
    Copy-Item 'build/virtio-input-x86_64/virtio-input-pointer.elf' `
        'esp/driver-virtio-input-pointer.elf' -Force
    Copy-Item 'build/virtio-input-x86_64/virtio-input-pointer.manifest' `
        'esp/driver-virtio-input-pointer.manifest' -Force
}
if ($i915Staging) {
    Copy-Item -LiteralPath (Join-Path $i915StageDirectory $i915Staging.runner_file) `
        -Destination 'esp/i915-linux-compat.elf' -Force
    Copy-Item -LiteralPath (Join-Path $i915StageDirectory $i915Staging.manifest_file) `
        -Destination 'esp/i915-linux-compat.manifest' -Force
    Copy-Item -LiteralPath $i915ModuleImage.Path `
        -Destination (Join-Path 'esp' $i915ModuleImage.File) -Force
    foreach ($firmware in $i915FirmwareFiles) {
        Copy-Item -LiteralPath $firmware.Path `
            -Destination (Join-Path 'esp' $firmware.File) -Force
    }
}
if ($nvidiaStaging) {
    Copy-Item -LiteralPath (Join-Path $nvidiaStageDirectory $nvidiaStaging.runner_file) `
        -Destination 'esp/nvidia-linux-compat.elf' -Force
    Copy-Item -LiteralPath (Join-Path $nvidiaStageDirectory $nvidiaStaging.manifest_file) `
        -Destination 'esp/nvidia-linux-compat.manifest' -Force
    Copy-Item -LiteralPath $nvidiaModuleImage.Path `
        -Destination (Join-Path 'esp' $nvidiaModuleImage.File) -Force
    foreach ($firmware in $nvidiaFirmwareFiles) {
        Copy-Item -LiteralPath $firmware.Path `
            -Destination (Join-Path 'esp' $firmware.File) -Force
    }
}
if ($amdStaging) {
    Copy-Item -LiteralPath (Join-Path $amdStageDirectory $amdStaging.runner_file) `
        -Destination 'esp/amdgpu-linux-compat.elf' -Force
    Copy-Item -LiteralPath (Join-Path $amdStageDirectory $amdStaging.manifest_file) `
        -Destination 'esp/amdgpu-linux-compat.manifest' -Force
    Copy-Item -LiteralPath $amdModuleImage.Path `
        -Destination (Join-Path 'esp' $amdModuleImage.File) -Force
    foreach ($firmware in $amdFirmwareFiles) {
        Copy-Item -LiteralPath $firmware.Path `
            -Destination (Join-Path 'esp' $firmware.File) -Force
    }
}
foreach ($windowsStage in $windowsDriverStages) {
    Copy-Item -LiteralPath $windowsStage.RunnerPath `
        -Destination (Join-Path 'esp' $windowsStage.RunnerFileName) -Force
    Copy-Item -LiteralPath $windowsStage.ManifestPath `
        -Destination (Join-Path 'esp' $windowsStage.ManifestFileName) -Force
    Copy-Item -LiteralPath $windowsStage.ModulePath `
        -Destination (Join-Path 'esp' $windowsStage.ModuleFileName) -Force
}
if ($nvmeQemuTest) {
    Copy-Item "$out/user/nvme_read_test.elf" 'esp/driver-nvme-read-test.bin' -Force
    Copy-Item 'build/driver-nvme-read-test.manifest' `
        'esp/driver-nvme-read-test.manifest' -Force
}
$limineTemplate = 'build/limine-x86_64-base.conf'
$baseLimineConfig.TrimEnd() + "`n" |
    Set-Content -LiteralPath $limineTemplate -Encoding ascii
$mlibcBuild = 'build/mlibc-x86_64-shared'
$mlibcInclude = 'build/mlibc-x86_64-shared-stage/include'
$mlibcArtifacts = @(
    "$mlibcBuild/ld.so",
    "$mlibcBuild/libc.so",
    "$mlibcBuild/libpthread.so",
    "$mlibcBuild/libm.so",
    "$mlibcInclude/stdio.h"
)
if (($mlibcArtifacts | Where-Object { -not (Test-Path -LiteralPath $_ -PathType Leaf) }).Count -eq 0) {
    & 'scripts/build-mlibc-linux-app.ps1'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & 'scripts/build-cherryusb-posix.ps1' -Architecture 'x86_64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    Copy-Item "$mlibcBuild/ld.so" 'esp/mlibc-ld.so' -Force
    Copy-Item "$mlibcBuild/libc.so" 'esp/mlibc-libc.so' -Force
    Copy-Item "$mlibcBuild/libpthread.so" 'esp/mlibc-libpthread.so' -Force
    Copy-Item "$mlibcBuild/libm.so" 'esp/mlibc-libm.so' -Force
    Copy-Item 'build/mlibc-linux-app.elf' 'esp/mlibc-linux-app.elf' -Force
    $limineTemplate = 'build/limine-x86_64-mlibc.conf'
    $runtimeModules = @(
        '    module_path: boot():/mlibc-ld.so',
        '    module_string: lib:ld.so',
        '    module_path: boot():/mlibc-libc.so',
        '    module_string: lib:libc.so',
        '    module_path: boot():/mlibc-libpthread.so',
        '    module_string: lib:libpthread.so',
        '    module_path: boot():/mlibc-libm.so',
        '    module_string: lib:libm.so',
        '    module_path: boot():/mlibc-linux-app.elf',
        '    module_string: linux:mlibc-app'
    ) -join "`n"
    if ($env:OS_CHERRYUSB_POSIX_QEMU_TEST -eq '1') {
        & 'scripts/build-cherryusb-posix-smoke.ps1'
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        Copy-Item 'build/cherryusb-posix-x86_64-smoke.elf' `
            'esp/cherryusb-posix-smoke.elf' -Force
        $runtimeModules += "`n" + (@(
            '    module_path: boot():/cherryusb-posix-smoke.elf',
            '    module_string: linux:cherryusb-posix-smoke'
        ) -join "`n")
    }
    if ($env:OS_DPDK_EAL_QEMU_TEST -eq '1') {
        $dpdkSmoke = 'build/dpdk-eal-smoke.elf'
        $libdl = "$mlibcBuild/libdl.so"
        if (-not (Test-Path -LiteralPath $dpdkSmoke -PathType Leaf) -or
            -not (Test-Path -LiteralPath $libdl -PathType Leaf)) {
            throw 'OS_DPDK_EAL_QEMU_TEST requires the DPDK smoke ELF and mlibc libdl.so.'
        }
        Copy-Item $dpdkSmoke 'esp/dpdk-eal-smoke.elf' -Force
        Copy-Item $libdl 'esp/mlibc-libdl.so' -Force
        $runtimeModules += "`n" + (@(
            '    module_path: boot():/mlibc-libdl.so',
            '    module_string: lib:libdl.so',
            '    module_path: boot():/dpdk-eal-smoke.elf',
            '    module_string: linux:dpdk-eal-smoke'
        ) -join "`n")
    }
    $baseLimineConfig.TrimEnd() + "`n$runtimeModules`n" |
    Set-Content -LiteralPath $limineTemplate -Encoding ascii
}
if (Test-Path -LiteralPath "$mlibcInclude/stdio.h" -PathType Leaf) {
    & 'scripts/build-dpdk-os-pci.ps1' -Architecture 'x86_64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & 'scripts/build-sdl3.ps1' -Architecture 'x86_64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    if ($env:OS_DPDK_EAL_QEMU_TEST -ne '1' -and -not $windowsStorAhciQemuTest) {
        & 'scripts/build-mesa-demo.ps1' -Architecture 'x86_64' -SkipSdlBuild
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    }
    $sdlDemo = 'build/sdl3-x86_64/os-sdl3-framebuffer-demo.elf'
    if (Test-Path -LiteralPath $sdlDemo -PathType Leaf) {
        Copy-Item $sdlDemo 'esp/os-sdl3-framebuffer-demo.elf' -Force
        Add-Content -LiteralPath $limineTemplate -Value @'
    module_path: boot():/os-sdl3-framebuffer-demo.elf
    module_string: user:os-sdl3-demo
'@ -Encoding ascii
    }
}
if ($env:OS_DPDK_EAL_QEMU_TEST -ne '1' -and -not $windowsStorAhciQemuTest) {
    $mesaDemoDir = 'build/mesa-demo-x86_64'
    $mesaDemo = Join-Path $mesaDemoDir 'os-mesa-egl-demo.elf'
    $mesaRuntimeArtifacts = @(
        $mesaDemo,
        (Join-Path $mesaDemoDir 'lib/libEGL.so.1'),
        (Join-Path $mesaDemoDir 'lib/libgallium-26.3.1.so'),
        "$mlibcBuild/libdl.so",
        "$mlibcBuild/librt.so"
    )
    if (($mesaRuntimeArtifacts | Where-Object {
            -not (Test-Path -LiteralPath $_ -PathType Leaf)
        }).Count -eq 0) {
        Copy-Item $mesaDemo 'esp/os-mesa-egl-demo.elf' -Force
        Copy-Item (Join-Path $mesaDemoDir 'lib/libEGL.so.1') 'esp/mesa-libEGL.so.1' -Force
        Copy-Item (Join-Path $mesaDemoDir 'lib/libgallium-26.3.1.so') `
            'esp/mesa-libgallium-26.3.1.so' -Force
        Copy-Item "$mlibcBuild/libdl.so" 'esp/mlibc-libdl.so' -Force
        Copy-Item "$mlibcBuild/librt.so" 'esp/mlibc-librt.so' -Force
        Add-Content -LiteralPath $limineTemplate -Value @'
    module_path: boot():/mlibc-libdl.so
    module_string: lib:libdl.so
    module_path: boot():/mlibc-librt.so
    module_string: lib:librt.so
    module_path: boot():/mesa-libEGL.so.1
    module_string: lib:libEGL.so.1
    module_path: boot():/mesa-libgallium-26.3.1.so
    module_string: lib:libgallium-26.3.1.so
    module_path: boot():/os-mesa-egl-demo.elf
    module_string: user:os-mesa-demo
'@ -Encoding ascii
    } elseif (Test-Path -LiteralPath $mesaDemo -PathType Leaf) {
        Write-Output 'Mesa demo exists but its complete /lib runtime set is unavailable; skipping boot packaging.'
    }
}
$waylandStage = 'build/wayland-x86_64-stage/usr'
$waylandArchives = @(
    "$waylandStage/lib/libwayland-server.a",
    "$waylandStage/lib/libwayland-client.a",
    "$waylandStage/lib/libwayland-cursor.a",
    "$waylandStage/lib/libwayland-egl.a",
    'build/libffi-x86_64-stage/usr/lib/libffi.a'
)
if (($waylandArchives | Where-Object {
        -not (Test-Path -LiteralPath $_ -PathType Leaf)
    }).Count -ne 0) {
    if (-not (Test-Path -LiteralPath 'build/libffi-x86_64-stage/usr/lib/libffi.a')) {
        & 'scripts/build-libffi.ps1' -Architecture 'x86_64'
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    }
    & 'scripts/build-wayland-libraries.ps1' -Architecture 'x86_64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
if (($mlibcArtifacts | Where-Object {
        -not (Test-Path -LiteralPath $_ -PathType Leaf)
    }).Count -ne 0) {
    throw 'Wayland boot integration requires the staged x86-64 mlibc shared runtime.'
}
& 'scripts/build-wayland-framebuffer-demo.ps1' -Architecture 'x86_64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Copy-Item 'build/os-wayland-framebuffer-demo.elf' `
    'esp/os-wayland-framebuffer-demo.elf' -Force
Copy-Item 'build/os-wayland-framebuffer-demo.elf' `
    'esp/os-wayland-compositor.elf' -Force
Copy-Item 'build/os-wayland-welcome.elf' 'esp/os-wayland-welcome.elf' -Force
Copy-Item 'build/os-wayland-input-method.elf' `
    'esp/os-wayland-input-method.elf' -Force
Add-Content -LiteralPath $limineTemplate -Value @'
    module_path: boot():/os-wayland-framebuffer-demo.elf
    module_string: user:os-wayland-demo
    module_path: boot():/os-wayland-compositor.elf
    module_string: user:os-wayland-compositor
    module_path: boot():/os-wayland-welcome.elf
    module_string: user:os-wayland-welcome
    module_path: boot():/os-wayland-input-method.elf
    module_string: user:os-wayland-input-method
'@ -Encoding ascii
$peLimineTemplate = 'build/limine-x86_64-pe.conf'
$peRuntimeModule = @(
    '    module_path: boot():/windows-pe-smoke.exe',
    '    module_string: windows:pe-smoke',
    '    module_path: boot():/windows-pe-smoke-dll.dll',
    '    module_string: windows:pe-smoke-dll',
    '    module_path: boot():/windows-pe-win32-smoke.exe',
    '    module_string: windows:pe-win32-smoke',
    '    module_path: boot():/kernel32.dll',
    '    module_string: windows:kernel32',
    '    module_path: boot():/msvcrt.dll',
    '    module_string: windows:msvcrt',
    '    module_path: boot():/windows-pe-msvcrt-smoke.exe',
    '    module_string: windows:pe-msvcrt-smoke'
) -join "`n"
$nvmeRuntimeModule = ''
if ($nvmeQemuTest) {
    $nvmeRuntimeModule = @(
        '    module_path: boot():/driver-nvme-read-test.bin',
        '    module_string: driver:nvme-read-test',
        '    module_path: boot():/driver-nvme-read-test.manifest',
        '    module_string: manifest:driver:nvme-read-test'
    ) -join "`n"
}
(Get-Content -LiteralPath $limineTemplate -Raw).TrimEnd() +
    "`n$peRuntimeModule`n$nvmeRuntimeModule`n" |
    Set-Content -LiteralPath $peLimineTemplate -Encoding ascii
$appLimineTemplate = 'build/limine-x86_64-osapps.conf'
& node 'scripts/make-osapp-limine-template.js' $peLimineTemplate `
    $appSetPath $appLimineTemplate
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-limine-config.js' $appLimineTemplate 'esp' `
    'esp/limine.conf'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output 'esp/ assembled from the complete x86-64 build.'
