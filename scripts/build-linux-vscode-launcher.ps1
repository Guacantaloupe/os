param(
    [Parameter(Mandatory = $true)][string]$OutputDirectory
)

# Build the static glibc x86-64 Linux boot launchers for the VS Code
# compatibility gate.  Two variants are produced from the same source:
#   vscode-version-launcher.elf  headless code --version (ELECTRON_RUN_AS_NODE)
#   vscode-gui-launcher.elf      Wayland GUI with software GPU by default
# The official VSCode-linux-x64 tree is not modified and lives on a separate
# /data image; the launcher is booted as linux:smoke.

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
    throw 'llvm-readobj was not found.'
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

$source = Join-Path $root 'tests/linux_vscode_launcher.c'
$variants = @(
    @{ Stem = 'vscode-version'; Define = 'VSCODE_VERSION_ONLY'; Mode = 'headless code --version (ELECTRON_RUN_AS_NODE=1)' },
    @{ Stem = 'vscode-gui'; Define = 'VSCODE_GUI'; Mode = 'Wayland GUI; software GPU by default; VSCODE_GPU=1 opts into GPU' }
)
$manifest = @(
    'x86-64 Linux VS Code 1.151.1 launcher',
    'Target: x86_64 Linux static ET_EXEC (no PT_INTERP)',
    'glibc baseline: libc6 2.39-0ubuntu8.14 (amd64)'
)
foreach ($variant in $variants) {
    $image = Join-Path $output ($variant.Stem + '-launcher.elf')
    $log = Join-Path $output ($variant.Stem + '-launcher-build.log')
    $compileArguments = @(
        '--target=x86_64-unknown-linux-gnu', "--sysroot=$sysroot",
        '-static', '-fno-pie', '-fno-stack-protector', '-O2',
        '-Wall', '-Wextra',
        ('-D' + $variant.Define),
        '-o', $image, $source, '-fuse-ld=lld'
    )
    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $clang @compileArguments *> $log
    $compileResult = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($compileResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
        Get-Content -LiteralPath $log -Tail 40
        throw "The VS Code launcher compile failed: $($variant.Stem)"
    }
    if ((Get-Item -LiteralPath $log).Length -gt 0) {
        $warnings = Get-Content -LiteralPath $log | Select-String -Pattern 'warning:|error:'
        if ($warnings) {
            $warnings | ForEach-Object { Write-Warning $_.Line }
        }
    }

    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $fileHeaders = & $readobj --file-headers $image 2>&1 | Out-String
    $programHeaders = & $readobj --program-headers $image 2>&1 | Out-String
    $inspectResult = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($inspectResult) { throw "Could not inspect the VS Code launcher: $($variant.Stem)" }
    if ($fileHeaders -notmatch 'Type: Executable' -or
        $programHeaders -match 'PT_INTERP' -or
        $fileHeaders -notmatch 'Machine: EM_X86_64') {
        throw "The VS Code launcher is not a static x86-64 ET_EXEC: $($variant.Stem)"
    }

    $hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
    $manifest += "Launcher ($($variant.Stem)) SHA-256: $hash"
    $manifest += "Mode: $($variant.Mode)"
    $manifest += 'Data image: independent /root/linux-apps-data-gpt.img at /data'
    $manifest += 'VS Code root: /data/vscode/app (official tar.gz tree, unmodified)'
    $manifest += 'Runtime: /data/linux-runtime (Ubuntu 24.04 closure, Mesa, fonts, XKB, MIME, CA)'
    $manifest += 'Boot module: linux:smoke'
    $manifest += 'Data/write dirs: /data/users/vscode/{config,cache,share,data,extensions,run,tmp,work}'
    $manifest += 'Flags: --no-sandbox --disable-dev-shm-usage --ozone-platform=wayland'
    $manifest += 'Flags: --password-store=basic --skip-welcome --skip-release-notes --disable-updates --disable-telemetry'
    $manifest += 'Flags: --disable-workspace-trust --new-window --user-data-dir=/data/users/vscode/data --extensions-dir=/data/users/vscode/extensions'
    $manifest += 'Expected version markers: linux-vscode: code-version PASS; 1.151.1; 5333c1dd...; x64'
    $manifest += 'Expected GUI markers: linux-vscode: GUI wayland socket ready; GUI launching; GUI window log ready; GUI exit status 0; vs-code-gui-exit PASS'
    $manifest += 'The launcher supplies the guest window-log marker; the QMP wrapper supplies window/menu/input/close markers and screenshots.'
    Write-Output "Built $($variant.Stem) launcher: $image"
    Write-Output "Launcher SHA-256: $hash"
}
$manifest | Set-Content -LiteralPath (Join-Path $output 'vscode-launcher.manifest.txt') -Encoding ascii
Write-Output "Manifest: $(Join-Path $output 'vscode-launcher.manifest.txt')"
