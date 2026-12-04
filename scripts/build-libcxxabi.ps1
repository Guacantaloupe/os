param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = 'C:/Program Files/LLVM/bin/clang.exe'
$python = 'C:/msys64/mingw64/bin/python.exe'
$target = if ($Architecture -eq 'aarch64') {
    'aarch64-unknown-linux-gnu'
} else {
    'x86_64-unknown-linux-gnu'
}
$processor = if ($Architecture -eq 'aarch64') { 'aarch64' } else { 'x86_64' }
$mlibcInclude = "build/mlibc-$Architecture-shared-stage/include"
$uapiInclude = if ($Architecture -eq 'aarch64') {
    'build/linux-libc-dev-arm64-root/usr/aarch64-linux-gnu/include'
} else {
    'build/linux-uapi-clean/usr/include'
}
$libcxxBuild = "build/libcxx-$Architecture-target"
$abiBuild = "build/libcxxabi-$Architecture-port"

foreach ($required in @(
    $llvm,
    $python,
    (Join-Path $mlibcInclude 'pthread.h'),
    (Join-Path $uapiInclude 'asm/unistd.h'),
    'third_party/llvm-project-23.1.6/libcxx/CMakeLists.txt',
    'third_party/llvm-project-23.1.6/libcxxabi/CMakeLists.txt'
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required libc++ ABI build input is missing: $required"
    }
}

$mlibc = [IO.Path]::GetFullPath($mlibcInclude)
$uapi = [IO.Path]::GetFullPath($uapiInclude)
$flagsC = "--target=$target -ffreestanding -isystem `"$mlibc`" -isystem `"$uapi`""
$flagsCxx = "--target=$target -ffreestanding -nostdinc++ -isystem `"$mlibc`" -isystem `"$uapi`""
$common = @(
    '-G', 'Ninja',
    '-DCMAKE_SYSTEM_NAME:STRING=Linux',
    "-DCMAKE_SYSTEM_PROCESSOR:STRING=$processor",
    "-DCMAKE_C_COMPILER:FILEPATH=$llvm",
    "-DCMAKE_CXX_COMPILER:FILEPATH=$llvm",
    "-DCMAKE_C_COMPILER_ARG1:STRING=--target=$target",
    "-DCMAKE_CXX_COMPILER_ARG1:STRING=--target=$target",
    "-DCMAKE_C_FLAGS:STRING=$flagsC",
    "-DCMAKE_CXX_FLAGS:STRING=$flagsCxx",
    '-DCMAKE_TRY_COMPILE_TARGET_TYPE:STRING=STATIC_LIBRARY',
    '-DCMAKE_POSITION_INDEPENDENT_CODE:BOOL=ON',
    "-DPython3_EXECUTABLE:FILEPATH=$python"
)

$libcxxArgs = @(
    '-S', 'third_party/llvm-project-23.1.6/libcxx',
    '-B', $libcxxBuild
) + $common + @(
    '-DLIBCXX_ENABLE_SHARED:BOOL=OFF',
    '-DLIBCXX_ENABLE_STATIC:BOOL=ON',
    '-DLIBCXX_CXX_ABI:STRING=none',
    '-DLIBCXX_ENABLE_THREADS:BOOL=ON',
    '-DLIBCXX_HAS_PTHREAD_API:BOOL=ON',
    # mlibc does not yet provide the locale C API libc++ expects.
    '-DLIBCXX_ENABLE_LOCALIZATION:BOOL=OFF',
    '-DLIBCXX_INCLUDE_TESTS:BOOL=OFF',
    '-DLIBCXX_INSTALL_HEADERS:BOOL=OFF',
    '-DLIBCXX_INSTALL_LIBRARY:BOOL=OFF'
)
& cmake @libcxxArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& cmake --build $libcxxBuild --target generate-cxx-headers -j 8
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$libcxxHeaders = [IO.Path]::GetFullPath((Join-Path $libcxxBuild 'include/c++/v1'))
$abiFlagsCxx = "--target=$target -ffreestanding -nostdinc++ -isystem `"$libcxxHeaders`" -isystem `"$mlibc`" -isystem `"$uapi`""
$abiArgs = @(
    '-S', 'third_party/llvm-project-23.1.6/libcxxabi',
    '-B', $abiBuild
) + $common + @(
    "-DCMAKE_CXX_FLAGS:STRING=$abiFlagsCxx",
    '-DLLVM_ENABLE_RUNTIMES:STRING=libcxxabi',
    '-DLIBCXXABI_ENABLE_SHARED:BOOL=OFF',
    '-DLIBCXXABI_ENABLE_STATIC:BOOL=ON',
    '-DLIBCXXABI_ENABLE_THREADS:BOOL=ON',
    '-DLIBCXXABI_HAS_PTHREAD_API:BOOL=ON',
    '-DLIBCXXABI_USE_LLVM_UNWINDER:BOOL=OFF',
    '-DLIBCXXABI_INCLUDE_TESTS:BOOL=OFF',
    '-DLIBCXXABI_INSTALL_HEADERS:BOOL=OFF',
    '-DLIBCXXABI_INSTALL_LIBRARY:BOOL=OFF'
)
& cmake @abiArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& cmake --build $abiBuild --target cxxabi_static -j 8
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$abiHeaders = [IO.Path]::GetFullPath((Join-Path $abiBuild 'include/c++/v1'))
$abiLibrary = [IO.Path]::GetFullPath((Join-Path $abiBuild 'lib'))
$libcxxWithAbiArgs = @(
    '-S', 'third_party/llvm-project-23.1.6/libcxx',
    '-B', $libcxxBuild
) + $common + @(
    '-DLIBCXX_ENABLE_SHARED:BOOL=OFF',
    '-DLIBCXX_ENABLE_STATIC:BOOL=ON',
    '-DLIBCXX_CXX_ABI:STRING=system-libcxxabi',
    "-DLIBCXX_CXX_ABI_INCLUDE_PATHS:STRING=$abiHeaders",
    "-DLIBCXX_CXX_ABI_LIBRARY_PATH:PATH=$abiLibrary",
    '-DLIBCXX_ENABLE_THREADS:BOOL=ON',
    '-DLIBCXX_HAS_PTHREAD_API:BOOL=ON',
    '-DLIBCXX_ENABLE_LOCALIZATION:BOOL=OFF',
    '-DLIBCXX_INCLUDE_TESTS:BOOL=OFF',
    '-DLIBCXX_INSTALL_HEADERS:BOOL=OFF',
    '-DLIBCXX_INSTALL_LIBRARY:BOOL=OFF'
)
& cmake @libcxxWithAbiArgs
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& cmake --build $libcxxBuild --target generate-cxx-headers -j 8
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& cmake --build $libcxxBuild --target cxx_static -j 8
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$libcxxArchive = Join-Path $libcxxBuild 'lib/libc++.a'
if (-not (Test-Path -LiteralPath $libcxxArchive -PathType Leaf)) {
    throw "libc++ archive was not produced: $libcxxArchive"
}

$archive = Join-Path $abiBuild 'lib/libc++abi.a'
if (-not (Test-Path -LiteralPath $archive -PathType Leaf)) {
    throw "libc++abi archive was not produced: $archive"
}
Write-Output "Built libc++ and libc++abi static archives for ${Architecture}."
