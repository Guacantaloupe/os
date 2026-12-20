param(
    [ValidateSet('Fetch', 'PrepareTools', 'ConfigureBase', 'BuildCoreGui',
        'InstallCoreGui', 'BuildNetworkDbus', 'InstallNetworkDbus',
        'BuildAdditionalBase', 'InstallAdditionalBase',
        'BuildBaseWaylandClient', 'InstallBaseWaylandClient',
        'ConfigureSvg', 'BuildSvg', 'InstallSvg',
        'ConfigureQt5Compat', 'BuildQt5Compat', 'InstallQt5Compat',
        'ConfigureQtTools', 'BuildQtTools', 'InstallQtTools',
        'ConfigurePositioning', 'BuildPositioning', 'InstallPositioning',
        'ConfigureLocation', 'BuildLocation', 'InstallLocation',
        'ConfigureWayland', 'BuildWaylandClient',
        'InstallWayland', 'ConfigureShaderTools', 'BuildShaderTools',
        'InstallShaderTools', 'ConfigureHostShaderTools',
        'BuildHostShaderTools', 'InstallHostShaderTools',
        'ConfigureHostDeclarative', 'BuildHostDeclarative',
        'BuildHostDeclarativeTools', 'InstallHostDeclarativeTools',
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
$qtSvgArchiveName = "qtsvg-everywhere-src-$version.tar.xz"
$qt5CompatArchiveName = "qt5compat-everywhere-src-$version.tar.xz"
$qtToolsArchiveName = "qttools-everywhere-src-$version.tar.xz"
$qtPositioningArchiveName = "qtpositioning-everywhere-src-$version.tar.xz"
$qtLocationArchiveName = "qtlocation-everywhere-src-$version.tar.xz"
$llvmVersion = '23.1.6'
$llvmArchiveName = "llvm-project-$llvmVersion.src.tar.xz"
$qtBaseSha256 = 'cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53'
$qtWaylandSha256 = '226cafcfd3b8c009f178d157d0772f902f6ee693ee39d219aba50eef0473c143'
$qtShaderToolsSha256 = 'f8c5b9c91eca0927198918c537d1b4d515f96dc9a3b178a88a1ff1d2f85c7877'
$qtDeclarativeSha256 = '91853e52d7ba958bfd85ea46b5efcf4a3b28b02e7bcd0e7c97a7b797ed6d1ecc'
$qtSvgSha256 = '6a7157a9a0556a129ae6582c7fbe57a0d6c0b83083cfcbd38d5d4a93b30c46e1'
$qt5CompatSha256 = '32f47f68de1299d48faf02858be66fd708ee1273b1579e4fad474e7e728318b5'
$qtToolsSha256 = '0d3d1a7eba32d1477f36211fb527c2c75f60cb10f3ddc41fdb804fd94147b640'
$qtPositioningSha256 = '8d8a27660c52c45ad71ab552968c1b073912cd09a4eb864ef67b7d6133e74fef'
$qtLocationSha256 = '2bf9c9f48550412b2d4d18f3fa7bacd9af9a236a88a1376dc5741be2f6f9eb7b'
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
$qtSvgSource = Join-Path $sourceRoot "qtsvg-everywhere-src-$version"
$qt5CompatSource = Join-Path $sourceRoot "qt5compat-everywhere-src-$version"
$qtToolsSource = Join-Path $sourceRoot "qttools-everywhere-src-$version"
$qtPositioningSource = Join-Path $sourceRoot "qtpositioning-everywhere-src-$version"
$qtLocationSource = Join-Path $sourceRoot "qtlocation-everywhere-src-$version"
$qtBaseArchive = Join-Path $sourceRoot $qtBaseArchiveName
$qtWaylandArchive = Join-Path $sourceRoot $qtWaylandArchiveName
$qtShaderToolsArchive = Join-Path $sourceRoot $qtShaderToolsArchiveName
$qtDeclarativeArchive = Join-Path $sourceRoot $qtDeclarativeArchiveName
$qtSvgArchive = Join-Path $sourceRoot $qtSvgArchiveName
$qt5CompatArchive = Join-Path $sourceRoot $qt5CompatArchiveName
$qtToolsArchive = Join-Path $sourceRoot $qtToolsArchiveName
$qtPositioningArchive = Join-Path $sourceRoot $qtPositioningArchiveName
$qtLocationArchive = Join-Path $sourceRoot $qtLocationArchiveName
$llvmArchive = Join-Path $sourceRoot $llvmArchiveName
$llvmSourceRoot = "build/llvm-project-$llvmVersion.src"
$compilerRtSource = Join-Path $llvmSourceRoot 'compiler-rt'
$hostRuntimePackageDir = 'build/qt6-host-runtime/packages'
$hostRuntimeStage = 'build/qt6-host-runtime/bin'

$qtBaseBuild = 'build/qt6-x86_64-target-asm'
$qtWaylandBuild = 'build/qtwayland-x86_64-target'
$qtShaderToolsBuild = 'build/qtshadertools-x86_64-target'
$qtDeclarativeBuild = 'build/qtdeclarative-x86_64-target'
$qtSvgBuild = 'build/qtsvg-x86_64-target'
$qt5CompatBuild = 'build/qt5compat-x86_64-target'
$qtToolsBuild = 'build/qttools-x86_64-target'
$qtPositioningBuild = 'build/qtpositioning-x86_64-target'
$qtLocationBuild = 'build/qtlocation-x86_64-target'
$qtHostShaderToolsBuild = 'build/qtshadertools-host-x86_64'
$qtHostDeclarativeBuild = 'build/qtdeclarative-host-x86_64'
$compilerRtBuild = 'build/compiler-rt-x86_64-builtins'
$qtStage = 'build/qt6-x86_64-stage/usr'
$dbusStage = 'build/dbus-x86_64-stage/usr'
$hostToolBuild = 'build/qt6-host-wayland-scanner'
$hostToolStage = 'build/qt6-host-tools/usr'
$hostDeclarativeToolTargets = @(
    'qmlaotstats', 'qmlcachegen', 'qmlcontextpropertydump', 'qmldom',
    'qmlformat', 'qmlimportscanner', 'qmljsrootgen', 'qmllint',
    'qmlplugindump', 'qmlpreview', 'qmlprofiler', 'qmlscene',
    'qmltc', 'qmltestrunner', 'qmltime', 'qmltyperegistrar'
)
$unwindBuild = 'build/libunwind-x86_64-elfasm'
$mlibcStage = 'build/mlibc-x86_64-shared-stage'
$uapiStage = 'build/linux-uapi-clean/usr/include'
$waylandStage = 'build/wayland-x86_64-stage/usr'
$eglStage = 'build/mesa-egl-x86_64-stage/usr'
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

function Patch-QtDeclarativeQmllsDocDir {
    # The host qtpaths tool cannot run in this cross-build environment (its
    # MSYS2 binary fails to resolve its Qt6Core entry point). The optional
    # docDir query only feeds qmlls; omit it so QML module generation and
    # target builds do not depend on that host executable.
    $source = Join-Path $qtDeclarativeSource 'src/qml/Qt6QmlMacros.cmake'
    $content = [IO.File]::ReadAllText((ConvertTo-CMakePath $source))
    if ($content.Contains('The host qtpaths tool is unusable in this cross-build environment')) {
        return
    }

    $pattern = '(?s)    # qtpaths only supports --query when the settings config is enabled\r?\n    if\(QT_FEATURE_settings\)\r?\n.*?\r?\n    endif\(\)\r?\n'
    $replacement = "    # The host qtpaths tool is unusable in this cross-build environment; keep`n" +
        "    # .qmlls.build.ini valid but omit its optional documentation directory.`n"
    $updated = [regex]::Replace($content, $pattern, $replacement, 1)
    if ($updated -eq $content) {
        throw "Expected qtpaths .qmlls.build.ini block was not found: $source"
    }
    Write-Utf8File $source $updated
}

function Patch-QtBaseWidgetsIostream {
    # Target libc++ is built with LIBCXX_ENABLE_LOCALIZATION=OFF, which leaves
    # <sstream> types incomplete. QWidget debugging only needs a compact
    # coordinate string; build it with Qt's QByteArray instead of iostreams.
    $source = Join-Path $qtBaseSource 'src/widgets/kernel/qwidget.cpp'
    $content = [IO.File]::ReadAllText((ConvertTo-CMakePath $source))
    if (-not $content.Contains('std::stringstream')) { return }

    $content = $content.Replace("`r`n", "`n")
    $oldInclude = '#include <sstream>' + "`n"
    if (-not $content.Contains($oldInclude)) {
        throw "Expected qwidget.cpp sstream include was not found: $source"
    }
    $content = $content.Replace($oldInclude, '#include <QByteArray>' + "`n")
    $oldBlock = '        std::stringstream s;' + "`n" +
        "        s << '<'" + "`n" +
        "          << q->width() << 'x' << q->height()" + "`n" +
        "          << std::showpos << q->x() << q->y()" + "`n" +
        "          << '>';" + "`n" +
        '        flags += s.str();' + "`n"
    $newBlock = '        QByteArray dump;' + "`n" +
        "        dump += '<';" + "`n" +
        '        dump += QByteArray::number(q->width());' + "`n" +
        "        dump += 'x';" + "`n" +
        '        dump += QByteArray::number(q->height());' + "`n" +
        "        if (q->x() >= 0)" + "`n" +
        "            dump += '+';" + "`n" +
        '        dump += QByteArray::number(q->x());' + "`n" +
        "        if (q->y() >= 0)" + "`n" +
        "            dump += '+';" + "`n" +
        '        dump += QByteArray::number(q->y());' + "`n" +
        "        dump += '>';" + "`n" +
        '        flags += dump.constData();' + "`n"
    if (-not $content.Contains($oldBlock)) {
        throw "Expected qwidget.cpp stringstream block was not found: $source"
    }
    $content = $content.Replace($oldBlock, $newBlock)
    if ($content.Contains('std::stringstream')) {
        throw "qwidget.cpp iostream conversion was incomplete: $source"
    }
    Write-Utf8File $source $content
}

function Patch-QtDeclarativeIostream {
    # Target libc++ is configured with LIBCXX_ENABLE_LOCALIZATION=OFF, so
    # std::ostream is only forward-declared. This optional QML debug console
    # writes diagnostics to stderr; use C stdio instead of requiring iostreams.
    $source = Join-Path $qtDeclarativeSource 'src/qmldebug/qqmldebugconsole.cpp'
    $content = [IO.File]::ReadAllText((ConvertTo-CMakePath $source))
    if (-not $content.Contains('std::cerr')) { return }

    $content = $content.Replace("`r`n", "`n")
    $content = $content.Replace('#include <iostream>' + "`n", '#include <cstdio>' + "`n")
    $oldPrompt = '    if (!message.isEmpty())' + "`n" +
        '        std::cerr << qPrintable(message) << std::endl;' + "`n" +
        '    std::cerr << "> ";' + "`n"
    $newPrompt = '    if (!message.isEmpty())' + "`n" +
        '        std::fprintf(stderr, "%s\n", qPrintable(message));' + "`n" +
        '    std::fputs("> ", stderr);' + "`n"
    if (-not $content.Contains($oldPrompt)) {
        throw "Expected QML debug console stderr block was not found: $source"
    }
    $content = $content.Replace($oldPrompt, $newPrompt)
    $oldLine = '    std::cerr << qPrintable(message) << std::endl;' + "`n"
    $newLine = '    std::fprintf(stderr, "%s\n", qPrintable(message));' + "`n"
    if (-not $content.Contains($oldLine)) {
        throw "Expected QML debug console printLine block was not found: $source"
    }
    $content = $content.Replace($oldLine, $newLine)
    if ($content.Contains('std::cerr')) {
        throw "QML debug console iostream conversion was incomplete: $source"
    }
    Write-Utf8File $source $content
}

function Patch-Qt5CompatQmlImports {
    $cmake = Join-Path $qt5CompatSource 'src/CMakeLists.txt'
    $text = [IO.File]::ReadAllText($cmake)
    if ($text.Contains('TARGET Qt::ShaderTools')) {
        return
    }
    $normalized = $text.Replace("`r`n", "`n")
    $old = "if(TARGET Qt::Gui AND TARGET Qt::Quick)`n    add_subdirectory(imports)`nendif()`n"
    $new = "if(TARGET Qt::Gui AND TARGET Qt::Quick AND TARGET Qt::ShaderTools)`n    add_subdirectory(imports)`nendif()`n"
    if (-not $normalized.Contains($old)) {
        throw "Qt5Compat QML import guard was not found in $cmake"
    }
    $updated = $normalized.Replace($old, $new)
    [IO.File]::WriteAllText($cmake, $updated,
        (New-Object System.Text.UTF8Encoding($false)))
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

    $hostBuildTemp = ConvertTo-CMakePath (Join-Path 'build' 'qt6-host-temp')
    New-Item -ItemType Directory -Force -Path $hostBuildTemp | Out-Null
    $env:TEMP = $hostBuildTemp
    $env:TMP = $hostBuildTemp
    $env:TMPDIR = $hostBuildTemp
}

function Fetch-Sources {
    Ensure-PinnedArchive $qtBaseArchive "$qtArchiveRoot/$qtBaseArchiveName" $qtBaseSha256
    Ensure-PinnedArchive $qtWaylandArchive "$qtArchiveRoot/$qtWaylandArchiveName" $qtWaylandSha256
    Ensure-PinnedArchive $qtShaderToolsArchive "$qtArchiveRoot/$qtShaderToolsArchiveName" $qtShaderToolsSha256
    Ensure-PinnedArchive $qtDeclarativeArchive "$qtArchiveRoot/$qtDeclarativeArchiveName" $qtDeclarativeSha256
    Ensure-PinnedArchive $qtSvgArchive "$qtArchiveRoot/$qtSvgArchiveName" $qtSvgSha256
    Ensure-PinnedArchive $qt5CompatArchive "$qtArchiveRoot/$qt5CompatArchiveName" $qt5CompatSha256
    Ensure-PinnedArchive $qtToolsArchive "$qtArchiveRoot/$qtToolsArchiveName" $qtToolsSha256
    Ensure-PinnedArchive $qtPositioningArchive "$qtArchiveRoot/$qtPositioningArchiveName" $qtPositioningSha256
    Ensure-PinnedArchive $qtLocationArchive "$qtArchiveRoot/$qtLocationArchiveName" $qtLocationSha256
    Ensure-PinnedArchive $llvmArchive $llvmArchiveUrl $llvmArchiveSha256
    Ensure-ExtractedSource $qtBaseArchive $qtBaseSource (Join-Path $qtBaseSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtWaylandArchive $qtWaylandSource (Join-Path $qtWaylandSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtShaderToolsArchive $qtShaderToolsSource (Join-Path $qtShaderToolsSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtDeclarativeArchive $qtDeclarativeSource (Join-Path $qtDeclarativeSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtSvgArchive $qtSvgSource (Join-Path $qtSvgSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qt5CompatArchive $qt5CompatSource (Join-Path $qt5CompatSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtToolsArchive $qtToolsSource (Join-Path $qtToolsSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtPositioningArchive $qtPositioningSource (Join-Path $qtPositioningSource 'CMakeLists.txt')
    Ensure-ExtractedSource $qtLocationArchive $qtLocationSource (Join-Path $qtLocationSource 'CMakeLists.txt')
    Ensure-LlvmCompilerRtSources
    Patch-QtDoubleConversionLocale
    Patch-QtDeclarativeQmllsDocDir
    Patch-QtDeclarativeIostream
    Patch-Qt5CompatQmlImports
    Write-Output "Fetched and verified Qt $version Base, Wayland, ShaderTools, Declarative, Svg, Qt5Compat, QtTools, Positioning, and Location source archives."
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
        Egl = ConvertTo-CMakePath $eglStage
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
        (Join-Path $paths.Egl 'include/EGL/egl.h'),
        (Join-Path $paths.Egl 'include/GLES2/gl2.h'),
        (Join-Path $paths.Egl 'lib/libEGL.so'),
        (Join-Path $paths.Egl 'lib/libGLESv2.so'),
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
set(CMAKE_C_FLAGS_INIT "-nostdinc -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -isystem $($Inputs.Egl)/include -fPIC")
set(CMAKE_CXX_FLAGS_INIT "-nostdinc -nostdinc++ -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.CxxHeaders) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -isystem $($Inputs.Egl)/include -fPIC")
set(CMAKE_FIND_ROOT_PATH "$($Inputs.Mlibc);$($Inputs.Wayland);$($Inputs.Libffi);$($Inputs.QtStage);$($Inputs.CompilerRtLib);$($Inputs.Egl)")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY ON)
"@
    $targetLinkDirs = "-L$($Inputs.Mlibc)/lib -L$($Inputs.CxxLib) -L$($Inputs.CxxAbiLib) -L$($Inputs.UnwindLib) -L$($Inputs.Libffi)/lib -L$($Inputs.CompilerRtLib) -L$($Inputs.Egl)/lib"
    $targetLinkLibs = '-lc++ -lc++abi -lunwind -lffi -lclang_rt.builtins-x86_64 -lc -lm -lpthread'
    $toolchain = $toolchainCommon + "`n" + @"
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,-e,main -fuse-ld=lld -nostdlib $targetLinkDirs $targetLinkLibs")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld -nostdlib $targetLinkDirs $targetLinkLibs")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld -nostdlib $targetLinkDirs $targetLinkLibs")
"@
    $bootstrapLinkDirs = "-L$($Inputs.Mlibc)/lib -L$($Inputs.CxxLib) -L$($Inputs.CxxAbiLib)"
    $bootstrapLinkLibs = '-lc++ -lc++abi -lc -lm -lpthread'
    $bootstrapToolchain = $toolchainCommon + "`n" + @"
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,-e,main -fuse-ld=lld -nostdlib $bootstrapLinkDirs $bootstrapLinkLibs")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld -nostdlib $bootstrapLinkDirs $bootstrapLinkLibs")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld -nostdlib $bootstrapLinkDirs $bootstrapLinkLibs")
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
    Patch-QtBaseWidgetsIostream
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
    $cFlags = "-nostdinc -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -isystem $($Inputs.Egl)/include -fPIC"
    $cxxFlags = "-nostdinc -nostdinc++ -idirafter $($Inputs.ResourceInclude) -isystem $($Inputs.CxxHeaders) -isystem $($Inputs.Uapi) -isystem $($Inputs.Mlibc)/include -isystem $($Inputs.Egl)/include -fPIC"
    $linkDirs = "-L$($Inputs.Mlibc)/lib -L$($Inputs.CxxLib) -L$($Inputs.CxxAbiLib) -L$($Inputs.UnwindLib) -L$($Inputs.Libffi)/lib -L$($Inputs.CompilerRtLib) -L$($Inputs.Egl)/lib"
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
        "-DCMAKE_MODULE_LINKER_FLAGS=$sharedLinkerFlags",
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
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF', '-DINPUT_opengl=es2',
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
    Invoke-Checked $cmake @('--build', $qtBaseBuild, '--target', 'libQt6Core.so', 'libQt6Gui.so', 'libQt6OpenGL.so', '--parallel', "$Jobs") `
        'Building QtCore, QtGui, and QtOpenGL for x86_64 Linux ABI'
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
    $openglInstall = Join-Path $qtBaseBuild 'src/opengl/cmake_install.cmake'
    if (-not (Test-Path -LiteralPath $openglInstall -PathType Leaf)) {
        throw "QtBase did not generate the QtOpenGL install script: $openglInstall"
    }
    foreach ($component in @('Unspecified', 'Devel')) {
        Invoke-Checked $cmake @("-DCMAKE_INSTALL_PREFIX=$prefix",
            "-DCMAKE_INSTALL_COMPONENT=$component",
            '-DCMAKE_INSTALL_CONFIG_NAME=Release', '-P', $openglInstall) "Staging QtOpenGL ($component)"
    }
    $sourceMkspec = Join-Path $qtBaseSource 'mkspecs/linux-clang'
    $targetMkspec = Join-Path $qtStage 'mkspecs/linux-clang'
    New-Item -ItemType Directory -Force -Path $targetMkspec | Out-Null
    Copy-Item -Path (Join-Path $sourceMkspec '*') -Destination $targetMkspec -Recurse -Force
    foreach ($mkspecDir in @('common', 'features')) {
        $sourceDir = Join-Path $qtBaseSource "mkspecs/$mkspecDir"
        $targetDir = Join-Path $qtStage "mkspecs/$mkspecDir"
        if (Test-Path -LiteralPath $sourceDir -PathType Container) {
            New-Item -ItemType Directory -Force -Path $targetDir | Out-Null
            Copy-Item -Path (Join-Path $sourceDir '*') -Destination $targetDir -Recurse -Force
        }
    }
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

    # The component Devel install can stage CMake configs for QtBase modules
    # that are not built in this bring-up build. Without a targets file those
    # packages fail loudly when another module probes them as optional.
    foreach ($optionalModule in @('Qt6OpenGLWidgets', 'Qt6OpenGLWidgetsPrivate',
                                  'Qt6Sql', 'Qt6SqlPrivate', 'Qt6TestInternalsPrivate')) {
        $moduleDir = Join-Path $qtStage "lib/cmake/$optionalModule"
        if (Test-Path -LiteralPath $moduleDir -PathType Container) {
            $mainTarget = Join-Path $moduleDir "$optionalModule`Targets.cmake"
            if (-not (Test-Path -LiteralPath $mainTarget -PathType Leaf)) {
                Remove-Item -LiteralPath $moduleDir -Recurse -Force
            }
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

function Build-AdditionalBase {
    Patch-QtBaseWidgetsIostream
    Invoke-Checked $cmake @('--build', $qtBaseBuild,
        '--target', 'libQt6Xml.so', 'libQt6Widgets.so',
        'libQt6Test.so', 'libQt6Concurrent.so', 'Sql', 'PrintSupport',
        '--parallel', "$Jobs") `
        'Building QtBase Xml, Widgets, Test, Concurrent, Sql, and PrintSupport for the x86_64 Linux ABI'
}

function Install-AdditionalBase {
    $prefix = ConvertTo-CMakePath $qtStage
    foreach ($moduleInstall in @('src/xml/cmake_install.cmake', 'src/widgets/cmake_install.cmake',
            'src/testlib/cmake_install.cmake', 'src/concurrent/cmake_install.cmake',
            'src/sql/cmake_install.cmake', 'src/printsupport/cmake_install.cmake')) {
        $installScript = Join-Path $qtBaseBuild $moduleInstall
        if (-not (Test-Path -LiteralPath $installScript -PathType Leaf)) {
            throw "QtBase did not generate the module install script: $installScript"
        }
        foreach ($component in @('Unspecified', 'Devel')) {
            Invoke-Checked $cmake @("-DCMAKE_INSTALL_PREFIX=$prefix",
                "-DCMAKE_INSTALL_COMPONENT=$component",
                '-DCMAKE_INSTALL_CONFIG_NAME=Release', '-P', $installScript) `
                "Staging $moduleInstall ($component)"
        }
    }
    foreach ($module in @('Xml', 'Widgets', 'Test', 'Concurrent', 'Sql', 'PrintSupport')) {
        $dependencies = Join-Path $qtBaseBuild "lib/cmake/Qt6$module/Qt6${module}Dependencies.cmake"
        if (Test-Path -LiteralPath $dependencies -PathType Leaf) {
            Copy-Item -LiteralPath $dependencies `
                -Destination (Join-Path $qtStage "lib/cmake/Qt6$module/") -Force
        }
    }
}

function Build-BaseWaylandClient {
    Invoke-Checked $cmake @('--build', $qtBaseBuild,
        '--target',
        'WaylandClient', 'WaylandGlobalPrivate',
        'QWaylandIntegrationPlugin', 'QWaylandBradientDecorationPlugin',
        'QWaylandFullScreenShellV1IntegrationPlugin',
        'QWaylandWlShellIntegrationPlugin',
        'QWaylandXdgShellIntegrationPlugin',
        'QWaylandEglClientBufferPlugin', 'DrmEglServerBufferPlugin',
        'ShmServerBufferPlugin', 'DmaBufServerBufferPlugin',
        'VulkanServerBufferPlugin',
        '--parallel', "$Jobs") `
        'Building QtBase Wayland client module and platform plugins for the x86_64 Linux ABI'
}

function Install-BaseWaylandClient {
    $prefix = ConvertTo-CMakePath $qtStage
    $installScript = Join-Path $qtBaseBuild 'src/plugins/platforms/wayland/cmake_install.cmake'
    if (-not (Test-Path -LiteralPath $installScript -PathType Leaf)) {
        throw "QtBase did not generate the Wayland install script: $installScript"
    }
    foreach ($component in @('Unspecified', 'Devel')) {
        Invoke-Checked $cmake @("-DCMAKE_INSTALL_PREFIX=$prefix",
            "-DCMAKE_INSTALL_COMPONENT=$component",
            '-DCMAKE_INSTALL_CONFIG_NAME=Release', '-P', $installScript) `
            "Staging QtBase Wayland client module ($component)"
    }
    foreach ($module in @('Qt6WaylandClient', 'Qt6WaylandClientPrivate',
            'Qt6WaylandGlobalPrivate', 'Qt6WlShellIntegrationPrivate')) {
        $packageSource = Join-Path $qtBaseBuild "lib/cmake/$module"
        $packageTarget = Join-Path $qtStage "lib/cmake/$module"
        if (-not (Test-Path -LiteralPath $packageSource -PathType Container)) { continue }
        New-Item -ItemType Directory -Force -Path $packageTarget | Out-Null
        foreach ($file in Get-ChildItem -LiteralPath $packageSource -File) {
            $destination = Join-Path $packageTarget $file.Name
            if (-not (Test-Path -LiteralPath $destination)) {
                Copy-Item -LiteralPath $file.FullName -Destination $destination -Force
            }
        }
    }

    # The QtBase WaylandClient module's protocol helper is generated as an
    # extra CMake file for qtwaylandscanner. The target tool is not built in
    # this bring-up build, so install the helper explicitly and make the
    # WaylandClient package load it.
    $waylandClientCmake = Join-Path $qtStage 'lib/cmake/Qt6WaylandClient'
    Copy-Item -LiteralPath (Join-Path $qtBaseSource 'src/tools/qtwaylandscanner/Qt6WaylandClientMacros.cmake') `
        -Destination (Join-Path $waylandClientCmake 'Qt6WaylandClientMacros.cmake') -Force
    $waylandClientConfig = Join-Path $waylandClientCmake 'Qt6WaylandClientConfig.cmake'
    if (Test-Path -LiteralPath $waylandClientConfig -PathType Leaf) {
        $configText = [IO.File]::ReadAllText($waylandClientConfig)
        $configText = $configText.Replace('foreach(extra_cmake_include )',
            'foreach(extra_cmake_include Qt6WaylandClientMacros.cmake)')
        [IO.File]::WriteAllText($waylandClientConfig, $configText,
            [Text.UTF8Encoding]::new($false))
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

function Build-HostDeclarativeTools {
    Stage-HostQtRuntime
    Prepare-HostDeclarativeToolRuntime
    $buildArgs = @('--build', $qtHostDeclarativeBuild, '--parallel', "$Jobs",
        '--target') + $hostDeclarativeToolTargets
    Invoke-Checked $cmake $buildArgs 'Building native Qt Declarative tools'
}

function Install-HostDeclarativeTools {
    $targetBin = Join-Path $hostToolStage 'bin'
    New-Item -ItemType Directory -Force -Path $targetBin | Out-Null
    foreach ($tool in $hostDeclarativeToolTargets) {
        $executable = Get-ChildItem -LiteralPath $qtHostDeclarativeBuild `
            -Filter "$tool.exe" -File -Recurse | Select-Object -First 1
        if (-not $executable) {
            throw "Host Qt Declarative tool is missing: $tool.exe"
        }
        Copy-Item -LiteralPath $executable.FullName `
            -Destination (Join-Path $targetBin "$tool.exe") -Force
    }
    Get-ChildItem -LiteralPath (Join-Path $qtHostDeclarativeBuild 'bin') `
        -Filter 'Qt6*.dll' -File | Copy-Item -Destination $targetBin -Force
    Write-HostQtToolsPackage 'Qt6QmlTools' $hostDeclarativeToolTargets

    # svgtoqml is only built when the native host QtSvg package is available.
    # Expose an otherwise-empty QuickTools package so target declares can
    # still configure; it can be regenerated once svgtoqml exists.
    $quickTools = @()
    $svgtoqml = Get-ChildItem -LiteralPath $qtHostDeclarativeBuild `
        -Filter 'svgtoqml.exe' -File -Recurse | Select-Object -First 1
    if ($svgtoqml) {
        Copy-Item -LiteralPath $svgtoqml.FullName `
            -Destination (Join-Path $targetBin 'svgtoqml.exe') -Force
        $quickTools = @('svgtoqml')
    }
    Write-HostQtToolsPackage 'Qt6QuickTools' $quickTools
}

function Update-QtShaderToolsSourceText([string]$Path, [string]$Old, [string]$New,
    [string]$Description) {
    $encoding = New-Object System.Text.UTF8Encoding($false)
    $text = [IO.File]::ReadAllText($Path).Replace("`r`n", "`n")
    $Old = $Old.Replace("`r`n", "`n")
    $New = $New.Replace("`r`n", "`n")
    if ($text.Contains($New)) { return }
    if (-not $text.Contains($Old)) {
        throw "$Description patch anchor was not found in $Path"
    }
    $text = $text.Replace($Old, $New)
    [IO.File]::WriteAllText($Path, $text, $encoding)
}

function Patch-QtShaderToolsIostream {
    $compatSource = [IO.Path]::GetFullPath('patches/qt/QtShaderToolsIostreamCompat.h')
    if (-not (Test-Path -LiteralPath $compatSource -PathType Leaf)) {
        throw "Qt ShaderTools iostream compatibility header is missing: $compatSource"
    }
    $glslangRoot = Join-Path $qtShaderToolsSource 'src/3rdparty/glslang'
    $compatDestination = Join-Path $glslangRoot 'glslang/Include/QtShaderToolsIostreamCompat.h'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $compatDestination) | Out-Null
    Copy-Item -LiteralPath $compatSource -Destination $compatDestination -Force

    $logger = Join-Path $glslangRoot 'SPIRV/Logger.cpp'
    Update-QtShaderToolsSourceText $logger '#include "Logger.h"' `
        "#include `"Logger.h`"`n#include `"../glslang/Include/QtShaderToolsIostreamCompat.h`"" `
        'QtShaderTools Logger include'
    Update-QtShaderToolsSourceText $logger 'std::ostringstream messages;' `
        '::QtShaderToolsIostreamCompat messages;' 'QtShaderTools Logger stream'

    $resourceLimits = Join-Path $glslangRoot 'glslang/ResourceLimits/ResourceLimits.cpp'
    Update-QtShaderToolsSourceText $resourceLimits '#include <sstream>' `
        "#include <sstream>`n#include `"../Include/QtShaderToolsIostreamCompat.h`"" `
        'QtShaderTools ResourceLimits include'
    Update-QtShaderToolsSourceText $resourceLimits 'std::ostringstream ostream;' `
        '::QtShaderToolsIostreamCompat ostream;' 'QtShaderTools ResourceLimits stream'

    $initialize = Join-Path $glslangRoot 'glslang/MachineIndependent/Initialize.cpp'
    Update-QtShaderToolsSourceText $initialize '#include <sstream>' `
        "#include <sstream>`n#include `"../Include/QtShaderToolsIostreamCompat.h`"" `
        'QtShaderTools Initialize include'
    Update-QtShaderToolsSourceText $initialize 'std::stringstream cooperativeMatrixFuncs;' `
        '::QtShaderToolsIostreamCompat cooperativeMatrixFuncs;' 'QtShaderTools Initialize cooperative matrix stream'
    Update-QtShaderToolsSourceText $initialize 'std::stringstream coopMatConvFuncs;' `
        '::QtShaderToolsIostreamCompat coopMatConvFuncs;' 'QtShaderTools Initialize conversion stream'
    Update-QtShaderToolsSourceText $initialize 'std::ostringstream ostream;' `
        '::QtShaderToolsIostreamCompat ostream;' 'QtShaderTools Initialize tensor stream'

    $parseHelper = Join-Path $glslangRoot 'glslang/MachineIndependent/ParseHelper.cpp'
    Update-QtShaderToolsSourceText $parseHelper '#include "ParseHelper.h"' `
        "#include `"ParseHelper.h`"`n#include `"../Include/QtShaderToolsIostreamCompat.h`"" `
        'QtShaderTools ParseHelper include'
    Update-QtShaderToolsSourceText $parseHelper 'std::stringstream buf;' `
        '::QtShaderToolsIostreamCompat buf;' 'QtShaderTools ParseHelper stream'

    $ppContext = Join-Path $glslangRoot 'glslang/MachineIndependent/preprocessor/PpContext.h'
    Update-QtShaderToolsSourceText $ppContext '    std::istringstream strtodStream;' `
        '    // strtodStream was removed for the localization-less target libc++ build.' `
        'QtShaderTools preprocessor stream member'
    $ppContextCpp = Join-Path $glslangRoot 'glslang/MachineIndependent/preprocessor/PpContext.cpp'
    Update-QtShaderToolsSourceText $ppContextCpp '    strtodStream.imbue(std::locale::classic());' `
        '    // strtodStream locale setup removed for the localization-less target libc++ build.' `
        'QtShaderTools preprocessor stream locale'

    $oldStrtod = @'
        strtodStream.clear();
        strtodStream.str(numstr.c_str());
        strtodStream >> ppToken->dval;
        if (strtodStream.fail()) {
'@
    $newStrtod = @'
        ppToken->dval = 0.0;
        char *strtodEnd = nullptr;
        const double parsedValue = std::strtod(numstr.c_str(), &strtodEnd);
        if (strtodEnd != numstr.c_str()) {
            ppToken->dval = parsedValue;
        }
        if (strtodEnd == numstr.c_str()) {
'@
    $ppScanner = Join-Path $glslangRoot 'glslang/MachineIndependent/preprocessor/PpScanner.cpp'
    Update-QtShaderToolsSourceText $ppScanner $oldStrtod $newStrtod `
        'QtShaderTools preprocessor numeric parsing'

    $spvIr = Join-Path $glslangRoot 'SPIRV/spvIR.h'
    Update-QtShaderToolsSourceText $spvIr '#include <iostream>' `
        "#include <iostream>`n#include <string>" 'QtShaderTools SPIR-V IR string include'

    $oldOutput = @'
// Write SPIR-V out to a binary file
bool OutputSpvBin(const std::vector<unsigned int>& spirv, const char* baseName)
{
    std::ofstream out;
    out.open(baseName, std::ios::binary | std::ios::out);
    if (out.fail()) {
        printf("ERROR: Failed to open file: %s\n", baseName);
        return false;
    }
    for (int i = 0; i < (int)spirv.size(); ++i) {
        unsigned int word = spirv[i];
        out.write((const char*)&word, 4);
    }
    out.close();
    return true;
}

// Write SPIR-V out to a text file with 32-bit hexadecimal words
bool OutputSpvHex(const std::vector<unsigned int>& spirv, const char* baseName, const char* varName)
{
    std::ofstream out;
    out.open(baseName, std::ios::binary | std::ios::out);
    if (out.fail()) {
        printf("ERROR: Failed to open file: %s\n", baseName);
        return false;
    }
    out << "\t// " <<
        GetSpirvGeneratorVersion() <<
        GLSLANG_VERSION_MAJOR << "." << GLSLANG_VERSION_MINOR << "." << GLSLANG_VERSION_PATCH <<
        GLSLANG_VERSION_FLAVOR << std::endl;
    if (varName != nullptr) {
        out << "\t #pragma once" << std::endl;
        out << "const uint32_t " << varName << "[] = {" << std::endl;
    }
    const int WORDS_PER_LINE = 8;
    for (int i = 0; i < (int)spirv.size(); i += WORDS_PER_LINE) {
        out << "\t";
        for (int j = 0; j < WORDS_PER_LINE && i + j < (int)spirv.size(); ++j) {
            const unsigned int word = spirv[i + j];
            out << "0x" << std::hex << std::setw(8) << std::setfill('0') << word;
            if (i + j + 1 < (int)spirv.size()) {
                out << ",";
            }
        }
        out << std::endl;
    }
    if (varName != nullptr) {
        out << "};";
        out << std::endl;
    }
    out.close();
    return true;
}
'@
    $newOutput = @'
// Write SPIR-V out to a binary file
bool OutputSpvBin(const std::vector<unsigned int>& spirv, const char* baseName)
{
    std::FILE *out = std::fopen(baseName, "wb");
    if (!out) {
        printf("ERROR: Failed to open file: %s\n", baseName);
        return false;
    }
    for (int i = 0; i < (int)spirv.size(); ++i) {
        unsigned int word = spirv[i];
        std::fwrite(&word, sizeof(word), 1, out);
    }
    std::fclose(out);
    return true;
}

// Write SPIR-V out to a text file with 32-bit hexadecimal words
bool OutputSpvHex(const std::vector<unsigned int>& spirv, const char* baseName, const char* varName)
{
    std::FILE *out = std::fopen(baseName, "wb");
    if (!out) {
        printf("ERROR: Failed to open file: %s\n", baseName);
        return false;
    }
    std::fprintf(out, "\t// %d%d.%d.%d%s\n",
        GetSpirvGeneratorVersion(),
        GLSLANG_VERSION_MAJOR, GLSLANG_VERSION_MINOR, GLSLANG_VERSION_PATCH,
        GLSLANG_VERSION_FLAVOR);
    if (varName != nullptr) {
        std::fputs("\t #pragma once\n", out);
        std::fprintf(out, "const uint32_t %s[] = {\n", varName);
    }
    const int WORDS_PER_LINE = 8;
    for (int i = 0; i < (int)spirv.size(); i += WORDS_PER_LINE) {
        std::fputc('\t', out);
        for (int j = 0; j < WORDS_PER_LINE && i + j < (int)spirv.size(); ++j) {
            const unsigned int word = spirv[i + j];
            std::fprintf(out, "0x%08x", word);
            if (i + j + 1 < (int)spirv.size()) {
                std::fputc(',', out);
            }
        }
        std::fputc('\n', out);
    }
    if (varName != nullptr) {
        std::fputs("};\n", out);
    }
    std::fclose(out);
    return true;
}
'@
    $glslangToSpv = Join-Path $glslangRoot 'SPIRV/GlslangToSpv.cpp'
    Update-QtShaderToolsSourceText $glslangToSpv "#include <fstream>`n#include <iomanip>" `
        '#include <cstdio>' 'QtShaderTools SPIR-V output includes'
    Update-QtShaderToolsSourceText $glslangToSpv $oldOutput $newOutput 'QtShaderTools SPIR-V output functions'

    $oldFloatProxyExtract = @'
// Reads a FloatProxy value as a normal float from a stream.
template <typename T>
std::istream& operator>>(std::istream& is, FloatProxy<T>& value) {
  T float_val;
  is >> float_val;
  value = FloatProxy<T>(float_val);
  return is;
}
'@
    $hexFloat = Join-Path $glslangRoot 'SPIRV/hex_float.h'
    Update-QtShaderToolsSourceText $hexFloat $oldFloatProxyExtract `
        '// FloatProxy stream extraction removed for the localization-less target libc++ build.' `
        'QtShaderTools FloatProxy stream extraction'
    $hexFloatText = [IO.File]::ReadAllText($hexFloat).Replace("`r`n", "`n")
    $streamMarker = '// Outputs the given HexFloat to the stream.'
    $hexFloatEnd = '#endif  // LIBSPIRV_UTIL_HEX_FLOAT_H_'
    if ($hexFloatText.Contains($streamMarker)) {
        $streamStart = $hexFloatText.IndexOf($streamMarker)
        $hexFloatEndIndex = $hexFloatText.IndexOf($hexFloatEnd)
        if ($streamStart -lt 0 -or $hexFloatEndIndex -lt 0 -or $hexFloatEndIndex -lt $streamStart) {
            throw 'QtShaderTools hex_float stream block markers were not found'
        }
        $hexFloatText = $hexFloatText.Substring(0, $streamStart) + "}`n`n" +
            $hexFloatText.Substring($hexFloatEndIndex)
        [IO.File]::WriteAllText($hexFloat, $hexFloatText,
            (New-Object System.Text.UTF8Encoding($false)))
    }

    $glslangCmake = Join-Path $qtShaderToolsSource 'src/glslang/CMakeLists.txt'
    Update-QtShaderToolsSourceText $glslangCmake '    ../3rdparty/glslang/SPIRV/disassemble.cpp' `
        '    # disassemble.cpp omitted for the localization-less target libc++ build' `
        'QtShaderTools glslang disassembler source'
}

function Configure-ShaderTools($Inputs, $Toolchains) {
    Patch-QtShaderToolsIostream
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
        '-DQT_BUILD_TESTS=OFF', '-DQT_GENERATE_SBOM=OFF'
    )
    Invoke-Checked $cmake $args 'Configuring Qt ShaderTools for x86_64 Linux ABI'
}

function Configure-QtSvg($Inputs, $Toolchains) {
    foreach ($required in @(
        (Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6ZlibPrivate/Qt6ZlibPrivateConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "QtSvg requires staged QtBase packages: $required"
        }
    }
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $args = @(
        '-S', $qtSvgSource, '-B', $qtSvgBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PREFIX_PATH=$qtPrefix", "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", '-DCMAKE_BUILD_TYPE=Release',
        '-DQT_BUILD_TESTS=OFF', '-DQT_BUILD_EXAMPLES=OFF',
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF', '-DQT_GENERATE_SBOM=OFF',
        '-DQT_SKIP_AUTO_PLUGIN_INCLUSION=ON'
    )
    Invoke-Checked $cmake $args 'Configuring QtSvg for x86_64 Linux ABI'
}

function Build-QtSvg {
    Invoke-Checked $cmake @('--build', $qtSvgBuild, '--parallel', "$Jobs") `
        'Building target QtSvg'
}

function Install-QtSvg {
    Invoke-Checked $cmake @('--install', $qtSvgBuild,
        '--prefix', (ConvertTo-CMakePath $qtStage)) 'Staging QtSvg'
}

function Configure-Qt5Compat($Inputs, $Toolchains) {
    Patch-Qt5CompatQmlImports
    foreach ($required in @(
        (Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6CorePrivate/Qt6CorePrivateConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Qt5Compat requires staged QtBase packages: $required"
        }
    }
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $hostShaderToolsTools = Get-HostQtToolPackage 'Qt6ShaderToolsTools'
    $hostQmlTools = Get-HostQtToolPackage 'Qt6QmlTools'
    $hostQuickTools = Get-HostQtToolPackage 'Qt6QuickTools'
    $args = @(
        '-S', $qt5CompatSource, '-B', $qt5CompatBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PREFIX_PATH=$qtPrefix", "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQt6ShaderToolsTools_DIR=$hostShaderToolsTools",
        "-DQt6QmlTools_DIR=$hostQmlTools",
        "-DQt6QuickTools_DIR=$hostQuickTools",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", '-DCMAKE_BUILD_TYPE=Release',
        '-DQT_BUILD_TESTS=OFF', '-DQT_BUILD_EXAMPLES=OFF',
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF', '-DQT_GENERATE_SBOM=OFF',
        '-DQT_SKIP_AUTO_PLUGIN_INCLUSION=ON', '-DFEATURE_iconv=OFF'
    )
    Invoke-Checked $cmake $args 'Configuring Qt5Compat for x86_64 Linux ABI'
}

function Build-Qt5Compat {
    Invoke-Checked $cmake @('--build', $qt5CompatBuild, '--parallel', "$Jobs") `
        'Building target Qt5Compat'
}

function Install-Qt5Compat {
    Invoke-Checked $cmake @('--install', $qt5CompatBuild,
        '--prefix', (ConvertTo-CMakePath $qtStage)) 'Staging Qt5Compat'
}

function Configure-QtTools($Inputs, $Toolchains) {
    foreach ($required in @(
        (Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "QtTools UiTools requires staged Qt packages: $required"
        }
    }
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $args = @(
        '-S', $qtToolsSource, '-B', $qtToolsBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PREFIX_PATH=$qtPrefix", "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", '-DCMAKE_BUILD_TYPE=Release',
        '-DQT_BUILD_TESTS=OFF', '-DQT_BUILD_EXAMPLES=OFF',
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF', '-DQT_GENERATE_SBOM=OFF',
        '-DQT_SKIP_AUTO_PLUGIN_INCLUSION=ON',
        '-DFEATURE_assistant=OFF', '-DFEATURE_clang=OFF',
        '-DFEATURE_clang_rtti=OFF', '-DFEATURE_qdoc=OFF',
        '-DFEATURE_qdoc_coverage=OFF', '-DFEATURE_designer=OFF',
        '-DFEATURE_distancefieldgenerator=OFF', '-DFEATURE_kmap2qmap=OFF',
        '-DFEATURE_linguist=OFF', '-DFEATURE_pixeltool=OFF',
        '-DFEATURE_qdbus=OFF', '-DFEATURE_qev=OFF',
        '-DFEATURE_qtattributionsscanner=OFF', '-DFEATURE_qtdiag=OFF',
        '-DFEATURE_qtplugininfo=OFF', '-DFEATURE_fullqthelp=OFF',
        '-DFEATURE_objcnamemangler=OFF'
    )
    Invoke-Checked $cmake $args 'Configuring QtTools (UiTools only) for x86_64 Linux ABI'
}

function Build-QtTools {
    Invoke-Checked $cmake @('--build', $qtToolsBuild, '--parallel', "$Jobs") `
        'Building target QtTools UiTools'
}

function Install-QtTools {
    Invoke-Checked $cmake @('--install', $qtToolsBuild,
        '--prefix', (ConvertTo-CMakePath $qtStage)) 'Staging QtTools UiTools'
}

function Patch-QtPositioningPoly2TriIostream {
    $shapePath = [IO.Path]::GetFullPath(
        'build/qt6-sources/qtpositioning-everywhere-src-6.12.1/src/3rdparty/poly2tri/common/shapes.cpp')
    $shape = [IO.File]::ReadAllText($shapePath)
    if ($shape.Contains('#include <iostream>') -or $shape.Contains('cout <<')) {
        $shape = $shape.Replace("`r`n", "`n")
        $shape = $shape.Replace('#include <iostream>', '#include <cstdio>')
        $old = @'
void Triangle::DebugPrint()
{
  using namespace std;
  cout << points_[0]->x << "," << points_[0]->y << " ";
  cout << points_[1]->x << "," << points_[1]->y << " ";
  cout << points_[2]->x << "," << points_[2]->y << endl;
}
'@
        $new = @'
void Triangle::DebugPrint()
{
  fprintf(stdout, "%g,%g %g,%g %g,%g\n",
          points_[0]->x, points_[0]->y,
          points_[1]->x, points_[1]->y,
          points_[2]->x, points_[2]->y);
}
'@
        $shape = $shape.Replace($old.Replace("`r`n", "`n"), $new)
        if ($shape.Contains('cout <<') -or $shape.Contains('std::cout')) {
            throw "QtPositioning poly2tri iostream conversion was incomplete: $shapePath"
        }
        [IO.File]::WriteAllText($shapePath, $shape,
            (New-Object System.Text.UTF8Encoding($false)))
    }

    $clipperHeaderPath = [IO.Path]::GetFullPath(
        'build/qt6-sources/qtpositioning-everywhere-src-6.12.1/src/3rdparty/clipper/clipper.h')
    $clipperHeader = [IO.File]::ReadAllText($clipperHeaderPath).Replace("`r`n", "`n")
    if (-not $clipperHeader.Contains('#include <string>')) {
        $needle = "#include <ostream>`n"
        if (-not $clipperHeader.Contains($needle)) {
            throw "QtPositioning clipper header has no ostream include: $clipperHeaderPath"
        }
        $clipperHeader = $clipperHeader.Replace($needle, "$needle#include <string>`n")
        [IO.File]::WriteAllText($clipperHeaderPath, $clipperHeader,
            (New-Object System.Text.UTF8Encoding($false)))
    }

    $clipperPath = [IO.Path]::GetFullPath(
        'build/qt6-sources/qtpositioning-everywhere-src-6.12.1/src/3rdparty/clipper/clipper.cpp')
    $clipper = [IO.File]::ReadAllText($clipperPath).Replace("`r`n", "`n")
    $oldPoint = @'
std::ostream& operator <<(std::ostream &s, const IntPoint &p)
{
  s << "(" << p.X << "," << p.Y << ")";
  return s;
}
'@
    $newPoint = @'
std::ostream& operator <<(std::ostream &s, const IntPoint &p)
{
  return s;
}
'@
    $oldPath = @'
std::ostream& operator <<(std::ostream &s, const Path &p)
{
  if (p.empty()) return s;
  Path::size_type last = p.size() -1;
  for (Path::size_type i = 0; i < last; i++)
    s << "(" << p[i].X << "," << p[i].Y << "), ";
  s << "(" << p[last].X << "," << p[last].Y << ")\n";
  return s;
}
'@
    $newPath = @'
std::ostream& operator <<(std::ostream &s, const Path &p)
{
  return s;
}
'@
    $oldPaths = @'
std::ostream& operator <<(std::ostream &s, const Paths &p)
{
  for (Paths::size_type i = 0; i < p.size(); i++)
    s << p[i];
  s << "\n";
  return s;
}
'@
    $newPaths = @'
std::ostream& operator <<(std::ostream &s, const Paths &p)
{
  return s;
}
'@
    $clipper = $clipper.Replace($oldPoint, $newPoint)
    $clipper = $clipper.Replace($oldPath, $newPath)
    $clipper = $clipper.Replace($oldPaths, $newPaths)
    if ($clipper.Contains('s << "("') -or $clipper.Contains('s << p[i]') -or
        $clipper.Contains('s << "\n"')) {
        throw "QtPositioning clipper ostream conversion was incomplete: $clipperPath"
    }
    [IO.File]::WriteAllText($clipperPath, $clipper,
        (New-Object System.Text.UTF8Encoding($false)))
}

function Configure-QtPositioning($Inputs, $Toolchains) {
    Patch-QtPositioningPoly2TriIostream
    foreach ($required in @(
        (Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Network/Qt6NetworkConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Qml/Qt6QmlConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Quick/Qt6QuickConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "QtPositioning requires staged Qt packages: $required"
        }
    }
    $hostShaderTools = Get-HostQtToolPackage 'Qt6ShaderToolsTools'
    $hostQmlTools = Get-HostQtToolPackage 'Qt6QmlTools'
    $hostQuickTools = Get-HostQtToolPackage 'Qt6QuickTools'
    $hostCoreToolsOverride = ConvertTo-CMakePath (Join-Path $hostToolStage 'lib/cmake/Qt6CoreToolsHostOverride')
    $hostDbusToolsOverride = ConvertTo-CMakePath (Join-Path $hostToolStage 'lib/cmake/Qt6DBusToolsHostOverride')
    foreach ($required in @(
        (Join-Path $hostCoreToolsOverride 'Qt6CoreToolsConfig.cmake'),
        (Join-Path $hostDbusToolsOverride 'Qt6DBusToolsConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "QtPositioning requires host tool override packages: $required"
        }
    }
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $args = @(
        '-S', $qtPositioningSource, '-B', $qtPositioningBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PREFIX_PATH=$qtPrefix", "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQt6CoreTools_DIR=$hostCoreToolsOverride",
        "-DQt6DBusTools_DIR=$hostDbusToolsOverride",
        "-DQt6ShaderToolsTools_DIR=$hostShaderTools",
        "-DQt6QmlTools_DIR=$hostQmlTools", "-DQt6QuickTools_DIR=$hostQuickTools",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", '-DCMAKE_BUILD_TYPE=Release',
        '-DQT_BUILD_TESTS=OFF', '-DQT_BUILD_EXAMPLES=OFF',
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF', '-DQT_GENERATE_SBOM=OFF',
        '-DQT_SKIP_AUTO_PLUGIN_INCLUSION=ON'
    )
    Invoke-Checked $cmake $args 'Configuring QtPositioning for x86_64 Linux ABI'
}

function Build-QtPositioning {
    Invoke-Checked $cmake @('--build', $qtPositioningBuild, '--parallel', "$Jobs") `
        'Building target QtPositioning'
}

function Install-QtPositioning {
    Invoke-Checked $cmake @('--install', $qtPositioningBuild,
        '--prefix', (ConvertTo-CMakePath $qtStage)) 'Staging QtPositioning'
}

function Configure-QtLocation($Inputs, $Toolchains) {
    foreach ($required in @(
        (Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Network/Qt6NetworkConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Qml/Qt6QmlConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Quick/Qt6QuickConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Test/Qt6TestConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6QuickTest/Qt6QuickTestConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Positioning/Qt6PositioningConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6PositioningQuick/Qt6PositioningQuickConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6QuickShapes/Qt6QuickShapesConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "QtLocation requires staged Qt packages: $required"
        }
    }
    $hostShaderTools = Get-HostQtToolPackage 'Qt6ShaderToolsTools'
    $hostQmlTools = Get-HostQtToolPackage 'Qt6QmlTools'
    $hostQuickTools = Get-HostQtToolPackage 'Qt6QuickTools'
    $hostCoreToolsOverride = ConvertTo-CMakePath (Join-Path $hostToolStage 'lib/cmake/Qt6CoreToolsHostOverride')
    $hostDbusToolsOverride = ConvertTo-CMakePath (Join-Path $hostToolStage 'lib/cmake/Qt6DBusToolsHostOverride')
    foreach ($required in @(
        (Join-Path $hostCoreToolsOverride 'Qt6CoreToolsConfig.cmake'),
        (Join-Path $hostDbusToolsOverride 'Qt6DBusToolsConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "QtLocation requires host tool override packages: $required"
        }
    }
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $args = @(
        '-S', $qtLocationSource, '-B', $qtLocationBuild, '-G', 'Ninja',
        "-DCMAKE_TOOLCHAIN_FILE=$($Toolchains.Qt)",
        "-DCMAKE_PREFIX_PATH=$qtPrefix", "-DQt6_DIR=$qtPrefix/lib/cmake/Qt6",
        "-DQt6CoreTools_DIR=$hostCoreToolsOverride",
        "-DQt6DBusTools_DIR=$hostDbusToolsOverride",
        "-DQt6ShaderToolsTools_DIR=$hostShaderTools",
        "-DQt6QmlTools_DIR=$hostQmlTools", "-DQt6QuickTools_DIR=$hostQuickTools",
        "-DQT_HOST_PATH=$(ConvertTo-CMakePath $hostQt)",
        "-DQT_HOST_PATH_CMAKE_DIR=$(ConvertTo-CMakePath (Join-Path $hostQt 'lib/cmake'))",
        "-DCMAKE_INSTALL_PREFIX=$qtPrefix", '-DCMAKE_BUILD_TYPE=Release',
        '-DQT_BUILD_TESTS=OFF', '-DQT_BUILD_EXAMPLES=OFF',
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF', '-DQT_GENERATE_SBOM=OFF',
        '-DQT_SKIP_AUTO_PLUGIN_INCLUSION=ON'
    )
    Invoke-Checked $cmake $args 'Configuring QtLocation for x86_64 Linux ABI'
}

function Build-QtLocation {
    Invoke-Checked $cmake @('--build', $qtLocationBuild, '--parallel', "$Jobs") `
        'Building target QtLocation'
}

function Install-QtLocation {
    Invoke-Checked $cmake @('--install', $qtLocationBuild,
        '--prefix', (ConvertTo-CMakePath $qtStage)) 'Staging QtLocation'
}

function Configure-Declarative($Inputs, $Toolchains) {
    # Target ShaderTools is optional for Declarative: without it the
    # QT_FEATURE_quick_shadereffect feature is disabled, while QtQml and the
    # rest of QtQuick still build. The native ShaderToolsTools package below
    # is still required by the Qt build tooling.
    foreach ($required in @(
        (Join-Path $qtStage 'lib/cmake/Qt6/Qt6Config.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Core/Qt6CoreConfig.cmake'),
        (Join-Path $qtStage 'lib/cmake/Qt6Gui/Qt6GuiConfig.cmake')
    )) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "Qt Declarative requires staged QtBase packages: $required"
        }
    }
    Patch-QtDeclarativeQmllsDocDir
    Patch-QtDeclarativeIostream
    $hostShaderTools = Get-HostQtToolPackage 'Qt6ShaderToolsTools'
    $hostQmlTools = Get-HostQtToolPackage 'Qt6QmlTools'
    $hostQuickTools = Get-HostQtToolPackage 'Qt6QuickTools'
    $qtPrefix = ConvertTo-CMakePath $qtStage
    $targetLinkDirs = "-L$($Inputs.Mlibc)/lib -L$($Inputs.CxxLib) -L$($Inputs.CxxAbiLib) -L$($Inputs.UnwindLib) -L$($Inputs.Libffi)/lib -L$($Inputs.CompilerRtLib) -L$($Inputs.Egl)/lib"
    $targetLinkLibs = '-lc++ -lc++abi -lunwind -lffi -lclang_rt.builtins-x86_64 -lc -lm -lpthread'
    $moduleLinkerFlags = "-fuse-ld=lld -nostdlib $targetLinkDirs $targetLinkLibs"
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
        "-DCMAKE_MODULE_LINKER_FLAGS=$moduleLinkerFlags",
        '-DQT_GENERATE_SBOM=OFF',
        '-DQT_BUILD_TESTS=OFF',
        '-DQT_BUILD_TOOLS_BY_DEFAULT=OFF',
        '-DFEATURE_quick_vectorimage=OFF',
        '-DQT_SKIP_AUTO_PLUGIN_INCLUSION=ON'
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
    'BuildAdditionalBase' {
        Stage-HostQtRuntime
        Build-AdditionalBase
    }
    'InstallAdditionalBase' {
        Install-AdditionalBase
    }
    'BuildBaseWaylandClient' {
        Stage-HostQtRuntime
        Build-BaseWaylandClient
    }
    'InstallBaseWaylandClient' {
        Install-BaseWaylandClient
    }
    'ConfigureSvg' {
        $prepared = Prepare-Tools
        Configure-QtSvg $prepared.Inputs $prepared.Toolchains
    }
    'BuildSvg' {
        Stage-HostQtRuntime
        Build-QtSvg
    }
    'InstallSvg' {
        Install-QtSvg
    }
    'ConfigureQt5Compat' {
        $prepared = Prepare-Tools
        Configure-Qt5Compat $prepared.Inputs $prepared.Toolchains
    }
    'BuildQt5Compat' {
        Stage-HostQtRuntime
        Build-Qt5Compat
    }
    'InstallQt5Compat' {
        Install-Qt5Compat
    }
    'ConfigureQtTools' {
        $prepared = Prepare-Tools
        Configure-QtTools $prepared.Inputs $prepared.Toolchains
    }
    'BuildQtTools' {
        Stage-HostQtRuntime
        Build-QtTools
    }
    'InstallQtTools' {
        Install-QtTools
    }
    'ConfigurePositioning' {
        $prepared = Prepare-Tools
        Configure-QtPositioning $prepared.Inputs $prepared.Toolchains
    }
    'BuildPositioning' {
        Stage-HostQtRuntime
        Build-QtPositioning
    }
    'InstallPositioning' {
        Install-QtPositioning
    }
    'ConfigureLocation' {
        $prepared = Prepare-Tools
        Configure-QtLocation $prepared.Inputs $prepared.Toolchains
    }
    'BuildLocation' {
        Stage-HostQtRuntime
        Build-QtLocation
    }
    'InstallLocation' {
        Install-QtLocation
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
        Patch-QtShaderToolsIostream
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
    'BuildHostDeclarativeTools' {
        Build-HostDeclarativeTools
    }
    'InstallHostDeclarative' {
        Install-HostDeclarative
    }
    'InstallHostDeclarativeTools' {
        Install-HostDeclarativeTools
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
