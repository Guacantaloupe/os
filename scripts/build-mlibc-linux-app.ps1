param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64',
    [string]$MlibcBuildDir,
    [string]$MlibcIncludeDir,
    [string]$Output,
    [string]$Source = 'kernel/user/linux_mlibc_hello.c',
    [switch]$WithDbus
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$clang = if ($env:LLVM) { Join-Path $env:LLVM 'clang.exe' } `
         else { 'C:\Program Files\LLVM\bin\clang.exe' }
$target = if ($Architecture -eq 'aarch64') {
    'aarch64-unknown-linux-gnu'
} else {
    'x86_64-unknown-linux-gnu'
}
$uapi = if ($Architecture -eq 'aarch64') {
    'build/linux-libc-dev-arm64-root/usr/aarch64-linux-gnu/include'
} else {
    'build/linux-uapi-clean/usr/include'
}
if (-not $MlibcBuildDir) {
    $MlibcBuildDir = "build/mlibc-$Architecture-shared"
}
if (-not $MlibcIncludeDir) {
    if ($Architecture -eq 'aarch64') {
        $MlibcIncludeDir = 'build/mlibc-aarch64-shared-stage/include'
    } else {
        $MlibcIncludeDir = 'build/mlibc-x86_64-shared-stage/include'
    }
}
if (-not $Output) {
    if ($Architecture -eq 'aarch64') {
        $Output = 'build/mlibc-linux-app-aarch64.elf'
    } else {
        $Output = 'build/mlibc-linux-app.elf'
    }
}
$buildDir = [IO.Path]::GetFullPath($MlibcBuildDir)
$includeDir = [IO.Path]::GetFullPath($MlibcIncludeDir)
$outputPath = [IO.Path]::GetFullPath($Output)
$sysdeps = Join-Path $buildDir 'sysdeps/linux'
$libc = Join-Path $buildDir 'libc.so'
$stdioHeader = Join-Path $includeDir 'stdio.h'
$seekHeader = Join-Path $includeDir 'abi-bits/seek-whence.h'

# Meson's Windows DESTDIR staging can leave source-relative symlink text in
# abi-bits headers. Reinstall the built target into the shared stage so the
# compiler sees the resolved header contents for either architecture.
$needsInstall = -not (Test-Path -LiteralPath $stdioHeader -PathType Leaf) -or
                -not (Test-Path -LiteralPath $seekHeader -PathType Leaf)
if (-not $needsInstall) {
    $seekHeaderText = [IO.File]::ReadAllText($seekHeader)
    $needsInstall = $seekHeaderText.StartsWith('../../') -or
                    $seekHeaderText.StartsWith('..\..\')
}
if ($needsInstall) {
    $meson = Get-Command 'meson.exe' -ErrorAction SilentlyContinue
    if ($meson) {
        $meson = $meson.Source
    } else {
        $meson = @(
            'C:\msys64\mingw64\bin\meson.exe',
            'C:\msys64\clang64\bin\meson.exe'
        ) | Where-Object { Test-Path -LiteralPath $_ } |
            Select-Object -First 1
    }
    if (-not $meson) {
        throw 'Meson is required to stage resolved mlibc headers.'
    }
    $stageDir = Split-Path -Parent $includeDir
    & $meson install -C $buildDir --destdir $stageDir
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

foreach ($required in @(
    $clang,
    $stdioHeader,
    (Join-Path $sysdeps 'Scrt1.o'),
    (Join-Path $sysdeps 'crti.o'),
    (Join-Path $sysdeps 'crtn.o'),
    $libc
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required mlibc application input is missing: $required"
    }
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputPath) |
    Out-Null
$object = [IO.Path]::ChangeExtension($outputPath, '.o')
$clangResource = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath (Join-Path $clangResource 'include/stddef.h'))) {
    throw 'Clang resource headers are unavailable.'
}
$extraIncludes = @()
$extraLibraries = @()
if ($WithDbus) {
    if ($Architecture -ne 'x86_64') { throw 'The staged D-Bus target is x86_64.' }
    $dbusStage = [IO.Path]::GetFullPath('build/dbus-x86_64-stage/usr')
    foreach ($directory in @('include/dbus-1.0', 'lib/dbus-1.0/include')) {
        $path = Join-Path $dbusStage $directory
        if (-not (Test-Path -LiteralPath $path -PathType Container)) {
            throw "Missing D-Bus target headers: $path"
        }
        $extraIncludes += @('-isystem', $path)
    }
    $extraLibraries = @("-L$(Join-Path $dbusStage 'lib')", '-l:libdbus-1.so.3')
}
& $clang "--target=$target" '-std=c11' '-O2' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $includeDir @extraIncludes '-idirafter' $uapi `
    '-idirafter' (Join-Path $clangResource 'include') '-c' $Source `
    '-o' $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-fuse-ld=lld' '-nostdlib' `
    '-pie' '-Wl,-e,_start' '-Wl,--dynamic-linker,/lib/ld.so' `
    '-Wl,-z,now' '-Wl,-rpath,/lib' `
    (Join-Path $sysdeps 'Scrt1.o') (Join-Path $sysdeps 'crti.o') $object `
    '-L' $buildDir @extraLibraries '-lc' (Join-Path $sysdeps 'crtn.o') `
    '-o' $outputPath
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built mlibc $Architecture Linux application: $outputPath"
