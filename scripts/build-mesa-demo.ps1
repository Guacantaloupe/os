param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64',
    [switch]$SkipSdlBuild,
    [switch]$SkipMesaBuild,
    [switch]$EnableVirgl
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
if ($EnableVirgl -and $Architecture -ne 'x86_64') {
    throw 'The Opt-in Mesa virgl demo is currently enabled only for x86_64.'
}

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$target = if ($Architecture -eq 'aarch64') {
    'aarch64-unknown-linux-gnu'
} else {
    'x86_64-unknown-linux-gnu'
}
$mesaBuild = if ($EnableVirgl) { "build/mesa-$Architecture-virgl" } else { "build/mesa-$Architecture" }
$sdlBuild = "build/sdl3-$Architecture"
$mlibcBuild = "build/mlibc-$Architecture-shared"
$mlibcInclude = "build/mlibc-$Architecture-shared-stage/include"
$sysdeps = Join-Path $mlibcBuild 'sysdeps/linux'
$output = if ($EnableVirgl) { "build/mesa-demo-$Architecture-virgl" } else { "build/mesa-demo-$Architecture" }
$runtimeLib = Join-Path $output 'lib'
$demoObject = Join-Path $output 'linux_mesa_egl_demo.o'
$demoElf = Join-Path $output 'os-mesa-egl-demo.elf'

if (-not $SkipMesaBuild) {
    & 'scripts/build-mesa.ps1' -Architecture $Architecture -EnableEgl -EnableVirgl:$EnableVirgl
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
if (-not $SkipSdlBuild) {
    & 'scripts/build-sdl3.ps1' -Architecture $Architecture
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

$egl = Join-Path $mesaBuild 'src/egl/libEGL.so.1.0.0'
$gallium = Join-Path $mesaBuild 'src/gallium/targets/dri/libgallium-26.3.1.so'
$sdl = Join-Path $sdlBuild 'libSDL3.a'
foreach ($required in @(
    $clang,
    $egl,
    $gallium,
    $sdl,
    (Join-Path $sysdeps 'Scrt1.o'),
    (Join-Path $sysdeps 'crti.o'),
    (Join-Path $sysdeps 'crtn.o'),
    (Join-Path $mlibcBuild 'libc.so'),
    (Join-Path $mlibcBuild 'libpthread.so'),
    (Join-Path $mlibcBuild 'libm.so'),
    (Join-Path $mlibcBuild 'libdl.so'),
    (Join-Path $mlibcBuild 'librt.so')
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required Mesa demo input is missing: $required"
    }
}

New-Item -ItemType Directory -Force -Path $output, $runtimeLib | Out-Null
Copy-Item -LiteralPath $egl -Destination (Join-Path $runtimeLib 'libEGL.so.1') -Force
Copy-Item -LiteralPath $gallium -Destination (Join-Path $runtimeLib 'libgallium-26.3.1.so') -Force

$include = 'third_party/mesa-26.3.1/include'
$sdlInclude = Join-Path $sdlBuild 'include'
& $clang "--target=$target" '-std=c11' '-O2' '-fPIE' '-fno-stack-protector' `
    '-isystem' $include '-isystem' $sdlInclude '-isystem' $mlibcInclude `
    '-c' 'kernel/user/linux_mesa_egl_demo.c' '-o' $demoObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-fuse-ld=lld' '-nostdlib' '-pie' `
    '-Wl,-e,_start' '-Wl,--dynamic-linker,/lib/ld.so' '-Wl,-z,now' `
    '-Wl,-rpath,/lib' (Join-Path $sysdeps 'Scrt1.o') `
    (Join-Path $sysdeps 'crti.o') $demoObject $sdl $egl `
    "-L$mlibcBuild" '-lc' '-lpthread' '-lm' '-ldl' '-lrt' `
    (Join-Path $sysdeps 'crtn.o') '-o' $demoElf
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built Mesa EGL framebuffer demo for $Architecture at $demoElf"
Write-Output "Runtime libraries staged in $runtimeLib"
