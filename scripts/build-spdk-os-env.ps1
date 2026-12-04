param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$clang = if ($env:LLVM) { Join-Path $env:LLVM 'clang.exe' } `
         else { 'C:\Program Files\LLVM\bin\clang.exe' }
$archiver = if ($env:LLVM) { Join-Path $env:LLVM 'llvm-ar.exe' } `
            else { 'C:\Program Files\LLVM\bin\llvm-ar.exe' }
$stage = "build/mlibc-$Architecture-shared-stage/include"
$target = if ($Architecture -eq 'aarch64') { 'aarch64-unknown-linux-gnu' } `
          else { 'x86_64-unknown-linux-gnu' }
$resourceDir = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$compilerHeaders = Join-Path $resourceDir 'include'
$uapiHeaders = 'build/linux-uapi-clean/usr/include'
$output = "build/spdk-env-os-$Architecture"
foreach ($required in @($clang, $archiver, "$stage/stdio.h",
                        "$compilerHeaders/stdarg.h", "$uapiHeaders/asm/ioctls.h")) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required SPDK OS build input is missing: $required"
    }
}
New-Item -ItemType Directory -Force -Path $output | Out-Null

$flags = @(
    "--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fPIC', '-fno-stack-protector', '-nostdinc',
    '-isystem', $compilerHeaders, '-isystem', $stage,
    '-I', $uapiHeaders, '-Ithird_party/spdk/lib/env_os/include',
    '-Ithird_party/spdk/include', '-Ikernel/user', '-c'
)
$objects = @()
foreach ($source in @(
        'third_party/spdk/lib/env_os/env.c',
        'kernel/user/spdk_os_dma.c')) {
    $name = [IO.Path]::GetFileNameWithoutExtension($source)
    $object = Join-Path $output "$name.o"
    & $clang @flags '-o' $object $source
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}
$archive = Join-Path $output 'libspdk_env_os.a'
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output "Built the SPDK OS environment slice: $archive"
