$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$objcopy = Join-Path $llvm 'llvm-objcopy.exe'
$out = 'build/intel-i915-gt-service-x86_64'
New-Item -ItemType Directory -Force -Path $out | Out-Null

$flags = @(
    '--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin',
    '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone',
    '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include',
    '-Ikernel/user', '-c'
)
$object = Join-Path $out 'intel_i915_gt_service.o'
$elf = Join-Path $out 'intel-i915-gt-service.elf'
$binary = Join-Path $out 'intel-i915-gt-service.bin'
$manifest = Join-Path $out 'intel-i915-gt-service.manifest'
$configPath = 'config/driver-intel-i915-gt-service-x86_64.json'

$config = Get-Content -LiteralPath $configPath -Raw |
    ConvertFrom-Json -ErrorAction Stop
$resources = @($config.resources)
$expectedSlots = @(
    [pscustomobject]@{
        type = 'pci_match'; rights = 'read,write'; parent = -1
        arg0 = 0x8086; arg1 = 0xA7A8; arg2 = 0x030000
    },
    [pscustomobject]@{
        type = 'mmio_bar'; rights = 'read'; parent = 0
        arg0 = 0; arg1 = 0; arg2 = 1
    },
    [pscustomobject]@{
        type = 'mmio_bar'; rights = 'read'; parent = 0
        arg0 = 0; arg1 = 2; arg2 = 1
    },
    [pscustomobject]@{
        type = 'endpoint_private'; rights = 'read,write'; parent = -1
        arg0 = 1; arg1 = 1; arg2 = $null
    }
)
if ([Convert]::ToUInt64($config.id) -ne 23 -or
    [string]$config.name -cne 'intel-i915-gt-service-x86_64' -or
    [string]$config.image_module -cne
        'driver:intel-i915-gt-service-x86_64' -or
    [Convert]::ToUInt64($config.entry) -ne 4194304 -or
    [Convert]::ToUInt64($config.user_stack) -ne 2147483648 -or
    $resources.Count -ne $expectedSlots.Count) {
    throw 'Intel i915 GT service manifest identity or resource count is not the exact A7A8 policy.'
}
for ($slot = 0; $slot -lt $expectedSlots.Count; $slot++) {
    $resource = $resources[$slot]
    $expected = $expectedSlots[$slot]
    $rights = (@($resource.rights) | Sort-Object) -join ','
    if ([string]$resource.type -cne $expected.type -or
        $rights -cne $expected.rights -or
        [Convert]::ToUInt32($resource.arg0) -ne $expected.arg0 -or
        [Convert]::ToUInt64($resource.arg1) -ne $expected.arg1 -or
        ($null -ne $expected.arg2 -and
         [Convert]::ToUInt64($resource.arg2) -ne $expected.arg2)) {
        throw "Intel i915 GT service manifest resource slot $slot is outside the audited policy."
    }
    if ($expected.parent -ge 0) {
        if ([Convert]::ToUInt32($resource.parent_resource) -ne
            $expected.parent) {
            throw "Intel i915 GT service manifest resource slot $slot has an invalid parent."
        }
    } elseif ($resource.PSObject.Properties.Name -contains
              'parent_resource') {
        throw "Intel i915 GT service manifest resource slot $slot must not have a parent."
    }
}

& $clang @flags '-o' $object 'kernel/user/intel_i915_gt_service.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $linker '-T' 'kernel/user/user.ld' '-o' $elf $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $objcopy '-O' 'binary' $elf $binary
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& node 'scripts/make-driver-manifest.js' `
    $configPath $manifest
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built opt-in Intel A7A8 GT service artifacts under $out."
