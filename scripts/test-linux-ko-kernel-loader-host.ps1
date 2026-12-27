param(
    [string]$ModuleDirectory = 'build/linux-ko-kernel-stage1',
    [string]$StockModule = 'build/linux-ko-kernel-stage1-stock/nls_iso8859-1.ko',
    [string]$ExpectedStockSha256 = '0001e53d1d957f94adcf9c51fa1ac5b6b4d6e088f549472248c772f06803568c',
    [string]$Clang,
    [string]$Linker,
    [string]$LlvmNm,
    [string]$LlvmReadobj,
    [string]$LlvmObjcopy
)

$LLVM = if ($Clang) {
    Split-Path -Parent ([IO.Path]::GetFullPath($Clang))
} elseif ($env:LLVM) {
    $env:LLVM
} else {
    'C:\Program Files\LLVM\bin'
}

# Build the genuine Linux 6.8 test module and run it through the same loader
# source used by the kernel, on the host with explicit SysV ABI entry stubs.
# This is loader logic evidence, not Ring 0 execution evidence.

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$buildArguments = @{
    OutputDirectory = $ModuleDirectory
    Source = 'tests/linux_ko_kernel_probe.c'
    ModuleName = 'linux_ko_kernel_probe'
    NoStackProtector = $true
}
if ($Clang) { $buildArguments.Clang = $Clang }
if ($Linker) { $buildArguments.Linker = $Linker }
if ($LlvmNm) { $buildArguments.LlvmNm = $LlvmNm }
if ($LlvmReadobj) { $buildArguments.LlvmReadobj = $LlvmReadobj }
if ($LlvmObjcopy) { $buildArguments.LlvmObjcopy = $LlvmObjcopy }
& (Join-Path $PSScriptRoot 'build-linux-header-ko.ps1') @buildArguments

$modulePath = Join-Path $ModuleDirectory 'linux_ko_kernel_probe.ko'
$stockPath = [IO.Path]::GetFullPath((Join-Path $repoRoot $StockModule))
if (-not (Test-Path -LiteralPath $stockPath -PathType Leaf)) {
    throw "Stock Ubuntu nls_iso8859-1.ko is missing: $stockPath (extract it from linux-modules-6.8.0-31-generic_6.8.0-31.31_amd64.deb)"
}
$stockHash = (Get-FileHash -LiteralPath $stockPath -Algorithm SHA256).Hash.ToLowerInvariant()
if ($stockHash -cne $ExpectedStockSha256.ToLowerInvariant()) {
    throw "Stock nls_iso8859-1.ko SHA-256 mismatch: $stockHash"
}
$executablePath = Join-Path $ModuleDirectory 'linux_ko_kernel_loader_host_test.exe'
$compiler = Get-Command gcc -ErrorAction Stop
$arguments = @(
    '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
    '-DLINUX_KO_KERNEL_HOST_TEST', '-Ikernel/src',
    'tests/linux_ko_kernel_loader_host_test.c',
    'kernel/src/drivers/linux_ko_kernel_loader.c',
    '-o', $executablePath,
    '-Wl,--image-base,0x10000000', '-Wl,--disable-dynamicbase'
)
& $compiler.Source @arguments
if ($LASTEXITCODE -ne 0) { throw 'Linux .ko kernel-loader host test compile failed.' }
& $executablePath $modulePath $stockPath
if ($LASTEXITCODE -ne 0) { throw 'Linux .ko kernel-loader host test failed.' }
$hash = (Get-FileHash -LiteralPath $modulePath -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Output "PASS kernel-mode Linux .ko stage-1 loader host lifecycle test (synthetic sha256 $hash, stock nls sha256 $stockHash)"

# Also compile every new kernel object with the exact x86-64 kernel flags and
# the stage-1 boot hook enabled. This is object-build evidence, not a QEMU run.
$clangPath = Join-Path $LLVM 'clang.exe'
$kernelFlags = @(
    '--target=x86_64-unknown-none', '-std=c11', '-O2', '-g', '-Wall', '-Wextra',
    '-Wno-missing-braces', '-ffreestanding', '-fstack-protector-strong',
    '-fno-pic', '-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
    '-mno-sse2', '-mno-avx', '-msoft-float', '-mgeneral-regs-only', '-nostdlib',
    '-Ikernel/include', '-Ikernel/src', '-Ithird_party/lwip/src/include',
    '-Ikernel/src/net/lwip', '-DOS_LINUX_KO_KERNEL_STAGE1=1', '-c'
)
$kernelSources = @(
    'kernel/src/drivers/linux_ko_kernel_loader.c',
    'kernel/src/drivers/linux_ko_kernel_abi.c',
    'kernel/src/drivers/linux_ko_kernel_platform.c',
    'kernel/src/drivers/linux_ko_kernel_stage1.c',
    'kernel/src/arch/x86_64/vmm.c',
    'kernel/src/main.c'
)
$objectLog = Join-Path $ModuleDirectory 'kernel-object-build.log'
$kernelLines = [System.Collections.Generic.List[string]]::new()
foreach ($source in $kernelSources) {
    $object = Join-Path $ModuleDirectory `
        (([IO.Path]::GetFileNameWithoutExtension($source)) + '.o')
    $kernelLines.Add("compile: $source -> $object")
    # Do not merge native stderr into a terminating PowerShell error stream:
    # unrelated existing warnings would mask the real compiler exit code.
    & $clangPath @kernelFlags $source '-o' $object
    if ($LASTEXITCODE -ne 0) {
        $kernelLines | Set-Content -LiteralPath $objectLog -Encoding utf8
        throw "Kernel object compile failed for ${source}: $LASTEXITCODE"
    }
    $kernelLines.Add("  exit=0")
}
$kernelLines | Set-Content -LiteralPath $objectLog -Encoding utf8
Write-Output "Kernel object build PASS: $objectLog"
Write-Output 'No QEMU was started; kernel-mode execution itself remains unrun here.'
