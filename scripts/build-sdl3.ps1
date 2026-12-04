param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64'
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
$include = "build/mlibc-$Architecture-shared-stage/include"
$mlibcBuild = "build/mlibc-$Architecture-shared"
$sourceRoot = 'third_party/sdl3'
$out = "build/sdl3-$Architecture"
$sysdeps = Join-Path $mlibcBuild 'sysdeps/linux'

if (-not (Test-Path -LiteralPath (Join-Path $include 'pthread.h'))) {
    throw "mlibc $Architecture headers are missing at $include; build mlibc first."
}
New-Item -ItemType Directory -Force -Path "$out/obj", "$out/include/SDL3" | Out-Null
$config = Get-Content "$sourceRoot/include/build_config/SDL_build_config_minimal.h" -Raw
$config = $config.Replace('#define SDL_LOADSO_DUMMY 1', '')
$config = $config.Replace('#define SDL_THREADS_DISABLED 1', '')
$config = $config.Replace('#endif /* SDL_build_config_minimal_h_ */', @'
#define SDL_VIDEO_DRIVER_OS 1
#define SDL_FILESYSTEM_UNIX 1
#define SDL_FSOPS_POSIX 1
#define SDL_LOADSO_DLOPEN 1
#define SDL_LOCALE_UNIX 1
#define SDL_MISC_UNIX 1
#define SDL_STORAGE_GENERIC 1
#define SDL_THREAD_PTHREAD 1
#define SDL_TIME_UNIX 1
#define SDL_TIMER_UNIX 1
#define HAVE_DLOPEN 1
#define HAVE_O_CLOEXEC 1
#define HAVE_GETRESUID 1
#define HAVE_GETRESGID 1
#define HAVE_PTHREAD_H 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGS_H 1
#define HAVE_UNISTD_H 1
#endif /* SDL_build_config_minimal_h_ */
'@)
[IO.File]::WriteAllText((Join-Path $out 'SDL_build_config.h'), $config,
    [Text.UTF8Encoding]::new($false))
Get-ChildItem "$sourceRoot/include/SDL3" -Filter '*.h' -File |
    Where-Object { $_.Name -notlike 'SDL_test*' } |
    Copy-Item -Destination "$out/include/SDL3" -Force
Copy-Item 'kernel/user/sdl3/SDL_platform_custom.h' "$out/include/SDL3" -Force

# Build SDL's generic source set plus the OS framebuffer driver. Audio
# and input remain dummy backends until their OS services are available.
$sourceDirectories = @(
    'src', 'src/atomic', 'src/audio', 'src/camera', 'src/cpuinfo',
    'src/dynapi', 'src/events', 'src/io', 'src/io/generic',
    'src/libm',
    'src/core', 'src/core/unix', 'src/dialog', 'src/filesystem', 'src/haptic',
    'src/joystick', 'src/locale', 'src/misc', 'src/power', 'src/process',
    'src/render', 'src/render/software', 'src/stdlib', 'src/storage/generic',
    'src/thread', 'src/time/unix', 'src/timer', 'src/timer/unix',
    'src/video', 'src/video/yuv2rgb', 'src/audio/disk', 'src/audio/dummy',
    'src/camera/dummy', 'src/dialog/dummy', 'src/filesystem/dummy',
    'src/filesystem/unix', 'src/filesystem/posix', 'src/haptic/dummy',
    'src/joystick/dummy', 'src/locale/unix', 'src/loadso/dlopen',
    'src/main', 'src/main/generic', 'src/misc/unix', 'src/process/dummy',
    'src/sensor', 'src/sensor/dummy', 'src/thread/pthread',
    'src/tray', 'src/tray/dummy', 'src/video/dummy', 'src/video/os'
)
$sources = @()
foreach ($relativeDirectory in $sourceDirectories) {
    $directory = Join-Path $sourceRoot $relativeDirectory
    $sources += Get-ChildItem -LiteralPath $directory -Filter '*.c' -File -ErrorAction SilentlyContinue |
        ForEach-Object FullName
}
$sources += @(
    (Join-Path $sourceRoot 'src/thread/generic/SDL_syscond.c'),
    (Join-Path $sourceRoot 'src/thread/generic/SDL_sysrwlock.c')
)

$objects = @()
$sourcePrefix = [IO.Path]::GetFullPath($sourceRoot) +
    [IO.Path]::DirectorySeparatorChar
foreach ($source in $sources) {
    $relative = [IO.Path]::GetFullPath($source).Substring($sourcePrefix.Length)
    $objectName = ($relative -replace '[\\/]', '_') -replace '\.c$', '.o'
    $object = Join-Path "$out/obj" $objectName
    & $clang "--target=$target" '-std=gnu11' '-O2' '-DNDEBUG' '-fPIC' `
        '-DSDL_BUILDING_LIBRARY' '-DSDL_STATIC' '-Wno-unused-parameter' `
        '-include' 'kernel/user/sdl3/SDL_platform_custom.h' `
        "-I$out" "-I$include" "-I$sourceRoot/include" `
        '-Ikernel/include/abi' `
        "-I$sourceRoot/src" '-c' $source '-o' $object
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}

$archive = Join-Path $out 'libSDL3.a'
if (Test-Path -LiteralPath $archive) {
    Remove-Item -LiteralPath $archive -Force
}
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output "Built SDL3 OS framebuffer archive for $Architecture at $archive"

$demoObject = Join-Path "$out/obj" 'linux_sdl3_framebuffer_demo.o'
$demoElf = Join-Path $out 'os-sdl3-framebuffer-demo.elf'
& $clang "--target=$target" '-std=c11' '-O2' '-fPIE' `
    '-fno-stack-protector' '-DSDL_STATIC' `
    '-isystem' $include "-I$out/include" "-I$sourceRoot/include" `
    '-c' 'kernel/user/linux_sdl3_framebuffer_demo.c' '-o' $demoObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

foreach ($required in @(
    (Join-Path $sysdeps 'Scrt1.o'),
    (Join-Path $sysdeps 'crti.o'),
    (Join-Path $sysdeps 'crtn.o'),
    (Join-Path $mlibcBuild 'libc.so'),
    (Join-Path $mlibcBuild 'libpthread.so'),
    (Join-Path $mlibcBuild 'libm.so')
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required SDL3 application input is missing: $required"
    }
}
& $clang "--target=$target" '-fuse-ld=lld' '-nostdlib' '-pie' `
    '-Wl,-e,_start' '-Wl,--dynamic-linker,/lib/ld.so' '-Wl,-z,now' `
    '-Wl,-rpath,/lib' (Join-Path $sysdeps 'Scrt1.o') `
    (Join-Path $sysdeps 'crti.o') $demoObject $archive `
    "-L$mlibcBuild" '-lc' '-lpthread' '-lm' `
    (Join-Path $sysdeps 'crtn.o') '-o' $demoElf
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output "Built SDL3 framebuffer demo ELF for $Architecture at $demoElf"
