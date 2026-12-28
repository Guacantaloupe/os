param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64',
    [switch]$EnableEgl,
    [switch]$EnableGbm,
    [switch]$EnableHardwareDrivers,
    [switch]$EnableVirgl
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$virglEnabled = [bool]$EnableVirgl
$eglEnabled = [bool]$EnableEgl -or $virglEnabled
$gbmEnabled = [bool]$EnableGbm -or $virglEnabled
if ($virglEnabled -and $Architecture -ne 'x86_64') {
    throw 'Mesa virgl is currently enabled only for x86_64.'
}
if ($virglEnabled -and $EnableHardwareDrivers) {
    throw 'The virgl profile cannot be combined with the driver-object-only hardware profile.'
}
if ($EnableHardwareDrivers -and $Architecture -ne 'x86_64') {
    throw 'Mesa hardware Gallium drivers are currently enabled only for x86_64.'
}
if ($EnableHardwareDrivers -and $EnableEgl) {
    throw 'The opt-in hardware driver-object build cannot be combined with -EnableEgl yet.'
}

$mesaHostToolsRoot = 'build/mesa-host-tools-x86_64/mesa-native'
$mesaClcDir = Join-Path $mesaHostToolsRoot 'src/compiler/clc'
$vtnBindgen2Dir = Join-Path $mesaHostToolsRoot 'src/compiler/spirv'
$mesaHostToolPaths = @($mesaClcDir, $vtnBindgen2Dir) | ForEach-Object {
    [IO.Path]::GetFullPath($_)
}
$mesaClc = Join-Path $mesaClcDir 'mesa_clc.exe'
$vtnBindgen2 = Join-Path $vtnBindgen2Dir 'vtn_bindgen2.exe'
if ($EnableHardwareDrivers) {
    & 'scripts/build-mesa-host-tools.ps1'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    foreach ($tool in @($mesaClc, $vtnBindgen2)) {
        if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
            throw "Pinned Mesa host-tool build did not produce the required tool: $tool"
        }
    }
}
$enableIris = $EnableHardwareDrivers

$source = 'third_party/mesa-26.3.1'
$mlibcBuild = "build/mlibc-$Architecture-shared"
$mlibcInclude = "build/mlibc-$Architecture-shared-stage/include"
$cxxInclude = "build/libcxx-$Architecture-target/include/c++/v1"
$uapiInclude = if ($Architecture -eq 'aarch64') {
    'build/linux-libc-dev-arm64-root/usr/aarch64-linux-gnu/include'
} else {
    'build/linux-uapi-clean/usr/include'
}
$output = if ($EnableHardwareDrivers) {
    "build/mesa-$Architecture-hardware-drivers"
} elseif ($virglEnabled) {
    "build/mesa-$Architecture-virgl"
} else {
    "build/mesa-$Architecture"
}
$crossFile = "build/mesa-$Architecture.cross"
$nativeFile = 'build/mesa-native.ini'
$pythonDeps = 'build/mesa-python-deps'
$generatorPath = 'build/mesa-tools'
$msysGeneratorPath = 'C:\msys64\usr\bin'
$msysFlexPath = Join-Path $msysGeneratorPath 'flex.exe'
$msysBisonPath = Join-Path $msysGeneratorPath 'bison.exe'
$useMsysGenerators = (Test-Path -LiteralPath $msysFlexPath -PathType Leaf) -and
    (Test-Path -LiteralPath $msysBisonPath -PathType Leaf)
$generatorProfile = if ($useMsysGenerators) { 'msys2' } else { 'bundled-windows' }
$generatorSearchPaths = @()
if ($useMsysGenerators) { $generatorSearchPaths += $msysGeneratorPath }
$generatorSearchPaths += $generatorPath
$flexPath = if ($useMsysGenerators) {
    $msysFlexPath
} else {
    Join-Path $generatorPath 'flex.exe'
}
$bisonPath = if ($useMsysGenerators) {
    $msysBisonPath
} else {
    Join-Path $generatorPath 'bison.exe'
}
$cxxRuntimeBuild = "build/libcxx-$Architecture-target"
$cxxAbiBuild = "build/libcxxabi-$Architecture-port"
$gccRuntime = if ($Architecture -eq 'aarch64') {
    'build/libgcc-aarch64-root/usr/lib/gcc-cross/aarch64-linux-gnu/14'
} else {
    'build/libgcc-14-dev-root/usr/lib/gcc/x86_64-linux-gnu/14'
}

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$mesonCandidates = @(
    (Get-Command 'meson.exe' -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source),
    'C:\msys64\mingw64\bin\meson.exe',
    'C:\msys64\clang64\bin\meson.exe'
)
$meson = $mesonCandidates | Where-Object {
    $_ -and (Test-Path -LiteralPath $_ -PathType Leaf)
} | Select-Object -First 1

& 'scripts/build-libcxxabi.ps1' -Architecture $Architecture
if ($LASTEXITCODE) { exit $LASTEXITCODE }

foreach ($required in @(
    (Join-Path $source 'meson.build'),
    (Join-Path $mlibcBuild 'libc.so'),
    (Join-Path $mlibcBuild 'libpthread.so'),
    (Join-Path $mlibcBuild 'libm.so'),
    (Join-Path $mlibcInclude 'stdio.h'),
    (Join-Path $cxxInclude 'cstdlib'),
    (Join-Path $cxxInclude '__config_site'),
    (Join-Path $cxxRuntimeBuild 'lib/libc++.a'),
    (Join-Path $cxxAbiBuild 'lib/libc++abi.a'),
    (Join-Path $gccRuntime 'libgcc_eh.a'),
    (Join-Path $gccRuntime 'libgcc.a'),
    (Join-Path $uapiInclude 'asm/ioctls.h'),
    (Join-Path $uapiInclude 'linux/sockios.h'),
    (Join-Path $pythonDeps 'mako'),
    (Join-Path $pythonDeps 'yaml'),
    $flexPath,
    $bisonPath,
    'C:\msys64\mingw64\bin\python.exe',
    'C:\msys64\mingw64\bin\ninja.exe',
    (Join-Path $llvm 'clang.exe'),
    (Join-Path $llvm 'clang++.exe'),
    (Join-Path $llvm 'llvm-ar.exe'),
    (Join-Path $llvm 'llvm-strip.exe'),
    $meson
)) {
    if (-not $required -or -not (Test-Path -LiteralPath $required)) {
        throw "Required Mesa build input is missing: $required"
    }
}

# Prefer MSYS2's POSIX flex/bison for the cross build. Keep the bundled
# Windows-native generators as a fallback on machines without those tools.
if (-not $useMsysGenerators) {
    Copy-Item -LiteralPath (Join-Path $generatorPath 'win_flex.exe') `
        -Destination $flexPath -Force
    Copy-Item -LiteralPath (Join-Path $generatorPath 'win_bison.exe') `
        -Destination $bisonPath -Force
}

$nativeTools = 'C:\msys64\clang64\bin'
$nativeToolsIni = [IO.Path]::GetFullPath($nativeTools).Replace('\', '\\')
$nativeContents = @"
# OS_MESA_GENERATOR_PROFILE=$generatorProfile
[binaries]
c = '$nativeToolsIni\\clang.exe'
cpp = '$nativeToolsIni\\clang++.exe'
ar = '$nativeToolsIni\\llvm-ar.exe'
strip = '$nativeToolsIni\\llvm-strip.exe'
flex = '$([IO.Path]::GetFullPath($flexPath).Replace('\', '\\'))'
bison = '$([IO.Path]::GetFullPath($bisonPath).Replace('\', '\\'))'
"@
$nativeFileChanged = -not (Test-Path -LiteralPath $nativeFile -PathType Leaf) -or
    ((Get-Content -LiteralPath $nativeFile -Raw) -cne $nativeContents)
if ($nativeFileChanged) {
    $nativeContents | Set-Content -LiteralPath $nativeFile -Encoding ascii
}
if ($eglEnabled -or $EnableHardwareDrivers) {
    $libdrmArchive = 'third_party/mesa-26.3.1/subprojects/packagecache/libdrm-2.4.133.tar.xz'
    if (-not (Test-Path -LiteralPath $libdrmArchive -PathType Leaf)) {
        throw "The pinned libdrm source archive is required for this Mesa profile: $libdrmArchive"
    }
    $libdrmHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $libdrmArchive).Hash
    if ($libdrmHash -ne 'FC68F9D0BA2EA63C9432A299E14FEA09FAD7A8A66E8039FCD7802CA59F77B4F5') {
        throw 'Pinned libdrm 2.4.133 source archive has an unexpected SHA-256.'
    }
}

$target = if ($Architecture -eq 'aarch64') {
    'aarch64-unknown-linux-gnu'
} else {
    'x86_64-unknown-linux-gnu'
}
$hostCpu = $Architecture
$include = [IO.Path]::GetFullPath($mlibcInclude).Replace('\', '\\')
$cxx = [IO.Path]::GetFullPath($cxxInclude).Replace('\', '\\')
$uapi = [IO.Path]::GetFullPath($uapiInclude).Replace('\', '\\')
$lib = [IO.Path]::GetFullPath($mlibcBuild).Replace('\', '\\')
$cxxLib = [IO.Path]::GetFullPath((Join-Path $cxxRuntimeBuild 'lib')).Replace('\', '\\')
$cxxAbiLib = [IO.Path]::GetFullPath((Join-Path $cxxAbiBuild 'lib')).Replace('\', '\\')
$gccLib = [IO.Path]::GetFullPath($gccRuntime).Replace('\', '\\')
$llvmPath = [IO.Path]::GetFullPath($llvm).Replace('\', '\\')
$crossContents = @"
[binaries]
c = ['$llvmPath\\clang.exe', '--target=$target']
cpp = ['$llvmPath\\clang++.exe', '--target=$target']
ar = '$llvmPath\\llvm-ar.exe'
strip = '$llvmPath\\llvm-strip.exe'

[properties]
needs_exe_wrapper = true

[built-in options]
c_args = ['-ffreestanding', '-isystem', '$include', '-isystem', '$uapi']
cpp_args = ['-ffreestanding', '-isystem', '$cxx', '-isystem', '$include', '-isystem', '$uapi']
c_link_args = ['-nostdlib', '-fuse-ld=lld', '-L$lib', '-lc', '-lpthread', '-lm', '-Wl,--dynamic-linker,/lib/ld.so']
cpp_link_args = ['-nostdlib', '-fuse-ld=lld', '-L$lib', '-L$cxxLib', '-L$cxxAbiLib', '-L$gccLib', '-Wl,--whole-archive', '-lc++', '-lc++abi', '-lgcc_eh', '-Wl,--no-whole-archive', '-Wl,--no-as-needed', '-lc', '-lpthread', '-lm', '-lgcc', '-Wl,--dynamic-linker,/lib/ld.so']

[host_machine]
system = 'linux'
cpu_family = '$hostCpu'
cpu = '$hostCpu'
endian = 'little'
"@
$crossFileChanged = -not (Test-Path -LiteralPath $crossFile -PathType Leaf) -or
    ((Get-Content -LiteralPath $crossFile -Raw) -cne $crossContents)
if ($crossFileChanged) {
    $crossContents | Set-Content -LiteralPath $crossFile -Encoding ascii
}

$pythonRoot = 'C:\msys64\mingw64\bin'
$nativeTools = 'C:\msys64\clang64\bin'
$env:PYTHONPATH = [IO.Path]::GetFullPath($pythonDeps)
$mesaPathEntries = @(
    $nativeTools,
    $pythonRoot
)
if ($EnableHardwareDrivers) { $mesaPathEntries += $mesaHostToolPaths }
$mesaPathEntries += $generatorSearchPaths
$mesaPathEntries += $env:PATH
$env:PATH = $mesaPathEntries -join ';'

$galliumDrivers = if ($EnableHardwareDrivers) {
    'softpipe,iris,nouveau,radeonsi'
} elseif ($virglEnabled) {
    'softpipe,virgl'
} else {
    'softpipe'
}
$mesonArgs = @(
    '--cross-file', $crossFile,
    '--native-file', $nativeFile,
    '--wrap-mode=nodownload',
    '-Dplatforms=',
    "-Dgallium-drivers=$galliumDrivers",
    '-Dvulkan-drivers=',
    '-Dglx=disabled',
    "-Degl=$(if ($eglEnabled) { 'enabled' } else { 'disabled' })",
    "-Dgbm=$(if ($gbmEnabled -or $EnableHardwareDrivers) { 'enabled' } else { 'disabled' })",
    '-Dllvm=disabled',
    "-Dmesa-clc=$(if ($enableIris) { 'system' } else { 'auto' })",
    '-Dgles1=disabled',
    "-Dgles2=$(if ($eglEnabled -or $EnableHardwareDrivers) { 'enabled' } else { 'disabled' })",
    "-Dopengl=$(if ($EnableHardwareDrivers) { 'false' } else { 'true' })",
    '-Dbuild-tests=false',
    '-Dlibdrm:tests=false',
    '-Dlibdrm:install-test-programs=false',
    '-Dlibunwind=disabled',
    '-Dexpat=disabled',
    '-Dvalgrind=disabled',
    '-Dxmlconfig=disabled',
    '-Dzlib=disabled',
    '-Dzstd=disabled',
    '-Dshader-cache=disabled',
    '-Ddefault_library=static',
    '-Dbuildtype=release',
    '-Dcpp_std=c++23'
)
if ($gbmEnabled -or $EnableHardwareDrivers) {
    $mesonArgs += '-Dgbm-backends-path=/usr/lib/gbm'
}
$mesonArgs += if ($eglEnabled -or $EnableHardwareDrivers) {
    '-Dallow-fallback-for=libdrm'
} else {
    # Meson preserves prior options across --reconfigure, so explicitly clear
    # EGL's libdrm fallback when returning to the baseline softpipe build.
    '-Dallow-fallback-for=[]'
}
if ((Test-Path -LiteralPath (Join-Path $output 'meson-private/coredata.dat')) -and -not $crossFileChanged -and -not $nativeFileChanged) {
    & $meson setup --reconfigure $output $source @mesonArgs
} elseif (Test-Path -LiteralPath (Join-Path $output 'meson-private/coredata.dat')) {
    # Meson keeps cross-file values in coredata during --reconfigure. Wipe the
    # build dir when either cross/native toolchain configuration changes.
    & $meson setup --wipe $output $source @mesonArgs
} else {
    & $meson setup $output $source @mesonArgs
}
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $meson compile -C $output
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$expectedArchives = if ($EnableHardwareDrivers) {
    $archives = @(
        "$output/src/gallium/drivers/softpipe/libsoftpipe.a",
        "$output/src/gallium/drivers/nouveau/libnouveau.a",
        "$output/src/gallium/winsys/nouveau/drm/libnouveauwinsys.a",
        "$output/src/gallium/drivers/radeonsi/libradeonsi.a",
        "$output/src/gallium/winsys/radeon/drm/libradeonwinsys.a",
        "$output/src/gallium/winsys/amdgpu/drm/libamdgpuwinsys.a"
    )
    if ($enableIris) {
        $archives += @(
            "$output/src/gallium/drivers/iris/libiris.a",
            "$output/src/gallium/winsys/iris/drm/libiriswinsys.a"
        )
    }
    $archives
} else {
    $archives = @(
        "$output/src/gallium/drivers/softpipe/libsoftpipe.a",
        "$output/src/mesa/glapi/shared-glapi/libglapi.a"
    )
    if ($virglEnabled) {
        $archives += @(
            "$output/src/gallium/drivers/virgl/libvirgl.a",
            "$output/src/gallium/winsys/virgl/common/libvirglcommon.a",
            "$output/src/gallium/winsys/virgl/drm/libvirgldrm.a",
            "$output/src/gallium/winsys/virgl/vtest/libvirglvtest.a"
        )
    }
    $archives
}
foreach ($archive in $expectedArchives) {
    if (-not (Test-Path -LiteralPath $archive -PathType Leaf)) {
        throw "Mesa build did not produce the expected archive: $archive"
    }
}
$eglStatus = if ($eglEnabled) { 'EGL enabled' } else { 'EGL disabled' }
if ($virglEnabled) {
    Write-Output "Built opt-in Mesa $Architecture Gallium virgl and libdrm objects, plus softpipe ($eglStatus)."
    Write-Output 'These archives are not packaged or runtime-usable yet: the OS has no DRM/VirtGPU render node.'
} elseif ($EnableHardwareDrivers) {
    Write-Output 'Built opt-in Mesa x86-64 Gallium driver objects: Nouveau and RadeonSI, plus softpipe.'
    if ($enableIris) {
        Write-Output 'Iris was included using locally source-built mesa_clc and vtn_bindgen2 tools.'
    }
    Write-Output 'These archives are not packaged or runtime-usable yet: the OS has no DRM/KMS device ABI or GPU driver backend.'
} else {
    Write-Output "Built Mesa 26.3.1 Gallium softpipe and GL API dispatch archives for $Architecture ($eglStatus)."
}
