$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$aarch64CherryUsbEnabled = $env:OS_AARCH64_CHERRYUSB -ne '0'
$aarch64VirtioInputEnabled = $env:OS_AARCH64_VIRTIO_INPUT -eq '1'
$windowsStageWorkspaceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$windowsNativeStageRoot = [IO.Path]::GetFullPath(
    'build/windows-native-drivers-x86_64')
$windowsNativeStages = @()
$windowsStageDriverIds = [System.Collections.Generic.HashSet[uint32]]::new()
$windowsStageModuleTags = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::Ordinal)
$windowsStageManifestTags = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::Ordinal)
$windowsStageOutputNames = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)

function Resolve-WindowsStageFile {
    param(
        [string]$RootDirectory,
        [string]$RelativeToDirectory,
        [string]$RelativePath,
        [string]$Field
    )
    if ([string]::IsNullOrWhiteSpace($RelativePath) -or
        [IO.Path]::IsPathRooted($RelativePath)) {
        throw "Windows driver staging $Field must be a non-empty relative path."
    }
    $trimSeparators = [char[]]@([IO.Path]::DirectorySeparatorChar,
        [IO.Path]::AltDirectorySeparatorChar)
    $rootPath = [IO.Path]::GetFullPath($RootDirectory)
    $rootPath = $rootPath.TrimEnd($trimSeparators)
    $basePath = [IO.Path]::GetFullPath($RelativeToDirectory)
    $candidate = [IO.Path]::GetFullPath((Join-Path $basePath $RelativePath))
    $rootPrefix = $rootPath + [IO.Path]::DirectorySeparatorChar
    if (-not $candidate.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Windows driver staging $Field escapes its staging directory."
    }
    if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
        throw "Windows driver staging $Field is missing: $candidate"
    }
    Assert-WindowsStageNoReparse -RootDirectory $rootPath -Path $candidate
    $candidate
}

function Assert-WindowsStageNoReparse {
    param([string]$RootDirectory, [string]$Path)
    $trimSeparators = [char[]]@([IO.Path]::DirectorySeparatorChar,
        [IO.Path]::AltDirectorySeparatorChar)
    $rootPath = [IO.Path]::GetFullPath($RootDirectory).TrimEnd($trimSeparators)
    $currentPath = [IO.Path]::GetFullPath($Path)
    $rootPrefix = $rootPath + [IO.Path]::DirectorySeparatorChar
    if (-not $currentPath.Equals($rootPath, [StringComparison]::OrdinalIgnoreCase) -and
        -not $currentPath.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Windows driver staging path is outside the expected directory: $currentPath"
    }
    while ($true) {
        $item = Get-Item -LiteralPath $currentPath -Force
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "Windows driver staging refuses a symlink or junction: $currentPath"
        }
        if ($currentPath.Equals($rootPath, [StringComparison]::OrdinalIgnoreCase)) {
            break
        }
        $currentPath = [IO.Path]::GetDirectoryName($currentPath)
        if ([string]::IsNullOrEmpty($currentPath)) {
            throw "Windows driver staging path did not reach its expected directory: $Path"
        }
    }
}

function Assert-WindowsStageDigest {
    param([string]$Path, [string]$Digest, [string]$Field)
    if ($Digest -cnotmatch '^[0-9a-f]{64}$') {
        throw "Windows driver staging $Field has an invalid SHA-256."
    }
    $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -cne $Digest) {
        throw "Windows driver staging $Field SHA-256 mismatch: $Path"
    }
}

function Assert-Aarch64StageRunner {
    param([string]$Path)
    $stream = [IO.File]::OpenRead($Path)
    try {
        $header = New-Object byte[] 20
        if ($stream.Read($header, 0, $header.Length) -ne $header.Length -or
            $header[0] -ne 0x7f -or $header[1] -ne 0x45 -or
            $header[2] -ne 0x4c -or $header[3] -ne 0x46 -or
            $header[4] -ne 2 -or $header[5] -ne 1 -or
            ([uint16]$header[18] + ([uint16]$header[19] -shl 8)) -ne 183) {
            throw "Windows compatibility runner is not an AArch64 ELF: $Path"
        }
    } finally {
        $stream.Dispose()
    }
}

function Copy-VerifiedWindowsStageArtifact {
    param([string]$Source, [string]$FileName, [string]$Digest)
    Assert-WindowsStageDigest -Path $Source -Digest $Digest -Field 'artifact before ESP copy'
    $destination = Join-Path 'esp_aarch64' $FileName
    if (Test-Path -LiteralPath $destination) {
        if (-not (Test-Path -LiteralPath $destination -PathType Leaf)) {
            throw "Windows driver ESP destination is not a file: $destination"
        }
        $existingDigest = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($existingDigest -cne $Digest) {
            throw "Windows driver ESP destination already exists with different content: $destination"
        }
        return
    }
    Copy-Item -LiteralPath $Source -Destination $destination
}

if (Test-Path -LiteralPath $windowsNativeStageRoot -PathType Container) {
    Assert-WindowsStageNoReparse -RootDirectory $windowsStageWorkspaceRoot `
        -Path $windowsNativeStageRoot
    $trimSeparators = [char[]]@([IO.Path]::DirectorySeparatorChar,
        [IO.Path]::AltDirectorySeparatorChar)
    $stageRootPath = $windowsNativeStageRoot.TrimEnd($trimSeparators)
    $stageRootPrefix = $stageRootPath +
        [IO.Path]::DirectorySeparatorChar
    foreach ($descriptorFile in Get-ChildItem -LiteralPath $windowsNativeStageRoot `
                 -Filter '*.staging.json' -File -Recurse) {
        $stageDirectory = [IO.Path]::GetFullPath($descriptorFile.DirectoryName)
        if (-not $stageDirectory.StartsWith($stageRootPrefix,
                [StringComparison]::OrdinalIgnoreCase)) {
            throw "Windows driver staging descriptor is outside the staging root: $($descriptorFile.FullName)"
        }
        Assert-WindowsStageNoReparse -RootDirectory $windowsNativeStageRoot `
            -Path $stageDirectory
        Assert-WindowsStageNoReparse -RootDirectory $windowsStageWorkspaceRoot `
            -Path $descriptorFile.FullName
        try {
            $staging = Get-Content -LiteralPath $descriptorFile.FullName -Raw |
                ConvertFrom-Json -ErrorAction Stop
        } catch {
            throw "Cannot read Windows driver staging descriptor $($descriptorFile.FullName): $($_.Exception.Message)"
        }
        if ($staging.schema -ne 'os-windows-native-driver-staging-v1') {
            throw "Windows driver staging descriptor has an unsupported schema: $($descriptorFile.FullName)"
        }
        if ($staging.target_isa -notin @('x86_64', 'aarch64')) {
            throw "Windows driver staging descriptor has an invalid target_isa: $($descriptorFile.FullName)"
        }
        if ($staging.target_isa -ne 'aarch64') { continue }

        try {
            $driverId = [Convert]::ToUInt32($staging.driver_id)
            $moduleId = [Convert]::ToUInt32($staging.module_image.module_id)
            $moduleSize = [Convert]::ToUInt64($staging.module_image.size)
        } catch {
            throw "Windows driver staging descriptor has an invalid driver ID or module size: $($descriptorFile.FullName)"
        }
        $driverName = [string]$staging.driver_name
        $moduleTag = [string]$staging.module_tag
        $manifestTag = [string]$staging.manifest_tag
        $runnerLeaf = [IO.Path]::GetFileName([string]$staging.runner_file)
        $manifestLeaf = [IO.Path]::GetFileName([string]$staging.manifest_file)
        $configLeaf = [IO.Path]::GetFileName([string]$staging.manifest_config_file)
        $moduleSha = [string]$staging.module_image.sha256
        $moduleFile = [string]$staging.module_image.file
        $expectedModuleFile = 'driver-module-{0:x8}-{1}.sys' -f $moduleId, $moduleSha
        $expectedModuleTag = 'driver-module:{0:x8}:{1}' -f $moduleId, $moduleSha
        if ($driverId -eq 0 -or $moduleId -ne $driverId -or
            $moduleSize -lt 256 -or $moduleSize -gt 64MB -or
            [string]::IsNullOrWhiteSpace($driverName) -or
            [Text.Encoding]::UTF8.GetByteCount($driverName) -ge 32 -or
            $moduleSha -cnotmatch '^[0-9a-f]{64}$' -or
            $moduleFile -cne $expectedModuleFile -or
            [string]$staging.module_image_tag -cne $expectedModuleTag -or
            $moduleTag -cnotmatch '^driver:[A-Za-z0-9._-]{1,56}$' -or
            $manifestTag -cne "manifest:$moduleTag" -or
            $runnerLeaf -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*\.elf$' -or
            $manifestLeaf -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*\.manifest$' -or
            $configLeaf -cne ($manifestLeaf + '.json')) {
            throw "Windows driver staging descriptor has an invalid identity: $($descriptorFile.FullName)"
        }

        $runnerPath = Resolve-WindowsStageFile -RootDirectory $stageDirectory `
            -RelativeToDirectory $stageDirectory -RelativePath ([string]$staging.runner_file) `
            -Field 'runner_file'
        $manifestPath = Resolve-WindowsStageFile -RootDirectory $stageDirectory `
            -RelativeToDirectory $stageDirectory -RelativePath ([string]$staging.manifest_file) `
            -Field 'manifest_file'
        $configPath = Resolve-WindowsStageFile -RootDirectory $stageDirectory `
            -RelativeToDirectory $stageDirectory -RelativePath ([string]$staging.manifest_config_file) `
            -Field 'manifest_config_file'
        $modulePath = Resolve-WindowsStageFile -RootDirectory $stageDirectory `
            -RelativeToDirectory $stageDirectory -RelativePath ([string]$staging.module_image_source) `
            -Field 'module_image_source'
        if ([IO.Path]::GetFileName($modulePath) -cne $expectedModuleFile) {
            throw "Windows driver staging module image path does not match its filename: $modulePath"
        }
        Assert-WindowsStageDigest -Path $modulePath -Digest $moduleSha -Field 'module image'
        if ((Get-Item -LiteralPath $modulePath).Length -ne $moduleSize) {
            throw "Windows driver staging module image size mismatch: $modulePath"
        }

        $runnerSha = [string]$staging.runner_sha256
        $manifestSha = [string]$staging.manifest_sha256
        $configSha = [string]$staging.manifest_config_sha256
        Assert-WindowsStageDigest -Path $runnerPath -Digest $runnerSha -Field 'runner'
        Assert-WindowsStageDigest -Path $manifestPath -Digest $manifestSha -Field 'manifest'
        Assert-WindowsStageDigest -Path $configPath -Digest $configSha -Field 'manifest config'
        Assert-Aarch64StageRunner -Path $runnerPath
        if ((Get-Item -LiteralPath $runnerPath).Length -lt 64 -or
            (Get-Item -LiteralPath $runnerPath).Length -gt 16MB -or
            (Get-Item -LiteralPath $manifestPath).Length -eq 0 -or
            (Get-Item -LiteralPath $manifestPath).Length -gt 1MB -or
            (Get-Item -LiteralPath $configPath).Length -gt 1MB) {
            throw "Windows driver staging runner, manifest, or config size is invalid: $($descriptorFile.FullName)"
        }
        try {
            $manifestConfig = Get-Content -LiteralPath $configPath -Raw |
                ConvertFrom-Json -ErrorAction Stop
        } catch {
            throw "Cannot read staged Windows driver manifest config ${configPath}: $($_.Exception.Message)"
        }
        if ([Convert]::ToUInt32($manifestConfig.id) -ne $driverId -or
            [string]$manifestConfig.name -cne $driverName -or
            [string]$manifestConfig.image_module -cne $moduleTag -or
            [string]$manifestConfig.module_image_tag -cne $expectedModuleTag) {
            throw "Windows driver manifest config does not match its staging descriptor: $configPath"
        }
        $configModulePath = Resolve-WindowsStageFile -RootDirectory $stageDirectory `
            -RelativeToDirectory ([IO.Path]::GetDirectoryName($configPath)) `
            -RelativePath ([string]$manifestConfig.module_image_source) `
            -Field 'manifest config module_image_source'
        if ($configModulePath -cne $modulePath) {
            throw "Windows driver manifest config points to a different module image: $configPath"
        }
        $moduleResources = @($manifestConfig.resources | Where-Object {
            $_.type -eq 'driver_module_image'
        })
        if ($moduleResources.Count -ne 1 -or
            [Convert]::ToUInt32($moduleResources[0].module_id) -ne $moduleId -or
            [Convert]::ToUInt64($moduleResources[0].size) -ne $moduleSize -or
            [string]$moduleResources[0].sha256 -cne $moduleSha -or
            [string]$moduleResources[0].file -cne $expectedModuleFile -or
            @($moduleResources[0].rights).Count -ne 1 -or
            [string]$moduleResources[0].rights[0] -cne 'read') {
            throw "Windows driver manifest module resource does not match its staging descriptor: $configPath"
        }

        foreach ($outputFile in @($runnerPath, $manifestPath, $modulePath)) {
            $outputName = [IO.Path]::GetFileName($outputFile)
            if ($outputName -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$' -or
                -not $windowsStageOutputNames.Add($outputName)) {
                throw "Windows driver staging has an unsafe or duplicate ESP filename: $outputName"
            }
        }
        if (-not $windowsStageDriverIds.Add($driverId) -or
            -not $windowsStageModuleTags.Add($moduleTag) -or
            -not $windowsStageManifestTags.Add($manifestTag)) {
            throw "Windows driver staging reuses a driver ID or boot tag: $($descriptorFile.FullName)"
        }
        $windowsNativeStages += [pscustomobject]@{
            DriverId = $driverId
            StageDirectory = $stageDirectory
            DriverName = $driverName
            ModuleTag = $moduleTag
            ManifestTag = $manifestTag
            ModuleImageTag = $expectedModuleTag
            RunnerPath = $runnerPath
            RunnerFile = [IO.Path]::GetFileName($runnerPath)
            ManifestPath = $manifestPath
            ManifestFile = [IO.Path]::GetFileName($manifestPath)
            ConfigPath = $configPath
            ModulePath = $modulePath
            ModuleFile = $expectedModuleFile
            RunnerSha256 = $runnerSha
            ManifestSha256 = $manifestSha
            ConfigSha256 = $configSha
            ModuleSha256 = $moduleSha
            ManifestConfig = $manifestConfig
        }
    }
}
New-Item -ItemType Directory -Force -Path 'build/aarch64/user', 'esp_aarch64/EFI/BOOT' | Out-Null
$qemu = if ($env:QEMU) { $env:QEMU } else { 'C:\Program Files\qemu\qemu-system-aarch64.exe' }
$qemuDtb = 'build/aarch64/virt.dtb'
$qemuDtbArgs = @(
    '-machine', "virt,gic-version=2,iommu=smmuv3,dumpdtb=$qemuDtb",
    '-cpu', 'cortex-a72', '-m', '512', '-smp', '1', '-display', 'none',
    '-nodefaults', '-netdev', 'user,id=net0',
    '-device', 'virtio-net-device,netdev=net0')
if ($aarch64CherryUsbEnabled) {
    $qemuDtbArgs += @('-device', 'usb-ehci,id=cherryusb-ehci')
}
& $qemu @qemuDtbArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if (-not (Test-Path -LiteralPath $qemuDtb)) {
    throw "QEMU did not generate the required AArch64 DTB at $qemuDtb"
}
& node 'scripts/make-fat12-image.js' 'build/aarch64/fat12-demo.img'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$userFlags = @('--target=aarch64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=small',
    '-nostdlib', '-Ikernel/include', '-c')
& $clang @userFlags '-o' 'build/aarch64/user.o' 'kernel/user/user_aarch64.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user_aarch64.ld' '-o' 'build/aarch64/user.elf' 'build/aarch64/user.o'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' 'build/aarch64/user.elf' 'build/aarch64/user.bin'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @userFlags '-o' 'build/aarch64/user/supervisor.o' `
    'kernel/user/supervisor.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user_aarch64.ld' `
    '-o' 'build/aarch64/user/supervisor.elf' `
    'build/aarch64/user/supervisor.o'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @userFlags '-o' 'build/aarch64/user/driver_control_service.o' `
    'kernel/user/driver_control_service.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user_aarch64.ld' `
    '-o' 'build/aarch64/user/driver_control_service.elf' `
    'build/aarch64/user/driver_control_service.o'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# Build the portable x86-64 guest interpreter for AArch64 hosts. The current
# native x86-64 block emitter is disabled on AArch64; unsupported native blocks
# remain on the software interpreter path.
$compatDbtObject = 'build/aarch64/user/driver_compat_dbt.o'
$compatCacheObject = 'build/aarch64/user/driver_compat_code_cache.o'
$compatElfLoaderObject = 'build/aarch64/user/driver_compat_elf64_loader.o'
$compatLinuxShimsObject = 'build/aarch64/user/driver_compat_linux_shims.o'
$compatLinuxWeakAbsenceObject = 'build/aarch64/user/driver_compat_linux_weak_absence.o'
$compatSha256Object = 'build/aarch64/user/driver_compat_sha256.o'
$compatLinuxGroupObject = 'build/aarch64/user/driver_compat_linux_group.o'
$compatWindowsPeObject = 'build/aarch64/user/driver_compat_windows_pe.o'
$compatWindowsShimsObject = 'build/aarch64/user/driver_compat_windows_shims.o'
$compatWindowsModuleObject = 'build/aarch64/user/driver_compat_windows_module.o'
$compatPeFormatObject = 'build/aarch64/user/pe_format.o'
$compatStringObject = 'build/aarch64/user/driver_compat_string.o'
$compatDbtArchive = 'build/aarch64/driver-compat-dbt.a'
$compatDbtFlags = @('--target=aarch64-unknown-none', '-std=c11', '-O2',
    '-Wall', '-Wextra', '-ffreestanding', '-fno-stack-protector', '-fno-pic',
    '-nostdlib', '-Ikernel/include', '-c')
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
Write-Output 'Built AArch64-host x86-64 guest interpreter with Linux ELF and Windows Native PE image-preparation prototypes (not boot-loaded).'

$appSetPath = 'build/osapp-image-set-aarch64.json'
& python 'scripts/build-osapp-set.py' --target-isa 'aarch64' `
    --clang $clang --linker $linker --output-dir 'build/aarch64' `
    --catalog 'kernel/include/abi/os_app_catalog_generated.h' `
    --set $appSetPath
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$appSet = Get-Content -LiteralPath $appSetPath -Raw | ConvertFrom-Json

& $clang @userFlags '-o' 'build/aarch64/linux_aarch64_smoke.o' `
    'kernel/user/linux_aarch64_smoke.S'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user_aarch64.ld' `
    '-o' 'build/aarch64/linux_aarch64_smoke.elf' `
    'build/aarch64/linux_aarch64_smoke.o'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang @userFlags '-o' 'build/aarch64/linux_aarch64_exec_child.o' `
    'kernel/user/linux_aarch64_exec_child.S'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user_aarch64.ld' `
    '-o' 'build/aarch64/linux_aarch64_exec_child.elf' `
    'build/aarch64/linux_aarch64_exec_child.o'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-ext2-image.js' 'build/aarch64/ext2-demo.img' `
    'build/aarch64/linux_aarch64_exec_child.elf' `
    --app-set $appSetPath
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$mlibcInclude = 'build/mlibc-aarch64-shared-stage/include'
$dpdkOSPciHeaders = Test-Path -LiteralPath "$mlibcInclude/stdio.h" -PathType Leaf
if ($dpdkOSPciHeaders) {
    & 'scripts/build-dpdk-os-pci.ps1' -Architecture 'aarch64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
$mlibcStaticDir = 'build/mlibc-aarch64-libc'
$mlibcAarch64DynamicDir = 'build/mlibc-aarch64-shared'
$mlibcAarch64SourceDir = 'build/mlibc-aarch64-source'
$mlibcAarch64DynamicSysdeps = Join-Path $mlibcAarch64DynamicDir 'sysdeps/linux'
if ((Test-Path (Join-Path $mlibcAarch64SourceDir 'options/rtld/generic/main.cpp')) -and
    (Test-Path (Join-Path $mlibcAarch64DynamicDir 'build.ninja'))) {
    Copy-Item 'third_party/mlibc/options/rtld/generic/main.cpp' `
        (Join-Path $mlibcAarch64SourceDir 'options/rtld/generic/main.cpp') -Force
    $ninja = Get-Command 'ninja.exe' -ErrorAction SilentlyContinue
    if (-not $ninja) { throw 'ninja.exe is required to rebuild the patched AArch64 mlibc loader.' }
    & $ninja.Source '-C' $mlibcAarch64DynamicDir 'ld.so'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
$mlibcAarch64Dynamic = (Test-Path (Join-Path $mlibcAarch64DynamicDir 'ld.so')) -and
    (Test-Path (Join-Path $mlibcAarch64DynamicDir 'libc.so')) -and
    (Test-Path (Join-Path $mlibcAarch64DynamicDir 'libpthread.so')) -and
    (Test-Path (Join-Path $mlibcAarch64DynamicDir 'libm.so')) -and
    (Test-Path "$mlibcInclude/unistd.h")
$libgcc = 'build/libgcc-aarch64-root/usr/lib/gcc-cross/aarch64-linux-gnu/14/libgcc.a'
$mlibcSysdeps = Join-Path $mlibcStaticDir 'sysdeps/linux'
$mlibcAarch64StaticSmoke = (Test-Path "$mlibcInclude/stdio.h") -and
    (Test-Path "$mlibcStaticDir/libc.a") -and
    (Test-Path "$mlibcSysdeps/crt1.o") -and (Test-Path $libgcc)
if ($mlibcAarch64StaticSmoke) {
    & $clang '--target=aarch64-unknown-linux-gnu' '-std=c11' '-O2' `
        '-ffreestanding' '-fno-stack-protector' '-nostdinc' `
        '-isystem' $mlibcInclude '-c' `
        'kernel/user/linux_mlibc_aarch64_static_smoke.c' `
        '-o' 'build/aarch64/mlibc_aarch64_static_smoke.o'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $clang '--target=aarch64-unknown-linux-gnu' '-fuse-ld=lld' `
        '-nostdlib' '-static' '-Wl,-e,_start' `
        (Join-Path $mlibcSysdeps 'crt1.o') `
        (Join-Path $mlibcSysdeps 'crti.o') `
        'build/aarch64/mlibc_aarch64_static_smoke.o' `
        "-L$mlibcStaticDir" '-lc' '-lm' '-lpthread' '-ldl' '-lrt' `
        '-lutil' '-lresolv' '-lssp_nonshared' $libgcc `
        (Join-Path $mlibcSysdeps 'crtn.o') `
        '-o' 'build/aarch64/mlibc_aarch64_static_smoke.elf'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    Write-Output 'built static AArch64 mlibc TLS smoke ELF'
} else {
    Write-Output 'AArch64 mlibc static smoke skipped (cross libc/libgcc artifacts missing)'
}
if ($mlibcAarch64Dynamic) {
    & $clang '--target=aarch64-unknown-linux-gnu' '-std=c11' '-O2' `
        '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
        '-isystem' $mlibcInclude '-c' `
        'kernel/user/linux_mlibc_aarch64_dynamic_smoke.c' `
        '-o' 'build/aarch64/mlibc_aarch64_dynamic_smoke.o'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $clang '--target=aarch64-unknown-linux-gnu' '-fuse-ld=lld' `
        '-nostdlib' '-pie' '-Wl,-e,_start' `
        '-Wl,--dynamic-linker,/lib/ld.so' '-Wl,-z,now' '-Wl,-rpath,/lib' `
        (Join-Path $mlibcAarch64DynamicSysdeps 'Scrt1.o') `
        (Join-Path $mlibcAarch64DynamicSysdeps 'crti.o') `
        'build/aarch64/mlibc_aarch64_dynamic_smoke.o' `
        "-L$mlibcAarch64DynamicDir" '-lc' '-lpthread' `
        (Join-Path $mlibcAarch64DynamicSysdeps 'crtn.o') `
        '-o' 'build/aarch64/mlibc_aarch64_dynamic_smoke.elf'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    Write-Output 'built dynamic AArch64 mlibc ELF smoke'
}
$mlibcAarch64NetworkSmoke = $false
if ($mlibcAarch64Dynamic) {
    & 'scripts/build-mlibc-linux-app.ps1' -Architecture 'aarch64' `
        -MlibcBuildDir $mlibcAarch64DynamicDir `
        -MlibcIncludeDir $mlibcInclude `
        -Output 'build/aarch64/mlibc_aarch64_network_smoke.elf'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $mlibcAarch64NetworkSmoke = $true
}
$mlibcAarch64SdlDemo = $false
if (Test-Path -LiteralPath "$mlibcInclude/pthread.h" -PathType Leaf) {
    & 'scripts/build-cherryusb-posix.ps1' -Architecture 'aarch64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & 'scripts/build-sdl3.ps1' -Architecture 'aarch64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & 'scripts/build-mesa-demo.ps1' -Architecture 'aarch64' -SkipSdlBuild
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $mlibcAarch64SdlDemo = Test-Path -LiteralPath `
        'build/sdl3-aarch64/os-sdl3-framebuffer-demo.elf' -PathType Leaf
}
$mesaAarch64DemoDir = 'build/mesa-demo-aarch64'
$mesaAarch64Runtime = @(
    (Join-Path $mesaAarch64DemoDir 'os-mesa-egl-demo.elf'),
    (Join-Path $mesaAarch64DemoDir 'lib/libEGL.so.1'),
    (Join-Path $mesaAarch64DemoDir 'lib/libgallium-26.3.1.so'),
    (Join-Path $mlibcAarch64DynamicDir 'libdl.so'),
    (Join-Path $mlibcAarch64DynamicDir 'librt.so')
)
$mlibcAarch64MesaDemo = $mlibcAarch64Dynamic -and
    (($mesaAarch64Runtime | Where-Object {
        -not (Test-Path -LiteralPath $_ -PathType Leaf)
    }).Count -eq 0)
$mlibcAarch64WaylandDemo = $mlibcAarch64Dynamic
if ($mlibcAarch64WaylandDemo) {
    $waylandStage = 'build/wayland-aarch64-stage/usr'
    $waylandArchives = @(
        "$waylandStage/lib/libwayland-server.a",
        "$waylandStage/lib/libwayland-client.a",
        "$waylandStage/lib/libwayland-cursor.a",
        "$waylandStage/lib/libwayland-egl.a",
        'build/libffi-aarch64-stage/usr/lib/libffi.a'
    )
    if (($waylandArchives | Where-Object {
            -not (Test-Path -LiteralPath $_ -PathType Leaf)
        }).Count -ne 0) {
        if (-not (Test-Path -LiteralPath 'build/libffi-aarch64-stage/usr/lib/libffi.a')) {
            & 'scripts/build-libffi.ps1' -Architecture 'aarch64'
            if ($LASTEXITCODE) { exit $LASTEXITCODE }
        }
        & 'scripts/build-wayland-libraries.ps1' -Architecture 'aarch64'
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    }
    & 'scripts/build-wayland-framebuffer-demo.ps1' -Architecture 'aarch64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
} else {
    Write-Output 'Wayland demo skipped: AArch64 mlibc shared runtime is unavailable.'
}

& $clang @userFlags '-o' 'build/aarch64/pl031_driver.o' `
    'kernel/user/pl031_driver_aarch64.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user_aarch64.ld' `
    '-o' 'build/aarch64/pl031_driver.elf' 'build/aarch64/pl031_driver.o'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' '--arch' 'aarch64' `
    'config/driver-pl031-aarch64.json' 'build/aarch64/driver-pl031.manifest'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @userFlags '-mgeneral-regs-only' `
    '-o' 'build/aarch64/nvme_block_aarch64.o' `
    'kernel/user/nvme_block_aarch64.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user_aarch64.ld' `
    '-o' 'build/aarch64/nvme_block_aarch64.elf' `
    'build/aarch64/nvme_block_aarch64.o'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' '--arch' 'aarch64' `
    'config/driver-nvme-block-aarch64.json' `
    'build/aarch64/driver-nvme-block-aarch64.manifest'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' '--arch' 'aarch64' `
    'config/driver-cherryusb-host-aarch64.json' `
    'build/aarch64/driver-cherryusb-host.manifest'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& 'scripts/build-cherryusb-ring3.ps1' -Architecture 'aarch64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ($aarch64VirtioInputEnabled) {
    & 'scripts/build-virtio-input-driver.ps1' -Architecture 'aarch64'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

$sources = @(
    'kernel/src/main_aarch64.c', 'kernel/src/app_manager.c',
    'kernel/src/process_metrics.c',
    'kernel/src/rng.c', 'kernel/src/stack_guard.c',
    'kernel/src/iommu/smmuv3.c',
    'kernel/src/display/framebuffer.c',
    'kernel/src/input/keyboard.c',
    'kernel/src/arch/aarch64/acpi_tables.c',
    'kernel/src/arch/aarch64/acpica_osl.c',
    'kernel/src/arch/aarch64/acpica_init.c',
    'kernel/src/arch/aarch64/fdt.c',
    'kernel/src/arch/aarch64/pci.c',
    'kernel/src/string.c', 'kernel/src/kprintf.c',
    'kernel/src/mm/pmm.c', 'kernel/src/mm/kmalloc.c',
    'kernel/src/arch/aarch64/vmm.c', 'kernel/src/arch/aarch64/smp.c',
    'kernel/src/arch/aarch64/smp_ap.S',
    'kernel/src/arch/aarch64/serial.c', 'kernel/src/arch/aarch64/platform.c',
    'kernel/src/time/clock.c',
    'kernel/src/drivers/firmware.c',
    'kernel/src/drivers/manager_aarch64.c',
    'kernel/src/sched/sched.c', 'kernel/src/sched/smp_progress_selftest.c',
    'kernel/src/sched/process_metrics_selftest.c',
    'kernel/src/syscall/syscall.c',
    'kernel/src/obj/cap.c', 'kernel/src/obj/endpoint.c', 'kernel/src/obj/memobj.c',
    'kernel/src/obj/addrspace.c',
    'kernel/src/obj/device.c', 'kernel/src/obj/mmio.c',
    'kernel/src/storage/block.c', 'kernel/src/storage/bootdisk.c',
    'kernel/src/storage/fatfs_diskio.c',
    'kernel/src/storage/fatfs_mount.c', 'kernel/src/storage/fatfs_sync.c',
    'kernel/src/storage/module_vfs.c',
    'kernel/src/storage/null_vfs.c',
    'kernel/src/storage/tmpfs_vfs.c',
    'kernel/src/storage/vfs.c',
    'kernel/src/storage/session_credential.c',
    'kernel/src/storage/user_account.c',
    'kernel/src/storage/system_boot.c',
    'kernel/src/arch/aarch64/power.c',
    'kernel/src/storage/storage_smp_selftest.c',
    'kernel/src/storage/fatfs_vfs.c',
    'kernel/src/net/netdev_endpoint.c',
    'kernel/src/arch/aarch64/context.S'
)
$objects = @()
$libfdtDir = 'build/aarch64/libfdt'
New-Item -ItemType Directory -Force -Path $libfdtDir | Out-Null
$libfdtFlags = @('--target=aarch64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mgeneral-regs-only',
    '-DLIBFDT_FREESTANDING', '-Ithird_party/libfdt', '-c')
$libfdtObjects = @()
foreach ($source in Get-ChildItem 'third_party/libfdt' -Filter '*.c' -File) {
    $object = Join-Path $libfdtDir ($source.BaseName + '.o')
    & $clang @libfdtFlags '-o' $object $source.FullName
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $libfdtObjects += $object
}
$libfdtArchive = 'build/aarch64/libfdt.a'
if (Test-Path $libfdtArchive) { Remove-Item -LiteralPath $libfdtArchive }
& $archiver 'rcs' $libfdtArchive @libfdtObjects
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$fatfsDir = 'build/aarch64/fatfs'
New-Item -ItemType Directory -Force -Path $fatfsDir | Out-Null
$fatfsObject = Join-Path $fatfsDir 'ff.o'
$fatfsFlags = @('--target=aarch64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=large',
    '-mgeneral-regs-only', '-nostdlib', '-Ithird_party/fatfs/port/include',
    '-Ithird_party/fatfs/include', '-c')
& $clang @fatfsFlags '-o' $fatfsObject 'third_party/fatfs/ff.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$fatfsUnicodeObject = Join-Path $fatfsDir 'ffunicode.o'
& $clang @fatfsFlags '-o' $fatfsUnicodeObject 'third_party/fatfs/ffunicode.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$fatfsArchive = 'build/aarch64/fatfs.a'
if (Test-Path $fatfsArchive) { Remove-Item -LiteralPath $fatfsArchive }
& $archiver 'rcs' $fatfsArchive $fatfsObject $fatfsUnicodeObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$lwipArchive = & 'scripts/build-lwip.ps1' -Arch 'aarch64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$lwext4Archive = & 'scripts/build-lwext4.ps1' -Arch 'aarch64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$cherryusbArchive = & 'scripts/build-cherryusb.ps1' -Arch 'aarch64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$acpicaArchive = & 'scripts/build-acpica.ps1' -Arch 'aarch64'
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$kernelFlags = @('--target=aarch64-unknown-none', '-std=c11', '-O2', '-g', '-Wall', '-Wextra', '-Wno-missing-braces',
    '-ffreestanding', '-fstack-protector-strong', '-fno-pic', '-mcmodel=large',
    '-DLIBFDT_FREESTANDING', '-Ithird_party/libfdt',
    '-mgeneral-regs-only', '-nostdlib', '-Ikernel/include', '-Ikernel/src', '-Ithird_party/lwip/src/include',
    '-Ikernel/src/net/lwip', '-c')
foreach ($source in $sources) {
    $base = [IO.Path]::GetFileNameWithoutExtension($source)
    $object = "build/aarch64/$base.o"
    if ($source -eq 'kernel/src/arch/aarch64/context.S') {
        $assemblyFlags = @($kernelFlags | Where-Object { $_ -ne '-mgeneral-regs-only' })
        $assemblyFlags += '-march=armv8-a+fp'
        & $clang @assemblyFlags '-o' $object $source
    } elseif ($source -eq 'kernel/src/arch/aarch64/acpica_osl.c' -or
              $source -eq 'kernel/src/arch/aarch64/acpica_init.c') {
        $acpicaFlags = $kernelFlags + @('-DACPI_OS_OS', '-DACPI_MACHINE_WIDTH=64',
            '-Wno-unused-parameter',
            '-Ithird_party/acpica/upstream/source/include')
        & $clang @acpicaFlags '-o' $object $source
    } else {
        & $clang @kernelFlags '-o' $object $source
    }
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}
& $linker '-T' 'kernel/linker_aarch64.ld' '-o' 'esp_aarch64/kernel.elf' `
    @objects $libfdtArchive $fatfsArchive $lwipArchive $lwext4Archive `
    $cherryusbArchive $acpicaArchive
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Copy-Item 'bootloader/BOOTAA64.EFI' 'esp_aarch64/EFI/BOOT/BOOTAA64.EFI' -Force
Copy-Item 'bootloader/limine-aarch64.conf' 'esp_aarch64/limine.conf' -Force
Copy-Item $qemuDtb 'esp_aarch64/virt.dtb' -Force
Copy-Item 'build/aarch64/user.bin' 'esp_aarch64/root-aarch64.bin' -Force
Copy-Item 'build/aarch64/user/supervisor.elf' `
    'esp_aarch64/supervisor-aarch64.elf' -Force
Copy-Item 'build/aarch64/user/driver_control_service.elf' `
    'esp_aarch64/driver-control-service-aarch64.elf' -Force
Copy-Item 'build/aarch64/linux_aarch64_smoke.elf' `
    'esp_aarch64/linux-aarch64-smoke.elf' -Force
foreach ($app in $appSet.applications) {
    Copy-Item -LiteralPath $app.elfPath `
        -Destination (Join-Path 'esp_aarch64' $app.bootFilename) -Force
}
if ($mlibcAarch64StaticSmoke) {
    Copy-Item 'build/aarch64/mlibc_aarch64_static_smoke.elf' `
        'esp_aarch64/mlibc-aarch64-static-smoke.elf' -Force
}
if ($mlibcAarch64Dynamic) {
    Copy-Item (Join-Path $mlibcAarch64DynamicDir 'ld.so') `
        'esp_aarch64/mlibc-ld-aarch64.so' -Force
    Copy-Item (Join-Path $mlibcAarch64DynamicDir 'libc.so') `
        'esp_aarch64/mlibc-libc-aarch64.so' -Force
    Copy-Item (Join-Path $mlibcAarch64DynamicDir 'libpthread.so') `
        'esp_aarch64/mlibc-libpthread-aarch64.so' -Force
    Copy-Item (Join-Path $mlibcAarch64DynamicDir 'libm.so') `
        'esp_aarch64/mlibc-libm-aarch64.so' -Force
    Copy-Item 'build/aarch64/mlibc_aarch64_dynamic_smoke.elf' `
        'esp_aarch64/mlibc-aarch64-dynamic-smoke.elf' -Force
}
if ($mlibcAarch64SdlDemo) {
    Copy-Item 'build/sdl3-aarch64/os-sdl3-framebuffer-demo.elf' `
        'esp_aarch64/os-sdl3-framebuffer-demo.elf' -Force
}
if ($mlibcAarch64MesaDemo) {
    Copy-Item (Join-Path $mesaAarch64DemoDir 'os-mesa-egl-demo.elf') `
        'esp_aarch64/os-mesa-egl-demo.elf' -Force
    Copy-Item (Join-Path $mesaAarch64DemoDir 'lib/libEGL.so.1') `
        'esp_aarch64/mesa-libEGL.so.1' -Force
    Copy-Item (Join-Path $mesaAarch64DemoDir 'lib/libgallium-26.3.1.so') `
        'esp_aarch64/mesa-libgallium-26.3.1.so' -Force
    Copy-Item (Join-Path $mlibcAarch64DynamicDir 'libdl.so') `
        'esp_aarch64/mlibc-libdl-aarch64.so' -Force
    Copy-Item (Join-Path $mlibcAarch64DynamicDir 'librt.so') `
        'esp_aarch64/mlibc-librt-aarch64.so' -Force
}
if ($mlibcAarch64NetworkSmoke) {
    Copy-Item 'build/aarch64/mlibc_aarch64_network_smoke.elf' `
        'esp_aarch64/mlibc-aarch64-network-smoke.elf' -Force
}
if ($mlibcAarch64WaylandDemo) {
    Copy-Item 'build/aarch64/os-wayland-framebuffer-demo.elf' `
        'esp_aarch64/os-wayland-framebuffer-demo.elf' -Force
    Copy-Item 'build/aarch64/os-wayland-framebuffer-demo.elf' `
        'esp_aarch64/os-wayland-compositor.elf' -Force
    Copy-Item 'build/aarch64/os-wayland-welcome.elf' `
        'esp_aarch64/os-wayland-welcome.elf' -Force
    Copy-Item 'build/aarch64/os-wayland-input-method.elf' `
        'esp_aarch64/os-wayland-input-method.elf' -Force
}
Copy-Item 'build/aarch64/fat12-demo.img' 'esp_aarch64/boot-fat12.img' -Force
Copy-Item 'build/aarch64/ext2-demo.img' 'esp_aarch64/boot-ext2.img' -Force
Copy-Item 'build/aarch64/pl031_driver.elf' `
    'esp_aarch64/pl031-driver-aarch64.bin' -Force
Copy-Item 'build/aarch64/driver-pl031.manifest' `
    'esp_aarch64/driver-pl031.manifest' -Force
Copy-Item 'build/aarch64/nvme_block_aarch64.elf' `
    'esp_aarch64/nvme-block-aarch64.elf' -Force
Copy-Item 'build/aarch64/driver-nvme-block-aarch64.manifest' `
    'esp_aarch64/driver-nvme-block-aarch64.manifest' -Force
Copy-Item 'build/cherryusb-ring3-aarch64/driver-cherryusb-host.elf' `
    'esp_aarch64/driver-cherryusb-host-aarch64.elf' -Force
Copy-Item 'build/aarch64/driver-cherryusb-host.manifest' `
    'esp_aarch64/driver-cherryusb-host-aarch64.manifest' -Force
if ($aarch64VirtioInputEnabled) {
    Copy-Item 'build/virtio-input-aarch64/virtio-input-pointer.elf' `
        'esp_aarch64/driver-virtio-input-pointer.elf' -Force
    Copy-Item 'build/virtio-input-aarch64/virtio-input-pointer.manifest' `
        'esp_aarch64/driver-virtio-input-pointer.manifest' -Force
}
$aarch64BaseLimineConfig = 'build/aarch64/limine-aarch64-osapps.conf'
& node 'scripts/make-osapp-limine-template.js' `
    'bootloader/limine-aarch64.conf' $appSetPath $aarch64BaseLimineConfig
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$limineConfigInput = $aarch64BaseLimineConfig
if ($mlibcAarch64StaticSmoke -or $mlibcAarch64Dynamic) {
    $limineConfigInput = 'build/aarch64/limine-aarch64-mlibc.conf'
    $configText = [IO.File]::ReadAllText($aarch64BaseLimineConfig)
    if ($mlibcAarch64Dynamic) {
        $configText += "`nmodule_path: boot():/mlibc-ld-aarch64.so`nmodule_string: lib:ld.so`n"
        $configText += "module_path: boot():/mlibc-libc-aarch64.so`nmodule_string: lib:libc.so`n"
        $configText += "module_path: boot():/mlibc-libpthread-aarch64.so`nmodule_string: lib:libpthread.so`n"
        $configText += "module_path: boot():/mlibc-libm-aarch64.so`nmodule_string: lib:libm.so`n"
        $configText += "module_path: boot():/mlibc-aarch64-dynamic-smoke.elf`nmodule_string: user:mlibc-aarch64-dynamic-smoke`n"
    }
    if ($mlibcAarch64MesaDemo) {
        $configText += "module_path: boot():/mlibc-libdl-aarch64.so`nmodule_string: lib:libdl.so`n"
        $configText += "module_path: boot():/mlibc-librt-aarch64.so`nmodule_string: lib:librt.so`n"
        $configText += "module_path: boot():/mesa-libEGL.so.1`nmodule_string: lib:libEGL.so.1`n"
        $configText += "module_path: boot():/mesa-libgallium-26.3.1.so`nmodule_string: lib:libgallium-26.3.1.so`n"
        $configText += "module_path: boot():/os-mesa-egl-demo.elf`nmodule_string: user:os-mesa-demo`n"
    }
    if ($mlibcAarch64NetworkSmoke) {
        $configText += "module_path: boot():/mlibc-aarch64-network-smoke.elf`nmodule_string: user:mlibc-aarch64-network-smoke`n"
    }
    if ($mlibcAarch64WaylandDemo) {
        $configText += "module_path: boot():/os-wayland-framebuffer-demo.elf`nmodule_string: user:os-wayland-demo`n"
        $configText += "module_path: boot():/os-wayland-compositor.elf`nmodule_string: user:os-wayland-compositor`n"
        $configText += "module_path: boot():/os-wayland-welcome.elf`nmodule_string: user:os-wayland-welcome`n"
        $configText += "module_path: boot():/os-wayland-input-method.elf`nmodule_string: user:os-wayland-input-method`n"
    }
    if ($mlibcAarch64SdlDemo) {
        $configText += "module_path: boot():/os-sdl3-framebuffer-demo.elf`nmodule_string: user:os-sdl3-demo`n"
    }
    if ($mlibcAarch64StaticSmoke) {
        $configText += "`nmodule_path: boot():/mlibc-aarch64-static-smoke.elf`nmodule_string: user:mlibc-aarch64-static-smoke`n"
    }
    [IO.File]::WriteAllText($limineConfigInput, $configText,
        [Text.UTF8Encoding]::new($false))
}
if ($aarch64CherryUsbEnabled) {
    if ($limineConfigInput -eq $aarch64BaseLimineConfig) {
        $limineConfigInput = 'build/aarch64/limine-aarch64-cherryusb.conf'
        $configText = [IO.File]::ReadAllText($aarch64BaseLimineConfig)
    }
    $configText += "`nmodule_path: boot():/driver-cherryusb-host-aarch64.elf`nmodule_string: driver:cherryusb-host-aarch64`n"
    $configText += "module_path: boot():/driver-cherryusb-host-aarch64.manifest`nmodule_string: manifest:driver:cherryusb-host-aarch64`n"
    [IO.File]::WriteAllText($limineConfigInput, $configText,
        [Text.UTF8Encoding]::new($false))
}
if ($aarch64VirtioInputEnabled) {
    if ($limineConfigInput -eq $aarch64BaseLimineConfig) {
        $limineConfigInput = 'build/aarch64/limine-aarch64-virtio-input.conf'
        $configText = [IO.File]::ReadAllText($aarch64BaseLimineConfig)
    }
    $configText += "`nmodule_path: boot():/driver-virtio-input-pointer.elf`nmodule_string: driver:virtio-input-pointer-aarch64`n"
    $configText += "module_path: boot():/driver-virtio-input-pointer.manifest`nmodule_string: manifest:driver:virtio-input-pointer-aarch64`n"
    [IO.File]::WriteAllText($limineConfigInput, $configText,
        [Text.UTF8Encoding]::new($false))
}
if ($windowsNativeStages.Count -gt 0) {
    $assembledConfig = [IO.File]::ReadAllText($limineConfigInput)
    $existingDriverTags = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::Ordinal)
    $existingManifestTags = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::Ordinal)
    $existingModuleIds = [System.Collections.Generic.HashSet[uint32]]::new()
    $existingManifestIds = [System.Collections.Generic.HashSet[uint64]]::new()
    $existingEspNames = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::OrdinalIgnoreCase)

    foreach ($match in [regex]::Matches(
        $assembledConfig,
        '(?m)^\s*module_string:\s*(driver:[A-Za-z0-9._-]+)\s*$')) {
        if (-not $existingDriverTags.Add($match.Groups[1].Value)) {
            throw "AArch64 Limine configuration repeats driver tag $($match.Groups[1].Value)"
        }
    }
    foreach ($match in [regex]::Matches(
        $assembledConfig,
        '(?m)^\s*module_string:\s*(manifest:driver:[A-Za-z0-9._-]+)\s*$')) {
        if (-not $existingManifestTags.Add($match.Groups[1].Value)) {
            throw "AArch64 Limine configuration repeats driver manifest tag $($match.Groups[1].Value)"
        }
    }
    foreach ($match in [regex]::Matches(
        $assembledConfig,
        '(?m)^\s*module_string:\s*driver-module:([0-9a-f]{8}):([0-9a-f]{64})\s*$')) {
        $existingModuleId = [Convert]::ToUInt32($match.Groups[1].Value, 16)
        if ($existingModuleId -eq 0 -or -not $existingModuleIds.Add($existingModuleId)) {
            throw ('AArch64 Limine configuration reuses driver module ID 0x{0:x8}.' -f $existingModuleId)
        }
    }
    foreach ($match in [regex]::Matches(
        $assembledConfig,
        '(?m)^\s*module_path:\s*boot\(\):/([^\s]+)\s*$')) {
        [void]$existingEspNames.Add([IO.Path]::GetFileName($match.Groups[1].Value))
    }

    $activeManifestModules = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::Ordinal)
    $validatedManifestModules = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::Ordinal)
    foreach ($match in [regex]::Matches(
        $assembledConfig,
        '(?m)^\s*module_string:\s*manifest:(driver:[A-Za-z0-9._-]+)\s*$')) {
        [void]$activeManifestModules.Add($match.Groups[1].Value)
    }
    foreach ($configFile in Get-ChildItem -LiteralPath 'config' `
                 -Filter 'driver-*.json' -File) {
        try {
            $knownConfig = Get-Content -LiteralPath $configFile.FullName -Raw |
                ConvertFrom-Json -ErrorAction Stop
            if (-not $knownConfig.image_module -or
                -not $activeManifestModules.Contains([string]$knownConfig.image_module)) {
                continue
            }
            [void]$validatedManifestModules.Add([string]$knownConfig.image_module)
            $knownId = [Convert]::ToUInt64($knownConfig.id)
            if ($knownId -eq 0 -or -not $existingManifestIds.Add($knownId)) {
                throw "Existing AArch64 driver manifests reuse or invalidate ID $knownId."
            }
            foreach ($resource in $knownConfig.resources) {
                if ($resource.type -ne 'driver_module_image') { continue }
                $knownModuleId = [Convert]::ToUInt32($resource.module_id)
                if ($knownModuleId -eq 0 -or
                    -not $existingModuleIds.Add($knownModuleId)) {
                    throw ('Existing AArch64 driver manifests reuse module ID 0x{0:x8}.' -f $knownModuleId)
                }
            }
        } catch {
            throw "Cannot validate active AArch64 manifest config $($configFile.FullName): $($_.Exception.Message)"
        }
    }
    foreach ($activeModule in $activeManifestModules) {
        if (-not $validatedManifestModules.Contains($activeModule)) {
            throw "No source config is available to validate active AArch64 driver manifest $activeModule"
        }
    }

    $windowsModuleLines = @()
    foreach ($stage in $windowsNativeStages) {
        if ($existingDriverTags.Contains($stage.ModuleTag) -or
            $existingManifestTags.Contains($stage.ManifestTag) -or
            $existingModuleIds.Contains([uint32]$stage.DriverId) -or
            $existingManifestIds.Contains([uint64]$stage.DriverId)) {
            throw ('Staged Windows driver ID/tag conflicts with the active AArch64 Limine configuration (ID 0x{0:x8}, {1}).' -f
                $stage.DriverId, $stage.ModuleTag)
        }
        foreach ($name in @($stage.RunnerFile, $stage.ManifestFile, $stage.ModuleFile)) {
            if (-not $existingEspNames.Add($name)) {
                throw "Staged Windows driver ESP filename conflicts with an existing boot module: $name"
            }
        }
        [void]$existingDriverTags.Add($stage.ModuleTag)
        [void]$existingManifestTags.Add($stage.ManifestTag)
        [void]$existingModuleIds.Add([uint32]$stage.DriverId)
        [void]$existingManifestIds.Add([uint64]$stage.DriverId)
        $windowsModuleLines += "module_path: boot():/$($stage.RunnerFile)"
        $windowsModuleLines += "module_string: $($stage.ModuleTag)"
        $windowsModuleLines += "module_path: boot():/$($stage.ManifestFile)"
        $windowsModuleLines += "module_string: $($stage.ManifestTag)"
        $windowsModuleLines += "module_path: boot():/$($stage.ModuleFile)"
        $windowsModuleLines += "module_string: $($stage.ModuleImageTag)"
    }

    foreach ($stage in $windowsNativeStages) {
        Assert-WindowsStageDigest -Path $stage.ConfigPath `
            -Digest $stage.ConfigSha256 -Field 'manifest config before ESP copy'
    }
    foreach ($stage in $windowsNativeStages) {
        Copy-VerifiedWindowsStageArtifact -Source $stage.RunnerPath `
            -FileName $stage.RunnerFile -Digest $stage.RunnerSha256
        Copy-VerifiedWindowsStageArtifact -Source $stage.ManifestPath `
            -FileName $stage.ManifestFile -Digest $stage.ManifestSha256
        Copy-VerifiedWindowsStageArtifact -Source $stage.ModulePath `
            -FileName $stage.ModuleFile -Digest $stage.ModuleSha256
    }
    $windowsConfigPath = 'build/aarch64/limine-aarch64-windows-drivers.conf'
    $assembledConfig = $assembledConfig.TrimEnd() + "`n" +
        ($windowsModuleLines -join "`n") + "`n"
    [IO.File]::WriteAllText($windowsConfigPath, $assembledConfig,
        [Text.UTF8Encoding]::new($false))
    $limineConfigInput = $windowsConfigPath
}
& node 'scripts/make-limine-config.js' $limineConfigInput `
    'esp_aarch64' 'esp_aarch64/limine.conf'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output 'esp_aarch64/ assembled'
