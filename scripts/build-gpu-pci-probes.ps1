$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$out = 'build/gpu-pci-probes-x86_64'
New-Item -ItemType Directory -Force -Path $out | Out-Null

$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-stack-protector',
    '-fno-pic', '-mcmodel=small', '-mno-red-zone', '-mno-mmx', '-mno-avx',
    '-nostdlib', '-Ikernel/include', '-Ikernel/user', '-c')
$probes = @(
    @{ Name = 'intel'; Vendor = 0x8086; Device = 0xA7A8;
       Config = 'config/driver-intel-gpu-pci-probe-x86_64.json' },
    @{ Name = 'nvidia'; Vendor = 0x10DE; Device = 0x28A0;
       Config = 'config/driver-nvidia-gpu-pci-probe-x86_64.json' }
)

foreach ($probe in $probes) {
    $stem = "$($probe.Name)-gpu-pci-probe"
    $object = Join-Path $out "$stem.o"
    $elf = Join-Path $out "$stem.elf"
    $binary = Join-Path $out "$stem.bin"
    $manifest = Join-Path $out "$stem.manifest"
    & $clang @flags "-DGPU_PROBE_EXPECTED_VENDOR=$($probe.Vendor)" `
        "-DGPU_PROBE_EXPECTED_DEVICE=$($probe.Device)" `
        '-o' $object 'kernel/user/gpu_pci_probe.c'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & $objcopy '-O' 'binary' $elf $binary
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    & node 'scripts/make-driver-manifest.js' $probe.Config $manifest
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

Write-Output "Built opt-in Intel and NVIDIA read-only PCI probes under $out."
