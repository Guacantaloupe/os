$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$source = 'third_party/windows-driver-reimpl/src/ntoskrnl/ntoskrnl.c'
$output = 'build/x86_64/ntoskrnl-round1-native.o'
$ddk = if ($env:WINDOWS_DDK_INCLUDE) {
    $env:WINDOWS_DDK_INCLUDE
} else {
    'C:\mingw64\x86_64-w64-mingw32\include\ddk'
}
$compiler = if ($env:WINDOWS_DRIVER_CC) { $env:WINDOWS_DRIVER_CC } else { 'gcc' }
$objcopyTool = if ($env:WINDOWS_DRIVER_OBJCOPY) {
    $env:WINDOWS_DRIVER_OBJCOPY
} else {
    'C:\mingw64\bin\objcopy.exe'
}

foreach ($path in @($source, $ddk, $objcopyTool)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required ntoskrnl round-one input/tool is missing: $path"
    }
}
if (-not (Get-Command $compiler -ErrorAction SilentlyContinue)) {
    throw "Windows driver C compiler was not found: $compiler"
}

New-Item -ItemType Directory -Force -Path (Split-Path $output) | Out-Null
$coff = 'build/x86_64/ntoskrnl-round1-coff.o'
$arguments = @(
    '-c', '-O2', '-Wall', '-Wextra', '-ffreestanding',
    '-fno-stack-protector', '-fno-asynchronous-unwind-tables',
    '-fno-unwind-tables', '-mno-mmx', '-mno-sse', '-mno-sse2',
    '-mno-avx', '-msoft-float', '-include',
    'kernel/src/arch/x86_64/ntoskrnl_intrin_compat.h',
    '-D_AMD64_', '-DWIN64', "-I$ddk",
    $source, '-o', $coff
)
& $compiler @arguments
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $objcopyTool '--input-target=pe-x86-64' '--output-target=elf64-x86-64' `
    '--redefine-sym=memset=ntoskrnl_round1_memset' $coff $output
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& python 'scripts/fix-coff-rel32-elf.py' $output
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Built x86-64 native test object: $output"
