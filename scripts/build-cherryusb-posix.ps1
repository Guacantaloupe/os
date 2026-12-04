param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64',
    [switch]$ActiveEHCI
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$target = if ($Architecture -eq 'x86_64') {
    'x86_64-unknown-linux-gnu'
} else {
    'aarch64-unknown-linux-gnu'
}
$stage = "build/mlibc-$Architecture-shared-stage/include"
$out = if ($ActiveEHCI) {
    "build/cherryusb-ehci-posix-$Architecture"
} else {
    "build/cherryusb-posix-$Architecture"
}
$resourceDir = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$compilerHeaders = Join-Path $resourceDir 'include'

foreach ($required in @($clang, $archiver, "$stage/pthread.h",
                        "$stage/semaphore.h", "$compilerHeaders/stdarg.h")) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required CherryUSB POSIX build input is missing: $required"
    }
}

New-Item -ItemType Directory -Force -Path $out | Out-Null
Copy-Item -LiteralPath 'third_party/cherryusb/cherryusb_config_template.h' `
    -Destination "$out/usb_config.h" -Force
$configPath = Join-Path $out 'usb_config.h'
$configText = Get-Content -LiteralPath $configPath -Raw
$configText = $configText.Replace(
    '#define CONFIG_USB_PRINTF(...) printf(__VA_ARGS__)',
    'int printf(const char *format, ...);' + "`r`n" +
        '#define CONFIG_USB_PRINTF(...) printf(__VA_ARGS__)')
$configText = $configText.Replace(
    '// #define CONFIG_USBHOST_MULT_HC', '#define CONFIG_USBHOST_MULT_HC')
$configText = $configText.Replace(
    '// #define CONFIG_USB_EHCI_CONFIGFLAG', '#define CONFIG_USB_EHCI_CONFIGFLAG')
[IO.File]::WriteAllText($configPath, $configText,
    [Text.UTF8Encoding]::new($false))

$flags = @(
    "--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-fPIC', '-fno-stack-protector', '-nostdinc',
    '-isystem', $compilerHeaders, '-isystem', $stage,
    '-DCONFIG_USBHOST', '-DCONFIG_USBHOST_HID', '-DCONFIG_USBHOST_MSC',
    "-I$((Get-Location).Path)/$out",
    '-Ithird_party/cherryusb', '-Ithird_party/cherryusb/common',
    '-Ithird_party/cherryusb/core', '-Ithird_party/cherryusb/port/ehci',
    '-Ithird_party/cherryusb/class/hub', '-Ithird_party/cherryusb/class/hid',
    '-Ithird_party/cherryusb/class/msc', '-c'
)
if (-not $ActiveEHCI) {
    $flags += '-DCONFIG_ZINNIA_POSIX_OSAL'
}
$sources = @(
    'third_party/cherryusb/osal/usb_osal_posix.c',
    'third_party/cherryusb/core/usbh_core.c',
    'third_party/cherryusb/port/ehci/usb_hc_ehci.c',
    'third_party/cherryusb/class/hub/usbh_hub.c',
    'third_party/cherryusb/class/hid/usbh_hid.c',
    'third_party/cherryusb/class/msc/usbh_msc.c'
)
if ($ActiveEHCI) {
    $flags += @('-Ikernel/user', '-Ikernel/include')
    $sources += 'kernel/user/cherryusb_ehci_dma.c'
}
$objects = @()
foreach ($source in $sources) {
    $object = Join-Path $out (([IO.Path]::GetFileNameWithoutExtension($source)) + '.o')
    & $clang @flags '-o' $object $source
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}

$archiveName = if ($ActiveEHCI) {
    'libcherryusb-ehci-posix.a'
} else {
    'libcherryusb-posix.a'
}
$archive = "$out/$archiveName"
if (Test-Path -LiteralPath $archive) { Remove-Item -LiteralPath $archive }
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output $archive
