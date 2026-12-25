param(
    [string]$OutputDirectory = 'build/isolated-aarch64-kernel',
    [string]$LibraryDirectory = 'build/aarch64',
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:/Program Files/LLVM/bin' }),
    [switch]$SmpStressTest,
    [switch]$NoDebugInfo
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$buildRoot = [IO.Path]::GetFullPath('build') + [IO.Path]::DirectorySeparatorChar
$output = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output.StartsWith($buildRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be inside the workspace build directory'
}
$libraries = @('libfdt.a', 'fatfs.a', 'lwip.a', 'lwext4.a', 'cherryusb.a', 'acpica.a') |
    ForEach-Object { Join-Path $LibraryDirectory $_ }
foreach ($library in $libraries) {
    if (-not (Test-Path -LiteralPath $library -PathType Leaf)) {
        throw "Missing kernel library $library"
    }
}
$objectsDirectory = Join-Path $output 'objects'
New-Item -ItemType Directory -Force $objectsDirectory | Out-Null
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$flags = @('--target=aarch64-unknown-none', '-std=c11', '-O2', '-g', '-Wall', '-Wextra',
    '-Wno-missing-braces', '-ffreestanding', '-fstack-protector-strong', '-fno-pic',
    '-mcmodel=large', '-DLIBFDT_FREESTANDING', '-Ithird_party/libfdt',
    '-mgeneral-regs-only', '-nostdlib', '-Ikernel/include', '-Ikernel/src',
    '-Ithird_party/lwip/src/include', '-Ikernel/src/net/lwip', '-c')
if ($NoDebugInfo) { $flags = @($flags | Where-Object { $_ -ne '-g' }) }
# Keep this source list in sync with scripts/build-aarch64.ps1.
$sources = @(
    'kernel/src/main_aarch64.c', 'kernel/src/app_manager.c',
    'kernel/src/process_metrics.c',
    'kernel/src/rng.c', 'kernel/src/stack_guard.c',
    'kernel/src/iommu/smmuv3.c', 'kernel/src/display/framebuffer.c',
    'kernel/src/input/keyboard.c',
    'kernel/src/arch/aarch64/acpi_tables.c',
    'kernel/src/arch/aarch64/acpica_osl.c', 'kernel/src/arch/aarch64/acpica_init.c',
    'kernel/src/arch/aarch64/fdt.c', 'kernel/src/arch/aarch64/pci.c',
    'kernel/src/string.c', 'kernel/src/kprintf.c',
    'kernel/src/mm/pmm.c', 'kernel/src/mm/kmalloc.c',
    'kernel/src/arch/aarch64/vmm.c', 'kernel/src/arch/aarch64/smp.c',
    'kernel/src/arch/aarch64/smp_ap.S',
    'kernel/src/arch/aarch64/serial.c', 'kernel/src/arch/aarch64/platform.c',
    'kernel/src/time/clock.c', 'kernel/src/drivers/firmware.c',
    'kernel/src/drivers/manager_aarch64.c',
    'kernel/src/sched/sched.c', 'kernel/src/sched/smp_progress_selftest.c',
    'kernel/src/sched/process_metrics_selftest.c',
    'kernel/src/syscall/syscall.c',
    'kernel/src/obj/cap.c', 'kernel/src/obj/endpoint.c', 'kernel/src/obj/memobj.c',
    'kernel/src/obj/addrspace.c', 'kernel/src/obj/device.c', 'kernel/src/obj/mmio.c',
    'kernel/src/storage/block.c', 'kernel/src/storage/bootdisk.c',
    'kernel/src/storage/fatfs_diskio.c', 'kernel/src/storage/fatfs_mount.c',
    'kernel/src/storage/fatfs_sync.c', 'kernel/src/storage/module_vfs.c',
    'kernel/src/storage/null_vfs.c', 'kernel/src/storage/tmpfs_vfs.c',
    'kernel/src/storage/vfs.c',
    'kernel/src/storage/session_credential.c',
    'kernel/src/storage/storage_smp_selftest.c', 'kernel/src/storage/fatfs_vfs.c',
    'kernel/src/net/netdev_endpoint.c', 'kernel/src/arch/aarch64/context.S'
)
$objects = @()
foreach ($source in $sources) {
    $relative = $source.Substring('kernel/src/'.Length)
    $base = [IO.Path]::ChangeExtension($relative, '') -replace '[/\\]', '_'
    $object = Join-Path $objectsDirectory "$base.o"
    $options = $flags
    if ($SmpStressTest -and $source -in @('kernel/src/main_aarch64.c',
                                           'kernel/src/sched/smp_progress_selftest.c')) {
        $options += '-DOS_SMP_STRESS_TEST=1'
    }
    if ($source -eq 'kernel/src/arch/aarch64/context.S') {
        $options = @($flags | Where-Object { $_ -ne '-mgeneral-regs-only' }) + '-march=armv8-a+fp'
    } elseif ($source -in @('kernel/src/arch/aarch64/acpica_osl.c',
                            'kernel/src/arch/aarch64/acpica_init.c')) {
        $options += @('-DACPI_OS_OS', '-DACPI_MACHINE_WIDTH=64', '-Wno-unused-parameter',
                      '-Ithird_party/acpica/upstream/source/include')
    }
    & $clang @options '-o' $object $source
    if ($LASTEXITCODE) { throw "Kernel compilation failed for $source" }
    $objects += $object
}
$image = Join-Path $output 'kernel.elf'
& $linker '-T' 'kernel/linker_aarch64.ld' '-o' $image @objects @libraries
if ($LASTEXITCODE) { throw 'Kernel link failed' }
Write-Output "Built isolated AArch64 kernel $image"
