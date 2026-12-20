param(
    [string]$Output = 'build/kwin-runtime-gpt.img',
    [string]$Seed = 'build/kwin-runtime.ext4',
    [string]$Manifest = 'build/kwin-runtime-manifest.txt',
    [string]$ClosureReport = 'build/kwin-runtime-closure.json',
    [string]$ClosureRoots = 'build/kwin-runtime-closure-roots.txt',
    [ValidateRange(64, 1024)][int]$SizeMiB = 1024,
    [ValidateSet(1024, 4096, 8192, 16384, 32768)][int]$BlockSize = 16384
)
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot
$buildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))

function Remove-BuildFile([string]$path) {
    $resolved = [IO.Path]::GetFullPath($path)
    if (-not $resolved.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar,
                                 [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove a path outside build/: $resolved"
    }
    if (Test-Path -LiteralPath $resolved) {
        Remove-Item -LiteralPath $resolved -Force
    }
}

function Add-ParentDirectories([string]$target,
                                [System.Collections.Generic.HashSet[string]]$directorySet) {
    $index = $target.LastIndexOf('/')
    while ($index -gt 0) {
        $parent = $target.Substring(0, $index)
        [void]$directorySet.Add($parent)
        $index = $parent.LastIndexOf('/')
    }
}

function Test-ElfFile([string]$path) {
    try {
        $stream = [IO.File]::OpenRead($path)
        try {
            $header = New-Object byte[] 4
            if ($stream.Read($header, 0, 4) -ne 4) { return $false }
            return $header[0] -eq 0x7f -and $header[1] -eq 0x45 -and
                   $header[2] -eq 0x4c -and $header[3] -eq 0x46
        } finally {
            $stream.Dispose()
        }
    } catch {
        return $false
    }
}

function Add-DirectoryMapping(
        [string]$sourceRelative,
        [string]$targetRoot,
        [System.Collections.Generic.Dictionary[string,string]]$fileMap,
        [System.Collections.Generic.HashSet[string]]$directorySet) {
    $sourceRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot $sourceRelative))
    if (-not (Test-Path -LiteralPath $sourceRoot -PathType Container)) {
        throw "Missing KWin runtime source directory: $sourceRoot"
    }
    $targetRoot = $targetRoot.TrimEnd('/')
    if (-not $targetRoot) { throw 'KWin runtime target root must not be empty.' }
    $reparse = Get-ChildItem -LiteralPath $sourceRoot -Recurse -Force -ErrorAction SilentlyContinue |
        Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }
    if ($reparse) {
        throw "KWin runtime source contains reparse points that must be materialized: $sourceRoot"
    }
    [void]$directorySet.Add($targetRoot)
    Add-ParentDirectories $targetRoot $directorySet
    foreach ($directory in Get-ChildItem -LiteralPath $sourceRoot -Directory -Recurse -Force) {
        $relative = $directory.FullName.Substring($sourceRoot.Length + 1) -replace '\\', '/'
        $target = "$targetRoot/$relative"
        [void]$directorySet.Add($target)
        Add-ParentDirectories $target $directorySet
    }
    foreach ($file in Get-ChildItem -LiteralPath $sourceRoot -File -Recurse -Force) {
        $relative = $file.FullName.Substring($sourceRoot.Length + 1) -replace '\\', '/'
        $target = "$targetRoot/$relative"
        if ($target.Contains('|') -or $file.FullName.Contains('|')) {
            throw "Runtime manifest path contains an unsupported | character: $target"
        }
        $fileMap[$target] = $file.FullName
        Add-ParentDirectories $target $directorySet
    }
}

$rootElf = 'build/kde-x86_64-stage/usr/bin/kwin_wayland'
$plasmaShellElf = 'build/kde-x86_64-stage/usr/bin/plasmashell'
foreach ($requiredRoot in @($rootElf, $plasmaShellElf)) {
    $requiredPath = Join-Path $repoRoot $requiredRoot
    if (-not (Test-Path -LiteralPath $requiredPath -PathType Leaf)) {
        throw "Missing KWin/Plasma runtime root ELF: $requiredPath"
    }
}
$searchDirs = @(
    'build/kde-x86_64-stage/usr/lib',
    'build/kf6-kwin-x86_64-stage/usr/lib',
    'build/kf6-plasma-x86_64-stage/usr/lib',
    'build/qt6-x86_64-stage/usr/lib',
    'build/mesa-egl-x86_64-stage/usr/lib',
    'build/graphics-deps-stage/usr/lib',
    'build/dbus-x86_64-stage/usr/lib',
    'build/mlibc-x86_64-shared-stage/lib'
) | Where-Object { Test-Path -LiteralPath $_ -PathType Container }
$baseLibs = @('libc.so', 'libm.so', 'libpthread.so', 'libdl.so', 'librt.so')

$directoryMappings = @(
    @{ Source = 'build/qt6-x86_64-stage/usr/plugins'; Target = 'plugins' },
    @{ Source = 'build/qt6-x86_64-stage/usr/qml'; Target = 'qml' },
    @{ Source = 'build/qt6-x86_64-stage/usr/share'; Target = 'share' },
    @{ Source = 'build/kf6-kwin-x86_64-stage/usr/lib/plugins'; Target = 'lib/plugins' },
    @{ Source = 'build/kf6-kwin-x86_64-stage/usr/lib/qml'; Target = 'lib/qml' },
    @{ Source = 'build/kf6-kwin-x86_64-stage/usr/share'; Target = 'share' },
    @{ Source = 'build/kf6-plasma-x86_64-stage/usr/lib/plugins'; Target = 'lib/plugins' },
    @{ Source = 'build/kf6-plasma-x86_64-stage/usr/lib/qml'; Target = 'lib/qml' },
    @{ Source = 'build/kf6-plasma-x86_64-stage/usr/share'; Target = 'share' },
    @{ Source = 'build/kde-x86_64-stage/usr/lib/plugins'; Target = 'lib/plugins' },
    @{ Source = 'build/kde-x86_64-stage/usr/lib/qml'; Target = 'lib/qml' },
    @{ Source = 'build/kde-x86_64-stage/usr/lib/fonts'; Target = 'lib/fonts' },
    @{ Source = 'build/kde-x86_64-stage/usr/share/icons/breeze_cursors'; Target = 'share/icons/default' },
    @{ Source = 'build/kde-x86_64-stage/usr/share'; Target = 'share' },
    @{ Source = 'build/xkbcommon-host-src/test/data'; Target = 'share/X11/xkb' },
    @{ Source = 'build/mesa-egl-x86_64-stage/usr/lib/gbm'; Target = 'lib/gbm' },
    @{ Source = 'build/mesa-egl-x86_64-stage/usr/share'; Target = 'share' }
)

# Resolve the union closure of KWin, Plasma Shell, and every plugin/QML ELF the
# runtime tree installs. Qt Quick, Kirigami, and Plasma QML plugins carry their
# own DT_NEEDED dependencies; resolving only kwin_wayland leaves many of those
# libraries out of the image.
$pluginRootDirs = @(
    'build/qt6-x86_64-stage/usr/plugins',
    'build/qt6-x86_64-stage/usr/qml',
    'build/kf6-kwin-x86_64-stage/usr/lib/plugins',
    'build/kf6-kwin-x86_64-stage/usr/lib/qml',
    'build/kf6-plasma-x86_64-stage/usr/lib/plugins',
    'build/kf6-plasma-x86_64-stage/usr/lib/qml',
    'build/kde-x86_64-stage/usr/lib/plugins',
    'build/kde-x86_64-stage/usr/lib/qml'
) | Where-Object { Test-Path -LiteralPath (Join-Path $repoRoot $_) -PathType Container }
$closureRootList = [Collections.Generic.List[string]]::new()
$seenRoots = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)
foreach ($root in @($rootElf, $plasmaShellElf)) {
    $absoluteRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot $root))
    if ($seenRoots.Add($absoluteRoot)) { $closureRootList.Add($absoluteRoot) }
}
foreach ($directory in $pluginRootDirs) {
    $sourceRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot $directory))
    foreach ($file in Get-ChildItem -LiteralPath $sourceRoot -File -Recurse -Force) {
        if (Test-ElfFile $file.FullName) {
            $absoluteRoot = [IO.Path]::GetFullPath($file.FullName)
            if ($seenRoots.Add($absoluteRoot)) { $closureRootList.Add($absoluteRoot) }
        }
    }
}
Set-Content -LiteralPath $ClosureRoots -Value $closureRootList -Encoding ascii
$closureRootsPath = [IO.Path]::GetFullPath((Join-Path $repoRoot $ClosureRoots))

$resolveArgs = @('scripts/resolve-linux-closure.py', '--root-list', $closureRootsPath)
# On Windows the installed stage can contain an older copy of the Qt resource
# object even after KWin was rebuilt. Resolve the newer library and its own
# dependencies together so the runtime image receives the current resources.
$builtKWinLibrary = Join-Path $repoRoot 'build/kde-kwin-x86_64/bin/libkwin.so.6'
$stagedKWinLibrary = Join-Path $repoRoot 'build/kde-x86_64-stage/usr/lib/libkwin.so.6'
if ((Test-Path -LiteralPath $builtKWinLibrary -PathType Leaf) -and
    (Test-Path -LiteralPath $stagedKWinLibrary -PathType Leaf) -and
    (Get-Item -LiteralPath $builtKWinLibrary).LastWriteTimeUtc -gt
    (Get-Item -LiteralPath $stagedKWinLibrary).LastWriteTimeUtc) {
    $resolveArgs += @('--library-override', "libkwin.so.6=$builtKWinLibrary")
    Write-Output "Using newer KWin build library: $builtKWinLibrary"
}
# The Mesa stage may also lag the build that produced the EGL drivers.
$mesaStageLib = Join-Path $repoRoot 'build/mesa-egl-x86_64-stage/usr/lib'
if (Test-Path -LiteralPath $mesaStageLib -PathType Container) {
    foreach ($stagedLibrary in Get-ChildItem -LiteralPath $mesaStageLib -Filter 'libgallium-*.so' -File) {
        $builtLibrary = Join-Path $repoRoot "build/mesa-x86_64/src/gallium/targets/dri/$($stagedLibrary.Name)"
        if ((Test-Path -LiteralPath $builtLibrary -PathType Leaf) -and
            (Get-Item -LiteralPath $builtLibrary).LastWriteTimeUtc -gt $stagedLibrary.LastWriteTimeUtc) {
            $resolveArgs += @('--library-override', "$($stagedLibrary.Name)=$builtLibrary")
            Write-Output "Using newer Mesa build library: $builtLibrary"
        }
    }
}
foreach ($directory in $searchDirs) {
    $resolveArgs += @('--search-dir', $directory)
}
foreach ($library in $baseLibs) {
    $resolveArgs += @('--base-lib', $library)
}
$closureRaw = & python @resolveArgs
if ($LASTEXITCODE) { throw 'Could not resolve the KWin/Plasma runtime library closure.' }
$closureText = $closureRaw -join "`n"
Set-Content -LiteralPath $ClosureReport -Value $closureText -Encoding ascii
$closure = $closureText | ConvertFrom-Json
if (@($closure.unresolved).Count -gt 0) {
    throw "KWin/Plasma runtime closure has unresolved libraries: $($closure.unresolved -join ', ')"
}
if (-not $closure.libraries -or @($closure.libraries).Count -eq 0) {
    throw 'KWin/Plasma runtime closure resolved no libraries.'
}

$fileMap = [System.Collections.Generic.Dictionary[string,string]]::new(
    [System.StringComparer]::Ordinal)
$directorySet = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::Ordinal)

foreach ($library in $closure.libraries) {
    $target = "lib/$($library.name)"
    if ($target.Contains('|') -or ([string]$library.path).Contains('|')) {
        throw "Closure path contains an unsupported | character: $target"
    }
    $fileMap[$target] = [IO.Path]::GetFullPath([string]$library.path)
    Add-ParentDirectories $target $directorySet
}

# KWin's Qt6DBus runtime loader resolves libdbus-1 with QLibrary, so the D-Bus
# library is not part of kwin_wayland's DT_NEEDED closure. Include the target
# shared library explicitly; it depends only on the base libc.
$extraLibraries = @(
    @{ Source = 'build/dbus-x86_64-stage/usr/lib/libdbus-1.so.3'; Target = 'lib/libdbus-1.so.3' },
    @{ Source = 'build/dbus-x86_64-stage/usr/lib/libdbus-1.so'; Target = 'lib/libdbus-1.so' }
)
foreach ($library in $extraLibraries) {
    $source = [IO.Path]::GetFullPath((Join-Path $repoRoot $library.Source))
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Missing KWin runtime extra library: $source; run scripts/build-dbus-x86_64.ps1 and scripts/build-dbus-shared-x86_64.ps1 first."
    }
    $fileMap[$library.Target] = $source
    Add-ParentDirectories $library.Target $directorySet
}

foreach ($mapping in $directoryMappings) {
    Add-DirectoryMapping $mapping.Source $mapping.Target $fileMap $directorySet
}

$totalBytes = 0
foreach ($sourcePath in $fileMap.Values) {
    $totalBytes += (Get-Item -LiteralPath $sourcePath -Force).Length
}
if ($totalBytes -gt ($SizeMiB * 1024 * 1024 * 0.80)) {
    throw "KWin runtime tree is too large for ${SizeMiB} MiB ($([math]::Round($totalBytes / 1MB, 1)) MiB of files); increase -SizeMiB."
}

$manifestLines = [Collections.Generic.List[string]]::new()
foreach ($directory in ($directorySet | Sort-Object)) {
    $manifestLines.Add("D|0755|$directory")
}
foreach ($target in ($fileMap.Keys | Sort-Object)) {
    $manifestLines.Add("F|0755|$($fileMap[$target])|$target")
}
Set-Content -LiteralPath $Manifest -Value $manifestLines -Encoding ascii

$hostToolDir = Join-Path $repoRoot 'build/lwext4-journal-image'
cmake -S 'scripts/lwext4-journal-image' -B $hostToolDir -G Ninja `
    '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
if ($LASTEXITCODE) { throw 'Could not configure the host lwext4 image generator.' }
cmake --build $hostToolDir --target lwext4-journal-image
if ($LASTEXITCODE) { throw 'Could not build the host lwext4 image generator.' }
$hostTool = Join-Path $hostToolDir 'lwext4-journal-image.exe'
if (-not (Test-Path -LiteralPath $hostTool -PathType Leaf)) {
    throw "Host lwext4 image generator was not produced: $hostTool"
}

Remove-BuildFile $Seed
& $hostTool $Seed --manifest $Manifest --size-mib $SizeMiB `
    --block-size $BlockSize --clean --skip-readme
if ($LASTEXITCODE) { throw 'Could not create the KWin ext4 runtime seed.' }
if (-not (Test-Path -LiteralPath $Seed -PathType Leaf)) {
    throw "KWin runtime seed was not created: $Seed"
}

Remove-BuildFile $Output
python 'scripts/make-os-data-gpt-image.py' --seed $Seed --output $Output
if ($LASTEXITCODE) { throw 'Could not wrap the KWin runtime seed in a GPT disk.' }
if (-not (Test-Path -LiteralPath $Output -PathType Leaf)) {
    throw "KWin runtime GPT disk was not created: $Output"
}
Write-Output ("KWin/Plasma runtime libraries: {0} closure + {1} extra" -f @($closure.libraries).Count, @($extraLibraries).Count)
Write-Output ("KWin/Plasma runtime tree: {0} files, {1} directories, {2} MiB" -f
    $fileMap.Count, $directorySet.Count, [math]::Round($totalBytes / 1MB, 1))
Write-Output "KWin runtime seed: $Seed ($((Get-Item -LiteralPath $Seed).Length) bytes, ${BlockSize}-byte blocks)"
Write-Output "KWin runtime GPT disk: $Output ($((Get-Item -LiteralPath $Output).Length) bytes)"
Write-Output "KWin runtime manifest: $Manifest"
Write-Output "KWin runtime closure: $ClosureReport"
