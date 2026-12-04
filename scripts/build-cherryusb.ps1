param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Arch
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$target = if ($Arch -eq 'x86_64') { 'x86_64-unknown-none' } else { 'aarch64-unknown-none' }
$out = "build/$Arch/cherryusb"
New-Item -ItemType Directory -Force -Path $out | Out-Null
Copy-Item -LiteralPath 'third_party/cherryusb/cherryusb_config_template.h' `
    -Destination "$out/usb_config.h" -Force
$configPath = Join-Path $out 'usb_config.h'
$configText = Get-Content -LiteralPath $configPath -Raw
$configText = $configText.Replace(
    '#define CONFIG_USB_PRINTF(...) printf(__VA_ARGS__)',
    "void kprintf(const char *format, ...);`r`n#define CONFIG_USB_PRINTF(...) kprintf(__VA_ARGS__)")
$configText = $configText.Replace(
    '// #define CONFIG_USBHOST_MULT_HC',
    '#define CONFIG_USBHOST_MULT_HC')
$configText = $configText.Replace(
    '// #define CONFIG_USB_EHCI_CONFIGFLAG',
    '#define CONFIG_USB_EHCI_CONFIGFLAG')
Set-Content -LiteralPath $configPath -Value $configText -NoNewline

$flags = @("--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-nostdlib',
    '-DCONFIG_USBHOST', '-DCONFIG_USBHOST_HID', '-DCONFIG_USBHOST_MSC',
    '-DCONFIG_ZINNIA_KERNEL_OSAL',
    "-I$repoRoot/kernel/include",
    "-I$repoRoot/kernel/include/freestanding",
    "-I$repoRoot/kernel/src",
    "-I$repoRoot/$out", "-I$repoRoot/third_party/cherryusb",
    "-I$repoRoot/third_party/cherryusb/common",
    "-I$repoRoot/third_party/cherryusb/core",
    "-I$repoRoot/third_party/cherryusb/port/ehci",
    "-I$repoRoot/third_party/cherryusb/class/hub",
    "-I$repoRoot/third_party/cherryusb/class/hid",
    "-I$repoRoot/third_party/cherryusb/class/msc", '-c')
if ($Arch -eq 'x86_64') {
    $flags += @('-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
        '-mno-sse2', '-mno-avx', '-msoft-float', '-mgeneral-regs-only')
} else {
    $flags += @('-mcmodel=small')
}

$sources = @(
    'kernel/src/usb/cherryusb_osal.c',
    'kernel/src/usb/cherryusb_osal_selftest.c',
    'third_party/cherryusb/core/usbh_core.c',
    'third_party/cherryusb/port/ehci/usb_hc_ehci.c',
    'third_party/cherryusb/class/hub/usbh_hub.c',
    'third_party/cherryusb/class/hid/usbh_hid.c',
    'third_party/cherryusb/class/msc/usbh_msc.c'
)
$objects = @()
foreach ($source in $sources) {
    $object = Join-Path $out (([IO.Path]::GetFileNameWithoutExtension($source)) + '.o')
    & $clang @flags '-o' $object $source
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}

$archive = "build/$Arch/cherryusb.a"
if (Test-Path $archive) { Remove-Item -LiteralPath $archive }
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output $archive
