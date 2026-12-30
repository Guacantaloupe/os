param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$Dynamic,
    [switch]$ForkProbe,
    [switch]$SpawnProbe,
    [switch]$SignalProbe,
    [switch]$ProcProbe,
    [switch]$TmpProbe,
    [switch]$SharedMmapProbe,
    [switch]$SocketProbe,
    [switch]$SymlinkProbe,
    [switch]$RuntimeProbe,
    [switch]$ThreadExitProbe
)

$ErrorActionPreference = 'Stop'
if (($ForkProbe -or $SpawnProbe -or $SignalProbe -or $ProcProbe -or $TmpProbe -or $SharedMmapProbe -or $SocketProbe -or $SymlinkProbe -or $RuntimeProbe -or $ThreadExitProbe) -and
    -not $Dynamic) {
    throw '-ForkProbe, -SpawnProbe, -SignalProbe, -ProcProbe, -TmpProbe, -SharedMmapProbe, -SocketProbe, -SymlinkProbe, -RuntimeProbe and -ThreadExitProbe require -Dynamic.'
}
$probeKinds = @($ForkProbe, $SpawnProbe, $SignalProbe, $ProcProbe, $TmpProbe, $SharedMmapProbe, $SocketProbe, $SymlinkProbe, $RuntimeProbe, $ThreadExitProbe) |
    Where-Object { $_ }
if ($probeKinds.Count -gt 1) {
    throw 'Choose only one of -ForkProbe, -SpawnProbe, -SignalProbe, -ProcProbe, -TmpProbe, -SharedMmapProbe, -SocketProbe, -SymlinkProbe, -RuntimeProbe or -ThreadExitProbe.'
}
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $output | Out-Null

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$readobj = Join-Path $llvm 'llvm-readobj.exe'
if (-not (Test-Path -LiteralPath $clang -PathType Leaf)) {
    throw 'LLVM clang was not found; set LLVM to the LLVM bin directory.'
}
$sevenZip = if ($env:SEVEN_ZIP) { $env:SEVEN_ZIP } else { 'C:\Program Files\7-Zip\7z.exe' }
if (-not (Test-Path -LiteralPath $sevenZip -PathType Leaf)) {
    throw '7-Zip was not found; set SEVEN_ZIP to 7z.exe.'
}
$windowsTar = Join-Path $env:SystemRoot 'System32\tar.exe'
if (-not (Test-Path -LiteralPath $windowsTar -PathType Leaf)) {
    throw 'Windows tar.exe was not found.'
}

$cache = Join-Path $root 'build/glibc-probe-cache'
$packages = Join-Path $cache 'packages'
$sysroot = Join-Path $cache 'sysroot'
New-Item -ItemType Directory -Force -Path $packages, $sysroot | Out-Null

$packageSets = @(
    @{
        File = 'libc6_2.39-0ubuntu8.14_amd64.deb'
        Url = 'https://archive.ubuntu.com/ubuntu/pool/main/g/glibc/libc6_2.39-0ubuntu8.14_amd64.deb'
        Hash = 'D8A19CFAA7F524F8027BA84763C984C2CA1667CC73F22C8BF9B9F8160E1019B6'
    },
    @{
        File = 'libc6-dev_2.39-0ubuntu8.14_amd64.deb'
        Url = 'https://archive.ubuntu.com/ubuntu/pool/main/g/glibc/libc6-dev_2.39-0ubuntu8.14_amd64.deb'
        Hash = '1EE6A7CEF6D2EE9AFB84DAD70F68723EC749110503D0EA70485BEEC2D1487D54'
    },
    @{
        File = 'libgcc-13-dev_13.2.0-23ubuntu4_amd64.deb'
        Url = 'https://archive.ubuntu.com/ubuntu/pool/main/g/gcc-13/libgcc-13-dev_13.2.0-23ubuntu4_amd64.deb'
        Hash = 'D36C9ACB969DD37FDC0496120715D8BBA67A5CC43A0C2569717314E6AD80020C'
    },
    @{
        File = 'linux-libc-dev_6.8.0-31.31_amd64.deb'
        Url = 'https://archive.ubuntu.com/ubuntu/pool/main/l/linux/linux-libc-dev_6.8.0-31.31_amd64.deb'
        Hash = '21C631BA4DA3D38D92A133E28A8A14278E1E00174ED135A20661D1E532E05CA5'
    },
    @{
        File = 'libgcc-s1_14.2.0-4ubuntu2~24.04.1_amd64.deb'
        Url = 'https://launchpadlibrarian.net/843554443/libgcc-s1_14.2.0-4ubuntu2~24.04.1_amd64.deb'
        Hash = 'AA7FADBE33B78BCF99885318040601C550C208929565B179891D9A3CC2AA68CD'
    }
)

foreach ($package in $packageSets) {
    $path = Join-Path $packages $package.File
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        Write-Output "Downloading $($package.File)."
        Invoke-WebRequest -Uri $package.Url -OutFile $path -UseBasicParsing -TimeoutSec 180
    }
    $actual = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    if ($actual -ne $package.Hash) {
        throw "Package hash mismatch for $($package.File): $actual"
    }
}

$requiredFiles = @(
    'usr/include/stdio.h',
    'usr/include/x86_64-linux-gnu/asm/unistd.h',
    'usr/include/linux/fs.h',
    'usr/lib/x86_64-linux-gnu/crt1.o',
    'usr/lib/x86_64-linux-gnu/crti.o',
    'usr/lib/x86_64-linux-gnu/crtn.o',
    'usr/lib/x86_64-linux-gnu/libc.a',
    'usr/lib/gcc/x86_64-linux-gnu/13/crtbeginT.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/crtend.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/libgcc.a',
    'usr/lib/gcc/x86_64-linux-gnu/13/libgcc_eh.a'
)
if ($Dynamic) {
    $requiredFiles += @(
        'usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2',
        'usr/lib/x86_64-linux-gnu/libc.so.6',
        'usr/lib/x86_64-linux-gnu/libc_nonshared.a',
        'usr/lib/x86_64-linux-gnu/libm.so.6',
        'usr/lib/x86_64-linux-gnu/libgcc_s.so.1',
        'usr/lib/x86_64-linux-gnu/Scrt1.o'
    )
}
$haveSysroot = $true
foreach ($relative in $requiredFiles) {
    if (-not (Test-Path -LiteralPath (Join-Path $sysroot $relative) -PathType Leaf)) {
        $haveSysroot = $false
        break
    }
}
if (-not $haveSysroot) {
    foreach ($package in $packageSets) {
        $path = Join-Path $packages $package.File
        $working = Join-Path $cache ('extract-' + [IO.Path]::GetFileNameWithoutExtension($package.File))
        if (Test-Path -LiteralPath $working) {
            Remove-Item -LiteralPath $working -Recurse -Force
        }
        New-Item -ItemType Directory -Force -Path $working | Out-Null
        $oldPreference = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        & $sevenZip x -y "-o$working" $path *> $null
        $dehydrated = $LASTEXITCODE
        $data = Join-Path $working 'data.tar'
        if (-not (Test-Path -LiteralPath $data -PathType Leaf)) {
            $archive = Get-ChildItem -LiteralPath $working -Filter 'data.tar*' |
                Select-Object -First 1
            if ($archive) {
                & $sevenZip x -y "-o$working" $archive.FullName *> $null
            }
        }
        $ErrorActionPreference = $oldPreference
        if ($dehydrated -or -not (Test-Path -LiteralPath $data -PathType Leaf)) {
            throw "Could not extract the package payload from $($package.File)."
        }
        $oldPreference = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        & $windowsTar -xf $data -C $sysroot 2> $null
        $ErrorActionPreference = $oldPreference
    }
}

$missing = @($requiredFiles | Where-Object {
    -not (Test-Path -LiteralPath (Join-Path $sysroot $_) -PathType Leaf)
})
if ($missing.Count) {
    throw "Glibc probe sysroot is incomplete: $($missing -join ', ')."
}

# Ubuntu's libc6 linker scripts name /lib/x86_64-linux-gnu and /lib64 paths.
# The Debian packages are merged-/usr, so expose the same tree to lld's sysroot
# lookup without duplicating package contents.
if ($Dynamic) {
    $sysrootLib = Join-Path $sysroot 'lib'
    $sysrootLib64 = Join-Path $sysroot 'lib64'
    if (-not (Test-Path -LiteralPath $sysrootLib)) {
        New-Item -ItemType Junction -Path $sysrootLib `
            -Target (Join-Path $sysroot 'usr\lib') | Out-Null
    }
    if (-not (Test-Path -LiteralPath $sysrootLib64)) {
        New-Item -ItemType Junction -Path $sysrootLib64 `
            -Target (Join-Path $sysroot 'usr\lib\x86_64-linux-gnu') | Out-Null
    }
}

if ($Dynamic) {
    $source = Join-Path $root 'tests/linux_glibc_dynamic_probe.c'
    $image = Join-Path $output 'glibc-dynamic-probe.elf'
    $compileLog = Join-Path $output 'glibc-dynamic-probe-build.log'
    if ($ForkProbe) {
        $source = Join-Path $root 'tests/linux_glibc_fork_probe.c'
        $image = Join-Path $output 'glibc-fork-probe.elf'
        $compileLog = Join-Path $output 'glibc-fork-probe-build.log'
    }
    if ($SpawnProbe) {
        $source = Join-Path $root 'tests/linux_glibc_spawn_probe.c'
        $image = Join-Path $output 'glibc-spawn-probe.elf'
        $compileLog = Join-Path $output 'glibc-spawn-probe-build.log'
    }
    if ($SignalProbe) {
        $source = Join-Path $root 'tests/linux_glibc_signal_probe.c'
        $image = Join-Path $output 'glibc-signal-probe.elf'
        $compileLog = Join-Path $output 'glibc-signal-probe-build.log'
    }
    if ($ProcProbe) {
        $source = Join-Path $root 'tests/linux_glibc_proc_probe.c'
        $image = Join-Path $output 'glibc-proc-probe.elf'
        $compileLog = Join-Path $output 'glibc-proc-probe-build.log'
    }
    if ($TmpProbe) {
        $source = Join-Path $root 'tests/linux_glibc_tmp_probe.c'
        $image = Join-Path $output 'glibc-tmp-probe.elf'
        $compileLog = Join-Path $output 'glibc-tmp-probe-build.log'
    }
    if ($SharedMmapProbe) {
        $source = Join-Path $root 'tests/linux_glibc_shared_mmap_probe.c'
        $image = Join-Path $output 'glibc-shared-mmap-probe.elf'
        $compileLog = Join-Path $output 'glibc-shared-mmap-probe-build.log'
    }
    if ($SocketProbe) {
        $source = Join-Path $root 'tests/linux_glibc_socket_probe.c'
        $image = Join-Path $output 'glibc-socket-probe.elf'
        $compileLog = Join-Path $output 'glibc-socket-probe-build.log'
    }
    if ($SymlinkProbe) {
        $source = Join-Path $root 'tests/linux_glibc_symlink_probe.c'
        $image = Join-Path $output 'glibc-symlink-probe.elf'
        $compileLog = Join-Path $output 'glibc-symlink-probe-build.log'
    }
    if ($RuntimeProbe) {
        $source = Join-Path $root 'tests/linux_glibc_runtime_probe.c'
        $image = Join-Path $output 'glibc-runtime-probe.elf'
        $compileLog = Join-Path $output 'glibc-runtime-probe-build.log'
    }
    if ($ThreadExitProbe) {
        $source = Join-Path $root 'tests/linux_glibc_thread_exit_wait_probe.c'
        $image = Join-Path $output 'glibc-thread-exit-wait-probe.elf'
        $compileLog = Join-Path $output 'glibc-thread-exit-wait-probe-build.log'
    }
    $compileArguments = @(
        '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
        '-fPIE', '-pie', '-fno-stack-protector', '-O2', '-static-libgcc',
        '-o', $image, $source
    )
    if (-not ($ForkProbe -or $SpawnProbe -or $SignalProbe -or $ProcProbe -or $TmpProbe -or $SharedMmapProbe -or $SocketProbe -or $SymlinkProbe -or $RuntimeProbe -or $ThreadExitProbe)) {
        $compileArguments += '-lm'
    }
    if ($SignalProbe -or $ProcProbe -or $RuntimeProbe -or $ThreadExitProbe) { $compileArguments += '-pthread' }
    $compileArguments += '-fuse-ld=lld'
} else {
    $source = Join-Path $root 'tests/linux_glibc_probe.c'
    $image = Join-Path $output 'glibc-probe.elf'
    $compileLog = Join-Path $output 'glibc-probe-build.log'
    $compileArguments = @(
        '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
        '-static', '-fno-pie', '-fno-stack-protector', '-O2',
        '-o', $image, $source, '-fuse-ld=lld'
    )
}
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang @compileArguments *> $compileLog
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $compileLog -Tail 30
    throw 'The glibc probe compile failed.'
}
if (-not (Test-Path -LiteralPath $readobj -PathType Leaf)) {
    throw 'llvm-readobj was not found; set LLVM to the LLVM bin directory.'
}
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
$fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
$readobjResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($readobjResult) { throw 'Could not inspect the glibc probe ELF.' }
if ($Dynamic) {
    $neededLibraries = & $readobj --needed-libs $image 2>&1 | Out-String
    $neededResult = $LASTEXITCODE
    $interpreterDump = & $readobj --string-dump=.interp $image 2>&1 | Out-String
    $interpreterResult = $LASTEXITCODE
    $interpreterMatch = [regex]::Match($interpreterDump, '\[\s*\d+\]\s*(\S+)')
    if ($neededResult -or $interpreterResult -or
        -not ($programHeaders -match 'PT_INTERP') -or
        -not $interpreterMatch.Success -or
        $fileHeaders -notmatch 'Type: SharedObject' -or
        $neededLibraries -notmatch 'libc\.so\.6' -or
        (-not ($ForkProbe -or $SpawnProbe -or $SignalProbe -or $ProcProbe -or
               $TmpProbe -or $SharedMmapProbe -or $SocketProbe -or $SymlinkProbe -or $RuntimeProbe -or $ThreadExitProbe) -and
         $neededLibraries -notmatch 'libm\.so\.6')) {
        throw 'The glibc probe is not a dynamic PIE image with PT_INTERP and shared libraries.'
    }
    $interpreter = $interpreterMatch.Groups[1].Value
    if ($interpreter -ne '/lib64/ld-linux-x86-64.so.2') {
        throw "Unexpected glibc dynamic probe interpreter: $interpreter"
    }
} else {
    if ($programHeaders -match 'PT_INTERP' -or $fileHeaders -notmatch 'Type: Executable') {
        throw 'The glibc probe is not a static ET_EXEC image.'
    }
    $interpreter = 'none (static ET_EXEC)'
}
$probeHash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifestKind = if ($Dynamic) { 'dynamic' } else { 'static' }
$manifest = @(
    "Target: x86_64 Linux $manifestKind ELF",
    'glibc package: libc6 2.39-0ubuntu8.14 (amd64)',
    'glibc development package: libc6-dev 2.39-0ubuntu8.14 (amd64)',
    'GCC runtime package: libgcc-13-dev 13.2.0-23ubuntu4 (amd64)',
    'Linux UAPI package: linux-libc-dev 6.8.0-31.31 (amd64)',
    "Probe SHA-256: $probeHash",
    "Interpreter: $interpreter"
)
if ($Dynamic) {
    if ($ForkProbe -or $SpawnProbe -or $SignalProbe -or $ProcProbe -or $TmpProbe -or $SharedMmapProbe -or $SocketProbe -or $SymlinkProbe -or $RuntimeProbe -or $ThreadExitProbe) {
        $manifest += 'Shared libraries: libc.so.6 ld-linux-x86-64.so.2'
    } else {
        $manifest += 'Shared libraries: libc.so.6 libm.so.6 ld-linux-x86-64.so.2'
    }
    $runtime = Join-Path $output 'runtime'
    New-Item -ItemType Directory -Force -Path $runtime | Out-Null
    $runtimeFiles = @(
        @{ Source = 'usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2'; Name = 'glibc-ld-linux-x86-64.so.2' },
        @{ Source = 'usr/lib/x86_64-linux-gnu/libc.so.6'; Name = 'glibc-libc.so.6' },
        @{ Source = 'usr/lib/x86_64-linux-gnu/libm.so.6'; Name = 'glibc-libm.so.6' },
        @{ Source = 'usr/lib/x86_64-linux-gnu/libdl.so.2'; Name = 'glibc-libdl.so.2' },
        @{ Source = 'usr/lib/x86_64-linux-gnu/libpthread.so.0'; Name = 'glibc-libpthread.so.0' },
        @{ Source = 'usr/lib/x86_64-linux-gnu/librt.so.1'; Name = 'glibc-librt.so.1' },
        @{ Source = 'usr/lib/x86_64-linux-gnu/libresolv.so.2'; Name = 'glibc-libresolv.so.2' }
    )
    $runtimeManifest = @(
        'Glibc x86-64 dynamic runtime tree for boot-module staging',
        'glibc package: libc6 2.39-0ubuntu8.14 (amd64)',
        'Source sysroot: build/glibc-probe-cache/sysroot'
    )
    foreach ($runtimeFile in $runtimeFiles) {
        $source = Join-Path $sysroot $runtimeFile.Source
        $destination = Join-Path $runtime $runtimeFile.Name
        Copy-Item -LiteralPath $source -Destination $destination -Force
        $runtimeHash = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash
        $runtimeManifest += "$($runtimeFile.Name) SHA-256: $runtimeHash"
    }
    $libgccRuntime = Join-Path $sysroot 'usr/lib/x86_64-linux-gnu/libgcc_s.so.1'
    if (Test-Path -LiteralPath $libgccRuntime -PathType Leaf) {
        $libgccDestination = Join-Path $runtime 'glibc-libgcc_s.so.1'
        Copy-Item -LiteralPath $libgccRuntime -Destination $libgccDestination -Force
        $libgccHash = (Get-FileHash -LiteralPath $libgccDestination -Algorithm SHA256).Hash
        $runtimeManifest += "glibc-libgcc_s.so.1 SHA-256: $libgccHash"
    } else {
        $runtimeManifest += 'libgcc_s.so.1: not staged (pinned package set has no libgcc-s1 runtime DSO; only the libgcc-13-dev linker script)'
    }
    $runtimeManifest | Set-Content -LiteralPath (Join-Path $runtime 'glibc-runtime.manifest.txt') -Encoding ascii
    Write-Output "Staged dynamic glibc runtime tree: $runtime"
}
$manifestName = if ($ForkProbe) { 'glibc-fork-probe.manifest.txt' } elseif ($SpawnProbe) { 'glibc-spawn-probe.manifest.txt' } elseif ($SignalProbe) { 'glibc-signal-probe.manifest.txt' } elseif ($ProcProbe) { 'glibc-proc-probe.manifest.txt' } elseif ($TmpProbe) { 'glibc-tmp-probe.manifest.txt' } elseif ($SharedMmapProbe) { 'glibc-shared-mmap-probe.manifest.txt' } elseif ($SocketProbe) { 'glibc-socket-probe.manifest.txt' } elseif ($SymlinkProbe) { 'glibc-symlink-probe.manifest.txt' } elseif ($RuntimeProbe) { 'glibc-runtime-probe.manifest.txt' } elseif ($ThreadExitProbe) { 'glibc-thread-exit-wait-probe.manifest.txt' } elseif ($Dynamic) { 'glibc-dynamic-probe.manifest.txt' } else { 'glibc-probe.manifest.txt' }
$manifest | Set-Content -LiteralPath (Join-Path $output $manifestName) -Encoding ascii
Write-Output "Built $manifestKind glibc probe: $image"
Write-Output "Interpreter: $interpreter"
Write-Output "Probe SHA-256: $probeHash"
