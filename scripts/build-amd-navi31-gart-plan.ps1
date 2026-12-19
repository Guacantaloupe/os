param(
    [string]$OutputDirectory = 'build/amd-navi31-gart-plan-x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$buildRoot = [IO.Path]::GetFullPath('build')
$out = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $out.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar,
                         [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must remain inside the workspace build directory.'
}
if (Test-Path -LiteralPath $out) {
    throw "Refusing to overwrite existing output directory $out. Choose a new OutputDirectory."
}

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
if (-not (Test-Path -LiteralPath $clang -PathType Leaf)) {
    throw "Required LLVM compiler is missing: $clang"
}

New-Item -ItemType Directory -Path $out | Out-Null
$object = Join-Path $out 'amd-navi31-gart-plan.o'
$flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-g',
    '-Wall', '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin',
    '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone',
    '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include', '-Ikernel/user', '-c')
& $clang @flags '-o' $object 'kernel/user/amd_navi31_gart_plan.c'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Output "Built CPU-only Navi 31 GART planner object under $out."
