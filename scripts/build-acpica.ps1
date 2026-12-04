param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Arch = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$sourceRoot = 'third_party/acpica/upstream/source'
$outputRoot = "build/$Arch/acpica/core"
$directories = @(
    'dispatcher', 'events', 'executer', 'hardware', 'namespace',
    'parser', 'resources', 'tables', 'utilities'
)
$target = if ($Arch -eq 'x86_64') { 'x86_64-unknown-none' } else { 'aarch64-unknown-none' }
$flags = @(
    "--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-Wno-unused-parameter', '-Wno-null-pointer-subtraction',
    '-ffreestanding', '-fstack-protector-strong', '-fno-pic',
    '-mgeneral-regs-only', '-nostdlib', '-DACPI_OS_OS',
    '-DACPI_MACHINE_WIDTH=64', '-DACPI_USE_BUILTIN_STDARG',
    '-DACPI_USE_SYSTEM_CLIBRARY', '-include', 'kernel/src/string.h',
    '-DACPI_DEBUG_OUTPUT',
    "-I$sourceRoot/include", "-I$sourceRoot/include/platform",
    '-c'
)
if ($Arch -eq 'x86_64') {
    $flags += @('-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
        '-mno-sse2', '-mno-avx', '-msoft-float')
} else {
    $flags += @('-mcmodel=small')
}

$objects = @()
foreach ($directory in $directories) {
    $outputDirectory = Join-Path $outputRoot $directory
    New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
    $sources = Get-ChildItem (Join-Path $sourceRoot "components/$directory") `
        -Filter '*.c' -File
    foreach ($source in $sources) {
        $object = Join-Path $outputDirectory ($source.BaseName + '.o')
        & $clang @flags '-o' $object $source.FullName
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
        $objects += $object
    }
}

$archive = "build/$Arch/acpica.a"
if (Test-Path $archive) { Remove-Item -LiteralPath $archive }
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Host "ACPICA $Arch core archive assembled ($($objects.Count) objects): $archive"
Write-Output $archive
