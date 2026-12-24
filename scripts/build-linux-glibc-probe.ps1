param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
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

$source = Join-Path $root 'tests/linux_glibc_probe.c'
$image = Join-Path $output 'glibc-probe.elf'
$compileLog = Join-Path $output 'glibc-probe-build.log'
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $clang '--target=x86_64-unknown-linux-gnu' "--sysroot=$sysroot" `
    '-static' '-fno-pie' '-fno-stack-protector' '-O2' `
    '-o' $image $source '-fuse-ld=lld' *> $compileLog
$compileResult = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
    Get-Content -LiteralPath $compileLog -Tail 30
    throw 'The static glibc probe compile failed.'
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
if ($programHeaders -match 'PT_INTERP' -or $fileHeaders -notmatch 'Type: Executable') {
    throw 'The glibc probe is not a static ET_EXEC image.'
}
$probeHash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
$manifest = @(
    'Target: x86_64 Linux static ELF',
    'glibc package: libc6 2.39-0ubuntu8.14 (amd64)',
    'glibc development package: libc6-dev 2.39-0ubuntu8.14 (amd64)',
    'GCC runtime package: libgcc-13-dev 13.2.0-23ubuntu4 (amd64)',
    'Linux UAPI package: linux-libc-dev 6.8.0-31.31 (amd64)',
    "Probe SHA-256: $probeHash",
    'Interpreter: none (static ET_EXEC)'
)
$manifest | Set-Content -LiteralPath (Join-Path $output 'glibc-probe.manifest.txt') -Encoding ascii
Write-Output "Built static glibc probe: $image"
Write-Output "Probe SHA-256: $probeHash"
