param(
    [ValidateSet('Fetch', 'PrepareTools', 'ConfigureBase', 'BuildCoreGui',
        'InstallCoreGui', 'BuildNetworkDbus', 'InstallNetworkDbus',
        'ConfigureWayland', 'BuildWaylandClient',
        'InstallWayland', 'ConfigureShaderTools', 'BuildShaderTools',
        'InstallShaderTools', 'ConfigureHostShaderTools',
        'BuildHostShaderTools', 'InstallHostShaderTools',
        'ConfigureHostDeclarative', 'BuildHostDeclarative',
        'InstallHostDeclarative', 'ConfigureDeclarative',
        'BuildDeclarative', 'InstallDeclarative', 'Verify')]
    [string]$Action = 'Fetch',
    [ValidateRange(1, 2)]
    [int]$Jobs = 1
)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root

$version = '6.12.1'
$qtBaseArchiveName = "qtbase-everywhere-src-$version.tar.xz"
$qtWaylandArchiveName = "qtwayland-everywhere-src-$version.tar.xz"
$qtShaderToolsArchiveName = "qtshadertools-everywhere-src-$version.tar.xz"
$qtDeclarativeArchiveName = "qtdeclarative-everywhere-src-$version.tar.xz"
$llvmVersion = '23.1.6'
$llvmArchiveName = "llvm-project-$llvmVersion.src.tar.xz"
$qtBaseSha256 = 'cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53'
$qtWaylandSha256 = '226cafcfd3b8c009f178d157d0772f902f6ee693ee39d219aba50eef0473c143'
$qtShaderToolsSha256 = 'f8c5b9c91eca0927198918c537d1b4d515f96dc9a3b178a88a1ff1d2f85c7877'
$qtDeclarativeSha256 = '91853e52d7ba958bfd85ea46b5efcf4a3b28b02e7bcd0e7c97a7b797ed6d1ecc'
$llvmArchiveSha256 = 'd3b86ab29cfb4445a6652e5c2642ccc75e04e38084dde3701d323320f35a31da'
$hostRuntimePackageRoot = 'https://repo.msys2.org/mingw/clang64'
$hostLibcxxRuntimeName = 'mingw-w64-clang-x86_64-libc++-runtime-23.1.6-2-any.pkg.tar.zst'
$hostLibunwindName = 'mingw-w64-clang-x86_64-libunwind-23.1.6-2-any.pkg.tar.zst'
$hostZlibName = 'mingw-w64-clang-x86_64-zlib-1.4-2-any.pkg.tar.zst'
$hostLibcxxRuntimeSha256 = '959e157e201d521fb23e5ce60d72b948fa37eb0d9a101f52405d4b8de7d98304'
$hostLibunwindSha256 = 'd505026a0cbc05a67d194b523bc109cfbc476c706b136329c6498a814843aeeb'
$hostZlibSha256 = '346b9f1fec4339ed3a7ca0280de060bdfe8e52294193331c40629ca741a9b109'
$qtArchiveRoot = "https://download.qt.io/archive/qt/6.12/$version/submodules"
$llvmArchiveUrl = "https://github.com/llvm/llvm-project/releases/download/llvmorg-$llvmVersion/$llvmArchiveName"
$sourceRoot = 'build/qt6-sources'
$qtBaseSource = Join-Path $sourceRoot "qtbase-everywhere-src-$version"
$qtWaylandSource = Join-Path $sourceRoot "qtwayland-everywhere-src-$version"
$qtShaderToolsSource = Join-Path $sourceRoot "qtshadertools-everywhere-src-$version"
$qtDeclarativeSource = Join-Path $sourceRoot "qtdeclarative-everywhere-src-$version"
$qtBaseArchive = Join-Path $sourceRoot $qtBaseArchiveName
$qtWaylandArchive = Join-Path $sourceRoot $qtWaylandArchiveName
$qtShaderToolsArchive = Join-Path $sourceRoot $qtShaderToolsArchiveName
$qtDeclarativeArchive = Join-Path $sourceRoot $qtDeclarativeArchiveName
$llvmArchive = Join-Path $sourceRoot $llvmArchiveName
$llvmSourceRoot = "build/llvm-project-$llvmVersion.src"
$compilerRtSource = Join-Path $llvmSourceRoot 'compiler-rt'
$hostRuntimePackageDir = 'build/qt6-host-runtime/packages'
$hostRuntimeStage = 'build/qt6-host-runtime/bin'

$qtBaseBuild = 'build/qt6-x86_64-target-asm'
$qtWaylandBuild = 'build/qtwayland-x86_64-target'
$qtShaderToolsBuild = 'build/qtshadertools-x86_64-target'
$qtDeclarativeBuild = 'build/qtdeclarative-x86_64-target'
$qtHostShaderToolsBuild = 'build/qtshadertools-host-x86_64'
$qtHostDeclarativeBuild = 'build/qtdeclarative-host-x86_64'
$compilerRtBuild = 'build/compiler-rt-x86_64-builtins'
$qtStage = 'build/qt6-x86_64-stage/usr'
$dbusStage = 'build/dbus-x86_64-stage/usr'
$hostToolBuild = 'build/qt6-host-wayland-scanner'
$hostToolStage = 'build/qt6-host-tools/usr'
$unwindBuild = 'build/libunwind-x86_64-elfasm'
$mlibcStage = 'build/mlibc-x86_64-shared-stage'
$uapiStage = 'build/linux-uapi-clean/usr/include'
$waylandStage = 'build/wayland-x86_64-stage/usr'
$libffiStage = 'build/libffi-x86_64-stage/usr'
$libcxxBuild = 'build/libcxx-x86_64-target'
$libcxxabiBuild = 'build/libcxxabi-x86_64-qt-pic'

$llvmBin = if ($env:LLVM) { $env:LLVM } else { 'C:/msys64/clang64/bin' }
$hostQt = if ($env:QT_HOST_PATH) { $env:QT_HOST_PATH } else { 'C:/msys64/clang64' }
$clang = Join-Path $llvmBin 'clang.exe'
$clangxx = Join-Path $llvmBin 'clang++.exe'
$llvmAr = Join-Path $llvmBin 'llvm-ar.exe'
$llvmRanlib = Join-Path $llvmBin 'llvm-ranlib.exe'
$llvmReadobj = Join-Path $llvmBin 'llvm-readobj.exe'
$llvmNm = Join-Path $llvmBin 'llvm-nm.exe'
$cmake = (Get-Command cmake -ErrorAction Stop).Source
$ninja = (Get-Command ninja -ErrorAction Stop).Source
$tar = (Get-Command tar.exe -ErrorAction Stop).Source
$env:PATH = "$([IO.Path]::GetFullPath($hostRuntimeStage));$(Join-Path $hostQt 'bin');$llvmBin;$env:PATH"

function ConvertTo-CMakePath([string]$Path) {
    return [IO.Path]::GetFullPath($Path).Replace('\', '/')
}

function Write-Utf8File([string]$Path, [string]$Content) {
    $parent = Split-Path -Parent $Path
    New-Item -ItemType Directory -Force -Path $parent | Out-Null
    $fullPath = [IO.Path]::GetFullPath($Path)
    if ((Test-Path -LiteralPath $fullPath -PathType Leaf) -and
        [IO.File]::ReadAllText($fullPath) -ceq $Content) {
        return
    }
    [IO.File]::WriteAllText($fullPath, $Content,
        [Text.UTF8Encoding]::new($false))
}

function Invoke-Checked([string]$Executable, [string[]]$Arguments,
                        [string]$Description) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Description failed with exit code $LASTEXITCODE."
    }
}

function Ensure-PinnedArchive([string]$Path, [string]$Url, [string]$Sha256) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        $temporary = "$Path.$PID.partial"
        Invoke-WebRequest -Uri $Url -OutFile $temporary -TimeoutSec 180
        $downloadHash = (Get-FileHash -LiteralPath $temporary -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($downloadHash -ne $Sha256) {
            throw "SHA-256 mismatch for $Url; got $downloadHash, expected $Sha256. Preserved $temporary."
        }
        Move-Item -LiteralPath $temporary -Destination $Path
    }

    $actualHash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actualHash -ne $Sha256) {
        throw "Existing archive has unexpected SHA-256 ($actualHash): $Path"
    }
}

function Ensure-ExtractedSource([string]$Archive, [string]$Destination,
                                [string]$ExpectedCMakeLists) {
    if (Test-Path -LiteralPath $ExpectedCMakeLists -PathType Leaf) {
        return
    }
    if (Test-Path -LiteralPath $Destination) {
        throw "Source directory exists without its expected CMakeLists.txt; preserving it: $Destination"
    }

    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    Invoke-Checked $tar @('-xf', (ConvertTo-CMakePath $Archive), '-C',
        (ConvertTo-CMakePath $Destination), '--strip-components=1') "Extracting $Archive"
    if (-not (Test-Path -LiteralPath $ExpectedCMakeLists -PathType Leaf)) {
        throw "Extracted source is missing $ExpectedCMakeLists"
    }
}

function Patch-QtDoubleConversionLocale {
    $source = Join-Path $qtBaseSource 'src/3rdparty/double-conversion/double-conversion/string-to-double.cc'
    $content = [IO.File]::ReadAllText((ConvertTo-CMakePath $source))
    if ($content.Contains("return static_cast<char>(ch - 'A' + 'a');")) {
        return
    }

    $pattern = 'inline char ToLower\(char ch\) \{\s*static const std::ctype<char>& cType =\s*std::use_facet<std::ctype<char> >\(std::locale::classic\(\)\);\s*return cType\.tolower\(ch\);\s*\}'
    $replacement = @'
inline char ToLower(char ch) {
  if (ch >= 'A' && ch <= 'Z')
    return static_cast<char>(ch - 'A' + 'a');
  return ch;
}
'@
    $updated = [regex]::Replace($content, $pattern, $replacement.TrimEnd(), 1)
    if ($updated -eq $content) {
        throw "Expected upstream double-conversion locale helper was not found: $source"
    }
    $updated = [regex]::Replace($updated, '(?m)^#include <locale>\r?\n', '', 1)
    Write-Utf8File $source $updated
}

function Ensure-LlvmCompilerRtSources {
    $builtinsCmake = Join-Path $compilerRtSource 'lib/builtins/CMakeLists.txt'
    $llvmCmakeModules = Join-Path $llvmSourceRoot 'llvm/cmake/modules/AddLLVM.cmake'
    $commonCmakePolicy = Join-Path $llvmSourceRoot 'cmake/Modules/CMakePolicy.cmake'
    if ((Test-Path -LiteralPath $builtinsCmake -PathType Leaf) -and
        (Test-Path -LiteralPath $llvmCmakeModules -PathType Leaf) -and
        (Test-Path -LiteralPath $commonCmakePolicy -PathType Leaf)) {
        return
    }

    New-Item -ItemType Directory -Force -Path $llvmSourceRoot | Out-Null
    Invoke-Checked $tar @('-xf', (ConvertTo-CMakePath $llvmArchive), '-C',
        (ConvertTo-CMakePath $llvmSourceRoot), '--strip-components=1',
        "llvm-project-$llvmVersion.src/compiler-rt",
        "llvm-project-$llvmVersion.src/cmake",
        "llvm-project-$llvmVersion.src/llvm/cmake/modules") `
        'Extracting pinned LLVM compiler-rt sources and CMake modules'
    foreach ($required in @($builtinsCmake, $llvmCmakeModules, $commonCmakePolicy)) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Pinned LLVM compiler-rt source archive is missing $required"
        }
    }
}

function Stage-HostQtRuntime {
    $packages = @(
        @{ Name = $hostLibcxxRuntimeName; Sha256 = $hostLibcxxRuntimeSha256; File = 'clang64/bin/libc++.dll' },
        @{ Name = $hostLibunwindName; Sha256 = $hostLibunwindSha256; File = 'clang64/bin/libunwind.dll' },
        @{ Name = $hostZlibName; Sha256 = $hostZlibSha256; File = 'clang64/bin/libz-1.dll' }
    )
    New-Item -ItemType Directory -Force -Path $hostRuntimeStage | Out-Null
    foreach ($package in $packages) {
        $archive = Join-Path $hostRuntimePackageDir $package.Name
        Ensure-PinnedArchive $archive "$hostRuntimePackageRoot/$($package.Name)" $package.Sha256
        Invoke-Checked $tar @('-xf', (ConvertTo-CMakePath $archive), '-C',
            (ConvertTo-CMakePath $hostRuntimeStage), '--strip-components=2', $package.File) `
            "Staging pinned host Qt dependency $($package.File)"
    }
    $env:PATH = "$(ConvertTo-CMakePath (Join-Path $hostToolStage 'bin'));$(ConvertTo-CMakePath (Join-Path $hostToolStage 'libexec'));$(ConvertTo-CMakePath $hostRuntimeStage);$(ConvertTo-CMakePath (Join-Path $hostQt 'bin'));$(ConvertTo-CMakePath $llvmBin);$env:PATH"
}

function Fetch-Sources {
    Ensure-PinnedArchive $qtBaseArchive "$qtArchiveRoot/$qtBaseArchiveName" $qtBaseSha256
    Ensure-PinnedArchive $qtWaylandArchive "$qtArchiveRoot/$qtWaylandArchiveName" $qtWaylandSha256
    Ensure-PinnedArchive $qtShaderToolsArchive "$qtArchiveRoot/$qtShaderToolsArchiveName" $qtShaderToolsSha256
    Ensure-PinnedArchive $qtDeclarativeArchive "$qtArchiveRoot/$qtDeclarativeArchiveName" $qtDeclarativeSha256
    Ensure-PinnedArchive $llvmArchive $llvmArchiveUrl $llvmArchiveSha256
    Ensure-ExtractedSource $qtBaseArchive $qtBaseSource (Join-Path $qtBaseSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtWaylandArchive $qtWaylandSource (Join-Path $qtWaylandSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtShaderToolsArchive $qtShaderToolsSource (Join-Path $qtShaderToolsSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtDeclarativeArchive $qtDeclarativeSource (Join-Path $qtDeclarativeSource 'CMakeLists.txt')
    Ensure-LlvmCompilerRtSources
    Patch-QtDoubleConversionLocale
    Write-Output "Fetched and verified Qt $version Base, Wayland, ShaderTools and Declarative source archives."
}

function Get-TargetInputs {
    $resourceDir = (& $clang '-print-resource-dir').Trim()
    if ($LASTEXITCODE -ne 0 -or -not $resourceDir) {
        throw "Could not query the Clang resource directory from $clang"
    }

    $paths = @{
        Mlibc = ConvertTo-CMakePath $mlibcStage
        Uapi = ConvertTo-CMakePath $uapiStage
        Wayland = ConvertTo-CMakePath $waylandStage
        Libffi = ConvertTo-CMakePath $libffiStage
        CxxHeaders = ConvertTo-CMakePath (Join-Path $libcxxBuild 'include/c++/v1')
        CxxLib = ConvertTo-CMakePath (Join-Path $libcxxBuild 'lib')
        CxxAbiLib = ConvertTo-CMakePath (Join-Path $libcxxabiBuild 'lib')
        UnwindLib = ConvertTo-CMakePath (Join-Path $unwindBuild 'lib')
        QtStage = ConvertTo-CMakePath $qtStage
        CompilerRtLib = ConvertTo-CMakePath (Join-Path $qtStage "lib/clang/$(Split-Path $resourceDir -Leaf)/lib/linux")
        ResourceInclude = (ConvertTo-CMakePath $resourceDir) + '/include'
    }

    foreach ($required in @(
        (Join-Path $paths.Mlibc 'include/pthread.h'),
        (Join-Path $paths.Mlibc 'lib/libc.so'),
        (Join-Path $paths.Uapi 'asm/ioctls.h'),
        (Join-Path $paths.Uapi 'asm-generic/ioctls.h'),
        (Join-Path $paths.Uapi 'linux/sockios.h'),
        (Join-Path $paths.Wayland 'include/wayland-client.h'),
        (Join-Path $paths.Wayland 'lib/libwayland-client.a'),
        (Join-Path $paths.Libffi 'lib/libffi.a'),
        (Join-Path $paths.CxxHeaders 'vector'),
        (Join-Path $paths.CxxLib 'libc++.a'),
        (Join-Path $paths.CxxAbiLib 'libc++abi.a'),
        (Join-Path $paths.CompilerRtLib 'libclang_rt.builtins-x86_64.a'),
        $clang, $clangxx, $llvmAr, $llvmRanlib, $llvmReadobj, $llvmNm
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Required Qt target input is missing: $required"
        }
    }
    return $paths
}

function Write-TargetToolchains($Inputs) {
    $toolchainCommon = @"
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "$($clang.Replace('\','/'))")
set(CMAKE_CXX_COMPILER "$($clangxx.Replace('\','/'))")
set(CMAKE_ASM_COMPILER "$($clang.Replace('\','/'))")
set(CMAKE_C_COMPILER_TARGET x86_64-unknown-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET x86_64-unknown-linux-gnu)
set(CMAKE_ASM_COMPILER_TARGET x86_64-unknown-linux-gnu)
set(CMAKE_SYSROOT "$($Inputs.Mlibc)")
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_FLAGS_INIT "-nostdinc -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -fPIC")
set(CMAKE_CXX_FLAGS_INIT "-nostdinc -nostdinc++ -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.CxxHeaders) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -fPIC")
set(CMAKE_FIND_ROOT_PATH "$($Inputs.Mlibc);$($Inputs.Wayland);$($Inputs.Libffi);$($Inputs.QtStage);$($Inputs.CompilerRtLib)")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY ON)
"@
    $targetLinkDirs = "-L$($Inputs.Mlibc)/lib -L$($Inputs.CxxLib) -L$($Inputs.CxxAbiLib) -L$($Inputs.UnwindLib) -L$($Inputs.Libffi)/lib -L$($Inputs.CompilerRtLib)"
    $targetLinkLibs = '-lc++ -lc++abi -lunwind -lffi -lclang_rt.builtins-x86_64 -lc -lm -lpthread'
    $toolchain = $toolchainCommon + "`n" + @"
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,-e,main -fuse-ld=lld -nostdlib $targetLinkDirs $targetLinkLibs")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld -nostdlib $targetLinkDirs $targetLinkLibs")
"@
    $bootstrapLinkDirs = "-L$($Inputs.Mlibc)/lib -L$($Inputs.CxxLib) -L$($Inputs.CxxAbiLib)"
    $bootstrapLinkLibs = '-lc++ -lc++abi -lc -lm -lpthread'
    $bootstrapToolchain = $toolchainCommon + "`n" + @"
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,-e,main -fuse-ld=lld -nostdlib $bootstrapLinkDirs $bootstrapLinkLibs")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld -nostdlib $bootstrapLinkDirs $bootstrapLinkLibs")
"@
    $toolchainPath = Join-Path 'build' 'qt6-x86_64-toolchain.cmake'
    Write-Utf8File $toolchainPath $toolchain
    $unwindToolchainPath = Join-Path 'build' 'libunwind-x86_64-toolchain.cmake'
    Write-Utf8File $unwindToolchainPath $bootstrapToolchain
    return @{
        Qt = ConvertTo-CMakePath $toolchainPath
        Unwind = ConvertTo-CMakePath $unwindToolchainPath
    }
}

function Prepare-TargetUnwind($Inputs, $Toolchains) {
    $hookPath = Join-Path 'build' 'qt6-enable-asm-language.cmake'
    Write-Utf8File $hookPath "enable_language(ASM)`n"
    $unwindSource = 'third_party/llvm-project-23.1.6/libunwind'
    foreach ($required in @(
        (Join-Path $unwindSource 'CMakeLists.txt'),
        (Join-Path $unwindSource 'src/UnwindRegistersSave.S'),
        (Join-Path $unwindSource 'src/UnwindRegistersRestore.S')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Pinned LLVM libunwind source is missing: $required"
        }
    }

    $configure = @(
        '-S', $unwindSource, '-B', $unwindBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Unwind)",
        "-DCMAKE_PROJECT_INCLUDE=$(ConvertTo-CMakePath $hookPath)",
        '-DCMAKE_BUILD_TYPE=Release',
        '-DLIBUNWIND_ENABLE_SHARED=OFF', '-DLIBUNWIND_ENABLE_STATIC=ON',
        '-DLIBUNWIND_INCLUDE_TESTS=OFF', '-DLIBUNWIND_INCLUDE_DOCS=OFF',
        '-DLIBUNWIND_INSTALL_HEADERS=OFF', '-DLIBUNWIND_INSTALL_LIBRARY=OFF',
        '-DLIBUNWIND_ENABLE_PEDANTIC=OFF'
    )
    Invoke-Checked $cmake $configure 'Configuring LLVM libunwind for x86_64'
    Invoke-Checked $cmake @('--build', $unwindBuild, '--target', 'unwind_static', '--parallel', "$Jobs") `
        'Building real LLVM libunwind for x86_64'

    $archive = Join-Path $unwindBuild 'lib/libunwind.a'
    $saveObject = Join-Path $unwindBuild 'src/CMakeFiles/unwind_static_objects.dir/UnwindRegistersSave.S.o'
    $restoreObject = Join-Path $unwindBuild 'src/CMakeFiles/unwind_static_objects.dir/UnwindRegistersRestore.S.o'
    foreach ($object in @($saveObject, $restoreObject)) {
        $header = & $llvmReadobj '--file-headers' $object
        if ($LASTEXITCODE -ne 0 -or ($header -join "`n") -notmatch '(?m)^Format:\s+elf64-x86-64\s*$') {
            throw "LLVM libunwind assembly object is not x86_64 ELF: $object"
        }
    }
    $symbols = & $llvmNm '-g' $archive
    if ($LASTEXITCODE -ne 0 -or ($symbols -join "`n") -notmatch '(?m)\bT\s+__unw_getcontext\b' -or
        ($symbols -join "`n") -notmatch '(?m)\bT\s+__libunwind_Registers_x86_64_jumpto\b') {
        throw "Real x86_64 context-switch symbols are missing from $archive"
    }
}

function Prepare-PicCxxAbi {
    $abiSource = 'third_party/llvm-project-23.1.6/libcxxabi'
    $libcxxHeaders = ConvertTo-CMakePath (Join-Path $libcxxBuild 'include/c++/v1')
    $mlibcHeaders = ConvertTo-CMakePath (Join-Path $mlibcStage 'include')
    $uapiHeaders = ConvertTo-CMakePath $uapiStage
    $compiler = ConvertTo-CMakePath $clangxx
    $cCompiler = ConvertTo-CMakePath $clang
    foreach ($required in @(
        (Join-Path $abiSource 'CMakeLists.txt'),
        (Join-Path $libcxxBuild 'include/c++/v1/vector'),
        (Join-Path $mlibcHeaders 'pthread.h'),
        (Join-Path $uapiHeaders 'asm/unistd.h')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "PIC libc++abi build input is missing: $required"
        }
    }

    $cFlags = "-nostdinc -isystem $uapiHeaders -isystem $mlibcHeaders"
    $cxxFlags = "-nostdinc++ -fPIC -isystem $libcxxHeaders -isystem $uapiHeaders -isystem $mlibcHeaders"
    $configure = @(
        '-S', $abiSource, '-B', $libcxxabiBuild, '-G', 'Ninja',
        '-DCMAKE_SYSTEM_NAME=Linux', '-DCMAKE_SYSTEM_PROCESSOR=x86_64',
        "-DCMAKE_C_COMPILER=$cCompiler", "-DCMAKE_CXX_COMPILER=$compiler",
        '-DCMAKE_C_COMPILER_TARGET=x86_64-unknown-linux-gnu',
        '-DCMAKE_CXX_COMPILER_TARGET=x86_64-unknown-linux-gnu',
        "-DCMAKE_SYSROOT=$(ConvertTo-CMakePath $mlibcStage)",
        "-DCMAKE_C_FLAGS=$cFlags", "-DCMAKE_CXX_FLAGS=$cxxFlags",
        '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY',
        '-DCMAKE_POSITION_INDEPENDENT_CODE=ON',
        '-DCMAKE_BUILD_TYPE=Release', '-DLIBCXXABI_ENABLE_SHARED=OFF',
        '-DLIBCXXABI_ENABLE_STATIC=ON', '-DLIBCXXABI_ENABLE_THREADS=ON',
        '-DLIBCXXABI_HAS_PTHREAD_API=ON', '-DLIBCXXABI_USE_LLVM_UNWINDER=OFF',
        '-DLIBCXXABI_INCLUDE_TESTS=OFF', '-DLIBCXXABI_INSTALL_HEADERS=OFF',
        '-DLIBCXXABI_INSTALL_LIBRARY=OFF'
    )
    Invoke-Checked $cmake $configure 'Configuring PIC libc++abi for Qt shared libraries'
    Invoke-Checked $cmake @('--build', $libcxxabiBuild, '--target', 'cxxabi_static', '--parallel', "$Jobs") `
        'Building PIC libc++abi for Qt shared libraries'
}

function Prepare-CompilerRt {
    $builtinsSource = Join-Path $compilerRtSource 'lib/builtins'
    $resourceDir = (& $clang '-print-resource-dir').Trim()
    if ($LASTEXITCODE -ne 0 -or -not $resourceDir) {
        throw "Could not query the Clang resource directory from $clang"
    }
    $resourceInclude = ConvertTo-CMakePath (Join-Path $resourceDir 'include')
    $mlibcHeaders = ConvertTo-CMakePath (Join-Path $mlibcStage 'include')
    $uapiHeaders = ConvertTo-CMakePath $uapiStage
    $cxxHeaders = ConvertTo-CMakePath (Join-Path $libcxxBuild 'include/c++/v1')
    $sysroot = ConvertTo-CMakePath $mlibcStage
    $targetArchive = Join-Path $compilerRtBuild 'lib/linux/libclang_rt.builtins-x86_64.a'
    $stageDir = Join-Path $qtStage "lib/clang/$(Split-Path $resourceDir -Leaf)/lib/linux"
    $stageArchive = Join-Path $stageDir 'libclang_rt.builtins-x86_64.a'
    $cFlags = "-ffreestanding -fPIC -nostdinc -idirafter $resourceInclude -isystem $uapiHeaders -isystem $mlibcHeaders"
    $cxxFlags = "-ffreestanding -fPIC -nostdinc++ -idirafter $resourceInclude -isystem $cxxHeaders -isystem $uapiHeaders -isystem $mlibcHeaders"
    $configure = @(
        '-S', $builtinsSource, '-B', $compilerRtBuild, '-G', 'Ninja',
        '-DCMAKE_SYSTEM_NAME=Linux', '-DCMAKE_SYSTEM_PROCESSOR=x86_64',
        "-DCMAKE_C_COMPILER=$(ConvertTo-CMakePath $clang)",
        "-DCMAKE_CXX_COMPILER=$(ConvertTo-CMakePath $clangxx)",
        "-DCMAKE_ASM_COMPILER=$(ConvertTo-CMakePath $clang)",
        '-DCMAKE_C_COMPILER_TARGET=x86_64-unknown-linux-gnu',
        '-DCMAKE_CXX_COMPILER_TARGET=x86_64-unknown-linux-gnu',
        '-DCMAKE_ASM_COMPILER_TARGET=x86_64-unknown-linux-gnu',
        "-DCMAKE_SYSROOT=$sysroot", "-DCMAKE_C_FLAGS=$cFlags", "-DCMAKE_CXX_FLAGS=$cxxFlags",
        "-DCMAKE_AR=$(ConvertTo-CMakePath $llvmAr)",
        "-DCMAKE_RANLIB=$(ConvertTo-CMakePath $llvmRanlib)",
        '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY',
        '-DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON', '-DCOMPILER_RT_INCLUDE_TESTS=OFF',
        '-DCMAKE_BUILD_TYPE=Release'
    )
    Invoke-Checked $cmake $configure 'Configuring pinned LLVM compiler-rt builtins for x86_64'
    Invoke-Checked $cmake @('--build', $compilerRtBuild, '--target', 'clang_rt.builtins-x86_64', '--parallel', "$Jobs") `
        'Building x86_64 LLVM compiler-rt builtins'
    if (-not (Test-Path -LiteralPath $targetArchive -PathType Leaf)) {
        throw "LLVM compiler-rt builtins archive was not produced: $targetArchive"
    }
    $symbols = & $llvmNm '-g' $targetArchive
    if ($LASTEXITCODE -ne 0 -or ($symbols -join "`n") -notmatch '(?m)\bT\s+__udivti3\b' -or
        ($symbols -join "`n") -notmatch '(?m)\bT\s+__umodti3\b' -or
        ($symbols -join "`n") -notmatch '(?m)\bT\s+__udivmodti4\b') {
        throw "LLVM compiler-rt archive lacks x86_64 128-bit division helpers: $targetArchive"
    }
    New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
    Copy-Item -LiteralPath $targetArchive -Destination $stageArchive -Force
}

function Prepare-HostWaylandScanner {
    $hostCore = Join-Path $hostQt 'lib/cmake/Qt6/Qt6Config.cmake'
    $hostMoc = Join-Path $hostQt 'share/qt6/bin/moc.exe'
    $waylandScanner = Join-Path 'build/wayland-scanner/src' 'wayland-scanner.exe'
    foreach ($required in @($hostCore, $hostMoc, $waylandScanner)) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Host Qt or Wayland scanner prerequisite is missing: $required"
        }
    }

    $toolSource = Join-Path $qtBaseSource 'src/tools/qtwaylandscanner/qtwaylandscanner.cpp'
    $projectDir = Join-Path 'build' 'qt6-host-wayland-scanner-src'
    $projectFile = Join-Path $projectDir 'CMakeLists.txt'
    $project = @"
cmake_minimum_required(VERSION 3.25)
project(QtWaylandScannerHost LANGUAGES CXX)
find_package(Qt6 $version EXACT REQUIRED CONFIG COMPONENTS Core)
add_executable(qtwaylandscanner "$((ConvertTo-CMakePath $toolSource))")
target_link_libraries(qtwaylandscanner PRIVATE Qt6::Core)
set_target_properties(qtwaylandscanner PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
install(TARGETS qtwaylandscanner RUNTIME DESTINATION bin)
"@
    Write-Utf8File $projectFile $project

    $hostBuildArgs = @(
        '-S', $projectDir, '-B', $hostToolBuild, '-G', 'Ninja',
        "-DCMAKE_C_COMPILER=$($clang.Replace('\','/'))",
        "-DCMAKE_CXX_COMPILER=$($clangxx.Replace('\','/'))",
        "-DCMAKE_PREFIX_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQt6_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake/Qt6'))",
        "-DCMAKE_INSTALL_PREFIX=$(ConvertTo-CMakePath $hostToolStage)"
    )
    $env:PATH = "$(ConvertTo-CMakePath $hostRuntimeStage);$(ConvertTo-CMakePath (Join-Path $hostQt 'bin'));$(ConvertTo-CMakePath $llvmBin);$env:PATH"
    Invoke-Checked $cmake $hostBuildArgs 'Configuring the Qt host Wayland scanner'
    Invoke-Checked $cmake @('--build', $hostToolBuild, '--target', 'qtwaylandscanner', '--parallel', "$Jobs") `
        'Building the Qt host Wayland scanner'
    Invoke-Checked $cmake @('--install', $hostToolBuild) 'Staging the Qt host Wayland scanner'

    $packageDir = Join-Path $hostToolStage 'lib/cmake/Qt6WaylandScannerTools'
    New-Item -ItemType Directory -Force -Path $packageDir | Out-Null
    $config = @'
set(Qt6WaylandScannerTools_FOUND TRUE)
set(Qt6WaylandScannerTools_VERSION "6.12.1")
if(NOT TARGET Qt6::qtwaylandscanner)
    add_executable(Qt6::qtwaylandscanner IMPORTED GLOBAL)
    set_target_properties(Qt6::qtwaylandscanner PROPERTIES
        IMPORTED_LOCATION "${CMAKE_CURRENT_LIST_DIR}/../../../bin/qtwaylandscanner.exe")
endif()
'@
    $versionFile = @'
set(PACKAGE_VERSION "6.12.1")
if(PACKAGE_FIND_VERSION VERSION_GREATER PACKAGE_VERSION)
    set(PACKAGE_VERSION_COMPATIBLE FALSE)
else()
    set(PACKAGE_VERSION_COMPATIBLE TRUE)
    if(PACKAGE_FIND_VERSION VERSION_EQUAL PACKAGE_VERSION)
        set(PACKAGE_VERSION_EXACT TRUE)
    endif()
endif()
'@
    Write-Utf8File (Join-Path $packageDir 'Qt6WaylandScannerToolsConfig.cmake') $config
    Write-Utf8File (Join-Path $packageDir 'Qt6WaylandScannerToolsConfigVersion.cmake') $versionFile

    if (-not (Test-Path -LiteralPath (Join-Path $hostToolStage 'bin/qtwaylandscanner.exe') -PathType Leaf)) {
        throw 'Host qtwaylandscanner.exe was not staged.'
    }
}

function Prepare-Tools {
    Fetch-Sources
    Stage-HostQtRuntime
    Prepare-PicCxxAbi
    Prepare-CompilerRt
    $inputs = Get-TargetInputs
    $toolchains = Write-TargetToolchains $inputs
    Prepare-TargetUnwind $inputs $toolchains
    Prepare-HostWaylandScanner
    return @{ Inputs = $inputs; Toolchains = $toolchains }
}

function Configure-QtBase($Inputs, $Toolchains) {
    $scannerHook = Join-Path 'build' 'qt6-global-wayland-scanner.cmake'
    $scanner = ConvertTo-CMakePath (Join-Path 'build/wayland-scanner/src' 'wayland-scanner.exe')
    $hook = @"
if(NOT TARGET Wayland::Scanner)
    add_executable(Wayland::Scanner IMPORTED GLOBAL)
    set_target_properties(Wayland::Scanner PROPERTIES IMPORTED_LOCATION "$scanner")
endif()
"@
    Write-Utf8File $scannerHook $hook

    $hostQtCmake = ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake')
    $hostToolPackage = ConvertTo-CMakePath (Join-Path $hostToolStage 'lib/cmake/Qt6WaylandScannerTools')
    $cFlags = "-nostdinc -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -fPIC"
    $cxxFlags = "-nostdinc -nostdinc++ -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.CxxHeaders) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -fPIC"
    $linkDirs = "-L$($Inputs.Mlibc)/lib -L$($Inputs.CxxLib) -L$($Inputs.CxxAbiLib) -L$($Inputs.UnwindLib) -L$($Inputs.Libffi)/lib -L$($Inputs.CompilerRtLib)"
    $sharedLinkerFlags = "-fuse-ld=lld -nostdlib $linkDirs -lc++ -lc++abi -lunwind -lffi -lclang_rt.builtins-x86_64 -lc -lm -lpthread"
    $exeLinkerFlags = "-Wl,-e,main $sharedLinkerFlags"
    $dbusPcDir = Join-Path $dbusStage 'lib/pkgconfig'
    $dbusPc = Join-Path $dbusPcDir 'dbus-1.pc'
    $dbusArchive = Join-Path $dbusStage 'lib/libdbus-1.a'
    $pkgConfigExe = 'C:\msys64\mingw64\bin\pkg-config.exe'
    foreach ($required in @($dbusPc, $dbusArchive, $pkgConfigExe)) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "QtDBus requires the staged x86_64 D-Bus development input: $required"
        }
    }
    $dbusPcPath = ConvertTo-CMakePath $dbusPcDir
    $dbusSysroot = ConvertTo-CMakePath $dbusStage
    $env:PKG_CONFIG = ConvertTo-CMakePath $pkgConfigExe
    $env:PKG_CONFIG_PATH = $dbusPcPath
    $env:PKG_CONFIG_LIBDIR = $dbusPcPath
    $env:PKG_CONFIG_SYSROOT_DIR = $dbusSysroot

    $args = @(
        '-S', $qtBaseSource, '-B', $qtBaseBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_C_FLAGS=$cFlags", "-DCMAKE_CXX_FLAGS=$cxxFlags",
        "-DCMAKE_SHARED_LINKER_FLAGS=$sharedLinkerFlags",
        "-DCMAKE_EXE_LINKER_FLAGS=$exeLinkerFlags",
        "-DCMAKE_PROJECT_INCLUDE=$(ConvertTo-CMakePath $scannerHook)",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$hostQtCmake",
        "-DQt6WaylandScannerTools_DIR=$hostToolPackage",
        "-DWaylandScanner_EXECUTABLE=$scanner",
        "-DCMAKE_INSTALL_PREFIX=$($Inputs.QtStage)",
        "-DPKG_CONFIG_EXECUTABLE=$(ConvertTo-CMakePath $pkgConfigExe)",
        '-DCMAKE_BUILD_TYPE=Release', '-DQT_QMAKE_TARGET_MKSPEC=linux-clang',
        '-DQT_BUILD_TESTS=OFF', '-DQT_BUILD_EXAMPLES=OFF',
        '-DQT_BUILD_BENCHMARKS=OFF', '-DQT_BUILD_DOCS=OFF',
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF', '-DINPUT_opengl=no',
        '-DFEATURE_network=ON', '-UQT_FEATURE_dbus', '-DINPUT_dbus=runtime',
        '-DFEATURE_waylandscanner=ON', '-DFEATURE_qtwaylandscanner=ON',
        '-DFEATURE_wayland_client=ON', '-DFEATURE_wayland_client_xdg_shell=ON',
        '-DFEATURE_wayland_server=OFF'
    )
    Invoke-Checked $cmake $args 'Configuring Qt 6.12.1 Base for the x86_64 Linux ABI'

    $cache = Get-Content (Join-Path $qtBaseBuild 'CMakeCache.txt')
    foreach ($feature in @(
        'QT_FEATURE_wayland:INTERNAL=ON',
        'QT_FEATURE_waylandscanner:INTERNAL=ON',
        'QT_FEATURE_qtwaylandscanner:INTERNAL=ON',
        'QT_FEATURE_wayland_client:INTERNAL=ON',
        'QT_FEATURE_network:INTERNAL=ON',
        'QT_FEATURE_dbus:INTERNAL=ON'
    )) {
        if (-not ($cache -contains $feature)) {
            throw "Qt Base configuration did not enable required feature: $feature"
        }
    }
}

function Build-CoreGui {
    Invoke-Checked $cmake @('--build', $qtBaseBuild, '--target', 'libQt6Core.so', 'libQt6Gui.so', '--parallel', "$Jobs") `
        'Building QtCore and QtGui for x86_64 Linux ABI'
}

function Install-CoreGui {
    $prefix = ConvertTo-CMakePath $qtStage
    Invoke-Checked $cmake @('--install', $qtBaseBuild, '--component', 'Devel', '--prefix', $prefix) `
        'Staging Qt development files'
    foreach ($moduleInstall in @('src/corelib/cmake_install.cmake', 'src/gui/cmake_install.cmake')) {
        $installScript = Join-Path $qtBaseBuild $moduleInstall
        Invoke-Checked $cmake @("-DCMAKE_INSTALL_PREFIX=$prefix", '-DCMAKE_INSTALL_COMPONENT=Unspecified',
            '-DCMAKE_INSTALL_CONFIG_NAME=Release', '-P', $installScript) "Staging $moduleInstall runtime files"
    }
    $sourceMkspec = Join-Path $qtBaseSource 'mkspecs/linux-clang'
    $targetMkspec = Join-Path $qtStage 'mkspecs/linux-clang'
    New-Item -ItemType Directory -Force -Path $targetMkspec | Out-Null
    Copy-Item -Path (Join-Path $sourceMkspec '*') -Destination $targetMkspec -Recurse -Force
    $targetCmakeDir = Join-Path $qtStage 'lib/cmake/Qt6'
    $buildCmakeDir = Join-Path $qtBaseBuild 'lib/cmake/Qt6'
    $targetExport = Get-ChildItem -LiteralPath (Join-Path $qtBaseBuild 'CMakeFiles/Export') `
        -Filter 'Qt6Targets.cmake' -File -Recurse | Select-Object -First 1
    if (-not $targetExport) { throw 'QtBase generated no installed Qt6Targets.cmake export.' }
    Copy-Item -LiteralPath $targetExport.FullName -Destination (Join-Path $targetCmakeDir $targetExport.Name) -Force
    $sourceCmakeDir = Join-Path $qtBaseSource 'cmake'
    foreach ($helper in Get-ChildItem -LiteralPath $sourceCmakeDir -Filter 'QtPublic*.cmake' -File) {
        Copy-Item -LiteralPath $helper.FullName -Destination (Join-Path $targetCmakeDir $helper.Name) -Force
    }
    $buildGuiCmakeDir = Join-Path $qtBaseBuild 'lib/cmake/Qt6Gui'
    $targetGuiCmakeDir = Join-Path $qtStage 'lib/cmake/Qt6Gui'
    foreach ($pattern in @('*PluginTargets*.cmake', '*PluginAdditionalTargetInfo.cmake')) {
        foreach ($export in Get-ChildItem -LiteralPath $buildGuiCmakeDir -Filter $pattern -File) {
            Copy-Item -LiteralPath $export.FullName `
                -Destination (Join-Path $targetGuiCmakeDir $export.Name) -Force
        }
    }
}

function Build-NetworkDbus {
    Invoke-Checked $cmake @('--build', $qtBaseBuild,
        '--target', 'libQt6Network.so', 'libQt6DBus.so',
        '--parallel', "$Jobs") `
        'Building QtNetwork and QtDBus for the x86_64 Linux ABI'
}

function Install-NetworkDbus {
    $prefix = ConvertTo-CMakePath $qtStage
    foreach ($moduleInstall in @('src/network/cmake_install.cmake', 'src/dbus/cmake_install.cmake')) {
        $installScript = Join-Path $qtBaseBuild $moduleInstall
        if (-not (Test-Path -LiteralPath $installScript -PathType Leaf)) {
            throw "QtBase did not generate the module install script: $installScript"
        }
        Invoke-Checked $cmake @("-DCMAKE_INSTALL_PREFIX=$prefix",
            '-DCMAKE_INSTALL_COMPONENT=Unspecified',
            '-DCMAKE_INSTALL_CONFIG_NAME=Release', '-P', $installScript) `
            "Staging $moduleInstall runtime and CMake package files"
    }
}

function Quarantine-IncompleteQtWaylandPackages {
    $buildRoot = [IO.Path]::GetFullPath((Join-Path $root 'build'))
    $cmakeRoot = [IO.Path]::GetFullPath((Join-Path $qtStage 'lib/cmake'))
    $quarantineRoot = [IO.Path]::GetFullPath((Join-Path $buildRoot 'qt6-incomplete-wayland-cmake'))
    foreach ($module in @('Qt6WaylandClient', 'Qt6WaylandClientPrivate', 'Qt6WaylandGlobalPrivate')) {
        $source = Join-Path $cmakeRoot $module
        $targets = Join-Path $source "$module`Targets.cmake"
        if ((Test-Path -LiteralPath $source -PathType Container) -and
            -not (Test-Path -LiteralPath $targets -PathType Leaf)) {
            New-Item -ItemType Directory -Force -Path $quarantineRoot | Out-Null
            $destination = Join-Path $quarantineRoot $module
            if (Test-Path -LiteralPath $destination) {
                $runDir = Join-Path $quarantineRoot (Get-Date -Format 'yyyyMMdd-HHmmss-fff')
                $destination = Join-Path $runDir $module
            }
            $sourceFull = [IO.Path]::GetFullPath($source)
            $destinationFull = [IO.Path]::GetFullPath($destination)
            $buildPrefix = $buildRoot + [IO.Path]::DirectorySeparatorChar
            $cmakePrefix = $cmakeRoot + [IO.Path]::DirectorySeparatorChar
            if (-not $sourceFull.StartsWith($cmakePrefix, [StringComparison]::OrdinalIgnoreCase) -or
                -not $destinationFull.StartsWith($buildPrefix, [StringComparison]::OrdinalIgnoreCase)) {
                throw 'Refusing to move an incomplete QtWayland package outside build/.'
            }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destinationFull) | Out-Null
            Move-Item -LiteralPath $sourceFull -Destination $destinationFull
        }
    }
}

function Configure-QtWayland($Inputs, $Toolchains) {
    Quarantine-IncompleteQtWaylandPackages
    $qtConfig = Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'
    foreach ($required in @(
        $qtConfig,
        (Join-Path $qtStage 'lib/libQt6Core.so.6.12.1'),
        (Join-Path $qtStage 'lib/libQt6Gui.so.6.12.1'),
        (Join-Path $hostToolStage 'lib/cmake/Qt6WaylandScannerTools/Qt6WaylandScannerToolsConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Qt Wayland configure prerequisite is missing: $required"
        }
    }

    $hostQtCmake = ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake')
    $hostToolPackage = ConvertTo-CMakePath (Join-Path $hostToolStage 'lib/cmake/Qt6WaylandScannerTools')
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $args = @(
        '-S', $qtWaylandSource, '-B', $qtWaylandBuild, '-G', 'Ninja',
        '-UQt6WaylandClient_DIR', '-UQt6WaylandClientPrivate_DIR', '-UQt6WaylandGlobalPrivate_DIR',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PROJECT_INCLUDE=$(ConvertTo-CMakePath (Join-Path 'build' 'qt6-global-wayland-scanner.cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", "-DCMAKE_PREFIX_PATH=$qtPrefix",
        "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQt6WaylandScannerTools_DIR=$hostToolPackage",
        "-DWaylandScanner_EXECUTABLE=$(ConvertTo-CMakePath (Join-Path 'build/wayland-scanner/src' 'wayland-scanner.exe'))",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)", "-DQT_HOST_PATH_CMAKE_DIR=$hostQtCmake",
        '-DCMAKE_BUILD_TYPE=Release', '-DQT_BUILD_TESTS=OFF',
        '-DFEATURE_wayland_client=ON', '-DFEATURE_wayland_server=OFF',
        '-DFEATURE_wayland_client_xdg_shell=ON'
    )
    Invoke-Checked $cmake $args 'Configuring QtWayland client for x86_64 Linux ABI'
}

function Get-HostQtToolPackage([string]$PackageName) {
    $staged = Join-Path $hostToolStage "lib/cmake/$PackageName/$PackageName`Config.cmake"
    $installed = Join-Path $hostQt "lib/cmake/$PackageName/$PackageName`Config.cmake"
    foreach ($candidate in @($staged, $installed)) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return ConvertTo-CMakePath (Split-Path -Parent $candidate)
        }
    }
    throw "Missing host Qt tool package $PackageName. Build/stage the native Qt $version module tools first; target QtQuick configure must not substitute target ELF tools."
}

function Get-HostQtNativeConfigureArguments([string]$Source, [string]$Build) {
    $hostQtPrefix = ConvertTo-CMakePath $hostQt
    $hostToolPrefix = ConvertTo-CMakePath $hostToolStage
    $hostQtCmake = ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake')
    $hostVersionFile = Join-Path $hostQt 'lib/cmake/Qt6Core/Qt6CoreConfigVersionImpl.cmake'
    foreach ($required in @(
        $clang, $clangxx, $cmake, $ninja,
        (Join-Path $hostQt 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $hostQt 'lib/cmake/Qt6BuildInternals/Qt6BuildInternalsConfig.cmake'),
        (Join-Path $hostQt 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $hostQt 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake'),
        (Join-Path $hostQt 'lib/cmake/Qt6Network/Qt6NetworkConfig.cmake'),
        (Join-Path $hostQt 'share/qt6/bin/moc.exe'),
        (Join-Path $Source 'CMakeLists.txt'), $hostVersionFile
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Qt $version native host-tool build input is missing: $required"
        }
    }
    if ((Get-Content -Raw $hostVersionFile) -notmatch 'set\(PACKAGE_VERSION\s+"6\.12\.1"\)') {
        throw "Native host tools must match Qt $version exactly: $hostVersionFile"
    }

    $env:PATH = "$(ConvertTo-CMakePath (Join-Path $hostToolStage 'bin'));$(ConvertTo-CMakePath (Join-Path $hostToolStage 'libexec'));$(ConvertTo-CMakePath $hostRuntimeStage);$(ConvertTo-CMakePath (Join-Path $hostQt 'bin'));$(ConvertTo-CMakePath $llvmBin);$env:PATH"
    return @(
        '-S', $Source, '-B', $Build, '-G', 'Ninja',
        "-DCMAKE_C_COMPILER=$(ConvertTo-CMakePath $clang)",
        "-DCMAKE_CXX_COMPILER=$(ConvertTo-CMakePath $clangxx)",
        "-DCMAKE_PREFIX_PATH=$hostToolPrefix;$hostQtPrefix",
        "-DQt6_DIR=$hostQtCmake/Qt6",
        "-DQT_HOST_PATH=$hostQtPrefix",
        "-DQT_HOST_PATH_CMAKE_DIR=$hostQtCmake",
        "-DCMAKE_INSTALL_PREFIX=$hostToolPrefix",
        '-DCMAKE_INSTALL_LIBDIR=lib', '-DCMAKE_BUILD_TYPE=Release',
        '-DBUILD_TESTING=OFF', '-DQT_BUILD_TESTS=OFF',
        '-DQT_BUILD_EXAMPLES=OFF', '-DQT_BUILD_BENCHMARKS=OFF',
        '-DQT_BUILD_DOCS=OFF', '-DQT_BUILD_TOOLS_BY_DEFAULT=ON'
    )
}

function Configure-HostShaderTools {
    $args = Get-HostQtNativeConfigureArguments $qtShaderToolsSource $qtHostShaderToolsBuild
    Invoke-Checked $cmake $args 'Configuring native Qt ShaderTools tools'
}

function Build-HostShaderTools {
    Stage-HostQtRuntime
    Invoke-Checked $cmake @('--build', $qtHostShaderToolsBuild, '--parallel', "$Jobs") `
        'Building native Qt ShaderTools tools'
}

function Write-HostQtToolsPackage([string]$PackageName, [string[]]$Tools,
                                 [string[]]$IncludeFiles = @()) {
    $packageDir = Join-Path $hostToolStage "lib/cmake/$PackageName"
    $configPath = Join-Path $packageDir "$PackageName`Config.cmake"
    $versionPath = Join-Path $packageDir "$PackageName`ConfigVersion.cmake"
    $targetBlocks = @()
    $targetNames = @()
    $includeBlocks = @()
    foreach ($tool in $Tools) {
        $executable = Get-ChildItem -LiteralPath $hostToolStage -Filter "$tool.exe" `
            -File -Recurse | Select-Object -First 1
        if (-not $executable) {
            throw "Host Qt tool package $PackageName requires an executable named $tool.exe."
        }
        $target = "Qt::$tool"
        $qt6Target = "Qt6::$tool"
        $toolPath = ConvertTo-CMakePath $executable.FullName
        $targetBlocks += @"
if(NOT TARGET $target)
    add_executable($target IMPORTED GLOBAL)
    set_target_properties($target PROPERTIES IMPORTED_LOCATION "$toolPath")
endif()
if(NOT TARGET $qt6Target)
    add_executable($qt6Target IMPORTED GLOBAL)
    set_target_properties($qt6Target PROPERTIES IMPORTED_LOCATION "$toolPath")
endif()
"@
        $targetNames += @($target, $qt6Target)
    }
    foreach ($includeFile in $IncludeFiles) {
        if (-not (Test-Path -LiteralPath $includeFile -PathType Leaf)) {
            throw "Host Qt tool package $PackageName requires CMake include $includeFile."
        }
        $includePath = ConvertTo-CMakePath $includeFile
        $includeBlocks += "include(`"$includePath`")"
    }

    New-Item -ItemType Directory -Force -Path $packageDir | Out-Null
    $configTemplate = @'
set(@PACKAGE@_FOUND TRUE)
set(@PACKAGE@_VERSION "@VERSION@")
@INCLUDES@
@TARGETS@
set(@PACKAGE@_TARGETS "@TARGET_NAMES@")
'@
    $config = $configTemplate.Replace('@PACKAGE@', $PackageName)
    $config = $config.Replace('@VERSION@', $version)
    $config = $config.Replace('@INCLUDES@', ($includeBlocks -join "`n"))
    $config = $config.Replace('@TARGETS@', ($targetBlocks -join "`n").Trim())
    $config = $config.Replace('@TARGET_NAMES@', ($targetNames -join ';'))
    Write-Utf8File $configPath $config

    $versionTemplate = @'
set(PACKAGE_VERSION "@VERSION@")
if(PACKAGE_FIND_VERSION VERSION_GREATER PACKAGE_VERSION)
    set(PACKAGE_VERSION_COMPATIBLE FALSE)
else()
    set(PACKAGE_VERSION_COMPATIBLE TRUE)
    if(PACKAGE_FIND_VERSION VERSION_EQUAL PACKAGE_VERSION)
        set(PACKAGE_VERSION_EXACT TRUE)
    endif()
endif()
'@
    Write-Utf8File $versionPath $versionTemplate.Replace('@VERSION@', $version)
}

function Install-HostShaderTools {
    Invoke-Checked $cmake @('--install', $qtHostShaderToolsBuild, '--prefix', (ConvertTo-CMakePath $hostToolStage)) `
        'Staging native Qt ShaderTools tools'
    $toolPackage = Join-Path $hostToolStage 'lib/cmake/Qt6ShaderToolsTools/Qt6ShaderToolsToolsConfig.cmake'
    Write-HostQtToolsPackage 'Qt6ShaderToolsTools' @('qsb') `
        @((Join-Path $qtShaderToolsSource 'tools/qsb/Qt6ShaderToolsMacros.cmake'))
    $qsb = Get-ChildItem -LiteralPath $hostToolStage -Filter 'qsb.exe' -File -Recurse |
        Select-Object -First 1
    if (-not $qsb) { throw 'Native Qt ShaderTools did not stage qsb.exe.' }
}

function Prepare-HostQtPathsPackageOverride {
    $sourceQtPaths = Join-Path $hostQt 'bin/qtpaths.exe'
    if (-not (Test-Path -LiteralPath $sourceQtPaths -PathType Leaf)) {
        throw "Host Qt qtpaths executable is missing: $sourceQtPaths"
    }
    $stagedQtPaths = Join-Path $hostToolStage 'bin/qtpaths.exe'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $stagedQtPaths) | Out-Null
    Copy-Item -LiteralPath $sourceQtPaths -Destination $stagedQtPaths -Force

    $coreToolsDir = Join-Path $hostQt 'lib/cmake/Qt6CoreTools'
    $coreToolsConfig = Join-Path $coreToolsDir 'Qt6CoreToolsConfig.cmake'
    $coreToolsVersion = Join-Path $coreToolsDir 'Qt6CoreToolsConfigVersion.cmake'
    $coreToolsVersionImpl = Join-Path $coreToolsDir 'Qt6CoreToolsConfigVersionImpl.cmake'
    if (-not (Test-Path -LiteralPath $coreToolsConfig -PathType Leaf) -or
        -not (Test-Path -LiteralPath $coreToolsVersion -PathType Leaf) -or
        -not (Test-Path -LiteralPath $coreToolsVersionImpl -PathType Leaf)) {
        throw "Host Qt CoreTools package is incomplete under $coreToolsDir."
    }
    $overlayDir = Join-Path $hostToolStage 'lib/cmake/Qt6CoreToolsHostOverride'
    New-Item -ItemType Directory -Force -Path $overlayDir | Out-Null
    $configPath = Join-Path $overlayDir 'Qt6CoreToolsConfig.cmake'
    $versionPath = Join-Path $overlayDir 'Qt6CoreToolsConfigVersion.cmake'
    $originalConfig = ConvertTo-CMakePath $coreToolsConfig
    $overridePath = ConvertTo-CMakePath $stagedQtPaths
    $override = @"
include(`"$originalConfig`")
if(TARGET Qt6::qtpaths)
    set_target_properties(Qt6::qtpaths PROPERTIES
        IMPORTED_LOCATION `"$overridePath`"
        IMPORTED_LOCATION_RELEASE `"$overridePath`"
        IMPORTED_LOCATION_RELWITHDEBINFO `"$overridePath`"
        IMPORTED_LOCATION_MINSIZEREL `"$overridePath`"
        IMPORTED_LOCATION_DEBUG `"$overridePath`"
    )
endif()
"@
    Write-Utf8File $configPath $override
    Copy-Item -LiteralPath $coreToolsVersion -Destination $versionPath -Force
    Copy-Item -LiteralPath $coreToolsVersionImpl `
        -Destination (Join-Path $overlayDir 'Qt6CoreToolsConfigVersionImpl.cmake') -Force
    return ConvertTo-CMakePath $overlayDir
}

function Configure-HostDeclarative {
    $shaderToolsConfig = Join-Path $hostToolStage 'lib/cmake/Qt6ShaderTools/Qt6ShaderToolsConfig.cmake'
    if (-not (Test-Path -LiteralPath $shaderToolsConfig -PathType Leaf)) {
        throw "Host Qt ShaderTools library package is missing: $shaderToolsConfig"
    }
    $shaderToolsPackage = Get-HostQtToolPackage 'Qt6ShaderToolsTools'
    $args = Get-HostQtNativeConfigureArguments $qtDeclarativeSource $qtHostDeclarativeBuild
    # Drop the earlier one-off generic-only override from this build directory; the
    # package overlay below now replaces every imported configuration explicitly.
    $args += '-UCMAKE_PROJECT_INCLUDE'
    $args += "-DQt6ShaderTools_DIR=$(ConvertTo-CMakePath (Split-Path -Parent $shaderToolsConfig))"
    $args += "-DQt6ShaderToolsTools_DIR=$shaderToolsPackage"
    $coreToolsOverride = Prepare-HostQtPathsPackageOverride
    $args += "-DQt6CoreTools_DIR=$coreToolsOverride"
    Invoke-Checked $cmake $args 'Configuring native Qt Declarative tools'
}

function Prepare-HostDeclarativeToolRuntime {
    $wrapper = Join-Path $qtHostDeclarativeBuild '.qt/bin/qt_setup_tool_path.bat'
    if (-not (Test-Path -LiteralPath $wrapper -PathType Leaf)) {
        throw "Qt Declarative tool runtime wrapper is missing: $wrapper"
    }
    $buildBin = ConvertTo-CMakePath (Join-Path $qtHostDeclarativeBuild 'bin')
    $runtimeBin = ConvertTo-CMakePath $hostRuntimeStage
    $hostQtBin = ConvertTo-CMakePath (Join-Path $hostQt 'bin')
    $content = [IO.File]::ReadAllText([IO.Path]::GetFullPath($wrapper))
    $pathLine = "set PATH=$buildBin;$runtimeBin;$hostQtBin;%PATH%"
    $updated = [regex]::Replace($content, '(?m)^set PATH=.*%PATH%\r?$',
        [System.Text.RegularExpressions.MatchEvaluator]{ param($match) $pathLine })
    if ($updated -ceq $content) {
        if ($content -notmatch '(?m)^set PATH=.*%PATH%\r?$') {
            throw "Qt Declarative tool runtime wrapper has no PATH line: $wrapper"
        }
    } else {
        [IO.File]::WriteAllText([IO.Path]::GetFullPath($wrapper), $updated,
            [Text.UTF8Encoding]::new($false))
    }
}

function Build-HostDeclarative {
    Stage-HostQtRuntime
    Prepare-HostDeclarativeToolRuntime
    $hostBuildTemp = ConvertTo-CMakePath (Join-Path 'build' 'qt6-host-temp')
    New-Item -ItemType Directory -Force -Path $hostBuildTemp | Out-Null
    # qsb's QTemporaryDir cannot create directories under the shared Windows
    # user TEMP on this host; keep build-only shader scratch in the workspace.
    $env:TEMP = $hostBuildTemp
    $env:TMP = $hostBuildTemp
    $env:TMPDIR = $hostBuildTemp
    Invoke-Checked $cmake @('--build', $qtHostDeclarativeBuild, '--parallel', "$Jobs") `
        'Building native Qt Declarative tools'
}

function Install-HostDeclarative {
    Invoke-Checked $cmake @('--install', $qtHostDeclarativeBuild, '--prefix', (ConvertTo-CMakePath $hostToolStage)) `
        'Staging native Qt Declarative tools'
    $qmlToolsConfig = Join-Path $hostToolStage 'lib/cmake/Qt6QmlTools/Qt6QmlToolsConfig.cmake'
    if (-not (Test-Path -LiteralPath $qmlToolsConfig -PathType Leaf)) {
        Write-HostQtToolsPackage 'Qt6QmlTools' @(
            'qmlcachegen', 'qmltyperegistrar', 'qmlimportscanner', 'qmltc'
        )
    }
    $quickToolsConfig = Join-Path $hostToolStage 'lib/cmake/Qt6QuickTools/Qt6QuickToolsConfig.cmake'
    if (-not (Test-Path -LiteralPath $quickToolsConfig -PathType Leaf)) {
        Write-HostQtToolsPackage 'Qt6QuickTools' @('svgtoqml')
    }
}

function Configure-ShaderTools($Inputs, $Toolchains) {
    $coreConfig = Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'
    $guiConfig = Join-Path $qtStage 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake'
    foreach ($required in @($coreConfig, $guiConfig)) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Qt ShaderTools requires the staged QtCore/QtGui packages: $required"
        }
    }
    $hostShaderTools = Get-HostQtToolPackage 'Qt6ShaderToolsTools'
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $args = @(
        '-S', $qtShaderToolsSource, '-B', $qtShaderToolsBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PROJECT_INCLUDE=$(ConvertTo-CMakePath (Join-Path 'build' 'qt6-global-wayland-scanner.cmake'))",
        "-DCMAKE_PREFIX_PATH=$qtPrefix", "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQt6ShaderToolsTools_DIR=$hostShaderTools",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", '-DCMAKE_BUILD_TYPE=Release',
        '-DQT_BUILD_TESTS=OFF'
    )
    Invoke-Checked $cmake $args 'Configuring Qt ShaderTools for x86_64 Linux ABI'
}

function Configure-Declarative($Inputs, $Toolchains) {
    foreach ($required in @(
        (Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6ShaderTools/Qt6ShaderToolsConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Qt Declarative requires staged QtBase and ShaderTools packages: $required"
        }
    }
    $hostShaderTools = Get-HostQtToolPackage 'Qt6ShaderToolsTools'
    $hostQmlTools = Get-HostQtToolPackage 'Qt6QmlTools'
    $hostQuickTools = Get-HostQtToolPackage 'Qt6QuickTools'
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $args = @(
        '-S', $qtDeclarativeSource, '-B', $qtDeclarativeBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PROJECT_INCLUDE=$(ConvertTo-CMakePath (Join-Path 'build' 'qt6-global-wayland-scanner.cmake'))",
        "-DCMAKE_PREFIX_PATH=$qtPrefix", "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQt6ShaderToolsTools_DIR=$hostShaderTools",
        "-DQt6QmlTools_DIR=$hostQmlTools", "-DQt6QuickTools_DIR=$hostQuickTools",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", '-DCMAKE_BUILD_TYPE=Release',
        '-DQT_BUILD_TESTS=OFF'
    )
    Invoke-Checked $cmake $args 'Configuring Qt Declarative and Quick for x86_64 Linux ABI'
}

function Verify-TargetElf([string]$Path) {
    $header = & $llvmReadobj '--file-headers' '--needed-libs' $Path
    if ($LASTEXITCODE -ne 0) { throw "llvm-readobj failed for $Path" }
    $text = $header -join "`n"
    if ($text -notmatch '(?m)^Format:\s+elf64-x86-64\s*$' -or
        $text -notmatch '(?m)^Machine:\s+EM_X86_64\s*\(') {
        throw "Artifact is not x86_64 ELF: $Path"
    }
    Write-Output "Verified x86_64 ELF: $Path"
    $needed = ($header | Where-Object { $_ -match '^  Needed:' }) -join ', '
    if ($needed) { Write-Output "  $needed" }
}

switch ($Action) {
    'Fetch' {
        Fetch-Sources
    }
    'PrepareTools' {
        Prepare-Tools | Out-Null
    }
    'ConfigureBase' {
        $prepared = Prepare-Tools
        Configure-QtBase $prepared.Inputs $prepared.Toolchains
    }
    'BuildCoreGui' {
        Stage-HostQtRuntime
        Build-CoreGui
    }
    'InstallCoreGui' {
        Install-CoreGui
    }
    'BuildNetworkDbus' {
        Stage-HostQtRuntime
        Build-NetworkDbus
    }
    'InstallNetworkDbus' {
        Install-NetworkDbus
    }
    'ConfigureWayland' {
        $prepared = Prepare-Tools
        Configure-QtWayland $prepared.Inputs $prepared.Toolchains
    }
    'BuildWaylandClient' {
        Stage-HostQtRuntime
        Invoke-Checked $cmake @('--build', $qtWaylandBuild, '--parallel', "$Jobs") `
            'Building QtWayland client'
    }
    'InstallWayland' {
        Invoke-Checked $cmake @('--install', $qtWaylandBuild, '--prefix', (ConvertTo-CMakePath $qtStage)) `
            'Staging QtWayland client libraries and platform plugin'
    }
    'ConfigureShaderTools' {
        $prepared = Prepare-Tools
        Configure-ShaderTools $prepared.Inputs $prepared.Toolchains
    }
    'BuildShaderTools' {
        Stage-HostQtRuntime
        Invoke-Checked $cmake @('--build', $qtShaderToolsBuild, '--parallel', "$Jobs") `
            'Building Qt ShaderTools'
    }
    'InstallShaderTools' {
        Invoke-Checked $cmake @('--install', $qtShaderToolsBuild, '--prefix', (ConvertTo-CMakePath $qtStage)) `
            'Staging Qt ShaderTools'
    }
    'ConfigureHostShaderTools' {
        Stage-HostQtRuntime
        Configure-HostShaderTools
    }
    'BuildHostShaderTools' {
        Build-HostShaderTools
    }
    'InstallHostShaderTools' {
        Install-HostShaderTools
    }
    'ConfigureHostDeclarative' {
        Stage-HostQtRuntime
        Configure-HostDeclarative
    }
    'BuildHostDeclarative' {
        Build-HostDeclarative
    }
    'InstallHostDeclarative' {
        Install-HostDeclarative
    }
    'ConfigureDeclarative' {
        $prepared = Prepare-Tools
        Configure-Declarative $prepared.Inputs $prepared.Toolchains
    }
    'BuildDeclarative' {
        Stage-HostQtRuntime
        Invoke-Checked $cmake @('--build', $qtDeclarativeBuild, '--parallel', "$Jobs") `
            'Building Qt Declarative / QtQuick'
    }
    'InstallDeclarative' {
        Invoke-Checked $cmake @('--install', $qtDeclarativeBuild, '--prefix', (ConvertTo-CMakePath $qtStage)) `
            'Staging Qt Declarative / QtQuick'
    }
    'Verify' {
        foreach ($library in @(
            (Join-Path $qtStage 'lib/libQt6Core.so.6.12.1'),
            (Join-Path $qtStage 'lib/libQt6Gui.so.6.12.1'),
            (Join-Path $qtStage 'lib/libQt6Network.so.6.12.1'),
            (Join-Path $qtStage 'lib/libQt6DBus.so.6.12.1'),
            (Join-Path $qtStage 'lib/libQt6WaylandClient.so.6.12.1')
        )) {
            if (-not (Test-Path -LiteralPath $library -PathType Leaf)) {
                throw "Expected Qt library is missing: $library"
            }
            Verify-TargetElf $library
        }
        $plugins = Get-ChildItem (Join-Path $qtStage 'plugins/platforms') -Filter '*wayland*.so' -File
        if (-not $plugins) { throw 'No Qt Wayland QPA platform plugin was staged.' }
        foreach ($plugin in $plugins) { Verify-TargetElf $plugin.FullName }
    }
}
