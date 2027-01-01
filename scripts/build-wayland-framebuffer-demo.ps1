param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64',
    [string]$OutputDirectory,
    [switch]$SurfaceDiagnostics
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$clang = if ($env:LLVM) { Join-Path $env:LLVM 'clang.exe' } `
         else { 'C:\Program Files\LLVM\bin\clang.exe' }
$target = if ($Architecture -eq 'aarch64') {
    'aarch64-unknown-linux-gnu'
} else {
    'x86_64-unknown-linux-gnu'
}
$uapi = if ($Architecture -eq 'aarch64') {
    'build/linux-libc-dev-arm64-root/usr/aarch64-linux-gnu/include'
} else {
    'build/linux-uapi-clean/usr/include'
}
$waylandStage = "build/wayland-$Architecture-stage/usr"
$waylandScanner = 'build/wayland-scanner/src/wayland-scanner.exe'
$xdgShellXml = 'third_party/sdl3/wayland-protocols/xdg-shell.xml'
$viewporterXml = 'third_party/sdl3/wayland-protocols/viewporter.xml'
$fractionalScaleXml = 'third_party/sdl3/wayland-protocols/fractional-scale-v1.xml'
$textInputXml = 'third_party/sdl3/wayland-protocols/text-input-unstable-v3.xml'
$inputMethodV2Xml = 'third_party/sdl3/wayland-protocols/input-method-unstable-v2.xml'
$xdgForeignXml = 'third_party/sdl3/wayland-protocols/xdg-foreign-unstable-v2.xml'
$xdgDialogXml = 'third_party/sdl3/wayland-protocols/xdg-dialog-v1.xml'
$decorationXml = 'third_party/sdl3/wayland-protocols/xdg-decoration-unstable-v1.xml'
$xdgOutputXml = 'third_party/sdl3/wayland-protocols/xdg-output-unstable-v1.xml'
$activationXml = 'third_party/sdl3/wayland-protocols/xdg-activation-v1.xml'
$primarySelectionXml = 'third_party/sdl3/wayland-protocols/primary-selection-unstable-v1.xml'
$dataControlXml = 'third_party/wayland-protocols/staging/ext-data-control/ext-data-control-v1.xml'
$singlePixelBufferXml = 'third_party/wayland-protocols/staging/single-pixel-buffer/single-pixel-buffer-v1.xml'
$dmabufXml = 'third_party/wayland-protocols/stable/linux-dmabuf/linux-dmabuf-v1.xml'
$presentationTimeXml = 'third_party/wayland-protocols/stable/presentation-time/presentation-time.xml'
$relativePointerXml = 'third_party/sdl3/wayland-protocols/relative-pointer-unstable-v1.xml'
$pointerConstraintsXml = 'third_party/sdl3/wayland-protocols/pointer-constraints-unstable-v1.xml'
$keyboardShortcutsInhibitXml = 'third_party/sdl3/wayland-protocols/keyboard-shortcuts-inhibit-unstable-v1.xml'
$xdgToplevelIconXml = 'third_party/sdl3/wayland-protocols/xdg-toplevel-icon-v1.xml'
$cursorShapeXml = 'third_party/sdl3/wayland-protocols/cursor-shape-v1.xml'
$tabletV2Xml = 'third_party/sdl3/wayland-protocols/tablet-v2.xml'
$xdgGenerated = 'build/xdg-shell-generated'
$xdgServerHeader = Join-Path $xdgGenerated 'xdg-shell-server-header.h'
$xdgClientHeader = Join-Path $xdgGenerated 'xdg-shell-client-header.h'
$xdgProtocolSource = Join-Path $xdgGenerated 'xdg-shell-private-code.c'
$xdgDialogServerHeader = Join-Path $xdgGenerated 'xdg-dialog-v1-server-header.h'
$xdgDialogProtocolSource = Join-Path $xdgGenerated 'xdg-dialog-v1-private-code.c'
$activationServerHeader = Join-Path $xdgGenerated 'xdg-activation-v1-server-header.h'
$activationProtocolSource = Join-Path $xdgGenerated 'xdg-activation-v1-private-code.c'
$primarySelectionServerHeader = Join-Path $xdgGenerated 'primary-selection-unstable-v1-server-header.h'
$primarySelectionClientHeader = Join-Path $xdgGenerated 'primary-selection-unstable-v1-client-header.h'
$primarySelectionProtocolSource = Join-Path $xdgGenerated 'primary-selection-unstable-v1-private-code.c'
$dataControlServerHeader = Join-Path $xdgGenerated 'ext-data-control-v1-server-header.h'
$dataControlClientHeader = Join-Path $xdgGenerated 'ext-data-control-v1-client-header.h'
$dataControlProtocolSource = Join-Path $xdgGenerated 'ext-data-control-v1-private-code.c'
$singlePixelBufferServerHeader = Join-Path $xdgGenerated 'single-pixel-buffer-v1-server-header.h'
$singlePixelBufferProtocolSource = Join-Path $xdgGenerated 'single-pixel-buffer-v1-private-code.c'
$dmabufServerHeader = Join-Path $xdgGenerated 'linux-dmabuf-v1-server-header.h'
$dmabufProtocolSource = Join-Path $xdgGenerated 'linux-dmabuf-v1-private-code.c'
$relativePointerServerHeader = Join-Path $xdgGenerated 'relative-pointer-unstable-v1-server-header.h'
$relativePointerClientHeader = Join-Path $xdgGenerated 'relative-pointer-unstable-v1-client-header.h'
$relativePointerProtocolSource = Join-Path $xdgGenerated 'relative-pointer-unstable-v1-private-code.c'
$pointerConstraintsServerHeader = Join-Path $xdgGenerated 'pointer-constraints-unstable-v1-server-header.h'
$pointerConstraintsClientHeader = Join-Path $xdgGenerated 'pointer-constraints-unstable-v1-client-header.h'
$pointerConstraintsProtocolSource = Join-Path $xdgGenerated 'pointer-constraints-unstable-v1-private-code.c'
$keyboardShortcutsInhibitServerHeader = Join-Path $xdgGenerated 'keyboard-shortcuts-inhibit-unstable-v1-server-header.h'
$keyboardShortcutsInhibitClientHeader = Join-Path $xdgGenerated 'keyboard-shortcuts-inhibit-unstable-v1-client-header.h'
$keyboardShortcutsInhibitProtocolSource = Join-Path $xdgGenerated 'keyboard-shortcuts-inhibit-unstable-v1-private-code.c'
$xdgToplevelIconServerHeader = Join-Path $xdgGenerated 'xdg-toplevel-icon-v1-server-header.h'
$xdgToplevelIconClientHeader = Join-Path $xdgGenerated 'xdg-toplevel-icon-v1-client-header.h'
$xdgToplevelIconProtocolSource = Join-Path $xdgGenerated 'xdg-toplevel-icon-v1-private-code.c'
$cursorShapeServerHeader = Join-Path $xdgGenerated 'cursor-shape-v1-server-header.h'
$cursorShapeProtocolSource = Join-Path $xdgGenerated 'cursor-shape-v1-private-code.c'
$tabletV2ServerHeader = Join-Path $xdgGenerated 'tablet-v2-server-header.h'
$tabletV2ProtocolSource = Join-Path $xdgGenerated 'tablet-v2-private-code.c'
$ffiStage = "build/libffi-$Architecture-stage/usr"
$mlibcBuild = "build/mlibc-$Architecture-shared"
$mlibcInclude = "build/mlibc-$Architecture-shared-stage/include"
$output = if ($Architecture -eq 'aarch64') {
    'build/aarch64/os-wayland-framebuffer-demo.elf'
} else {
    'build/os-wayland-framebuffer-demo.elf'
}
if ($OutputDirectory) {
    $OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
    New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
    $output = Join-Path $OutputDirectory 'os-wayland-framebuffer-demo.elf'
}
$object = [IO.Path]::ChangeExtension($output, '.o')
$compositorFileTransferObject = [IO.Path]::ChangeExtension($output, '.file-transfer.o')
$compositorFileClipboardObject = [IO.Path]::ChangeExtension($output, '.file-clipboard.o')
$protocolObject = [IO.Path]::ChangeExtension($output, '-xdg-shell-protocol.o')
$viewportProtocolObject = [IO.Path]::ChangeExtension($output, '-viewport-protocol.o')
$fractionalScaleProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-fractional-scale-protocol.o')
$textInputProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-text-input-protocol.o')
$inputMethodV2ProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-input-method-v2-protocol.o')
$xdgForeignProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-xdg-foreign-protocol.o')
$xdgDialogProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-xdg-dialog-protocol.o')
$decorationProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-decoration-protocol.o')
$xdgOutputProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-xdg-output-protocol.o')
$activationProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-activation-protocol.o')
$primarySelectionProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-primary-selection-protocol.o')
$dataControlProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-data-control-protocol.o')
$singlePixelBufferProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-single-pixel-buffer-protocol.o')
$dmabufProtocolObject = [IO.Path]::ChangeExtension($output, '-dmabuf-protocol.o')
$dmabufServerObject = [IO.Path]::ChangeExtension($output, '-dmabuf-server.o')
$presentationTimeProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-presentation-time-protocol.o')
$relativePointerProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-relative-pointer-protocol.o')
$pointerConstraintsProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-pointer-constraints-protocol.o')
$keyboardShortcutsInhibitProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-keyboard-shortcuts-inhibit-protocol.o')
$xdgToplevelIconProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-xdg-toplevel-icon-protocol.o')
$cursorShapeProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-cursor-shape-protocol.o')
$tabletV2ProtocolObject = [IO.Path]::ChangeExtension(
    $output, '-tablet-v2-protocol.o')
$welcomeOutput = if ($Architecture -eq 'aarch64') {
    'build/aarch64/os-wayland-welcome.elf'
} else {
    'build/os-wayland-welcome.elf'
}
if ($OutputDirectory) {
    $welcomeOutput = Join-Path $OutputDirectory 'os-wayland-welcome.elf'
}
$welcomeObject = [IO.Path]::ChangeExtension($welcomeOutput, '.o')
$fileTransferObject = [IO.Path]::ChangeExtension($welcomeOutput, '.file-transfer.o')
$fileTrashObject = [IO.Path]::ChangeExtension($welcomeOutput, '.file-trash.o')
$fileClipboardObject = [IO.Path]::ChangeExtension($welcomeOutput, '.file-clipboard.o')
$zipObject = [IO.Path]::ChangeExtension($welcomeOutput, '.zip.o')
$zipCreateObject = [IO.Path]::ChangeExtension($welcomeOutput, '.zip-create.o')
$welcomeProtocolObject = [IO.Path]::ChangeExtension(
    $welcomeOutput, '-xdg-shell-protocol.o')
$welcomeTextInputProtocolObject = [IO.Path]::ChangeExtension(
    $welcomeOutput, '-text-input-protocol.o')
$inputMethodOutput = if ($Architecture -eq 'aarch64') {
    'build/aarch64/os-wayland-input-method.elf'
} else {
    'build/os-wayland-input-method.elf'
}
if ($OutputDirectory) {
    $inputMethodOutput = Join-Path $OutputDirectory 'os-wayland-input-method.elf'
}
$inputMethodObject = [IO.Path]::ChangeExtension($inputMethodOutput, '.o')
$resourceDir = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$runtimeSupport = @()
if ($Architecture -eq 'aarch64') {
    $libgcc = 'build/libgcc-aarch64-root/usr/lib/gcc-cross/aarch64-linux-gnu/14/libgcc.a'
    if (-not (Test-Path -LiteralPath $libgcc -PathType Leaf)) {
        throw "AArch64 libgcc is required to link libffi callbacks: $libgcc"
    }
    $runtimeSupport = @($libgcc)
}

foreach ($required in @(
    $clang,
    $waylandScanner,
    $xdgShellXml,
    $viewporterXml,
    $fractionalScaleXml,
    $textInputXml,
    $inputMethodV2Xml,
    $xdgForeignXml,
    $xdgDialogXml,
    $decorationXml,
    $xdgOutputXml,
    $activationXml,
    $primarySelectionXml,
    $dataControlXml,
    $singlePixelBufferXml,
    $dmabufXml,
    $presentationTimeXml,
    $relativePointerXml,
    $pointerConstraintsXml,
    $keyboardShortcutsInhibitXml,
    $xdgToplevelIconXml,
    $cursorShapeXml,
    $tabletV2Xml,
    "$waylandStage/include/wayland-server-core.h",
    "$waylandStage/lib/libwayland-server.a",
    "$waylandStage/lib/libwayland-client.a",
    "$ffiStage/lib/libffi.a",
    "$mlibcInclude/stdio.h",
    "$mlibcBuild/libc.so",
    "$mlibcBuild/libpthread.so",
    "$mlibcBuild/sysdeps/linux/Scrt1.o",
    "$mlibcBuild/sysdeps/linux/crti.o",
    "$mlibcBuild/sysdeps/linux/crtn.o"
)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Wayland demo build input is missing: $required"
    }
}

$env:PATH = "C:\msys64\mingw64\bin;C:\msys64\clang64\bin;$env:PATH"
New-Item -ItemType Directory -Force -Path $xdgGenerated | Out-Null
foreach ($generation in @(
    @{ Mode = 'server-header'; Output = $xdgServerHeader },
    @{ Mode = 'client-header'; Output = $xdgClientHeader },
    @{ Mode = 'private-code'; Output = $xdgProtocolSource },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'viewporter-server-header.h'); Xml = $viewporterXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'viewporter-client-header.h'); Xml = $viewporterXml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'viewporter-private-code.c'); Xml = $viewporterXml },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'fractional-scale-v1-server-header.h'); Xml = $fractionalScaleXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'fractional-scale-v1-client-header.h'); Xml = $fractionalScaleXml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'fractional-scale-v1-private-code.c'); Xml = $fractionalScaleXml },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'text-input-unstable-v3-server-header.h'); Xml = $textInputXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'text-input-unstable-v3-client-header.h'); Xml = $textInputXml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'text-input-unstable-v3-private-code.c'); Xml = $textInputXml },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'input-method-unstable-v2-server-header.h'); Xml = $inputMethodV2Xml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'input-method-unstable-v2-client-header.h'); Xml = $inputMethodV2Xml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'input-method-unstable-v2-private-code.c'); Xml = $inputMethodV2Xml },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'xdg-foreign-unstable-v2-server-header.h'); Xml = $xdgForeignXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'xdg-foreign-unstable-v2-client-header.h'); Xml = $xdgForeignXml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'xdg-foreign-unstable-v2-private-code.c'); Xml = $xdgForeignXml },
    @{ Mode = 'server-header'; Output = $xdgDialogServerHeader; Xml = $xdgDialogXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'xdg-dialog-v1-client-header.h'); Xml = $xdgDialogXml },
    @{ Mode = 'private-code'; Output = $xdgDialogProtocolSource; Xml = $xdgDialogXml },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'xdg-decoration-server-header.h'); Xml = $decorationXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'xdg-decoration-client-header.h'); Xml = $decorationXml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'xdg-decoration-private-code.c'); Xml = $decorationXml },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'xdg-output-unstable-v1-server-header.h'); Xml = $xdgOutputXml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'xdg-output-unstable-v1-private-code.c'); Xml = $xdgOutputXml },
    @{ Mode = 'server-header'; Output = $activationServerHeader; Xml = $activationXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'xdg-activation-v1-client-header.h'); Xml = $activationXml },
    @{ Mode = 'private-code'; Output = $activationProtocolSource; Xml = $activationXml },
    @{ Mode = 'server-header'; Output = $primarySelectionServerHeader; Xml = $primarySelectionXml },
    @{ Mode = 'client-header'; Output = $primarySelectionClientHeader; Xml = $primarySelectionXml },
    @{ Mode = 'private-code'; Output = $primarySelectionProtocolSource; Xml = $primarySelectionXml },
    @{ Mode = 'server-header'; Output = $dataControlServerHeader; Xml = $dataControlXml },
    @{ Mode = 'client-header'; Output = $dataControlClientHeader; Xml = $dataControlXml },
    @{ Mode = 'private-code'; Output = $dataControlProtocolSource; Xml = $dataControlXml },
    @{ Mode = 'server-header'; Output = $singlePixelBufferServerHeader; Xml = $singlePixelBufferXml },
    @{ Mode = 'private-code'; Output = $singlePixelBufferProtocolSource; Xml = $singlePixelBufferXml },
    @{ Mode = 'server-header'; Output = $dmabufServerHeader; Xml = $dmabufXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'linux-dmabuf-v1-client-header.h'); Xml = $dmabufXml },
    @{ Mode = 'private-code'; Output = $dmabufProtocolSource; Xml = $dmabufXml },
    @{ Mode = 'server-header'; Output = (Join-Path $xdgGenerated 'presentation-time-server-header.h'); Xml = $presentationTimeXml },
    @{ Mode = 'private-code'; Output = (Join-Path $xdgGenerated 'presentation-time-private-code.c'); Xml = $presentationTimeXml },
    @{ Mode = 'server-header'; Output = $relativePointerServerHeader; Xml = $relativePointerXml },
    @{ Mode = 'client-header'; Output = $relativePointerClientHeader; Xml = $relativePointerXml },
    @{ Mode = 'private-code'; Output = $relativePointerProtocolSource; Xml = $relativePointerXml },
    @{ Mode = 'server-header'; Output = $pointerConstraintsServerHeader; Xml = $pointerConstraintsXml },
    @{ Mode = 'client-header'; Output = $pointerConstraintsClientHeader; Xml = $pointerConstraintsXml },
    @{ Mode = 'private-code'; Output = $pointerConstraintsProtocolSource; Xml = $pointerConstraintsXml },
    @{ Mode = 'server-header'; Output = $keyboardShortcutsInhibitServerHeader; Xml = $keyboardShortcutsInhibitXml },
    @{ Mode = 'client-header'; Output = $keyboardShortcutsInhibitClientHeader; Xml = $keyboardShortcutsInhibitXml },
    @{ Mode = 'private-code'; Output = $keyboardShortcutsInhibitProtocolSource; Xml = $keyboardShortcutsInhibitXml },
    @{ Mode = 'server-header'; Output = $xdgToplevelIconServerHeader; Xml = $xdgToplevelIconXml },
    @{ Mode = 'client-header'; Output = $xdgToplevelIconClientHeader; Xml = $xdgToplevelIconXml },
    @{ Mode = 'private-code'; Output = $xdgToplevelIconProtocolSource; Xml = $xdgToplevelIconXml },
    @{ Mode = 'server-header'; Output = $cursorShapeServerHeader; Xml = $cursorShapeXml },
    @{ Mode = 'client-header'; Output = (Join-Path $xdgGenerated 'cursor-shape-v1-client-header.h'); Xml = $cursorShapeXml },
    @{ Mode = 'private-code'; Output = $cursorShapeProtocolSource; Xml = $cursorShapeXml },
    @{ Mode = 'server-header'; Output = $tabletV2ServerHeader; Xml = $tabletV2Xml },
    @{ Mode = 'private-code'; Output = $tabletV2ProtocolSource; Xml = $tabletV2Xml }
)) {
    $xml = if ($generation.Xml) { $generation.Xml } else { $xdgShellXml }
    & $waylandScanner '-s' $generation.Mode $xml $generation.Output
    if ($LASTEXITCODE) { throw "wayland-scanner failed for $($generation.Mode)" }
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $output) |
    Out-Null
$wallpaperHeader = Join-Path (Split-Path -Parent $output) 'os-blue-wallpaper.h'
python 'scripts/generate-desktop-wallpaper.py' --header $wallpaperHeader
if ($LASTEXITCODE) { throw 'Could not generate the desktop wallpaper header.' }
$compositorDiagArgs = @()
if ($SurfaceDiagnostics) { $compositorDiagArgs += '-DWAYLAND_SURFACE_DIAG=1' }
& $clang @compositorDiagArgs "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated '-I' (Split-Path -Parent $output) `
    '-c' 'kernel/user/wayland_framebuffer_demo.c' '-o' $object
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$sessionLockObjects = @()
foreach ($source in @('kernel/user/session_lock.c', 'kernel/user/driver_compat_sha256.c')) {
    $lockObject = [IO.Path]::ChangeExtension($output, "-$([IO.Path]::GetFileNameWithoutExtension($source)).o")
    & $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
        '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
        '-isystem' $mlibcInclude '-idirafter' "$resourceDir/include" `
        '-c' $source '-o' $lockObject
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $sessionLockObjects += $lockObject
}

foreach ($part in @(
    @{ Source = 'kernel/user/linux_dmabuf_server.c'; Object = $dmabufServerObject },
    @{ Source = 'kernel/user/linux_dmabuf_smoke.c'; Object = (Join-Path (Split-Path -Parent $dmabufServerObject) "dmabuf-smoke-$Architecture.o") },
    @{ Source = $dmabufProtocolSource; Object = $dmabufProtocolObject }
)) {
    & $clang @compositorDiagArgs "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
        '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
        '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' $uapi `
        '-idirafter' "$resourceDir/include" `
        '-I' "$waylandStage/include" '-I' $xdgGenerated `
        '-c' $part.Source '-o' $part.Object
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'xdg-decoration-private-code.c') `
    '-o' $decorationProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $xdgProtocolSource '-o' $protocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'viewporter-private-code.c') `
    '-o' $viewportProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'fractional-scale-v1-private-code.c') `
    '-o' $fractionalScaleProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'text-input-unstable-v3-private-code.c') `
    '-o' $textInputProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'input-method-unstable-v2-private-code.c') `
    '-o' $inputMethodV2ProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'xdg-foreign-unstable-v2-private-code.c') `
    '-o' $xdgForeignProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $xdgDialogProtocolSource '-o' $xdgDialogProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'xdg-output-unstable-v1-private-code.c') `
    '-o' $xdgOutputProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $activationProtocolSource '-o' $activationProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $primarySelectionProtocolSource '-o' $primarySelectionProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $dataControlProtocolSource '-o' $dataControlProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $singlePixelBufferProtocolSource '-o' $singlePixelBufferProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'presentation-time-private-code.c') `
    '-o' $presentationTimeProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $relativePointerProtocolSource '-o' $relativePointerProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $pointerConstraintsProtocolSource '-o' $pointerConstraintsProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $keyboardShortcutsInhibitProtocolSource `
    '-o' $keyboardShortcutsInhibitProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $xdgToplevelIconProtocolSource '-o' $xdgToplevelIconProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $cursorShapeProtocolSource '-o' $cursorShapeProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $tabletV2ProtocolSource '-o' $tabletV2ProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-c' 'kernel/user/desktop_file_transfer.c' '-o' $compositorFileTransferObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-c' 'kernel/user/desktop_file_clipboard.c' '-o' $compositorFileClipboardObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-fuse-ld=lld' '-nostdlib' `
    '-pie' '-Wl,-e,_start' '-Wl,--dynamic-linker,/lib/ld.so' `
    '-Wl,-z,now' '-Wl,-rpath,/lib' `
    (Join-Path $mlibcBuild 'sysdeps/linux/Scrt1.o') `
    (Join-Path $mlibcBuild 'sysdeps/linux/crti.o') $object $compositorFileTransferObject $compositorFileClipboardObject @sessionLockObjects $protocolObject `
    $viewportProtocolObject $fractionalScaleProtocolObject `
    $textInputProtocolObject $inputMethodV2ProtocolObject `
    $xdgForeignProtocolObject `
    $xdgDialogProtocolObject `
    $decorationProtocolObject `
    $xdgOutputProtocolObject `
    $activationProtocolObject $primarySelectionProtocolObject `
    $dataControlProtocolObject $singlePixelBufferProtocolObject `
    $dmabufProtocolObject $dmabufServerObject (Join-Path (Split-Path -Parent $dmabufServerObject) "dmabuf-smoke-$Architecture.o") `
    $presentationTimeProtocolObject `
    $relativePointerProtocolObject `
    $pointerConstraintsProtocolObject `
    $keyboardShortcutsInhibitProtocolObject `
    $xdgToplevelIconProtocolObject `
    $cursorShapeProtocolObject `
    $tabletV2ProtocolObject `
    '-L' "$waylandStage/lib" '-L' "$ffiStage/lib" '-L' $mlibcBuild `
    '-Wl,--start-group' '-lwayland-server' '-lwayland-client' '-lffi' `
    '-lpthread' '-lc' '-lm' @runtimeSupport '-Wl,--end-group' `
    (Join-Path $mlibcBuild 'sysdeps/linux/crtn.o') '-o' $output
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Output "Built ${Architecture} Wayland framebuffer compositor/client: $output"

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' 'kernel/user/wayland_welcome.c' '-o' $welcomeObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-idirafter' "$resourceDir/include" `
    '-c' 'kernel/user/desktop_file_transfer.c' '-o' $fileTransferObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-idirafter' "$resourceDir/include" `
    '-c' 'kernel/user/desktop_file_trash.c' '-o' $fileTrashObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-idirafter' "$resourceDir/include" `
    '-c' 'kernel/user/desktop_file_clipboard.c' '-o' $fileClipboardObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$zlibSource = 'third_party/zlib-1.3.1'
$zlibObjects = @()
foreach ($source in @('zutil', 'inflate', 'inffast', 'inftrees', 'deflate', 'trees', 'crc32', 'adler32')) {
    $objectPath = [IO.Path]::ChangeExtension($welcomeOutput, ".zlib-$source.o")
    & $clang "--target=$target" '-std=c11' '-O2' '-ffreestanding' '-fPIE' `
        '-fno-stack-protector' '-nostdinc' '-isystem' $mlibcInclude `
        '-idirafter' "$resourceDir/include" '-I' $zlibSource `
        '-c' (Join-Path $zlibSource "$source.c") '-o' $objectPath
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $zlibObjects += $objectPath
}
& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-idirafter' "$resourceDir/include" `
    '-I' $zlibSource '-c' 'kernel/user/desktop_zip.c' '-o' $zipObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-idirafter' "$resourceDir/include" `
    '-I' $zlibSource '-c' 'kernel/user/desktop_zip_create.c' '-o' $zipCreateObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' $xdgProtocolSource '-o' $welcomeProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' (Join-Path $xdgGenerated 'text-input-unstable-v3-private-code.c') `
    '-o' $welcomeTextInputProtocolObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-fuse-ld=lld' '-nostdlib' `
    '-pie' '-Wl,-e,_start' '-Wl,--dynamic-linker,/lib/ld.so' `
    '-Wl,-z,now' '-Wl,-rpath,/lib' `
    (Join-Path $mlibcBuild 'sysdeps/linux/Scrt1.o') `
    (Join-Path $mlibcBuild 'sysdeps/linux/crti.o') `
    $welcomeObject $fileTransferObject $fileTrashObject $fileClipboardObject $zipObject $zipCreateObject @zlibObjects $welcomeProtocolObject $welcomeTextInputProtocolObject `
    $decorationProtocolObject `
    $dataControlProtocolObject `
    '-L' "$waylandStage/lib" '-L' "$ffiStage/lib" '-L' $mlibcBuild `
    '-Wl,--start-group' '-lwayland-client' '-lffi' '-lpthread' '-lc' '-lm' `
    @runtimeSupport '-Wl,--end-group' `
    (Join-Path $mlibcBuild 'sysdeps/linux/crtn.o') '-o' $welcomeOutput
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output "Built ${Architecture} standalone Wayland welcome client: $welcomeOutput"

& $clang "--target=$target" '-std=c11' '-O2' '-Wall' '-Wextra' `
    '-ffreestanding' '-fPIE' '-fno-stack-protector' '-nostdinc' `
    '-isystem' $mlibcInclude '-I' 'kernel/include' '-idirafter' "$resourceDir/include" `
    '-I' "$waylandStage/include" '-I' $xdgGenerated `
    '-c' 'kernel/user/wayland_input_method.c' '-o' $inputMethodObject
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $clang "--target=$target" '-fuse-ld=lld' '-nostdlib' `
    '-pie' '-Wl,-e,_start' '-Wl,--dynamic-linker,/lib/ld.so' `
    '-Wl,-z,now' '-Wl,-rpath,/lib' `
    (Join-Path $mlibcBuild 'sysdeps/linux/Scrt1.o') `
    (Join-Path $mlibcBuild 'sysdeps/linux/crti.o') `
    $inputMethodObject $inputMethodV2ProtocolObject `
    '-L' "$waylandStage/lib" '-L' "$ffiStage/lib" '-L' $mlibcBuild `
    '-Wl,--start-group' '-lwayland-client' '-lffi' '-lpthread' '-lc' '-lm' `
    @runtimeSupport '-Wl,--end-group' `
    (Join-Path $mlibcBuild 'sysdeps/linux/crtn.o') '-o' $inputMethodOutput
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output "Built ${Architecture} system input method service: $inputMethodOutput"
