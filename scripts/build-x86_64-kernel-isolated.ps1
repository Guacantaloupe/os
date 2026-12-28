param(
    [string]$OutputDirectory = 'build/isolated-x86_64-kernel',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:/Program Files/LLVM/bin' }),
    [switch]$StorAhciQemuTest,
    [switch]$StorAhciWriteReadback
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$buildRoot = [IO.Path]::GetFullPath('build') + [IO.Path]::DirectorySeparatorChar
$output = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output.StartsWith($buildRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be inside the workspace build directory'
}
$libraries = @('ntoskrnl-round1-native.o', 'libfdt.a', 'fatfs.a', 'lwip.a',
               'lwext4.a', 'cherryusb.a', 'acpica.a') |
    ForEach-Object { Join-Path $LibraryDirectory $_ }
foreach ($library in $libraries) {
    if (-not (Test-Path -LiteralPath $library -PathType Leaf)) {
        throw "Missing kernel library $library"
    }
}

# lwext4.a contains the VFS backend wrapper, compiled against storage/vfs.h.
# Rebuild it whenever its inputs are newer than the archive; otherwise a
# header-only change can leave a stale backend layout in the kernel (for
# example a backend object without the trailing shared_pages field).
$lwext4Archive = Join-Path $LibraryDirectory 'lwext4.a'
$lwext4Inputs = @()
$lwext4Inputs += Get-ChildItem 'third_party/lwext4' -Recurse -File
$lwext4Inputs += Get-ChildItem 'kernel/src/storage' -File -Filter 'lwext4_*'
$lwext4Inputs += Get-Item 'kernel/src/storage/vfs.h'
$lwext4Newest = $lwext4Inputs |
    ForEach-Object { $_.LastWriteTimeUtc } |
    Sort-Object -Descending | Select-Object -First 1
if ((Get-Item -LiteralPath $lwext4Archive).LastWriteTimeUtc -lt $lwext4Newest) {
    & (Join-Path $PSScriptRoot 'build-lwext4.ps1') -Arch x86_64 `
        -LibraryDirectory $LibraryDirectory
    if ($LASTEXITCODE) { throw 'Failed to rebuild lwext4.a' }
}
$objectsDirectory = Join-Path $output 'objects'
New-Item -ItemType Directory -Force $objectsDirectory | Out-Null
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-Wno-missing-braces', '-ffreestanding', '-fstack-protector-strong', '-fno-pic',
    '-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse', '-mno-sse2', '-mno-avx',
    '-msoft-float', '-mgeneral-regs-only', '-nostdlib', '-Ikernel/include', '-Ikernel/src',
    '-Ithird_party/lwip/src/include', '-Ikernel/src/net/lwip', '-c')
if ($env:OS_IO_DIAG -eq '1') { $flags += '-DBLOCK_IO_DIAG=1' }
if ($env:OS_LINUX_KO_KERNEL_STAGE1 -eq '1') {
    $flags += '-DOS_LINUX_KO_KERNEL_STAGE1=1'
}
$sources = @('kernel/src/main.c', 'kernel/src/app_manager.c',
    'kernel/src/process_metrics.c', 'kernel/src/rng.c',
    'kernel/src/stack_guard.c', 'kernel/src/string.c', 'kernel/src/kprintf.c', 'kernel/src/smp.c')
$sourceRoot = [IO.Path]::GetFullPath('kernel/src') + [IO.Path]::DirectorySeparatorChar
foreach ($directory in @('mm', 'sched', 'storage', 'syscall', 'obj', 'iommu',
                         'drivers', 'display', 'input', 'time', 'drm',
                         'arch/x86_64')) {
    $sources += Get-ChildItem "kernel/src/$directory" -File |
        Where-Object { ($_.Extension -eq '.c' -or
                        ($directory -eq 'arch/x86_64' -and $_.Extension -eq '.S')) -and
                       $_.Name -notlike 'lwext4_*.c' -and
                       -not ($directory -eq 'iommu' -and $_.Name -eq 'smmuv3.c') } |
        ForEach-Object FullName
}
$sources += 'kernel/src/net/netdev_endpoint.c'
$objects = @()
foreach ($source in $sources) {
    $sourcePath = [IO.Path]::GetFullPath($source)
    $relative = $sourcePath.Substring($sourceRoot.Length) -replace '\\', '/'
    $base = [IO.Path]::ChangeExtension($relative, '') -replace '[\\/]', '_'
    $object = Join-Path $objectsDirectory "$base.o"
    $options = $flags
    if (($StorAhciQemuTest -or $StorAhciWriteReadback) -and
        $relative -in @('main.c', 'obj/device.c', 'iommu/vtd.c')) {
        $options += '-DOS_WINDOWS_STORAHCI_QEMU_TEST=1'
    }
    if ($StorAhciWriteReadback -and $relative -eq 'main.c') {
        $options += '-DOS_WINDOWS_STORAHCI_QEMU_RW_TEST=1'
    }
    if ($relative -in @('arch/x86_64/acpica_osl.c', 'arch/x86_64/acpica_init.c')) {
        $options += @('-DACPI_OS_OS', '-DACPI_MACHINE_WIDTH=64',
                      '-Ithird_party/acpica/upstream/source/include')
    }
    if ($relative -eq 'arch/x86_64/context.S') {
        $options = @($flags | Where-Object {
            $_ -notin @('-mno-sse', '-mno-sse2', '-msoft-float', '-mgeneral-regs-only')
        }) + '-msse2'
    }
    & $clang @options '-o' $object $sourcePath
    if ($LASTEXITCODE) { throw "Kernel compilation failed for $relative" }
    $objects += $object
}
$image = Join-Path $output 'kernel.elf'
& $linker '-T' 'kernel/linker.ld' '-o' $image @objects @libraries
if ($LASTEXITCODE) { throw 'Kernel link failed' }
Write-Output "Built isolated x86-64 kernel $image"
