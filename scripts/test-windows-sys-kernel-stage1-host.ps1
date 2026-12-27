param(
    [string]$OutputDirectory = 'build/windows-sys-kernel-stage1',
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else {
        'C:\Program Files\LLVM\bin'
    })
)

# Stage-1 kernel Windows .sys loader checks that do not boot the OS kernel:
# 1. Build the synthetic PE32+ Native fixture from real Windows driver headers.
# 2. Compile the kernel loader source with the exact kernel clang flags.
# 3. Run the same loader source through a host VirtualAlloc/VirtualProtect
#    harness to exercise mapping, W^X, DIR64 relocation, imports, DriverEntry,
#    CREATE/DEVICE_CONTROL/CLOSE and DriverUnload logic.
# This is explicitly not Ring 0 runtime evidence; it prepares a boot test.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$out = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $out | Out-Null
$fixture = Join-Path $root 'build/windows-wdm-ioctl-fixture/wdm_ioctl.sys'
$hostTest = Join-Path $out 'windows_sys_kernel_stage1_host_test.exe'
$log = Join-Path $out 'host-test.log'
$objectLog = Join-Path $out 'kernel-object-build.log'
$clang = Join-Path $LLVM 'clang.exe'
foreach ($required in @($clang, 'kernel/src/arch/x86_64/windows_sys_kernel_stage1.c',
                        'kernel/src/arch/x86_64/pe_format.c', 'kernel/src/main.c',
                        'tests/windows_sys_kernel_stage1_host_test.c')) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required stage-1 build input is missing: $required"
    }
}

& powershell -NoProfile -ExecutionPolicy Bypass -File `
    'scripts/build-windows-wdm-ioctl-fixture.ps1' 2>&1 |
    Tee-Object -Variable fixtureBuild | Out-Host
if ($LASTEXITCODE -ne 0) { throw "WDM fixture build failed: $LASTEXITCODE" }
if (-not (Test-Path -LiteralPath $fixture)) {
    throw "WDM fixture was not produced: $fixture"
}

$compiler = (Get-Command gcc -ErrorAction Stop).Source
$hostFlags = @(
    '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-fno-builtin',
    '-DSTAGE1_KERNEL_IMAGE_BASE=0x20000000ULL',
    'tests/windows_sys_kernel_stage1_host_test.c',
    'kernel/src/arch/x86_64/windows_sys_kernel_stage1.c',
    'kernel/src/arch/x86_64/pe_format.c',
    '-o', $hostTest
)
& $compiler @hostFlags 2>&1 | Tee-Object -FilePath $log | Out-Host
if ($LASTEXITCODE -ne 0) { throw "stage-1 host harness compilation failed: $LASTEXITCODE" }
$harnessLines = @(& $hostTest $fixture 2>&1)
$harnessLines | Tee-Object -FilePath $log -Append | Out-Host
if ($LASTEXITCODE -ne 0) { throw "stage-1 host harness failed: $LASTEXITCODE" }
if ((($harnessLines | Out-String) -notmatch 'PASS windows-sys-kernel-stage1 host logic harness')) {
    throw 'stage-1 host harness did not emit the PASS marker'
}

$nullDriver = 'C:\Windows\System32\drivers\Null.sys'
$nullLog = Join-Path $out 'host-test-null.log'
if (Test-Path -LiteralPath $nullDriver) {
    $nullLines = @(& $hostTest $nullDriver 2>&1)
    $nullLines | Tee-Object -FilePath $nullLog | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "stock Null.sys host harness failed: $LASTEXITCODE" }
    $nullText = ($nullLines | Out-String)
    if ($nullText -notmatch 'driver image = C:\\Windows\\System32\\drivers\\Null\.sys' -or
        $nullText -notmatch 'load result = 0' -or
        $nullText -notmatch 'PASS windows-sys-kernel-stage1 host logic harness') {
        throw 'stock Null.sys host harness did not complete the expected path'
    }
    Write-Output "Stock Null.sys host logic harness PASS: $nullLog"
} else {
    Write-Output "Stock Null.sys host logic harness SKIP: $nullDriver is unavailable"
}

$kernelFlags = @(
    '--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Wno-missing-braces', '-ffreestanding',
    '-fstack-protector-strong', '-fno-pic', '-mcmodel=kernel', '-mno-red-zone',
    '-mno-mmx', '-mno-sse', '-mno-sse2', '-mno-avx', '-msoft-float',
    '-mgeneral-regs-only', '-nostdlib', '-Ikernel/include', '-Ikernel/src',
    '-Ithird_party/lwip/src/include', '-Ikernel/src/net/lwip', '-c'
)
$kernelSources = @(
    'kernel/src/arch/x86_64/windows_sys_kernel_stage1.c',
    'kernel/src/arch/x86_64/vmm.c',
    'kernel/src/main.c'
)
$kernelLines = [System.Collections.Generic.List[string]]::new()
foreach ($source in $kernelSources) {
    $object = Join-Path $out (([IO.Path]::GetFileNameWithoutExtension($source)) + '.o')
    $kernelLines.Add("compile: $source -> $object")
    # Do not redirect native stderr under Windows PowerShell 5.1 with
    # ErrorActionPreference=Stop: an existing unrelated main.c warning would
    # be promoted to a terminating error. The exit code is the build result.
    & $clang @kernelFlags $source '-o' $object
    if ($LASTEXITCODE -ne 0) {
        $kernelLines | Set-Content -LiteralPath $objectLog -Encoding utf8
        throw "kernel object compile failed for ${source}: $LASTEXITCODE"
    }
}
$kernelLines | Set-Content -LiteralPath $objectLog -Encoding utf8
Write-Output "Stage-1 host logic harness PASS: $log"
Write-Output "Kernel object build PASS: $objectLog"
