param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$WineDebug
)

# Build the static glibc x86-64 Linux launchers used as the OS boot module
# linux:smoke for the SteamSetup S2 attempt: normal first-window mode and /S
# silent mode. The original SteamSetup.exe is not run or unpacked here; it is
# passed through unchanged to Wine at OS runtime.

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
if (-not (Test-Path -LiteralPath $readobj -PathType Leaf)) {
    throw 'llvm-readobj was not found; set LLVM to the LLVM bin directory.'
}

$sysroot = Join-Path $root 'build/glibc-probe-cache/sysroot'
$required = @(
    'usr/include/stdio.h',
    'usr/include/x86_64-linux-gnu/sys/wait.h',
    'usr/lib/x86_64-linux-gnu/libc.a',
    'usr/lib/x86_64-linux-gnu/crt1.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/crtbeginT.o',
    'usr/lib/gcc/x86_64-linux-gnu/13/libgcc.a'
)
foreach ($relative in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $sysroot $relative) -PathType Leaf)) {
        throw "The pinned glibc 2.39 sysroot is incomplete: missing $relative"
    }
}

$source = Join-Path $root 'tests/linux_wine_steam_setup_launcher.c'
$variants = @(
    @{ Name = 'wine-steam-setup-normal.elf'; Define = $null },
    @{ Name = 'wine-steam-setup-silent.elf'; Define = '-DW7_STEAM_SILENT=1' }
)
$rows = @()
foreach ($variant in $variants) {
    $image = Join-Path $output $variant.Name
    $log = Join-Path $output ($variant.Name + '.build.log')
    $compileArguments = @(
        '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
        '-static', '-fno-pie', '-fno-stack-protector', '-O2'
    )
    if ($WineDebug) { $compileArguments += '-DW7_WINE_DEBUG_LEVEL=1' }
    if ($variant.Define) { $compileArguments += $variant.Define }
    $compileArguments += @('-o', $image, $source, '-fuse-ld=lld')
    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $clang @compileArguments *> $log
    $compileResult = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
        Get-Content -LiteralPath $log -Tail 30
        throw "The SteamSetup launcher compile failed for $($variant.Name)."
    }

    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
    $programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
    $inspectResult = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($inspectResult) { throw "Could not inspect $($variant.Name)." }
    if ($fileHeaders -notmatch 'Type: Executable' -or
        $programHeaders -match 'PT_INTERP' -or
        $fileHeaders -notmatch 'Machine: EM_X86_64') {
        throw "$($variant.Name) is not a static x86-64 ET_EXEC."
    }
    $hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
    $rows += "$($variant.Name) SHA-256: $hash"
}

$manifest = @(
    'SteamSetup S2 Linux Wine Wayland launchers',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)',
    'Boot module: linux:smoke',
    'Wine root: /data/system/wine/11.0 (wayland-gui profile)',
    'Installer: /data/tests/SteamSetup.exe, Windows path Z:\data\tests\SteamSetup.exe',
    'Installer SHA-256: 7d3654531c32d941b8cae81c4137fc542172bfa9635f169cb392f245a0a12bcb',
    'Installer bytes: 2380800',
    'Normal prefix: /data/users/w3/wineprefixes/w7steam-normal',
    'Silent prefix: /data/users/w3/wineprefixes/w7steam-silent',
    'Normal argv: Z:\data\tests\SteamSetup.exe',
    'Silent argv: Z:\data\tests\SteamSetup.exe /S',
    'Display: WAYLAND_DISPLAY=/os-wayland-0, DISPLAY unset',
    'Fontconfig: FONTCONFIG_FILE=/data/system/fontconfig/fonts.conf',
    'Normal markers: linux-wine-steam: launcher start mode=normal / normal installer exit status N',
    'Silent markers: linux-wine-steam: S2 silent attempt completed exit 0 / S2 silent attempt FAILED',
    'This is staging/build output, not an S2 pass or OS execution evidence.'
) + $rows
$manifest | Set-Content -LiteralPath (Join-Path $output 'wine-steam-setup-launcher.manifest.txt') -Encoding ascii
$rows | ForEach-Object { Write-Output $_ }
Write-Output 'Built SteamSetup normal and silent Wine launchers.'
