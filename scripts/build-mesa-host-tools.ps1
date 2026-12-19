param(
    [ValidateRange(1, 64)]
    [int]$Jobs = 8
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location -LiteralPath $repoRoot

$hostRoot = 'build/mesa-host-tools-x86_64'
$sourceRoot = Join-Path $hostRoot 'source'
$cmakeBuildRoot = Join-Path $hostRoot 'build'
$stageRoot = Join-Path $hostRoot 'stage'
$mesaSource = 'third_party/mesa-26.3.1'
$mesaBuild = Join-Path $hostRoot 'mesa-native'
$nativeFile = Join-Path $hostRoot 'mesa-native.ini'
$pythonDeps = 'build/mesa-python-deps'
$libdrmArchive = Join-Path $mesaSource 'subprojects/packagecache/libdrm-2.4.133.tar.xz'
$llvmRoot = 'C:/msys64/clang64'
$mesonRoot = 'C:/msys64/mingw64/bin'
$msysRoot = 'C:/msys64/usr/bin'

$spirvToolsCommit = '340b4c41f92610d914abbf3754ba2354856a580f'
$spirvToolsHeadersCommit = 'fb1379425b16e58dcbdda7be0f8604a7f5cdce78'
$translatorCommit = 'a2c6155836cfb24e4d6a3fe704fb60122422e5b4'
$translatorHeadersCommit = 'cb42dec3830d3ac67fa449ecdc0c0f73d5e74498'

$spirvToolsSource = Join-Path $sourceRoot 'SPIRV-Tools'
$spirvToolsHeaders = Join-Path $sourceRoot 'SPIRV-Headers'
$translatorSource = Join-Path $sourceRoot 'SPIRV-LLVM-Translator'
$translatorHeaders = Join-Path $sourceRoot 'SPIRV-Headers-translator'
$spirvToolsBuild = Join-Path $cmakeBuildRoot 'spirv-tools-v2026.5'
$translatorBuild = Join-Path $cmakeBuildRoot 'spirv-llvm-translator-v22.1.8'

function ConvertTo-CMakePath([string]$Path) {
    return [IO.Path]::GetFullPath($Path).Replace('\', '/')
}

function Invoke-Checked([string]$FilePath, [string[]]$Arguments, [string]$Description) {
    & $FilePath @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Description failed with exit code $LASTEXITCODE."
    }
}

$mesaMesonFile = Join-Path $mesaSource 'meson.build'
$mesaPatchMarker = "if not (cc.get_id() == 'clang' and host_machine.system() == 'windows')"
if (-not (Select-String -LiteralPath $mesaMesonFile -SimpleMatch -Pattern $mesaPatchMarker -Quiet)) {
    $mesaPatch = 'scripts/patches/mesa-host-win32-pragma-pack.patch'
    Invoke-Checked 'git' @('apply', "--directory=$mesaSource", $mesaPatch) 'Applying the narrow Windows host-tool warning patch'
}

function Ensure-PinnedGitCheckout(
    [string]$Name,
    [string]$Url,
    [string]$Revision,
    [string]$Commit,
    [string]$Path
) {
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
        $parent = Split-Path -Parent $Path
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
        $cloneArgs = @('clone', '--filter=blob:none', '--no-checkout', '--depth', '1')
        if ($Revision -ne $Commit) {
            $cloneArgs += @('--branch', $Revision)
        }
        $cloneArgs += @($Url, $Path)
        Invoke-Checked 'git.exe' $cloneArgs "Cloning pinned $Name source"
    }

    if (-not (Test-Path -LiteralPath (Join-Path $Path '.git') -PathType Container)) {
        throw "The existing $Name source directory is not a Git checkout: $Path"
    }

    $head = (& git.exe -C $Path rev-parse HEAD 2>$null)
    if ($LASTEXITCODE -ne 0 -or $head.Trim() -ne $Commit) {
        Invoke-Checked 'git.exe' @('-C', $Path, 'fetch', '--depth=1', 'origin', $Commit) "Fetching pinned $Name revision"
        Invoke-Checked 'git.exe' @('-C', $Path, 'checkout', '--detach', $Commit) "Checking out pinned $Name revision"
    }

    $head = (& git.exe -C $Path rev-parse HEAD 2>$null)
    if ($LASTEXITCODE -ne 0 -or $head.Trim() -ne $Commit) {
        throw "$Name source is not at the required commit $Commit."
    }
}

foreach ($required in @(
    (Join-Path $mesaSource 'meson.build'),
    (Join-Path $pythonDeps 'mako'),
    (Join-Path $pythonDeps 'yaml'),
    $libdrmArchive,
    (Join-Path $llvmRoot 'bin/clang.exe'),
    (Join-Path $llvmRoot 'bin/clang++.exe'),
    (Join-Path $llvmRoot 'bin/llvm-config.exe'),
    (Join-Path $llvmRoot 'bin/llvm-ar.exe'),
    (Join-Path $llvmRoot 'bin/llvm-strip.exe'),
    (Join-Path $msysRoot 'flex.exe'),
    (Join-Path $msysRoot 'bison.exe'),
    (Join-Path $mesonRoot 'meson.exe'),
    (Join-Path $mesonRoot 'ninja.exe'),
    'C:\Program Files\CMake\bin\cmake.exe',
    'C:\msys64\mingw64\bin\pkg-config.exe'
)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required Mesa host-tool input is missing: $required"
    }
}

$libdrmHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $libdrmArchive).Hash
if ($libdrmHash -ne 'FC68F9D0BA2EA63C9432A299E14FEA09FAD7A8A66E8039FCD7802CA59F77B4F5') {
    throw 'Pinned libdrm 2.4.133 source archive has an unexpected SHA-256.'
}

Ensure-PinnedGitCheckout 'SPIRV-Tools v2026.5' `
    'https://github.com/KhronosGroup/SPIRV-Tools.git' 'v2026.5' `
    $spirvToolsCommit $spirvToolsSource
Ensure-PinnedGitCheckout 'SPIRV-Headers (SPIRV-Tools pin)' `
    'https://github.com/KhronosGroup/SPIRV-Headers.git' $spirvToolsHeadersCommit `
    $spirvToolsHeadersCommit $spirvToolsHeaders
Ensure-PinnedGitCheckout 'SPIRV-LLVM-Translator v22.1.8' `
    'https://github.com/KhronosGroup/SPIRV-LLVM-Translator.git' 'v22.1.8' `
    $translatorCommit $translatorSource
Ensure-PinnedGitCheckout 'SPIRV-Headers (translator pin)' `
    'https://github.com/KhronosGroup/SPIRV-Headers.git' $translatorHeadersCommit `
    $translatorHeadersCommit $translatorHeaders

$cmake = 'C:\Program Files\CMake\bin\cmake.exe'
$ninja = ConvertTo-CMakePath (Join-Path $mesonRoot 'ninja.exe')
$clang = ConvertTo-CMakePath (Join-Path $llvmRoot 'bin/clang.exe')
$clangxx = ConvertTo-CMakePath (Join-Path $llvmRoot 'bin/clang++.exe')
$stage = ConvertTo-CMakePath $stageRoot
$spirvToolsArgs = @(
    '-S', $spirvToolsSource,
    '-B', $spirvToolsBuild,
    '-G', 'Ninja',
    "-DCMAKE_MAKE_PROGRAM=$ninja",
    "-DCMAKE_C_COMPILER=$clang",
    "-DCMAKE_CXX_COMPILER=$clangxx",
    "-DCMAKE_INSTALL_PREFIX=$stage",
    "-DSPIRV-Headers_SOURCE_DIR=$(ConvertTo-CMakePath $spirvToolsHeaders)",
    '-DSPIRV_SKIP_EXECUTABLES=ON',
    '-DSPIRV_SKIP_TESTS=ON',
    '-DSPIRV_WERROR=OFF',
    '-DSPIRV_TOOLS_BUILD_STATIC=ON',
    '-DBUILD_SHARED_LIBS=OFF',
    '-DCMAKE_BUILD_TYPE=Release'
)
$translatorArgs = @(
    '-S', $translatorSource,
    '-B', $translatorBuild,
    '-G', 'Ninja',
    "-DCMAKE_MAKE_PROGRAM=$ninja",
    "-DCMAKE_C_COMPILER=$clang",
    "-DCMAKE_CXX_COMPILER=$clangxx",
    "-DCMAKE_INSTALL_PREFIX=$stage",
    "-DLLVM_DIR=$(ConvertTo-CMakePath (Join-Path $llvmRoot 'lib/cmake/llvm'))",
    "-DLLVM_EXTERNAL_SPIRV_HEADERS_SOURCE_DIR=$(ConvertTo-CMakePath $translatorHeaders)",
    '-DLLVM_SPIRV_BUILD_EXTERNAL=YES',
    '-DLLVM_SPIRV_ENABLE_LIBSPIRV_DIS=OFF',
    '-DLLVM_SPIRV_INCLUDE_TESTS=OFF',
    '-DBUILD_SHARED_LIBS=OFF',
    '-DCMAKE_BUILD_TYPE=Release'
)

$oldPath = $env:PATH
$oldPkgConfigPath = $env:PKG_CONFIG_PATH
$oldPythonPath = $env:PYTHONPATH
$hostPkgConfigPath = @(
    (ConvertTo-CMakePath (Join-Path $stageRoot 'lib/pkgconfig')),
    (ConvertTo-CMakePath (Join-Path $llvmRoot 'lib/pkgconfig'))
) -join ';'
try {
    $env:PATH = (@(
        (Join-Path $llvmRoot 'bin'),
        $mesonRoot,
        $msysRoot,
        'C:\msys64\mingw64\bin'
    ) + @($oldPath)) -join ';'
    $env:PKG_CONFIG_PATH = $hostPkgConfigPath
    $env:PYTHONPATH = [IO.Path]::GetFullPath($pythonDeps)

    Invoke-Checked $cmake $spirvToolsArgs 'Configuring SPIRV-Tools'
    Invoke-Checked $cmake @('--build', $spirvToolsBuild, '--config', 'Release', '--parallel', "$Jobs") 'Building SPIRV-Tools libraries'
    Invoke-Checked $cmake @('--install', $spirvToolsBuild, '--config', 'Release') 'Installing SPIRV-Tools libraries'

    Invoke-Checked $cmake $translatorArgs 'Configuring SPIRV-LLVM-Translator'
    Invoke-Checked $cmake @('--build', $translatorBuild, '--config', 'Release', '--parallel', "$Jobs") 'Building LLVM-SPIRV translator library'
    Invoke-Checked $cmake @('--install', $translatorBuild, '--config', 'Release') 'Installing LLVM-SPIRV translator library'

    $nativeTools = [IO.Path]::GetFullPath((Join-Path $llvmRoot 'bin')).Replace('\', '\\')
    $nativeContents = @"
[binaries]
c = '$nativeTools\\clang.exe'
cpp = '$nativeTools\\clang++.exe'
ar = '$nativeTools\\llvm-ar.exe'
strip = '$nativeTools\\llvm-strip.exe'
flex = 'C:\\msys64\\usr\\bin\\flex.exe'
bison = 'C:\\msys64\\usr\\bin\\bison.exe'
"@
    $nativeChanged = -not (Test-Path -LiteralPath $nativeFile -PathType Leaf) -or
        ((Get-Content -LiteralPath $nativeFile -Raw) -cne $nativeContents)
    if ($nativeChanged) {
        New-Item -ItemType Directory -Path $hostRoot -Force | Out-Null
        $nativeContents | Set-Content -LiteralPath $nativeFile -Encoding ascii
    }

    $mesaArgs = @(
        '--native-file', $nativeFile,
        '--wrap-mode=nodownload',
        '-Dplatforms=',
        '-Dgallium-drivers=iris',
        '-Dvulkan-drivers=',
        '-Dglx=disabled',
        '-Degl=disabled',
        '-Dgbm=disabled',
        '-Dllvm=enabled',
        '-Dmesa-clc=enabled',
        '-Dinstall-mesa-clc=false',
        '-Dspirv-tools=enabled',
        '-Dgles1=disabled',
        '-Dgles2=disabled',
        '-Dopengl=false',
        '-Dbuild-tests=false',
        '-Dlibunwind=disabled',
        '-Dexpat=disabled',
        '-Dvalgrind=disabled',
        '-Dxmlconfig=disabled',
        '-Dzlib=enabled',
        '-Dzstd=disabled',
        '-Dshader-cache=disabled',
        '-Ddefault_library=static',
        '-Dbuildtype=release',
        '-Dcpp_std=c++23',
        # Clear stale host-tool flags from earlier iterations of this build.
        '-Dc_args=',
        '-Dcpp_args=',
        '-Dcpp_link_args=',
        '-Dallow-fallback-for=libdrm'
    )

    $meson = Join-Path $mesonRoot 'meson.exe'
    $profileFile = Join-Path $hostRoot 'mesa-native-profile.txt'
    $profileContents = $nativeContents + "`n--- Mesa options ---`n" + `
        ($mesaArgs -join "`n") + "`n--- Host pkg-config path ---`n" + $hostPkgConfigPath
    $profileChanged = -not (Test-Path -LiteralPath $profileFile -PathType Leaf) -or
        ((Get-Content -LiteralPath $profileFile -Raw).TrimEnd("`r", "`n") -cne $profileContents)
    $hasMesaBuild = Test-Path -LiteralPath (Join-Path $mesaBuild 'meson-private/coredata.dat')
    if ($hasMesaBuild -and $profileChanged) {
        $mesaSetupArgs = @('setup', '--wipe', $mesaBuild, $mesaSource) + $mesaArgs
        Invoke-Checked $meson $mesaSetupArgs 'Resetting native Mesa host-tool configuration'
    } elseif ($hasMesaBuild) {
        $mesaSetupArgs = @('setup', '--reconfigure', $mesaBuild, $mesaSource) + $mesaArgs
        Invoke-Checked $meson $mesaSetupArgs 'Reconfiguring native Mesa host tools'
    } else {
        $mesaSetupArgs = @('setup', $mesaBuild, $mesaSource) + $mesaArgs
        Invoke-Checked $meson $mesaSetupArgs 'Configuring native Mesa host tools'
    }
    $profileContents | Set-Content -LiteralPath $profileFile -Encoding ascii -NoNewline
    Invoke-Checked $meson @('compile', '-C', $mesaBuild, 'mesa_clc', 'vtn_bindgen2', '--jobs', "$Jobs") 'Building native Mesa shader tools'
} finally {
    $env:PATH = $oldPath
    $env:PKG_CONFIG_PATH = $oldPkgConfigPath
    $env:PYTHONPATH = $oldPythonPath
}

$mesaClc = Join-Path $mesaBuild 'src/compiler/clc/mesa_clc.exe'
$vtnBindgen2 = Join-Path $mesaBuild 'src/compiler/spirv/vtn_bindgen2.exe'
foreach ($tool in @($mesaClc, $vtnBindgen2)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "Native Mesa tool build did not produce: $tool"
    }
}

Write-Output "Built pinned Mesa host shader tools: $mesaClc and $vtnBindgen2"
