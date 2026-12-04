param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$clang = if ($env:LLVM) { Join-Path $env:LLVM 'clang.exe' } `
         else { 'C:\Program Files\LLVM\bin\clang.exe' }
$archiver = if ($env:LLVM) { Join-Path $env:LLVM 'llvm-ar.exe' } `
            else { 'C:\Program Files\LLVM\bin\llvm-ar.exe' }
$stage = "build/mlibc-$Architecture-shared-stage/include"
$target = if ($Architecture -eq 'aarch64') { 'aarch64-unknown-linux-gnu' } `
          else { 'x86_64-unknown-linux-gnu' }
$resourceDir = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$compilerHeaders = Join-Path $resourceDir 'include'
$output = "build/dpdk-os-$Architecture"
$generatedInclude = Join-Path $output 'include'
$archInclude = if ($Architecture -eq 'aarch64') { 'arm' } else { 'x86' }
foreach ($required in @($clang, $archiver, "$stage/stdio.h",
                        "$compilerHeaders/stdarg.h")) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required DPDK OS build input is missing: $required"
    }
}
New-Item -ItemType Directory -Force -Path $output | Out-Null
New-Item -ItemType Directory -Force -Path $generatedInclude | Out-Null

@'
#define RTE_EXEC_ENV 3
#define RTE_EXEC_ENV_OS 1
#define RTE_EXEC_ENV_NAME "os"
#define RTE_MAX_LCORE 1
#define RTE_MAX_NUMA_NODES 1
#define RTE_MAX_MEM_MB 2048
#define RTE_CACHE_LINE_SIZE 64
#define RTE_CACHE_LINE_SIZE_LOG2 6
#define RTE_IOVA_IN_MBUF 0
#define RTE_EAL_PMD_PATH "/lib/dpdk/pmds-26.03"
#define RTE_VER_YEAR 26
#define RTE_VER_MONTH 3
#define RTE_VER_MINOR 0
#define RTE_VER_RELEASE 99
#define RTE_VER_SUFFIX ""
'@ | Set-Content -LiteralPath (Join-Path $generatedInclude 'rte_build_config.h') -Encoding ascii
@'
#define ABI_VERSION "26.03"
'@ | Set-Content -LiteralPath (Join-Path $generatedInclude 'abi_version.h') -Encoding ascii
if ($Architecture -eq 'x86_64') {
    Add-Content -LiteralPath (Join-Path $generatedInclude 'rte_build_config.h') `
        -Value '#define RTE_COMPILE_TIME_CPUFLAGS RTE_CPUFLAG_SSE3, RTE_CPUFLAG_SSSE3, RTE_CPUFLAG_SSE4_1, RTE_CPUFLAG_SSE4_2, RTE_CPUFLAG_POPCNT' -Encoding ascii
} else {
    Add-Content -LiteralPath (Join-Path $generatedInclude 'rte_build_config.h') `
        -Value '#define RTE_COMPILE_TIME_CPUFLAGS RTE_CPUFLAG_NEON' -Encoding ascii
}

$flags = @(
    "--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fPIC', '-fno-stack-protector', '-nostdinc',
    '-DPATH_MAX=4096', '-DRTE_FORCE_INTRINSICS=1',
    '-isystem', $compilerHeaders, '-isystem', $stage,
    '-Ikernel/include', '-Ikernel/user',
    "-I$generatedInclude", '-Ithird_party/spdk/dpdk/config',
    '-Ithird_party/spdk/dpdk/lib/eal/include',
    '-Ithird_party/spdk/dpdk/lib/eal/os/include',
    "-Ithird_party/spdk/dpdk/lib/eal/$archInclude/include",
    '-Ithird_party/spdk/dpdk/lib/eal/linux/include',
    '-Ithird_party/spdk/dpdk/lib/eal/common',
    '-Ithird_party/spdk/dpdk/lib/pci',
    '-Ithird_party/spdk/dpdk/lib/log',
    '-Ithird_party/spdk/dpdk/lib/telemetry',
    '-Ithird_party/spdk/dpdk/drivers/bus/pci',
    '-Ithird_party/spdk/dpdk/lib/eal/os', '-c'
)
$adapterObject = Join-Path $output 'dpdk_os_pci.o'
$dmaObject = Join-Path $output 'dpdk_os_dma.o'
$busObject = Join-Path $output 'rte_bus_pci_os.o'
& $clang @flags '-o' $adapterObject `
    'third_party/spdk/dpdk/lib/eal/os/dpdk_os_pci.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @flags '-o' $dmaObject `
    'third_party/spdk/dpdk/lib/eal/os/dpdk_os_dma.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @flags '-o' $busObject `
    'third_party/spdk/dpdk/drivers/bus/pci/os/pci.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$commonObject = Join-Path $output 'pci_common_os.o'
$commonFlags = @($flags[0..($flags.Count - 2)]) + @(
    '-D_GNU_SOURCE', '-DRTE_EXEC_ENV_OS=1', '-DRTE_FORCE_INTRINSICS=1',
    '-DALLOW_INTERNAL_API', '-DALLOW_EXPERIMENTAL_API',
    '-include', (Join-Path $generatedInclude 'abi_version.h'),
    "-Ithird_party/spdk/dpdk/lib/eal/$archInclude/include",
    '-Ithird_party/spdk/dpdk/drivers/bus/pci/os', '-c'
)
foreach ($library in Get-ChildItem 'third_party/spdk/dpdk/lib' -Directory) {
    $commonFlags += "-I$($library.FullName)"
}
if ($Architecture -eq 'x86_64') {
    # DPDK's generic x86 target is Core i7 (SSSE3, SSE4.1/4.2, POPCNT).
    $commonFlags += @('-mssse3', '-msse4.1', '-msse4.2', '-mpopcnt', '-mrtm')
} else {
    # DPDK's architecture headers and ARM CPU feature table are selected by
    # generated build-config macros; Clang's target triple does not define them.
    $commonFlags += @('-DRTE_ARCH_64=1', '-DRTE_ARCH_ARM64=1')
}
& $clang @commonFlags '-o' $commonObject `
    'third_party/spdk/dpdk/drivers/bus/pci/pci_common.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$pciParamsObject = Join-Path $output 'pci_params_os.o'
& $clang @commonFlags '-o' $pciParamsObject `
    'third_party/spdk/dpdk/drivers/bus/pci/pci_params.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
foreach ($unixSource in @(
    'eal_debug.c', 'eal_file.c', 'eal_filesystem.c', 'eal_firmware.c',
    'eal_unix_memory.c', 'eal_unix_thread.c', 'eal_unix_timer.c',
    'rte_basename.c', 'rte_thread.c'
)) {
    $unixObject = Join-Path $output ($unixSource.Replace('.c', '_os.o'))
    $unixPath = Join-Path 'third_party/spdk/dpdk/lib/eal/unix' $unixSource
    & $clang @commonFlags '-o' $unixObject $unixPath
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
$commonEalSources = @(
    'eal_common_bus.c', 'eal_common_class.c', 'eal_common_config.c',
    'eal_common_debug.c', 'eal_common_dev.c', 'eal_common_devargs.c',
    'eal_common_errno.c', 'eal_common_fbarray.c', 'eal_common_hexdump.c',
    'eal_common_interrupts.c', 'eal_common_launch.c', 'eal_common_lcore.c',
    'eal_common_lcore_var.c', 'eal_common_mcfg.c', 'eal_common_memalloc.c',
    'eal_common_memory.c', 'eal_common_memzone.c', 'eal_common_options.c',
    'eal_common_string_fns.c', 'eal_common_tailqs.c', 'eal_common_thread.c',
    'eal_common_timer.c', 'eal_common_trace_points.c', 'eal_common_uuid.c',
    'malloc_elem.c', 'malloc_heap.c', 'rte_bitset.c', 'rte_malloc.c',
    'rte_random.c', 'rte_reciprocal.c', 'rte_service.c', 'rte_version.c',
    'eal_common_dynmem.c', 'eal_common_cpuflags.c',
    'eal_common_hypervisor.c', 'eal_common_proc.c', 'eal_common_trace.c',
    'eal_common_trace_ctf.c', 'eal_common_trace_utils.c', 'hotplug_mp.c',
    'malloc_mp.c', 'rte_keepalive.c'
)
$commonOutput = Join-Path $output 'eal-common'
New-Item -ItemType Directory -Force -Path $commonOutput | Out-Null
foreach ($commonSource in $commonEalSources) {
    $commonObjectPath = Join-Path $commonOutput ($commonSource.Replace('.c', '.o'))
    $commonSourcePath = Join-Path 'third_party/spdk/dpdk/lib/eal/common' $commonSource
    & $clang @commonFlags '-o' $commonObjectPath $commonSourcePath
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
$archEalDir = if ($Architecture -eq 'aarch64') { 'arm' } else { 'x86' }
$archEalSources = if ($Architecture -eq 'aarch64') {
    @('rte_cpuflags.c', 'rte_cycles.c', 'rte_hypervisor.c', 'rte_mmu.c',
      'rte_power_intrinsics.c')
} else {
    @('rte_cpuflags.c', 'rte_cycles.c', 'rte_hypervisor.c', 'rte_mmu.c',
      'rte_spinlock.c', 'rte_power_intrinsics.c')
}
$archOutput = Join-Path $output 'eal-arch'
New-Item -ItemType Directory -Force -Path $archOutput | Out-Null
foreach ($archSource in $archEalSources) {
    $archObjectPath = Join-Path $archOutput ($archSource.Replace('.c', '.o'))
    $archSourcePath = Join-Path "third_party/spdk/dpdk/lib/eal/$archEalDir" $archSource
    & $clang @commonFlags '-o' $archObjectPath $archSourcePath
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
$archive = Join-Path $output 'libdpdk_os.a'
& $archiver 'rcs' $archive $adapterObject $dmaObject $busObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$ealArchive = Join-Path $output 'libdpdk_os_eal_common.a'
$ealObjects = @(
    (Get-ChildItem $commonOutput -Filter '*.o' | ForEach-Object FullName),
    (Get-ChildItem $archOutput -Filter '*.o' | ForEach-Object FullName),
    (Get-ChildItem $output -Filter '*_os.o' |
        Where-Object { $_.Name -notin @('pci_common_os.o', 'pci_params_os.o') } |
        ForEach-Object FullName),
    $commonObject, $pciParamsObject
)
& $archiver 'rcs' $ealArchive @ealObjects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output "Built DPDK OS adapter archive $archive and Unix/common EAL archive $ealArchive"
