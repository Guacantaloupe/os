param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64',
    [switch]$VerboseUsb
)
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$linker = Join-Path $llvm 'ld.lld.exe'
$out = "build/cherryusb-ring3-$Architecture"
$targetFlags = if ($Architecture -eq 'aarch64') {
    @('--target=aarch64-unknown-none', '-mgeneral-regs-only')
} else {
    @('--target=x86_64-unknown-none', '-mno-red-zone')
}
$entrySource = if ($Architecture -eq 'aarch64') {
    'kernel/user/cherryusb_host_entry_aarch64.S'
} else {
    'kernel/user/cherryusb_host_entry.S'
}
$linkerScript = if ($Architecture -eq 'aarch64') {
    'kernel/user/cherryusb_host_aarch64.ld'
} else {
    'kernel/user/cherryusb_host.ld'
}
$serviceVectorFlags = if ($Architecture -eq 'x86_64') {
    @('-mno-mmx', '-mno-sse', '-mno-sse2', '-mno-avx')
} else {
    @()
}
foreach ($required in @($clang, $archiver, $linker)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required CherryUSB Ring 3 build input is missing: $required"
    }
}
New-Item -ItemType Directory -Force -Path $out | Out-Null

Copy-Item -LiteralPath 'third_party/cherryusb/cherryusb_config_template.h' -Destination "$out/usb_config.h" -Force
$configPath = Join-Path $out 'usb_config.h'
$configText = Get-Content -LiteralPath $configPath -Raw
$configText = $configText.Replace(
    '#define CONFIG_USB_PRINTF(...) printf(__VA_ARGS__)',
    'int printf(const char *format, ...);' + [Environment]::NewLine +
        '#define CONFIG_USB_PRINTF(...) printf(__VA_ARGS__)')
$configText = $configText.Replace(
    '// #define CONFIG_USBHOST_MULT_HC', '#define CONFIG_USBHOST_MULT_HC')
$configText = $configText.Replace(
    '// #define CONFIG_USB_EHCI_CONFIGFLAG', '#define CONFIG_USB_EHCI_CONFIGFLAG')
$configText = $configText.Replace(
    '#define CONFIG_USBHOST_MAX_RHPORTS          1',
    '#define CONFIG_USBHOST_MAX_RHPORTS          4')
[IO.File]::WriteAllText($configPath, $configText, [Text.UTF8Encoding]::new($false))

$flags = @($targetFlags) + @(
    '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=small',
    '-nostdlib', '-DCONFIG_USBHOST',
    '-DCONFIG_USBHOST_HID', '-DCONFIG_USBHOST_MSC',
    '-DCONFIG_ZINNIA_RING3_OSAL',
    '-Ikernel/user/freestanding', '-Ikernel/include',
    '-Ikernel/include/freestanding', '-Ikernel/user',
    "-I$((Get-Location).Path)/$out",
    '-Ithird_party/cherryusb', '-Ithird_party/cherryusb/common',
    '-Ithird_party/cherryusb/core', '-Ithird_party/cherryusb/port/ehci',
    '-Ithird_party/cherryusb/class/hub', '-Ithird_party/cherryusb/class/hid',
    '-Ithird_party/cherryusb/class/msc', '-c'
)
if ($VerboseUsb) {
    $flags += '-DCONFIG_USB_DBG_LEVEL=USB_DBG_LOG'
}
$sources = @(
    'kernel/user/cherryusb_ring3_osal.c',
    'kernel/user/cherryusb_ring3_stdio.c',
    'kernel/user/cherryusb_ring3_strtol.c',
    'kernel/src/string.c',
    'third_party/cherryusb/core/usbh_core.c',
    'kernel/user/cherryusb_printer_class.c',
    'third_party/cherryusb/port/ehci/usb_hc_ehci.c',
    'third_party/cherryusb/class/hub/usbh_hub.c',
    'third_party/cherryusb/class/hid/usbh_hid.c',
    'third_party/cherryusb/class/msc/usbh_msc.c',
    'kernel/user/cherryusb_ring3_ehci_glue.c',
    'kernel/user/cherryusb_ehci_dma.c'
)
$objects = @()
foreach ($source in $sources) {
    $name = [IO.Path]::GetFileNameWithoutExtension($source)
    if ($source -eq 'kernel/user/cherryusb_ring3_osal.c') {
        $name = 'cherryusb_ring3_osal'
    }
    $object = Join-Path $out "$name.o"
    & $clang @flags '-o' $object $source
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}

$archive = "$out/libcherryusb-ring3.a"
if (Test-Path -LiteralPath $archive) {
    Remove-Item -LiteralPath $archive
}
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$serviceFlags = @($targetFlags) + @(
    '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=small'
) + $serviceVectorFlags + @(
    '-nostdlib', '-Ikernel/include', '-Ikernel/include/freestanding',
    '-Ikernel/user/freestanding', '-Ikernel/user', "-I$((Get-Location).Path)/$out",
    '-Ithird_party/cherryusb', '-Ithird_party/cherryusb/common',
    '-Ithird_party/cherryusb/core', '-Ithird_party/cherryusb/port/ehci',
    '-Ithird_party/cherryusb/class/hub', '-Ithird_party/cherryusb/class/hid',
    '-Ithird_party/cherryusb/class/msc',
    '-c'
)
$serviceObject = "$out/cherryusb_host_service.o"
$entryObject = "$out/cherryusb_host_entry.o"
& $clang @serviceFlags '-o' $serviceObject 'kernel/user/cherryusb_host_service.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $clang @serviceFlags '-o' $entryObject $entrySource
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$service = "$out/driver-cherryusb-host.elf"
& $linker '-T' $linkerScript '--no-undefined' '-o' $service `
    $entryObject $serviceObject '--whole-archive' $archive '--no-whole-archive'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output $archive
Write-Output $service
