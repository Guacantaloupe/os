param([string]$Output = 'build/usb-x86_64-stage')
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$nm = Join-Path $llvm 'llvm-nm.exe'
$readobj = Join-Path $llvm 'llvm-readobj.exe'
$stage = [IO.Path]::GetFullPath((Join-Path $repoRoot $Output))
$build = Join-Path $repoRoot 'build/libusb-hidapi-x86_64'
$objectsDir = Join-Path $build 'objects'
$stageInclude = Join-Path $stage 'usr/include'
$stageLib = Join-Path $stage 'usr/lib'
$stagePc = Join-Path $stageLib 'pkgconfig'
$compileInclude = Join-Path $build 'mlibc-include'

foreach ($tool in @($clang, $archiver, $nm, $readobj)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Required USB library build tool is missing: $tool"
    }
}
foreach ($path in @(
    'third_party/libusb/UPSTREAM.md',
    'third_party/libusb/libusb/libusbi.h',
    'third_party/hidapi/UPSTREAM.md',
    'third_party/hidapi/libusb/hid.c',
    'build/mlibc-x86_64-stage/include/pthread.h',
    'kernel/include/abi/usb_host.h')) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required USB library build input is missing: $path"
    }
}
if ((Get-Content 'third_party/libusb/UPSTREAM.md' -Raw) -notmatch
    '15a7ebb4d426c5ce196684347d2b7cafad862626') {
    throw 'Vendored libusb does not match pinned commit 15a7ebb4d426c5ce196684347d2b7cafad862626.'
}
if ((Get-Content 'third_party/hidapi/UPSTREAM.md' -Raw) -notmatch
    'd6b2a974608dec3b76fb1e36c189f22b9cf3650c') {
    throw 'Vendored HIDAPI does not match pinned commit d6b2a974608dec3b76fb1e36c189f22b9cf3650c.'
}
New-Item -ItemType Directory -Force -Path $objectsDir,$stageInclude,$stageLib,$stagePc | Out-Null
if (Test-Path -LiteralPath $compileInclude) {
    Remove-Item -LiteralPath $compileInclude -Recurse -Force
}
Copy-Item -LiteralPath 'build/mlibc-x86_64-stage/include' `
    -Destination $compileInclude -Recurse -Force
foreach ($abiHeader in Get-ChildItem -LiteralPath (Join-Path $compileInclude 'abi-bits') -File) {
    $firstLine = (Get-Content -LiteralPath $abiHeader.FullName -TotalCount 1).Trim()
    if ($firstLine.StartsWith('../../../../abis/linux/')) {
        $resolved = Join-Path 'third_party/mlibc/abis/linux' $abiHeader.Name
        if (-not (Test-Path -LiteralPath $resolved -PathType Leaf)) {
            throw "Cannot resolve mlibc ABI header link: $($abiHeader.Name)"
        }
        Copy-Item -LiteralPath $resolved -Destination $abiHeader.FullName -Force
    }
}

$config = @'
#define HAVE_CLOCK_GETTIME 1
#define HAVE_FCNTL_H 1
#define HAVE_POLL_H 1
#define HAVE_PTHREAD 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1
#define DEFAULT_VISIBILITY __attribute__((visibility("default")))
#define PACKAGE "libusb-1.0"
#define PACKAGE_NAME "libusb"
#define PACKAGE_VERSION "1.0.29"
#define VERSION "1.0.29"
'@
[IO.File]::WriteAllText((Join-Path $build 'config.h'), $config, [Text.UTF8Encoding]::new($false))

$flags = @(
    '--target=x86_64-unknown-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-fPIC', '-fvisibility=hidden', '-fno-stack-protector', '-D_GNU_SOURCE',
    '-DPLATFORM_POSIX',
    "-I$build", "-I$compileInclude",
    '-Ithird_party/mlibc/sysdeps/linux/include-internal',
    '-Ithird_party/mlibc/sysdeps/linux/x86_64',
    '-Ikernel/include/abi', '-Ithird_party/libusb/libusb',
    '-Ithird_party/libusb/libusb/os', '-Ithird_party/hidapi/hidapi',
    '-Ithird_party/hidapi/libusb'
)
$libusbSources = @(
    'third_party/libusb/libusb/core.c', 'third_party/libusb/libusb/descriptor.c',
    'third_party/libusb/libusb/hotplug.c', 'third_party/libusb/libusb/io.c',
    'third_party/libusb/libusb/strerror.c', 'third_party/libusb/libusb/sync.c',
    'third_party/libusb/libusb/os/events_posix.c',
    'third_party/libusb/libusb/os/threads_posix.c',
    'third_party/libusb/libusb/os/zinnia_usb.c'
)
$libusbObjects = @()
foreach ($source in $libusbSources) {
    $object = Join-Path $objectsDir "libusb-$([IO.Path]::GetFileNameWithoutExtension($source)).o"
    & $clang @flags '-c' $source '-o' $object
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $libusbObjects += $object
}
$hidFlags = @($flags | Where-Object { $_ -ne '-D_GNU_SOURCE' }) + `
    @('-DNO_ICONV', '-DHIDAPI_OS_ZINNIA')
$hidObjects = @()
foreach ($source in @('third_party/hidapi/libusb/hid.c',
                       'third_party/hidapi/libusb/zinnia_capabilities.c')) {
    $object = Join-Path $objectsDir "hidapi-$([IO.Path]::GetFileNameWithoutExtension($source)).o"
    & $clang @hidFlags '-c' $source '-o' $object
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $hidObjects += $object
}

$libusbArchive = Join-Path $stageLib 'libusb-1.0.a'
$hidapiArchive = Join-Path $stageLib 'libhidapi-libusb.a'
foreach ($archive in @($libusbArchive, $hidapiArchive)) {
    if (Test-Path -LiteralPath $archive) { Remove-Item -LiteralPath $archive -Force }
}
& $archiver 'rcsD' $libusbArchive @libusbObjects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $archiver 'rcsD' $hidapiArchive @hidObjects
if ($LASTEXITCODE) { exit $LASTEXITCODE }

New-Item -ItemType Directory -Force -Path `
    (Join-Path $stageInclude 'libusb-1.0'), (Join-Path $stageInclude 'hidapi') | Out-Null
Copy-Item 'third_party/libusb/libusb/libusb.h' (Join-Path $stageInclude 'libusb-1.0/libusb.h') -Force
Copy-Item 'third_party/libusb/libusb/os/zinnia_usb.h' (Join-Path $stageInclude 'libusb-1.0/zinnia_usb.h') -Force
Copy-Item 'third_party/hidapi/hidapi/hidapi.h' (Join-Path $stageInclude 'hidapi/hidapi.h') -Force
Copy-Item 'third_party/hidapi/hidapi/hidapi_os.h' (Join-Path $stageInclude 'hidapi/hidapi_os.h') -Force

$libusbPc = @'
prefix=${pcfiledir}/../..
libdir=${prefix}/lib
includedir=${prefix}/include
Name: libusb-1.0
Description: Capability-backed USB host library for the OS
Version: 1.0.29
Libs: -L${libdir} -lusb-1.0
Cflags: -I${includedir}/libusb-1.0
'@
$hidapiPc = @'
prefix=${pcfiledir}/../..
libdir=${prefix}/lib
includedir=${prefix}/include
Name: hidapi-libusb
Description: HIDAPI using the OS capability-backed libusb backend
Version: 0.15.0
Requires.private: libusb-1.0
Libs: -L${libdir} -lhidapi-libusb
Cflags: -I${includedir}/hidapi
'@
[IO.File]::WriteAllText((Join-Path $stagePc 'libusb-1.0.pc'), $libusbPc, [Text.UTF8Encoding]::new($false))
[IO.File]::WriteAllText((Join-Path $stagePc 'hidapi-libusb.pc'), $hidapiPc, [Text.UTF8Encoding]::new($false))

$imports = Join-Path $build 'undefined-symbols.txt'
$allObjects = @($libusbObjects + $hidObjects)
$definedSymbols = [System.Collections.Generic.HashSet[string]]::new(
    [StringComparer]::Ordinal)
foreach ($line in (& $nm '--defined-only' @allObjects)) {
    if ($line -match '^\s*[0-9A-Fa-f]+\s+[A-Za-z?]\s+(.+?)\s*$') {
        [void]$definedSymbols.Add($Matches[1])
    }
}
$runtimeImports = [System.Collections.Generic.SortedSet[string]]::new(
    [StringComparer]::Ordinal)
foreach ($line in (& $nm '--undefined-only' @allObjects)) {
    if ($line -match '^\s*U\s+(\S+)\s*$' -and
        -not $definedSymbols.Contains($Matches[1])) {
        [void]$runtimeImports.Add($Matches[1])
    }
}
$runtimeImports | Set-Content -LiteralPath $imports
foreach ($object in $allObjects) {
    $headerInfo = & $readobj '--file-headers' $object | Out-String
    if ($headerInfo -notmatch 'Format: elf64-x86-64') {
        throw "USB library object is not an x86_64 Linux ELF: $object"
    }
}
Write-Output "Built libusb 1.0.29 + HIDAPI 0.15.0 x86_64 Linux-ABI libraries: $stage"
Write-Output "External runtime import list: $imports"
