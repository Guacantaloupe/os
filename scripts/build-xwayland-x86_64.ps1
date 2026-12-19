param(
    [ValidateSet('Fetch', 'Configure', 'Build')]
    [string]$Action = 'Fetch',
    [ValidateRange(1, 16)]
    [int]$Jobs = 2
)

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$pin = Get-Content -Raw 'config/kde-plasma-6.8.4.json' | ConvertFrom-Json
$git = (Get-Command git -ErrorAction Stop).Source
$python = 'C:\msys64\mingw64\bin\python.exe'
$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$llvmAr = 'C:\Program Files\LLVM\bin\llvm-ar.exe'
$llvmStrip = 'C:\Program Files\LLVM\bin\llvm-strip.exe'
$pkgConfig = 'C:\msys64\mingw64\bin\pkg-config.exe'
$source = $pin.repositories.xwayland.source
$mesonSource = $pin.repositories.meson.source
$build = 'build/kde-xwayland-x86_64'
$stageRoot = [IO.Path]::GetFullPath('build/xwayland-x86_64-stage')
$crossFile = 'build/kde-xwayland-x86_64.ini'

function Invoke-PinnedCheckout([string]$Name, [string]$Url,
                               [string]$Commit, [string]$Path) {
    if (Test-Path -LiteralPath $Path) {
        if (-not (Test-Path -LiteralPath (Join-Path $Path '.git'))) {
            throw "Pinned source path is occupied by a non-Git directory; preserving it: $Path"
        }
        $actual = (& $git -C $Path rev-parse HEAD).Trim()
        if ($LASTEXITCODE -ne 0) { throw "Cannot inspect $Name checkout: $Path" }
        if ($actual -ne $Commit) { throw "$Name pin mismatch: got $actual, expected $Commit" }
        Write-Output "$Name already matches pin $Commit"
        return
    }
    New-Item -ItemType Directory -Force -Path $Path | Out-Null
    & $git -C $Path init
    if ($LASTEXITCODE -ne 0) { throw "git init failed for $Name" }
    & $git -C $Path remote add origin $Url
    if ($LASTEXITCODE -ne 0) { throw "Adding $Name remote failed" }
    & $git -C $Path -c protocol.version=2 fetch --filter=blob:none --depth=1 origin $Commit
    if ($LASTEXITCODE -ne 0) { throw "Fetching pinned $Name commit failed" }
    & $git -C $Path checkout --detach FETCH_HEAD
    if ($LASTEXITCODE -ne 0) { throw "Checking out pinned $Name commit failed" }
    $actual = (& $git -C $Path rev-parse HEAD).Trim()
    if ($actual -ne $Commit) { throw "$Name checkout mismatch: got $actual, expected $Commit" }
}

Invoke-PinnedCheckout 'Xwayland 24.1.9' $pin.repositories.xwayland.url `
    $pin.repositories.xwayland.commit $source
Invoke-PinnedCheckout 'Meson 1.6.1 host build tool' $pin.repositories.meson.url `
    $pin.repositories.meson.commit $mesonSource
if ($Action -eq 'Fetch') { exit 0 }

foreach ($required in @($python, $clang, $llvmAr, $llvmStrip, $pkgConfig)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Xwayland build input is missing: $required"
    }
}
$mesonMain = Join-Path $mesonSource 'meson.py'
if (-not (Test-Path -LiteralPath $mesonMain -PathType Leaf)) {
    throw "Pinned Meson source has no meson.py entry point: $mesonMain"
}

$mlibcInclude = [IO.Path]::GetFullPath('build/mlibc-x86_64-shared-stage/include').Replace('\', '/')
$uapiInclude = [IO.Path]::GetFullPath('build/linux-uapi-clean/usr/include').Replace('\', '/')
$mlibcLib = [IO.Path]::GetFullPath('build/mlibc-x86_64-shared').Replace('\', '/')
$waylandPkgConfig = [IO.Path]::GetFullPath('build/wayland-x86_64-stage/usr/lib/pkgconfig').Replace('\', '/')
foreach ($path in @($mlibcInclude, $uapiInclude, $mlibcLib)) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Xwayland target sysroot input is missing: $path" }
}
$crossLines = @(
    '[binaries]',
    "c = ['$($clang.Replace('\','/'))', '--target=$($pin.target)']",
    "ar = '$($llvmAr.Replace('\','/'))'",
    "strip = '$($llvmStrip.Replace('\','/'))'",
    "pkg-config = '$($pkgConfig.Replace('\','/'))'",
    '',
    '[built-in options]',
    "c_args = ['-nostdinc', '-isystem', '$mlibcInclude', '-isystem', '$uapiInclude']",
    "c_link_args = ['-fuse-ld=lld', '-nostdlib', '-L$mlibcLib', '-lc', '-lm', '-lpthread', '-ldl']",
    '',
    '[host_machine]',
    "system = 'linux'",
    "cpu_family = 'x86_64'",
    "cpu = 'x86_64'",
    "endian = 'little'",
    '',
    '[properties]',
    'needs_exe_wrapper = true',
    "pkg_config_libdir = ['$waylandPkgConfig']"
)
[IO.File]::WriteAllText($crossFile, ($crossLines -join [Environment]::NewLine),
                        [Text.UTF8Encoding]::new($false))
$env:PKG_CONFIG = $pkgConfig
$env:PKG_CONFIG_PATH = $waylandPkgConfig
$env:PKG_CONFIG_LIBDIR = $waylandPkgConfig
Remove-Item Env:PKG_CONFIG_SYSROOT_DIR -ErrorAction SilentlyContinue

if ($Action -eq 'Build') {
    $driveName = [IO.Path]::GetPathRoot($root).TrimEnd('\').TrimEnd(':')
    $drive = Get-PSDrive -Name $driveName
    if ($drive.Free -lt 9GB) {
        throw "Xwayland build stopped to preserve an 8 GiB disk reserve; free space is $([math]::Round($drive.Free / 1GB, 2)) GiB."
    }
}

$mesonArgs = @($mesonMain, 'setup')
if (Test-Path -LiteralPath (Join-Path $build 'meson-private/coredata.dat')) {
    $mesonArgs += '--reconfigure'
}
$mesonArgs += @(
    $build, $source, '--cross-file', $crossFile,
    '--prefix', '/usr',
    '-Dglamor=false', '-Dglx=false', '-Ddri3=false', '-Dxvfb=false',
    '-Dxwayland_ei=false', '-Ddocs=false', '-Ddevel-docs=false',
    '-Dsecure-rpc=false', '-Dlisten_tcp=false'
)
& $python @mesonArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Action -eq 'Build') {
    & $python $mesonMain 'compile' '-C' $build '-j' $Jobs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null
    & $python $mesonMain 'install' '-C' $build '--destdir' $stageRoot
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    Write-Output "Built and staged Xwayland under $stageRoot/usr"
}
