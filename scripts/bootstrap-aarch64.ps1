[CmdletBinding()]
param(
    [string]$ManifestFile = 'config/aarch64-bootstrap-manifest.json',
    [switch]$Force,
    [switch]$CleanMlibcBuild,
    [switch]$SkipToolVersionCheck,
    [switch]$SkipMlibc,
    [switch]$SkipLibffi,
    [switch]$SkipWayland,
    [switch]$SkipWaylandDemo
)

# Bootstrap the ignored build/ inputs for the AArch64 desktop toolchain:
#   * Ubuntu arm64 cross libgcc and Linux UAPI headers
#   * the repository-local clang resource overlay and AArch64 clang wrappers
#   * mlibc 7.0.0 with its four wrap subprojects, resolved abi-bits headers,
#     and the C++23 freestanding header patch
#   * mlibc, libffi 3.8.2, Wayland 1.26.0, and the Wayland desktop ELFs
#
# Nothing outside this repository is modified: the AArch64 compiler-rt builtins
# archive is placed in build/aarch64-clang-resource and selected with
# -resource-dir, instead of installing it into the MSYS clang tree.

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$workspace = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location -LiteralPath $workspace
$buildRoot = [IO.Path]::GetFullPath((Join-Path $workspace 'build'))
$cacheRoot = Join-Path $buildRoot 'aarch64-bootstrap-cache'
# Some managed Windows sessions deny writes to the per-user TEMP directory when
# an image launched from the checkout spawns a compiler child process. Keep
# compiler temporary files inside the ignored build tree instead; this also
# makes the bootstrap independent of the host's TEMP location.
$bootstrapTemp = Join-Path $buildRoot 'aarch64-bootstrap-tmp'
New-Item -ItemType Directory -Force -Path $bootstrapTemp | Out-Null
$env:TMP = $bootstrapTemp
$env:TEMP = $bootstrapTemp
$windowsTar = Join-Path $env:SystemRoot 'System32\tar.exe'
$git = (Get-Command git.exe -ErrorAction Stop).Source

function Resolve-WorkspacePath {
    param([string]$RelativePath)
    if ([IO.Path]::IsPathRooted($RelativePath)) {
        return [IO.Path]::GetFullPath($RelativePath)
    }
    return [IO.Path]::GetFullPath((Join-Path $workspace $RelativePath))
}

function Assert-UnderBuild {
    param([string]$Path)
    $resolved = [IO.Path]::GetFullPath($Path)
    $prefix = $buildRoot.TrimEnd('\') + '\'
    if (-not $resolved.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to modify a path outside the workspace build directory: $resolved"
    }
    $resolved
}

function Remove-BuildPath {
    param([string]$Path)
    $resolved = Assert-UnderBuild $Path
    if (Test-Path -LiteralPath $resolved) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}

function Get-Sha256 {
    param([string]$Path)
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Assert-FileHash {
    param([string]$Path, [string]$Expected, [string]$Label)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Label is missing: $Path"
    }
    $actual = Get-Sha256 $Path
    if ($actual -ne $Expected) {
        throw "$Label SHA-256 mismatch: $Path`n  expected: $Expected`n  actual:   $actual"
    }
}

function Require-Path {
    param([string]$Path, [string]$Label)
    if (-not (Test-Path -LiteralPath $Path)) {
        throw "$Label is missing: $Path"
    }
}

function Invoke-Native {
    param([string]$FilePath, [string[]]$ArgumentList, [string]$Description)
    Write-Host "RUN  $FilePath $($ArgumentList -join ' ')"
    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) {
        throw "$Description failed with exit code $LASTEXITCODE"
    }
}

function ConvertTo-MsysPath {
    param([string]$Path)
    $full = [IO.Path]::GetFullPath($Path)
    if ($full -match '^([A-Za-z]):\\(.*)$') {
        return '/' + $Matches[1].ToLowerInvariant() + '/' + ($Matches[2] -replace '\\', '/')
    }
    throw "Cannot convert a non-drive path to an MSYS2 path: $full"
}

function Get-PinnedFile {
    param(
        [string]$Url,
        [string]$Sha256,
        [string]$Destination,
        [string]$Label
    )
    if ((Test-Path -LiteralPath $Destination -PathType Leaf) -and -not $Force) {
        $existing = Get-Sha256 $Destination
        if ($existing -eq $Sha256) {
            Write-Host "CACHE $Label ($Sha256)"
            return $Destination
        }
        Write-Host "STALE $Label does not match the manifest; refetching"
        Remove-Item -LiteralPath $Destination -Force
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Destination) | Out-Null
    $partial = "$Destination.partial"
    if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
    Write-Host "FETCH $Label <- $Url"
    try {
        Invoke-WebRequest -Uri $Url -OutFile $partial -UseBasicParsing -ErrorAction Stop
    } catch {
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
        throw "Failed to fetch $Label from $Url`: $($_.Exception.Message)"
    }
    $actual = Get-Sha256 $partial
    if ($actual -ne $Sha256) {
        Remove-Item -LiteralPath $partial -Force
        throw "SHA-256 mismatch for $Label`n  URL:      $Url`n  expected: $Sha256`n  actual:   $actual"
    }
    Move-Item -LiteralPath $partial -Destination $Destination -Force
    return $Destination
}

function Assert-ToolVersion {
    param(
        [string]$Path,
        [string]$Version,
        [string]$Label,
        [string]$Pattern
    )
    Require-Path $Path $Label
    $lines = @(& $Path '--version')
    if ($LASTEXITCODE -ne 0 -or $lines.Count -eq 0) {
        throw "Could not run $Label at $Path"
    }
    $text = $lines -join "`n"
    if (-not $SkipToolVersionCheck -and $text -notmatch $Pattern) {
        throw "$Label version does not match the pinned manifest (`$Version = $Version): $($lines[0])"
    }
    Write-Host "TOOL $Label $Version"
}

$manifestPath = Resolve-WorkspacePath $ManifestFile
Require-Path $manifestPath 'Bootstrap manifest'
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
$manifestSha = Get-Sha256 $manifestPath
Write-Host "Bootstrap manifest: $manifestPath (SHA-256 $manifestSha)"

$toolchain = $manifest.toolchain
Require-Path $toolchain.wrapper.source 'Clang wrapper source'
Require-Path $windowsTar 'Windows bsdtar'
Require-Path (Join-Path $toolchain.msysRoot 'usr/bin/tar.exe') 'MSYS2 GNU tar'
Require-Path (Join-Path $toolchain.msysRoot 'usr/bin/bash.exe') 'MSYS2 bash'
Require-Path (Join-Path $toolchain.msysRoot 'usr/bin/make.exe') 'MSYS2 make'
$msysTar = Join-Path $toolchain.msysRoot 'usr/bin/tar.exe'
$msysBash = Join-Path $toolchain.msysRoot 'usr/bin/bash.exe'

Assert-ToolVersion $toolchain.msysClang $toolchain.msysClangVersion 'MSYS2 clang' `
    ("clang version " + [regex]::Escape($toolchain.msysClangVersion))
Assert-ToolVersion $toolchain.msysMeson $toolchain.msysMesonVersion 'MSYS2 meson' `
    ('^' + [regex]::Escape($toolchain.msysMesonVersion) + '$')
Assert-ToolVersion $toolchain.msysNinja $toolchain.msysNinjaVersion 'MSYS2 ninja' `
    ('^' + [regex]::Escape($toolchain.msysNinjaVersion) + '$')
Require-Path (Join-Path $toolchain.hostLlvm 'ld.lld.exe') 'Host LLVM ld.lld'
Assert-ToolVersion (Join-Path $toolchain.hostLlvm 'clang.exe') $toolchain.hostLlvmVersion `
    'Host LLVM clang' ("clang version " + [regex]::Escape($toolchain.hostLlvmVersion))
Assert-ToolVersion $toolchain.hostMingwGcc $toolchain.hostMingwGccVersion 'Host MinGW gcc' `
    ([regex]::Escape($toolchain.hostMingwGccVersion))
Require-Path $toolchain.clangResourceInclude 'MSYS2 clang resource include directory'

$env:PATH = "$(Join-Path $toolchain.msysRoot 'mingw64/bin');$(Join-Path $toolchain.msysRoot 'clang64/bin');$env:PATH"

$gitHead = (& $git -C $workspace rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or -not $gitHead) { throw 'Could not determine the current git HEAD' }
Write-Host "Workspace HEAD: $gitHead"

# 1. Materialize the pinned Ubuntu cross packages.
foreach ($package in $manifest.packages) {
    $root = Resolve-WorkspacePath $package.extractTo
    $marker = Join-Path $cacheRoot "markers/$($package.name).sha256"
    $valid = $false
    if (-not $Force -and (Test-Path -LiteralPath $root -PathType Container) -and
        (Test-Path -LiteralPath $marker -PathType Leaf)) {
        $valid = ((Get-Content -LiteralPath $marker -Raw).Trim() -eq $package.sha256)
        if ($valid) {
            foreach ($leaf in $package.verifyFiles) {
                $leafPath = Join-Path $root $leaf.path
                if (-not (Test-Path -LiteralPath $leafPath -PathType Leaf) -or
                    (Get-Sha256 $leafPath) -ne $leaf.sha256) {
                    $valid = $false
                    break
                }
            }
        }
    }
    if ($valid) {
        Write-Host "READY $($package.name) $($package.version)"
        continue
    }

    $destination = Join-Path $cacheRoot "packages/$($package.filename)"
    $deb = Get-PinnedFile -Url $package.url -Sha256 $package.sha256 `
        -Destination $destination -Label $package.name
    $work = Join-Path $cacheRoot "work/package-$($package.name)"
    Remove-BuildPath $work
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    Invoke-Native $windowsTar @('-xf', $deb, '-C', $work) `
        "Extract $($package.name) .deb"
    $dataArchive = @(Get-ChildItem -LiteralPath $work -File |
        Where-Object { $_.Name -like 'data.tar*' } | Select-Object -First 1)
    if ($dataArchive.Count -ne 1) {
        throw "Could not find data.tar.* inside $deb"
    }
    $extractedRoot = Join-Path $work 'root'
    New-Item -ItemType Directory -Force -Path $extractedRoot | Out-Null
    # MSYS2 tar understands zstd and MSYS paths. The libgcc package contains
    # dangling symlinks for runtime shlibs; excluding those pinned members
    # avoids a spurious extraction failure on Windows while keeping every file
    # the AArch64 build consumes (libgcc.a, crt objects, static archives).
    $tarArguments = @('-xf', (ConvertTo-MsysPath $dataArchive[0].FullName),
        '-C', (ConvertTo-MsysPath $extractedRoot))
    if ($package.PSObject.Properties.Name -contains 'excludeMembers') {
        foreach ($member in $package.excludeMembers) {
            $tarArguments += "--exclude=$member"
        }
    }
    Invoke-Native $msysTar $tarArguments "Extract $($package.name) data archive"
    foreach ($leaf in $package.verifyFiles) {
        Assert-FileHash (Join-Path $extractedRoot $leaf.path) $leaf.sha256 `
            "$($package.name) $($leaf.path)"
    }
    Remove-BuildPath $root
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $root) | Out-Null
    Move-Item -LiteralPath $extractedRoot -Destination $root
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $marker) | Out-Null
    [IO.File]::WriteAllText($marker, $package.sha256 + "`n", [Text.UTF8Encoding]::new($false))
    Remove-BuildPath $work
    Write-Host "READY $($package.name) $($package.version) -> $root"
}

# 2. Build the repository-local clang resource overlay and wrappers.
$resourceDirectory = Resolve-WorkspacePath $toolchain.clangResource.directory
$resourceInclude = Resolve-WorkspacePath $toolchain.clangResource.include
$builtinsSource = Resolve-WorkspacePath $toolchain.clangResource.builtinsSource
$builtinsDestination = Resolve-WorkspacePath $toolchain.clangResource.builtinsDestination
Assert-FileHash $builtinsSource $toolchain.clangResource.builtinsSha256 'AArch64 libgcc.a'
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $builtinsDestination) | Out-Null
Copy-Item -LiteralPath $builtinsSource -Destination $builtinsDestination -Force
Assert-FileHash $builtinsDestination $toolchain.clangResource.builtinsSha256 `
    'AArch64 compiler-rt builtins overlay'
if (Test-Path -LiteralPath $resourceInclude) { Remove-BuildPath $resourceInclude }
New-Item -ItemType Directory -Force -Path $resourceInclude | Out-Null
Get-ChildItem -LiteralPath $toolchain.clangResourceInclude -Force | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination $resourceInclude -Recurse -Force
}
if (-not (Test-Path -LiteralPath (Join-Path $resourceInclude 'stddef.h') -PathType Leaf)) {
    throw "The clang resource include overlay was not populated: $resourceInclude"
}
$wrapperC = Resolve-WorkspacePath $toolchain.wrapper.c
$wrapperCpp = Resolve-WorkspacePath $toolchain.wrapper.cpp
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $wrapperC) | Out-Null
$wrapperTemp = Join-Path (Split-Path -Parent $wrapperC) "bootstrap-wrapper-$PID.exe"
if (Test-Path -LiteralPath $wrapperTemp) { Remove-Item -LiteralPath $wrapperTemp -Force }
# Compile to a fresh name and replace the final binaries afterward. Rebuilding
# in place over a recently executed wrapper can fail with a sharing violation.
Invoke-Native $toolchain.msysClang @(
    '-O2', '-Wall', '-Wextra', (Resolve-WorkspacePath $toolchain.wrapper.source),
    '-o', $wrapperTemp
) 'Compile AArch64 clang wrapper'
if (Test-Path -LiteralPath $wrapperC) { Remove-Item -LiteralPath $wrapperC -Force }
if (Test-Path -LiteralPath $wrapperCpp) { Remove-Item -LiteralPath $wrapperCpp -Force }
Move-Item -LiteralPath $wrapperTemp -Destination $wrapperC -Force
Copy-Item -LiteralPath $wrapperC -Destination $wrapperCpp -Force
Write-Host "READY clang resource overlay -> $resourceDirectory"
Write-Host "READY AArch64 clang wrappers"

# 3. Materialize mlibc from the tracked tree plus its pinned wrap subprojects.
function Get-AbiBitsPlaceholders {
    param([string]$SourceRoot)
    $placeholders = @()
    $candidates = Get-ChildItem -LiteralPath $SourceRoot -Recurse -File -Filter '*.h' |
        Where-Object { $_.FullName -match '[\\/]abi-bits[\\/]' }
    foreach ($file in $candidates) {
        $text = ([IO.File]::ReadAllText($file.FullName)).Trim()
        if ($text -match '^(\.\./)+([^/\r\n]+/)*[^/\r\n]+\.h$') {
            $placeholders += $file
        }
    }
    return $placeholders
}

function Resolve-AbiBitsPlaceholders {
    param([string]$SourceRoot, [int]$ExpectedCount)
    $rootPrefix = [IO.Path]::GetFullPath($SourceRoot).TrimEnd('\') + '\'
    $placeholders = @(Get-AbiBitsPlaceholders $SourceRoot)
    if ($placeholders.Count -ne $ExpectedCount) {
        throw "Expected $ExpectedCount abi-bits symlink placeholders in $SourceRoot, found $($placeholders.Count)"
    }
    foreach ($file in $placeholders) {
        $relativeTarget = ([IO.File]::ReadAllText($file.FullName)).Trim() -replace '/', '\'
        $target = [IO.Path]::GetFullPath((Join-Path $file.DirectoryName $relativeTarget))
        if (-not $target.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase)) {
            throw "abi-bits target escapes the mlibc source tree: $($file.FullName) -> $relativeTarget"
        }
        if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
            throw "abi-bits target is missing: $($file.FullName) -> $relativeTarget"
        }
        Copy-Item -LiteralPath $target -Destination $file.FullName -Force
    }
    return $placeholders.Count
}

function Invoke-GitApply {
    param([string]$Directory, [string]$PatchFile)
    $previousCeiling = $env:GIT_CEILING_DIRECTORIES
    $env:GIT_CEILING_DIRECTORIES = Split-Path -Parent $Directory
    Push-Location -LiteralPath $Directory
    try {
        & $git apply --check $PatchFile
        if ($LASTEXITCODE -ne 0) { throw "Patch does not apply: $PatchFile" }
        & $git apply $PatchFile
        if ($LASTEXITCODE -ne 0) { throw "Patch application failed: $PatchFile" }
    } finally {
        Pop-Location
        if ($null -eq $previousCeiling) {
            Remove-Item Env:GIT_CEILING_DIRECTORIES -ErrorAction SilentlyContinue
        } else {
            $env:GIT_CEILING_DIRECTORIES = $previousCeiling
        }
    }
}

function Install-MlibcSource {
    $mlibc = $manifest.mlibc
    $sourceRoot = Resolve-WorkspacePath $mlibc.source
    $target = Resolve-WorkspacePath $mlibc.stageDirectory
    if (-not (Test-Path -LiteralPath (Join-Path $sourceRoot 'options/rtld/generic/main.cpp') -PathType Leaf)) {
        throw "The tracked mlibc source is incomplete: $sourceRoot"
    }
    if (-not $Force -and (Test-Path -LiteralPath (Join-Path $target '.bootstrap-aarch64.json') -PathType Leaf)) {
        $marker = Get-Content -LiteralPath (Join-Path $target '.bootstrap-aarch64.json') -Raw |
            ConvertFrom-Json
        $subprojectsPresent = $true
        foreach ($subproject in $mlibc.subprojects) {
            if (-not (Test-Path -LiteralPath (Join-Path $target "subprojects/$($subproject.name)"))) {
                $subprojectsPresent = $false
            }
        }
        if ($marker.manifestSha256 -eq $manifestSha -and $marker.gitHead -eq $gitHead -and
            $marker.mlibcVersion -eq $mlibc.version -and $subprojectsPresent -and
            (@(Get-AbiBitsPlaceholders $target).Count -eq 0)) {
            Write-Host "READY mlibc source (reused) -> $target"
            return $target
        }
    }

    $work = Join-Path $cacheRoot 'work/mlibc-source'
    Remove-BuildPath $work
    $extractRoot = Join-Path $work 'src'
    $temporary = Join-Path $work 'tmp'
    New-Item -ItemType Directory -Force -Path $extractRoot, $temporary | Out-Null
    $archive = Join-Path $work 'third_party-mlibc.tar'
    Invoke-Native $git @('-C', $workspace, 'archive', '--format=tar', '-o', $archive,
        "HEAD:$($mlibc.source)") 'Export tracked mlibc source'
    Invoke-Native $windowsTar @('-xf', $archive, '-C', $extractRoot) 'Extract tracked mlibc source'
    $resolved = Resolve-AbiBitsPlaceholders -SourceRoot $extractRoot `
        -ExpectedCount $mlibc.expectedAbiBitsPlaceholders
    Write-Host "Materialized $resolved abi-bits headers"

    foreach ($subproject in $mlibc.subprojects) {
        $archivePath = Get-PinnedFile -Url $subproject.url -Sha256 $subproject.sha256 `
            -Destination (Join-Path $cacheRoot "subprojects/$($subproject.name)-$($subproject.revision).tar.gz") `
            -Label $subproject.name
        $subExtract = Join-Path $temporary "extract-$($subproject.name)"
        Remove-BuildPath $subExtract
        New-Item -ItemType Directory -Force -Path $subExtract | Out-Null
        Invoke-Native $windowsTar @('-xzf', $archivePath, '-C', $subExtract) `
            "Extract $($subproject.name) $($subproject.revision)"
        $tops = @(Get-ChildItem -LiteralPath $subExtract -Directory -Force)
        if ($tops.Count -ne 1) {
            throw "Expected one top-level directory in $archivePath, found $($tops.Count)"
        }
        $destination = Join-Path $extractRoot "subprojects/$($subproject.name)"
        if (Test-Path -LiteralPath $destination) {
            throw "The tracked mlibc archive unexpectedly contains subprojects/$($subproject.name)"
        }
        Move-Item -LiteralPath $tops[0].FullName -Destination $destination
        if ($subproject.PSObject.Properties.Name -contains 'packageFiles') {
            $overlay = Resolve-WorkspacePath $subproject.packageFiles
            if (-not (Test-Path -LiteralPath $overlay -PathType Container)) {
                throw "Subproject overlay directory is missing: $overlay"
            }
            Get-ChildItem -LiteralPath $overlay -Force | ForEach-Object {
                Copy-Item -LiteralPath $_.FullName -Destination $destination -Recurse -Force
            }
        }
        if ($subproject.PSObject.Properties.Name -contains 'patch') {
            $patchSource = Resolve-WorkspacePath $subproject.patch
            Require-Path $patchSource "Patch for $($subproject.name)"
            # The tracked patch file has CRLF in the working tree; git apply needs
            # the LF form to match the LF files extracted from the pinned archive.
            $patchText = [IO.File]::ReadAllText($patchSource).Replace("`r`n", "`n").Replace("`r", "`n")
            $patchCopy = Join-Path $temporary "$($subproject.name).patch"
            [IO.File]::WriteAllText($patchCopy, $patchText, [Text.UTF8Encoding]::new($false))
            Invoke-GitApply -Directory $destination -PatchFile $patchCopy
        }
        Write-Host "READY subproject $($subproject.name) $($subproject.revision)"
    }

    $patched = Join-Path $extractRoot 'subprojects/freestanding-cxx-hdrs/include/__fcxx/iterator_base.h'
    if (-not (Test-Path -LiteralPath $patched -PathType Leaf) -or
        -not (Select-String -LiteralPath $patched -Pattern 'mlibc: <algorithm> is provided from C\+\+23 on' -Quiet)) {
        throw 'The freestanding C++23 header patch was not applied'
    }

    $markerObject = [ordered]@{
        manifestSha256 = $manifestSha
        gitHead = $gitHead
        mlibcVersion = $mlibc.version
        subprojects = @($mlibc.subprojects | ForEach-Object {
            [ordered]@{ name = $_.name; revision = $_.revision; sha256 = $_.sha256 }
        })
    }
    $markerJson = $markerObject | ConvertTo-Json -Depth 5
    [IO.File]::WriteAllText((Join-Path $extractRoot '.bootstrap-aarch64.json'),
        $markerJson + "`n", [Text.UTF8Encoding]::new($false))

    $previous = Join-Path $cacheRoot 'work/mlibc-source.previous'
    Remove-BuildPath $previous
    if (Test-Path -LiteralPath $target) {
        Move-Item -LiteralPath $target -Destination $previous
        try {
            Move-Item -LiteralPath $extractRoot -Destination $target
        } catch {
            Move-Item -LiteralPath $previous -Destination $target
            throw
        }
        Remove-BuildPath $previous
    } else {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
        Move-Item -LiteralPath $extractRoot -Destination $target
    }
    Remove-BuildPath $work
    Write-Host "READY mlibc source -> $target"
    return $target
}

function Write-MlibcBuildFiles {
    $mlibc = $manifest.mlibc
    $root = ($workspace -replace '\\', '/')
    $msys = ($toolchain.msysRoot -replace '\\', '/')
    $crossFile = Resolve-WorkspacePath $mlibc.crossFile
    $nativeFile = Resolve-WorkspacePath $mlibc.nativeFile
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $crossFile) | Out-Null

    $cross = @"
[binaries]
c = '$root/$($toolchain.wrapper.c -replace '\\', '/')'
cpp = '$root/$($toolchain.wrapper.cpp -replace '\\', '/')'
ar = '$msys/clang64/bin/llvm-ar.exe'
strip = '$msys/clang64/bin/llvm-strip.exe'
ld = '$msys/clang64/bin/ld.lld.exe'

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[built-in options]
c_args = ['-nostdinc', '-idirafter', '$root/$($toolchain.clangResource.include -replace '\\', '/')', '-isystem', '$root/$($mlibc.linuxKernelHeaders -replace '\\', '/')']
cpp_args = ['-nostdinc', '-idirafter', '$root/$($toolchain.clangResource.include -replace '\\', '/')', '-isystem', '$root/$($mlibc.linuxKernelHeaders -replace '\\', '/')']
c_link_args = ['-fuse-ld=lld', '-nostdlib']
cpp_link_args = ['-fuse-ld=lld', '-nostdlib']
"@
    [IO.File]::WriteAllText($crossFile, $cross + "`n", [Text.UTF8Encoding]::new($false))

    $native = @"
[binaries]
c = '$msys/clang64/bin/clang.exe'
cpp = '$msys/clang64/bin/clang++.exe'
ar = '$msys/clang64/bin/llvm-ar.exe'
strip = '$msys/clang64/bin/llvm-strip.exe'
"@
    [IO.File]::WriteAllText($nativeFile, $native + "`n", [Text.UTF8Encoding]::new($false))
    Write-Host "READY mlibc cross file -> $crossFile"
    Write-Host "READY mlibc native file -> $nativeFile"
}

function Build-MlibcRuntime {
    $mlibc = $manifest.mlibc
    $source = Resolve-WorkspacePath $mlibc.stageDirectory
    $build = Resolve-WorkspacePath $mlibc.buildDirectory
    $stage = Resolve-WorkspacePath $mlibc.installDirectory
    $crossFile = Resolve-WorkspacePath $mlibc.crossFile
    $nativeFile = Resolve-WorkspacePath $mlibc.nativeFile
    $kernelHeaders = Resolve-WorkspacePath $mlibc.linuxKernelHeaders

    if ($CleanMlibcBuild) {
        Remove-BuildPath $build
        Remove-BuildPath $stage
    } elseif ((Test-Path -LiteralPath $build) -and
              -not (Test-Path -LiteralPath (Join-Path $build 'build.ninja') -PathType Leaf)) {
        Remove-BuildPath $build
    }

    $options = @(
        '--backend=ninja',
        '--cross-file', $crossFile,
        '--native-file', $nativeFile,
        '-Dbuildtype=release',
        '-Ddefault_library=shared',
        '-Dbuild_tests=false',
        '-Dheaders_only=false',
        ('-Dlinux_kernel_headers=' + $kernelHeaders),
        '-Dlinux_option=enabled',
        '-Dposix_option=enabled',
        '-Dglibc_option=enabled',
        '-Dlibgcc_dependency=true',
        '-Dno_headers=false',
        '-Dprefix=/'
    )
    if (Test-Path -LiteralPath (Join-Path $build 'build.ninja') -PathType Leaf) {
        Invoke-Native $toolchain.msysMeson (@('setup', '--reconfigure', $build, $source) + $options) `
            'Configure mlibc'
    } else {
        Invoke-Native $toolchain.msysMeson (@('setup', $build, $source) + $options) `
            'Configure mlibc'
    }
    Remove-BuildPath $stage
    Invoke-Native $toolchain.msysMeson @('compile', '-C', $build) 'Compile mlibc'
    Invoke-Native $toolchain.msysMeson @('install', '-C', $build, '--destdir', $stage) `
        'Install mlibc'

    foreach ($library in @('ld.so', 'libc.so', 'libpthread.so', 'libm.so', 'libdl.so', 'librt.so')) {
        Require-Path (Join-Path $build $library) "AArch64 mlibc build artifact $library"
    }
    Require-Path (Join-Path $stage 'include/stdio.h') 'Installed mlibc stdio.h'
    Require-Path (Join-Path $stage 'lib/libc.so') 'Installed mlibc libc.so'
    $seekWhence = Join-Path $stage 'include/abi-bits/seek-whence.h'
    Require-Path $seekWhence 'Installed mlibc abi-bits header'
    $text = ([IO.File]::ReadAllText($seekWhence)).Trim()
    if ($text.StartsWith('..')) {
        throw "Installed abi-bits header still contains a symlink placeholder: $seekWhence"
    }
    Write-Host "READY mlibc shared runtime and headers"
}

if (-not $SkipMlibc) {
    $null = Install-MlibcSource
    Write-MlibcBuildFiles
    Build-MlibcRuntime
} else {
    Write-Host 'SKIP mlibc source and runtime'
}

function Invoke-RepoScript {
    param([string]$RelativeScript, [string[]]$Arguments, [string]$Description)
    $scriptPath = Resolve-WorkspacePath $RelativeScript
    Require-Path $scriptPath $Description
    $command = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $scriptPath) + $Arguments
    Invoke-Native 'powershell.exe' $command $Description
}

$env:LLVM = $toolchain.hostLlvm
if (-not $SkipLibffi) {
    Invoke-RepoScript 'scripts/build-libffi.ps1' @('-Architecture', 'aarch64') `
        'Build AArch64 libffi'
} else {
    Write-Host 'SKIP libffi'
}

if (-not $SkipWayland) {
    Invoke-RepoScript 'scripts/build-wayland-scanner.ps1' @() 'Build host Wayland scanner'
    Invoke-RepoScript 'scripts/build-wayland-libraries.ps1' @('-Architecture', 'aarch64') `
        'Build AArch64 Wayland libraries'
} else {
    Write-Host 'SKIP Wayland scanner and libraries'
}

if (-not $SkipWaylandDemo) {
    Invoke-RepoScript 'scripts/build-wayland-framebuffer-demo.ps1' @('-Architecture', 'aarch64') `
        'Build AArch64 Wayland desktop ELFs'
} else {
    Write-Host 'SKIP AArch64 Wayland desktop ELFs'
}

# 4. Verify the expected artifacts for every phase that ran and record hashes.
$skipped = @{
    'mlibc' = [bool]$SkipMlibc
    'libffi' = [bool]$SkipLibffi
    'wayland' = [bool]$SkipWayland
    'wayland-demo' = [bool]$SkipWaylandDemo
}
$artifactRecords = @()
foreach ($relative in $manifest.expectedArtifacts) {
    $category = 'other'
    if ($relative -like 'build/mlibc-*') { $category = 'mlibc' }
    elseif ($relative -like 'build/libffi-*') { $category = 'libffi' }
    elseif ($relative -like 'build/wayland-*') { $category = 'wayland' }
    elseif ($relative -like 'build/aarch64/os-wayland-*') { $category = 'wayland-demo' }
    if ($skipped[$category]) { continue }
    $full = Resolve-WorkspacePath $relative
    Require-Path $full "Expected bootstrap artifact $relative"
    $record = [ordered]@{
        path = $relative
        bytes = (Get-Item -LiteralPath $full).Length
        sha256 = Get-Sha256 $full
    }
    $artifactRecords += $record
    Write-Host ("ARTIFACT {0} {1} {2}" -f $record.sha256, $record.bytes, $record.path)
}

$report = [ordered]@{
    manifest = $ManifestFile
    manifestSha256 = $manifestSha
    gitHead = $gitHead
    generatedAt = (Get-Date).ToUniversalTime().ToString('o')
    toolchain = [ordered]@{
        msysClang = $toolchain.msysClangVersion
        msysMeson = $toolchain.msysMesonVersion
        msysNinja = $toolchain.msysNinjaVersion
        hostLlvm = $toolchain.hostLlvmVersion
        hostMingwGcc = $toolchain.hostMingwGccVersion
    }
    packages = @($manifest.packages | ForEach-Object {
        [ordered]@{ name = $_.name; version = $_.version; url = $_.url; sha256 = $_.sha256 }
    })
    mlibcSubprojects = @($manifest.mlibc.subprojects | ForEach-Object {
        [ordered]@{ name = $_.name; revision = $_.revision; sha256 = $_.sha256 }
    })
    artifacts = $artifactRecords
}
$reportPath = Join-Path $buildRoot 'aarch64-bootstrap-report.json'
[IO.File]::WriteAllText($reportPath, ($report | ConvertTo-Json -Depth 8) + "`n",
    [Text.UTF8Encoding]::new($false))
Write-Host "Bootstrap report: $reportPath"
Write-Host 'AArch64 desktop bootstrap completed.'
