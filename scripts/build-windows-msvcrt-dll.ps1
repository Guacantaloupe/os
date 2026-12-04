$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'lld-link.exe'
$readobj = Join-Path $llvm 'llvm-readobj.exe'
$source = 'third_party/windows-driver-reimpl/src/win32/msvcrt/msvcrt.c'
$heapShim = 'kernel/user/windows_msvcrt_heap.c'
$exports = 'config/windows/msvcrt.def'
$output = 'build/windows-dll'
$object = Join-Path $output 'msvcrt.obj'
$heapObject = Join-Path $output 'msvcrt-heap.obj'
$dll = Join-Path $output 'msvcrt.dll'
$importLibrary = Join-Path $output 'msvcrt.lib'
$kernel32ImportLibrary = 'build/x86_64/user/kernel32.lib'

foreach ($required in @($clang, $linker, $readobj, $source, $heapShim,
                        $exports, $kernel32ImportLibrary)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required Windows CRT DLL build input is missing: $required"
    }
}

New-Item -ItemType Directory -Force -Path $output | Out-Null
& $clang '--target=x86_64-pc-windows-msvc' '-O2' '-ffreestanding' `
    '-fno-stack-protector' '-ffunction-sections' '-fdata-sections' `
    '-c' $source '-o' $object
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $clang '--target=x86_64-pc-windows-msvc' '-O2' '-ffreestanding' `
    '-fno-stack-protector' '-c' $heapShim '-o' $heapObject
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $linker '/dll' '/noentry' '/nodefaultlib' '/machine:x64' '/dynamicbase' `
    '/opt:ref' "/def:$exports" "/implib:$importLibrary" `
    "/out:$dll" $object $heapObject `
    $kernel32ImportLibrary
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$inspection = & $readobj '--file-headers' '--coff-exports' $dll
if ($LASTEXITCODE -ne 0) {
    throw "Could not inspect the generated Windows CRT DLL: $dll"
}
$inspectionText = $inspection -join "`n"
if ($inspectionText -notmatch '(?m)^Format: COFF-x86-64\s*$' -or
    $inspectionText -notmatch 'IMAGE_FILE_DLL' -or
    $inspectionText -notmatch '(?m)^\s+Magic: 0x20B\s*$') {
    throw "Generated CRT image is not an AMD64 PE DLL named msvcrt.dll: $dll"
}
foreach ($export in @('malloc', 'free', 'strlen', 'memcpy', 'memset',
                      '_strdup', 'strtol', '_atoi64', 'qsort', 'bsearch')) {
    if ($inspectionText -notmatch "(?m)^\s+Name: $([regex]::Escape($export))\s*$") {
        throw "Expected CRT export is missing from msvcrt.dll: $export"
    }
}
$imports = & $readobj '--coff-imports' $dll
if ($LASTEXITCODE -ne 0 -or ($imports -join "`n") -notmatch
    '(?m)^\s+Name: kernel32\.dll\s*$') {
    throw 'msvcrt.dll must import its process heap API from kernel32.dll.'
}

Write-Output "Built AMD64 msvcrt.dll with the reviewed export subset: $dll"
