$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$out = 'build/x86_64'
$gpuPciProbes = $env:OS_GPU_PCI_PROBES -eq '1'
$baseLimineConfig = Get-Content 'bootloader/limine.conf' -Raw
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
$nvmeQemuTest = $env:OS_NVME_QEMU_TEST -eq '1'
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
    $compatElfLoaderObject $compatLinuxShimsObject $compatWindowsPeObject `
    $compatWindowsShimsObject $compatWindowsModuleObject `
    $compatPeFormatObject $compatStringObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Host 'Built x86-64 driver DBT/SFI, Linux ELF and Windows Native PE image-preparation prototype archive (not boot-loaded).'

$appSetPath = 'build/osapp-image-set-x86_64.json'
& python 'scripts/build-osapp-set.py' --target-isa 'x86_64' `
    --clang $clang --linker $linker --output-dir "$out/user" `
    --catalog 'kernel/include/abi/os_app_catalog_generated.h' `
    --set $appSetPath
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$appSet = Get-Content -LiteralPath $appSetPath -Raw | ConvertFrom-Json

& node 'scripts/make-ext2-image.js' 'build/ext2-demo.img' `
    "$out/user/linux_exec_child.elf" --app-set $appSetPath
if ($LASTEXITCODE) { exit $LASTEXITCODE }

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
$sources = @(
    'kernel/src/main.c', 'kernel/src/app_manager.c',
    'kernel/src/rng.c', 'kernel/src/stack_guard.c', 'kernel/src/string.c',
    'kernel/src/kprintf.c', 'kernel/src/smp.c'
)
$kernelSourceRoot = [IO.Path]::GetFullPath('kernel/src') + [IO.Path]::DirectorySeparatorChar
foreach ($directory in @('mm', 'sched', 'storage', 'syscall', 'obj', 'iommu',
                         'drivers', 'display', 'input', 'time',
                         'arch/x86_64')) {
    $sources += Get-ChildItem "kernel/src/$directory" -File |
        Where-Object { $_.Extension -eq '.c' -or
                       ($directory -eq 'arch/x86_64' -and $_.Extension -eq '.S') } |
        Where-Object { $_.Name -notlike 'lwext4_*.c' -and
                       -not ($directory -eq 'iommu' -and
                             $_.Name -eq 'smmuv3.c') } |
        ForEach-Object FullName
}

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
    if ($env:OS_DPDK_EAL_QEMU_TEST -ne '1') {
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
if ($env:OS_DPDK_EAL_QEMU_TEST -ne '1') {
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
