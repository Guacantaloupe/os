param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 1024,
    [ValidateRange(1, 600)][int]$WaitSeconds = 240,
    [ValidateRange(1, 8)][int]$CpuCount = 1,
    [string]$BaseEsp = 'esp_aarch64',
    [string]$KernelImage,
    [string]$CompositorImage,
    [string]$WelcomeImage,
    [string]$LinuxSmokeImage,
    [string]$NvmeDriverImage,
    [string]$DataDisk,
    [switch]$SessionLockBootTest,
    [ValidatePattern('^[A-Za-z0-9_-]{1,64}$')][string]$StageLabel,
    [switch]$RequireMesa,
    [switch]$RequireLinuxSmoke,
    [switch]$RequireUsbHid,
    [switch]$RequireInput,
    [switch]$RequirePointer,
    [switch]$VirtioInput,
    [switch]$AppLaunchOnly,
    [switch]$KeyboardLayoutOnly,
    [switch]$WelcomeResizeOnly,
    [switch]$WindowMenuOnly,
    [switch]$KeyboardMoveOnly,
    [switch]$AltF10Only,
    [switch]$AltTabOnly,
    [switch]$AltF4Only
)
$ErrorActionPreference = 'Stop'
if ($SessionLockBootTest -and (-not $DataDisk -or $RequireMesa -or
    $RequireLinuxSmoke -or $RequireUsbHid -or $RequireInput -or $RequirePointer -or
    $AppLaunchOnly -or $KeyboardLayoutOnly -or $WelcomeResizeOnly -or
    $WindowMenuOnly -or $KeyboardMoveOnly -or $AltF10Only -or $AltTabOnly -or $AltF4Only)) {
    throw '-SessionLockBootTest requires -DataDisk and cannot be combined with other smoke modes.'
}
if ($RequireUsbHid -and
        ($RequireMesa -or $RequireLinuxSmoke -or $RequireInput -or
         $RequirePointer -or $AppLaunchOnly -or $KeyboardLayoutOnly -or
         $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or
         $AltF10Only -or $AltTabOnly -or $AltF4Only)) {
    throw '-RequireUsbHid cannot be combined with the selected Wayland smoke modes.'
}
if ($RequireInput -and $RequirePointer) {
    throw '-RequireInput and -RequirePointer are mutually exclusive.'
}
if ($AppLaunchOnly -and ($RequireInput -or $RequirePointer -or $AltF10Only -or $AltTabOnly -or
                         $RequireMesa -or $RequireLinuxSmoke)) {
    throw '-AppLaunchOnly cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($KeyboardLayoutOnly -and ($AppLaunchOnly -or $RequireInput -or $RequirePointer -or
        $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or
        $AltF10Only -or $AltTabOnly -or $AltF4Only -or $RequireMesa -or
        $RequireLinuxSmoke)) {
    throw '-KeyboardLayoutOnly cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($WelcomeResizeOnly -and ($AppLaunchOnly -or $AltF10Only -or $AltTabOnly -or $RequireInput -or
        $RequirePointer -or $RequireMesa -or $RequireLinuxSmoke)) {
    throw '-WelcomeResizeOnly cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($WindowMenuOnly -and ($AppLaunchOnly -or $WelcomeResizeOnly -or
        $KeyboardMoveOnly -or $AltF10Only -or $AltTabOnly -or $RequireInput -or $RequirePointer -or $RequireMesa -or
        $RequireLinuxSmoke)) {
    throw '-WindowMenuOnly cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($KeyboardMoveOnly -and ($AppLaunchOnly -or $WelcomeResizeOnly -or
        $WindowMenuOnly -or $AltF10Only -or $AltTabOnly -or $RequireInput -or $RequirePointer -or
        $RequireMesa -or $RequireLinuxSmoke)) {
    throw '-KeyboardMoveOnly cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($AltF10Only -and ($AppLaunchOnly -or $WelcomeResizeOnly -or
        $WindowMenuOnly -or $KeyboardMoveOnly -or $AltTabOnly -or $RequireInput -or
        $RequirePointer -or $RequireMesa -or $RequireLinuxSmoke)) {
    throw '-AltF10Only cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($AltTabOnly -and ($AppLaunchOnly -or $WelcomeResizeOnly -or
        $WindowMenuOnly -or $KeyboardMoveOnly -or $AltF10Only -or
        $RequireInput -or $RequirePointer -or $RequireMesa -or
        $RequireLinuxSmoke)) {
    throw '-AltTabOnly cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($AltF4Only -and ($AppLaunchOnly -or $WelcomeResizeOnly -or
        $WindowMenuOnly -or $KeyboardMoveOnly -or $AltF10Only -or
        $AltTabOnly -or $RequireInput -or $RequirePointer -or
        $RequireMesa -or $RequireLinuxSmoke)) {
    throw '-AltF4Only cannot be combined with other AArch64 Wayland smoke modes.'
}
if ($VirtioInput -and ($SessionLockBootTest -or $RequireMesa -or
        $RequireLinuxSmoke -or $RequireUsbHid -or $RequireInput -or
        $RequirePointer -or $AppLaunchOnly -or $KeyboardLayoutOnly -or
        $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or
        $AltF10Only -or $AltTabOnly -or $AltF4Only)) {
    throw '-VirtioInput cannot be combined with other AArch64 Wayland smoke modes.'
}
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot
$appCatalogHeader = Join-Path $repoRoot 'kernel/include/abi/os_app_catalog.h'
$generatedAppCatalogHeader = Join-Path $repoRoot `
    'kernel/include/abi/os_app_catalog_generated.h'
$appCatalogBaseCount = @(
    Select-String -LiteralPath $appCatalogHeader `
        -Pattern '^\s+ENTRY\(OS_APP_ENTRY_'
).Count
$packageCountLine = Select-String -LiteralPath $generatedAppCatalogHeader `
    -Pattern '^#define OS_GENERATED_OSAPP_CATALOG_AARCH64_COUNT (\d+)U$' |
    Select-Object -First 1
if (-not $packageCountLine) {
    throw "Could not determine the AArch64 packaged app count from $generatedAppCatalogHeader."
}
$appCatalogCount = $appCatalogBaseCount + [int]$packageCountLine.Matches[0].Groups[1].Value
if ($appCatalogCount -lt 1) {
    throw "Could not determine the built-in app count from $appCatalogHeader."
}
$qemu = if ($env:QEMU) { $env:QEMU } else { 'C:\Program Files\qemu\qemu-system-aarch64.exe' }
$sourceBootRoot = if ([IO.Path]::IsPathRooted($BaseEsp)) {
    [IO.Path]::GetFullPath($BaseEsp)
} else {
    [IO.Path]::GetFullPath((Join-Path $repoRoot $BaseEsp))
}
$stageName = if ($StageLabel) { "aarch64-wayland-$StageLabel-esp" } else { 'aarch64-wayland-qemu-esp' }
$bootRoot = Join-Path $repoRoot "build/$stageName"
if (-not (Test-Path -LiteralPath (Join-Path $sourceBootRoot 'limine.conf') -PathType Leaf)) {
    throw "The base ESP is missing limine.conf: $sourceBootRoot"
}
if ($sourceBootRoot.Equals($bootRoot, [StringComparison]::OrdinalIgnoreCase) -or
    $sourceBootRoot.StartsWith($bootRoot + [IO.Path]::DirectorySeparatorChar,
                               [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The base ESP must be outside the generated staging directory.'
}
if (Test-Path -LiteralPath $bootRoot) {
    $resolvedBootRoot = [IO.Path]::GetFullPath($bootRoot)
    $resolvedBuildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))
    if (-not $resolvedBootRoot.StartsWith(
            $resolvedBuildRoot + [IO.Path]::DirectorySeparatorChar,
            [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to replace staging path outside build/: $resolvedBootRoot"
    }
    Remove-Item -LiteralPath $resolvedBootRoot -Recurse -Force
}
New-Item -ItemType Directory -Path $bootRoot | Out-Null
Get-ChildItem -LiteralPath $sourceBootRoot -Force |
    Copy-Item -Destination $bootRoot -Recurse -Force
$builtWaylandCompositor = Join-Path $repoRoot `
    'build/aarch64/os-wayland-framebuffer-demo.elf'
$builtWaylandWelcome = Join-Path $repoRoot `
    'build/aarch64/os-wayland-welcome.elf'
$builtWaylandInputMethod = Join-Path $repoRoot `
    'build/aarch64/os-wayland-input-method.elf'
if ($CompositorImage) { $builtWaylandCompositor = [IO.Path]::GetFullPath($CompositorImage) }
if ($WelcomeImage) { $builtWaylandWelcome = [IO.Path]::GetFullPath($WelcomeImage) }
if ($KernelImage) {
    if (-not (Test-Path -LiteralPath $KernelImage -PathType Leaf)) { throw 'Kernel image not found.' }
    Copy-Item -LiteralPath $KernelImage -Destination (Join-Path $bootRoot 'kernel.elf') -Force
}
if ($NvmeDriverImage) {
    if (-not (Test-Path -LiteralPath $NvmeDriverImage -PathType Leaf)) { throw 'NVMe driver image not found.' }
    Copy-Item -LiteralPath $NvmeDriverImage -Destination (Join-Path $bootRoot 'nvme-block-aarch64.elf') -Force
}
if ($LinuxSmokeImage) {
    if (-not (Test-Path -LiteralPath $LinuxSmokeImage -PathType Leaf)) { throw 'Linux smoke image not found.' }
    Copy-Item -LiteralPath $LinuxSmokeImage -Destination (Join-Path $bootRoot 'mlibc-aarch64-dynamic-smoke.elf') -Force
}
if ((Test-Path -LiteralPath $builtWaylandCompositor -PathType Leaf) -and
    (Test-Path -LiteralPath $builtWaylandWelcome -PathType Leaf)) {
    Copy-Item -LiteralPath $builtWaylandCompositor `
        -Destination (Join-Path $bootRoot 'os-wayland-framebuffer-demo.elf') -Force
    Copy-Item -LiteralPath $builtWaylandCompositor `
        -Destination (Join-Path $bootRoot 'os-wayland-compositor.elf') -Force
    Copy-Item -LiteralPath $builtWaylandWelcome `
        -Destination (Join-Path $bootRoot 'os-wayland-welcome.elf') -Force
    if (Test-Path -LiteralPath $builtWaylandInputMethod -PathType Leaf) {
        Copy-Item -LiteralPath $builtWaylandInputMethod `
            -Destination (Join-Path $bootRoot 'os-wayland-input-method.elf') -Force
    }
    Write-Output 'Staged current AArch64 Wayland compositor and Welcome build outputs.'
}
if ($VirtioInput) {
    & 'scripts/build-virtio-input-driver.ps1' -Architecture 'aarch64'
    if ($LASTEXITCODE) { throw 'Could not build the opt-in AArch64 VirtIO-input pointer driver.' }
    foreach ($artifact in @(
        @{ Source = 'build/virtio-input-aarch64/virtio-input-pointer.elf'; File = 'driver-virtio-input-pointer.elf' },
        @{ Source = 'build/virtio-input-aarch64/virtio-input-pointer.manifest'; File = 'driver-virtio-input-pointer.manifest' }
    )) {
        if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
            throw "VirtIO-input build did not produce $($artifact.Source)."
        }
        Copy-Item -LiteralPath $artifact.Source `
            -Destination (Join-Path $bootRoot $artifact.File) -Force
    }
}
$aarch64CherryUsbEnabled = $RequireUsbHid -or (Select-String -LiteralPath `
    (Join-Path $bootRoot 'limine.conf') `
    -Pattern '^\s*module_string:\s*manifest:driver:cherryusb-host-aarch64\s*$' `
    -Quiet)
if ($RequireUsbHid) {
    foreach ($requiredUsbModule in @(
        (Join-Path $bootRoot 'driver-cherryusb-host-aarch64.elf'),
        (Join-Path $bootRoot 'driver-cherryusb-host-aarch64.manifest'))) {
        if (-not (Test-Path -LiteralPath $requiredUsbModule -PathType Leaf)) {
            throw "AArch64 USB HID module is missing: $requiredUsbModule; build with OS_AARCH64_CHERRYUSB=1."
        }
    }
}
$runtimeDtb = Join-Path $repoRoot 'build/aarch64-wayland-qemu-virt.dtb'
$runtimeDtbArgs = @(
    '-machine', "virt,gic-version=2,iommu=smmuv3,dumpdtb=$runtimeDtb",
    '-cpu', 'cortex-a72', '-m', '512', '-smp', $CpuCount.ToString(),
    '-netdev', 'user,id=net0', '-device', 'virtio-net-device,netdev=net0',
    '-display', 'none', '-nodefaults', '-chardev', 'null,id=uart0',
    '-serial', 'chardev:uart0', '-chardev', 'msmouse,id=waylandmouse',
    '-serial', 'chardev:waylandmouse')
if ($aarch64CherryUsbEnabled) {
    $runtimeDtbArgs += @(
        '-device', 'pcie-root-port,id=cherryusb-pcie,bus=pcie.0,addr=0x2,chassis=2,slot=0x2',
        '-device', 'usb-ehci,id=cherryusb-ehci,bus=cherryusb-pcie')
}
& $qemu @runtimeDtbArgs
if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $runtimeDtb -PathType Leaf)) {
    throw 'Could not generate the AArch64 QEMU DTB for the configured serial devices.'
}
Copy-Item -LiteralPath $runtimeDtb `
    -Destination (Join-Path $bootRoot 'virt.dtb') -Force
$configLines = @((Get-Content -LiteralPath (Join-Path $bootRoot 'limine.conf')) |
    ForEach-Object { $_ -replace '#[0-9a-fA-F]{128}', '' })
$skipLines = [Collections.Generic.HashSet[int]]::new()
for ($i = 0; $i -lt $configLines.Count; $i++) {
    if (-not ($SessionLockBootTest -or $AppLaunchOnly -or $KeyboardLayoutOnly -or $WelcomeResizeOnly -or $WindowMenuOnly -or
              $KeyboardMoveOnly -or $AltF10Only -or $AltTabOnly -or
              $AltF4Only) -and
        $configLines[$i] -match '^\s*module_string:\s*user:os-wayland-compositor\s*$') {
        if ($i -eq 0 -or $configLines[$i - 1] -notmatch '^\s*module_path:') {
            throw "Could not pair Wayland compositor module at limine.conf line $($i + 1)."
        }
        [void]$skipLines.Add($i - 1)
        [void]$skipLines.Add($i)
    }
}
$templateLines = for ($i = 0; $i -lt $configLines.Count; $i++) {
    if (-not $skipLines.Contains($i)) { $configLines[$i] }
}
if ($RequireInput) {
    $templateLines += @(
        'module_path: boot():/os-wayland-framebuffer-demo.elf',
        'module_string: user:os-wayland-input-smoke')
}
if ($RequireUsbHid) {
    $templateLines += @(
        'module_path: boot():/os-wayland-framebuffer-demo.elf',
        'module_string: user:os-wayland-usb-hid-smoke')
}
if ($RequireUsbHid) {
    $templateLines += @(
        'module_path: boot():/driver-cherryusb-host-aarch64.elf',
        'module_string: driver:cherryusb-host-aarch64',
        'module_path: boot():/driver-cherryusb-host-aarch64.manifest',
        'module_string: manifest:driver:cherryusb-host-aarch64')
}
if ($RequirePointer) {
    $templateLines += @(
        'module_path: boot():/os-wayland-framebuffer-demo.elf',
        'module_string: user:os-wayland-pointer-smoke')
}
if ($VirtioInput) {
    if ($templateLines -notcontains 'module_string: user:os-wayland-demo') {
        $templateLines += 'module_path: boot():/os-wayland-framebuffer-demo.elf'
        $templateLines += 'module_string: user:os-wayland-demo'
    }
    foreach ($module in @(
        @{ Path = 'boot():/driver-virtio-input-pointer.elf'; Id = 'driver:virtio-input-pointer-aarch64' },
        @{ Path = 'boot():/driver-virtio-input-pointer.manifest'; Id = 'manifest:driver:virtio-input-pointer-aarch64' }
    )) {
        if ($templateLines -notcontains "module_string: $($module.Id)") {
            $templateLines += "module_path: $($module.Path)"
            $templateLines += "module_string: $($module.Id)"
        }
    }
    foreach ($tag in @(
        'user:os-wayland-pointer-smoke',
        'user:os-wayland-virtio-input-smoke'
    )) {
        if ($templateLines -notcontains "module_string: $tag") {
            $templateLines += 'module_path: boot():/os-wayland-framebuffer-demo.elf'
            $templateLines += "module_string: $tag"
        }
    }
}
if ($AppLaunchOnly -or $KeyboardLayoutOnly) {
    $templateLines += @(
        'module_path: boot():/os-wayland-welcome.elf',
        'module_string: user:os-wayland-app-launch-smoke')
}
if (Test-Path -LiteralPath (Join-Path $bootRoot 'os-wayland-welcome.elf') -PathType Leaf) {
    $templateLines += @(
        'module_path: boot():/os-wayland-welcome.elf',
        'module_string: test:wayland-welcome-autostart')
}
if ($AppLaunchOnly) {
    $templateLines += @(
        'module_path: boot():/os-wayland-framebuffer-demo.elf',
        'module_string: user:os-wayland-pointer-settings-smoke')
}
if ($AltTabOnly -or $AltF4Only) {
    $templateLines += @(
        'module_path: boot():/os-wayland-welcome.elf',
        'module_string: user:os-wayland-welcome-dock-secondary')
}
if (Test-Path -LiteralPath (Join-Path $bootRoot 'os-wayland-input-method.elf') `
        -PathType Leaf) {
    $templateLines += @(
        'module_path: boot():/os-wayland-input-method.elf',
        'module_string: user:os-wayland-input-method')
}
$templatePath = Join-Path $repoRoot 'build/aarch64-wayland-qemu-limine.template'
$mouseMarker = Join-Path $bootRoot 'aux-pl011-mouse.marker'
[IO.File]::WriteAllBytes($mouseMarker, [byte[]](0x41, 0x55, 0x58, 0x4D, 0x53, 0x4D, 0x31))
# Legacy Settings acceptance (same tab/arrow/keyboard flow as x86-64) uses
# the compact layout. Normal AArch64 images do not carry this marker.
if (($AppLaunchOnly -or $KeyboardLayoutOnly) -and
    $templateLines -notcontains 'module_string: test:settings-compact-ui') {
    $settingsMarker = Join-Path $bootRoot 'settings-compact-ui.marker'
    [IO.File]::WriteAllBytes($settingsMarker,
        [byte[]](0x53,0x45,0x54,0x54,0x49,0x4E,0x47,0x53,0x2D,0x43,0x4F,0x4D,0x50,0x41,0x43,0x54,0x0A))
    $templateLines += 'module_path: boot():/settings-compact-ui.marker'
    $templateLines += 'module_string: test:settings-compact-ui'
}
# The AArch64 app-launch and keyboard-layout smokes map the whole catalog,
# including File Manager. Keep their legacy compact File Manager geometry and
# markers unchanged; normal AArch64 images and launches use the modern default.
if (($AppLaunchOnly -or $KeyboardLayoutOnly) -and
    $templateLines -notcontains 'module_string: test:file-manager-compact-ui') {
    $fileManagerMarker = Join-Path $bootRoot 'file-manager-compact-ui.marker'
    [IO.File]::WriteAllBytes($fileManagerMarker,
        [byte[]](0x46,0x49,0x4C,0x45,0x2D,0x4D,0x41,0x4E,0x41,0x47,0x45,0x52,
                 0x2D,0x43,0x4F,0x4D,0x50,0x41,0x43,0x54,0x0A))
    $templateLines += 'module_path: boot():/file-manager-compact-ui.marker'
    $templateLines += 'module_string: test:file-manager-compact-ui'
}
# The AArch64 app-launch and keyboard-layout smokes drive the legacy
# four-column launcher grid with Down/Right keys. Keep that geometry on those
# test-only images; ordinary AArch64 images use the default Windows-style Start
# menu.
if (($AppLaunchOnly -or $KeyboardLayoutOnly) -and
    $templateLines -notcontains 'module_string: test:start-menu-legacy') {
    $startMenuMarker = Join-Path $bootRoot 'start-menu-legacy.marker'
    [IO.File]::WriteAllBytes($startMenuMarker,
        [byte[]](0x53,0x54,0x41,0x52,0x54,0x2D,0x4D,0x45,0x4E,0x55,0x2D,
                 0x4C,0x45,0x47,0x41,0x43,0x59,0x0A))
    $templateLines += 'module_path: boot():/start-menu-legacy.marker'
    $templateLines += 'module_string: test:start-menu-legacy'
}
$templateLines += @(
    'module_path: boot():/aux-pl011-mouse.marker',
    'module_string: input:aux-pl011-mouse')
Set-Content -LiteralPath $templatePath -Value $templateLines -Encoding ascii
& node 'scripts/make-limine-config.js' $templatePath $bootRoot `
    (Join-Path $bootRoot 'limine.conf')
if ($LASTEXITCODE) {
    throw 'Could not generate the AArch64 Wayland QEMU test configuration.'
}
& node 'scripts/verify-limine-config.js' $bootRoot
if ($LASTEXITCODE) {
    throw 'AArch64 ESP Limine paths are stale; rebuild hashes before QEMU acceptance.'
}
$firmware = if ($env:OVMF) { $env:OVMF } else { 'C:\Program Files\qemu\share\edk2-aarch64-code.fd' }
$log = if ($WelcomeResizeOnly) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-welcome-resize.log'
} elseif ($WindowMenuOnly) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-window-menu.log'
} elseif ($KeyboardMoveOnly) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-keyboard-move.log'
} elseif ($AltF10Only) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-alt-f10.log'
} elseif ($AltTabOnly) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-alt-tab.log'
} elseif ($KeyboardLayoutOnly) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-keyboard-layout.log'
} elseif ($AltF4Only) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-alt-f4.log'
} elseif ($VirtioInput) {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland-virtio-input.log'
} else {
    Join-Path $repoRoot 'build/qemu-aarch64-wayland.log'
}
# Keep named runs independent of the default serial log.
if ($StageLabel) {
    $log = Join-Path $repoRoot "build/qemu-aarch64-wayland-$StageLabel.log"
}
$serialPort = 0
if ($RequireInput -or $RequireUsbHid -or $RequirePointer -or $VirtioInput -or $AppLaunchOnly -or $KeyboardLayoutOnly -or
    $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or
    $AltF10Only -or $AltTabOnly -or $AltF4Only) {
    $portProbe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $portProbe.Start()
    $serialPort = ([Net.IPEndPoint]$portProbe.LocalEndpoint).Port
    $portProbe.Stop()
}
$qmpPort = 0
$usbHidVncDisplay = -1
if ($RequireUsbHid -or $VirtioInput) {
    $qmpProbe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $qmpProbe.Start()
    $qmpPort = ([Net.IPEndPoint]$qmpProbe.LocalEndpoint).Port
    $qmpProbe.Stop()
}
if ($RequireUsbHid) {
    for ($candidate = 99; $candidate -ge 0; $candidate--) {
        $vncProbe = [Net.Sockets.TcpListener]::new(
            [Net.IPAddress]::Loopback, 5900 + $candidate)
        try {
            $vncProbe.Start()
            $vncProbe.Stop()
            $usbHidVncDisplay = $candidate
            break
        } catch {
            try { $vncProbe.Stop() } catch { }
        }
    }
    if ($usbHidVncDisplay -lt 0) {
        throw 'No loopback VNC display port is available for USB HID acceptance.'
    }
}
$mousePort = 0
if ($RequirePointer -or $WindowMenuOnly -or $AppLaunchOnly) {
    $mouseProbe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $mouseProbe.Start()
    $mousePort = ([Net.IPEndPoint]$mouseProbe.LocalEndpoint).Port
    $mouseProbe.Stop()
}
$arguments = @(
    '-machine', 'virt,gic-version=2,iommu=smmuv3', '-cpu', 'cortex-a72', '-m', $MemoryMiB.ToString(), '-smp', $CpuCount.ToString(),
    '-device', 'ramfb,id=video0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
    '-drive', "format=raw,file=fat:rw:$bootRoot",
    '-netdev', 'user,id=net0', '-device', 'virtio-net-device,netdev=net0',
    '-monitor', 'none',
    '-no-reboot', '-no-shutdown')
if ($DataDisk) {
    $dataDiskPath = [IO.Path]::GetFullPath($DataDisk)
    if (-not (Test-Path -LiteralPath $dataDiskPath -PathType Leaf)) {
        throw "Data disk does not exist: $dataDiskPath"
    }
    foreach ($bootDisk in @('esp/boot-ext2.img', 'build/ext2-demo.img', 'build/ext4-journal-demo.img')) {
        if ($dataDiskPath.Equals([IO.Path]::GetFullPath($bootDisk), [StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing to attach a boot/test filesystem as /data: $dataDiskPath"
        }
    }
    $arguments += @(
        '-device', 'pcie-root-port,id=osdata-pcie,bus=pcie.0,addr=0x3,chassis=3,slot=3',
        '-drive', "if=none,id=osdata,format=raw,file=$dataDiskPath",
        '-device', 'nvme,drive=osdata,serial=OSDATA0001,bus=osdata-pcie')
}
if ($RequireUsbHid) {
    # QEMU's usb-kbd input handler must be bound to an active display console
    # for QMP input-send-event to produce USB HID reports in a headless run.
    $arguments += @('-display', "vnc=127.0.0.1:$usbHidVncDisplay")
} else {
    $arguments += @('-display', 'none')
}
if ($aarch64CherryUsbEnabled) {
    $arguments += @(
        '-device', 'pcie-root-port,id=cherryusb-pcie,bus=pcie.0,addr=0x2,chassis=2,slot=0x2',
        '-device', 'usb-ehci,id=cherryusb-ehci,bus=cherryusb-pcie')
    if (-not $VirtioInput) {
        $arguments += @(
            '-device', 'usb-kbd,bus=cherryusb-ehci.0,display=video0',
            '-device', 'usb-mouse,bus=cherryusb-ehci.0')
    }
}
if ($RequireUsbHid) {
    $arguments += @('-qmp', "tcp:127.0.0.1:$qmpPort,server=on,wait=off")
}
if ($VirtioInput) {
    $arguments += @(
        '-qmp', "tcp:127.0.0.1:$qmpPort,server=on,wait=off",
        '-device', 'pcie-root-port,id=virtioinput-pcie,bus=pcie.0,addr=0x4,chassis=4,slot=4',
        '-device', 'virtio-mouse-pci,bus=virtioinput-pcie,iommu_platform=on,vectors=0,disable-legacy=on')
}
if ($env:OS_QEMU_TRACE_EVENTS) {
    $traceFile = Join-Path $repoRoot 'build/qemu-aarch64-wayland.trace'
    $arguments += @('-trace', "events=$($env:OS_QEMU_TRACE_EVENTS),file=$traceFile")
}
if ($RequireInput -or $RequireUsbHid -or $RequirePointer -or $VirtioInput -or $AppLaunchOnly -or $KeyboardLayoutOnly -or
    $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or
    $AltF10Only -or $AltTabOnly -or $AltF4Only) {
    $arguments += @(
        '-chardev', "socket,id=uart0,host=127.0.0.1,port=$serialPort,server=on,wait=on,logfile=$log,logappend=off",
        '-serial', 'chardev:uart0')
} else {
    $arguments += @('-serial', "file:$log")
}
if ($RequirePointer -or $WindowMenuOnly -or $AppLaunchOnly) {
    $arguments += @(
        '-chardev', "socket,id=waylandmouse,host=127.0.0.1,port=$mousePort,server=on,wait=off",
        '-serial', 'chardev:waylandmouse')
} elseif ($VirtioInput) {
    # Pointer events come through the VirtIO-input device and QMP; keep the
    # second PL011 topology identical to the generated DTB without registering
    # a competing QEMU msmouse input handler.
    $arguments += @(
        '-chardev', 'null,id=waylandmouse',
        '-serial', 'chardev:waylandmouse')
} else {
    $arguments += @(
        '-chardev', 'msmouse,id=waylandmouse',
        '-serial', 'chardev:waylandmouse')
}
$quoted = foreach ($argument in $arguments) {
    if ($argument -notmatch '[\s"]') { $argument; continue }
    '"' + ($argument -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.WorkingDirectory = $repoRoot
$start.Arguments = $quoted -join ' '
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
$start.RedirectStandardError = $true
$stderrLog = [IO.Path]::ChangeExtension($log, '.stderr.log')
Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $stderrLog -Force -ErrorAction SilentlyContinue
$process = [Diagnostics.Process]::Start($start)
# Drain stderr immediately so a QEMU startup error cannot block on the pipe
# and remains available after the guest run fails.
$stderrTask = $process.StandardError.ReadToEndAsync()
$serialClient = $null
$serialStream = $null
function Send-Aarch64QmpEvents([int]$port, $events, [string]$commandId,
                               [string]$Device = 'video0') {
    $client = [Net.Sockets.TcpClient]::new()
    $reader = $null
    $writer = $null
    try {
        $client.ReceiveTimeout = 4000
        $client.SendTimeout = 4000
        $client.Connect([Net.IPAddress]::Loopback, $port)
        $stream = $client.GetStream()
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $false, 1024, $true)
        $writer = [IO.StreamWriter]::new($stream, [Text.Encoding]::UTF8, 1024, $true)
        $writer.NewLine = "`r`n"
        $writer.AutoFlush = $true
        if (-not $reader.ReadLine()) { throw 'AArch64 QMP greeting was empty.' }
        $writer.WriteLine('{"execute":"qmp_capabilities","id":"caps"}')
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne 'caps'))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "AArch64 QMP capability negotiation failed: $reply"
        }
        $arguments = @{ events = $events }
        if ($Device) { $arguments.device = $Device }
        $request = @{ execute = 'input-send-event'; arguments = $arguments;
            id = $commandId } |
            ConvertTo-Json -Compress -Depth 8
        $writer.WriteLine($request)
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne $commandId))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "AArch64 QMP input injection failed: $reply"
        }
    } finally {
        if ($writer) { $writer.Dispose() }
        if ($reader) { $reader.Dispose() }
        $client.Dispose()
    }
}
function Send-Aarch64QmpKeyTap([int]$port, [string]$qcode, [string]$label) {
    Send-Aarch64QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-down"
    Start-Sleep -Milliseconds 100
    Send-Aarch64QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-up"
    Start-Sleep -Milliseconds 100
}
function Send-Aarch64QmpComposeSmoke([int]$port) {
    Send-Aarch64QmpKeyTap $port 'compose' 'text-compose-start'
    Send-Aarch64QmpKeyTap $port 'apostrophe' 'text-compose-acute'
    Send-Aarch64QmpKeyTap $port 'e' 'text-compose-e'
    Write-Output 'QMP injected Compose, apostrophe, and E for the AArch64 text-input smoke.'
}
function Send-Aarch64QmpUsbKeyboardTap([int]$port) {
    Send-Aarch64QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'a' } } }
    ) 'usb-hid-key-down'
    # Keep the emulated key down long enough for an OS that is still
    # enumerating the HID interface to receive at least one interrupt report.
    Start-Sleep -Milliseconds 2200
    Send-Aarch64QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'a' } } }
    ) 'usb-hid-key-up'
    Write-Output 'QMP injected an A press/release through the AArch64 USB keyboard.'
}
function Send-Aarch64QmpUsbMouseTap([int]$port) {
    Send-Aarch64QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 96 } }
        @{ type = 'rel'; data = @{ axis = 'y'; value = -96 } }
    ) 'usb-hid-mouse-motion'
    Start-Sleep -Milliseconds 300
    foreach ($button in @('left', 'right', 'middle', 'side', 'extra')) {
        Send-Aarch64QmpEvents $port @(
            @{ type = 'btn'; data = @{ button = $button; down = $true } }
        ) "usb-hid-mouse-$button-down"
        Start-Sleep -Milliseconds 180
        Send-Aarch64QmpEvents $port @(
            @{ type = 'btn'; data = @{ button = $button; down = $false } }
        ) "usb-hid-mouse-$button-up"
        Start-Sleep -Milliseconds 140
    }
    foreach ($wheel in @('wheel-up', 'wheel-down')) {
        Send-Aarch64QmpEvents $port @(
            @{ type = 'btn'; data = @{ button = $wheel; down = $true } }
        ) "usb-hid-mouse-$wheel-down"
        Start-Sleep -Milliseconds 160
        Send-Aarch64QmpEvents $port @(
            @{ type = 'btn'; data = @{ button = $wheel; down = $false } }
        ) "usb-hid-mouse-$wheel-up"
        Start-Sleep -Milliseconds 160
    }
    Write-Output 'QMP injected motion, left/right/middle/side/extra clicks, and wheel up/down through the AArch64 USB mouse.'
}
function Send-Aarch64QmpVirtioMouseSmoke([int]$port) {
    # The VirtIO-input mouse handler is unbound to a display console; omit
    # QMP's device routing so the active handler receives the events.
    Send-Aarch64QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 120 } }
        @{ type = 'rel'; data = @{ axis = 'y'; value = 90 } }
    ) 'virtio-input-mouse-motion' ''
    Start-Sleep -Milliseconds 300
    Send-Aarch64QmpEvents $port @(
        @{ type = 'btn'; data = @{ button = 'left'; down = $true } }
    ) 'virtio-input-left-down' ''
    Start-Sleep -Milliseconds 200
    Send-Aarch64QmpEvents $port @(
        @{ type = 'btn'; data = @{ button = 'left'; down = $false } }
    ) 'virtio-input-left-up' ''
    Write-Output 'QMP injected relative motion and a left click through the AArch64 VirtIO-input mouse.'
}
function Send-Aarch64QmpVirtioWheelSmoke([int]$port) {
    foreach ($wheel in @('wheel-up', 'wheel-down')) {
        Send-Aarch64QmpEvents $port @(
            @{ type = 'btn'; data = @{ button = $wheel; down = $true } }
        ) "virtio-input-$wheel-down" ''
        Start-Sleep -Milliseconds 200
        Send-Aarch64QmpEvents $port @(
            @{ type = 'btn'; data = @{ button = $wheel; down = $false } }
        ) "virtio-input-$wheel-up" ''
        Start-Sleep -Milliseconds 200
    }
    Write-Output 'QMP injected vertical wheel up/down through the AArch64 VirtIO-input mouse.'
}
function Send-AuxSerialMouseSmoke([int]$port) {
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.Connect([Net.IPAddress]::Loopback, $port)
        $stream = $client.GetStream()
        foreach ($packet in @(
            [byte[]]@(0x45, 0x38, 0x1A),
            [byte[]]@(0x45, 0x00, 0x00),
            [byte[]]@(0x45, 0x00, 0x00),
            [byte[]]@(0x40, 0x01, 0x01),
            [byte[]]@(0x60, 0x00, 0x00),
            [byte[]]@(0x40, 0x00, 0x00))) {
            $stream.Write($packet, 0, $packet.Length)
            $stream.Flush()
            Start-Sleep -Milliseconds 250
        }
        Write-Output 'Sent Microsoft serial mouse packets to the auxiliary PL011.'
    } finally {
        $client.Dispose()
    }
}
function New-AuxSerialMousePacket([int]$dx, [int]$dy,
                                 [bool]$leftDown = $false) {
    if ($dx -lt -128 -or $dx -gt 127 -or $dy -lt -128 -or $dy -gt 127) {
        throw 'Microsoft serial mouse packet delta must fit in a signed byte.'
    }
    $xByte = $dx -band 0xFF
    $yByte = $dy -band 0xFF
    $header = 0x40 -bor (($xByte -shr 6) -band 0x03) -bor `
        ((($yByte -shr 6) -band 0x03) -shl 2)
    if ($leftDown) { $header = $header -bor 0x20 }
    return [byte[]]@($header, ($xByte -band 0x3F), ($yByte -band 0x3F))
}
function Send-AuxSerialMouseMotion([int]$port, [int]$dx, [int]$dy,
                                   [bool]$leftDown = $false) {
    $totalDx = $dx
    $totalDy = $dy
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.Connect('127.0.0.1', $port)
        $stream = $client.GetStream()
        $sentPacket = $false
        while ($dx -ne 0 -or $dy -ne 0) {
            $stepX = [Math]::Max(-127, [Math]::Min(127, $dx))
            $stepY = [Math]::Max(-127, [Math]::Min(127, $dy))
            [byte[]]$packet = New-AuxSerialMousePacket $stepX $stepY $leftDown
            $stream.Write($packet, 0, $packet.Length)
            $stream.Flush()
            $dx -= $stepX
            $dy -= $stepY
            $sentPacket = $true
            Start-Sleep -Milliseconds 80
        }
        if (-not $sentPacket) {
            [byte[]]$packet = New-AuxSerialMousePacket 0 0 $leftDown
            $stream.Write($packet, 0, $packet.Length)
            $stream.Flush()
        }
        Start-Sleep -Milliseconds 120
        Write-Output "Injected auxiliary mouse delta=$totalDx,$totalDy button=$leftDown."
    } finally {
        $client.Dispose()
    }
}
function Send-AuxSerialDockClick([int]$port, [int]$pointerX,
                                [int]$pointerY, [int]$screenWidth,
                                [int]$screenHeight) {
    if ($screenWidth -le 0 -or $screenHeight -le 0) {
        throw 'AArch64 Dock click requires a nonempty output.'
    }
    $left = if ($screenWidth -ge 120) { 58 } elseif ($screenWidth -ge 48) { 32 } else { $screenWidth }
    $available = if ($screenWidth -gt ($left + 8)) {
        $screenWidth - $left - 8
    } else { 0 }
    if ($available -le 0) { throw 'AArch64 Dock has no button area.' }
    $buttonWidth = [Math]::Min(144, $available)
    $startX = $left + [int][Math]::Truncate(
        [Math]::Max(0, $available - $buttonWidth) / 2)
    $targetX = $startX + [int][Math]::Truncate($buttonWidth / 2)
    $barHeight = if ($screenHeight -lt 120) {
        if ($screenHeight -lt 32) { $screenHeight } else { 28 }
    } elseif ($screenHeight -lt 240) { 36 } else { 48 }
    $targetY = $screenHeight - [int][Math]::Truncate($barHeight / 2)
    $dx = $targetX - $pointerX
    $dy = $targetY - $pointerY
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.Connect('127.0.0.1', $port)
        $stream = $client.GetStream()
        while ($dx -ne 0 -or $dy -ne 0) {
            $stepX = [Math]::Max(-127, [Math]::Min(127, $dx))
            $stepY = [Math]::Max(-127, [Math]::Min(127, $dy))
            [byte[]]$packet = New-AuxSerialMousePacket $stepX $stepY $false
            $stream.Write($packet, 0, $packet.Length)
            $stream.Flush()
            $dx -= $stepX
            $dy -= $stepY
            Start-Sleep -Milliseconds 80
        }
        Start-Sleep -Milliseconds 160
        [byte[]]$press = New-AuxSerialMousePacket 0 0 $true
        $stream.Write($press, 0, $press.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 180
        [byte[]]$release = New-AuxSerialMousePacket 0 0 $false
        $stream.Write($release, 0, $release.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 200
        Write-Output "Injected auxiliary PL011 Dock click at $targetX,$targetY."
    } finally {
        $client.Dispose()
    }
}
function Send-SerialDockLauncherKeyboardSmoke([IO.Stream]$stream) {
    [byte[]]$keys = @(
        0x1B, 0x20,
        0x1B, 0x5B, 0x42,
        0x1B, 0x5B, 0x42,
        0x0D
    )
    $stream.Write($keys, 0, $keys.Length)
    $stream.Flush()
    Write-Output 'Injected PL011 Alt+Space, two Down arrows, and Enter.'
}
function Send-SerialDockLauncherEscapeSmoke([IO.Stream]$stream) {
    [byte[]]$open = @(0x1B, 0x20)
    $stream.Write($open, 0, $open.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 200
    [byte[]]$escape = @(0x1B)
    $stream.Write($escape, 0, $escape.Length)
    $stream.Flush()
    Write-Output 'Injected PL011 Alt+Space followed by standalone Escape.'
    Start-Sleep -Milliseconds 200
}
function Send-SerialClipboardProviderInput([IO.Stream]$stream) {
    [byte[]]$key = @(0x74)
    $stream.Write($key, 0, $key.Length)
    $stream.Flush()
    Write-Output 'Injected PL011 input to publish Clipboard Example text.'
}
function Send-SerialDockLauncherGridSmoke([IO.Stream]$stream, [int]$row,
                                          [string]$label) {
    # With an empty filter the launcher uses its 4-column app grid and starts
    # with hover row -1: Down selects row 0 and each Right advances one row.
    # Arrow keys are layout-independent, which matters because the Settings
    # smoke switches the compositor to Dvorak before the last launch.
    if ($row -lt 0 -or $row -ge $appCatalogCount) {
        throw "AArch64 Dock launcher row $row is outside the catalog."
    }
    [byte[]]$open = @(0x1B, 0x20)
    [byte[]]$down = @(0x1B, 0x5B, 0x42)
    [byte[]]$right = @(0x1B, 0x5B, 0x43)
    [byte[]]$enter = @(0x0D)
    $stream.Write($open, 0, $open.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 250
    $stream.Write($down, 0, $down.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    for ($step = 0; $step -lt $row; ++$step) {
        $stream.Write($right, 0, $right.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 100
    }
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Write-Output "Injected PL011 Alt+Space, Down, $row Right key(s), and Enter for Dock launch of $label."
}
function Send-SerialClipboardExampleLaunchSmoke([IO.Stream]$stream) {
    Send-SerialDockLauncherGridSmoke $stream 3 'Clipboard Example'
}
function Send-SerialSettingsWorkspaceSmoke([IO.Stream]$stream) {
    [byte[]]$tab = @(0x09)
    [byte[]]$down = @(0x1B, 0x5B, 0x42)
    [byte[]]$enter = @(0x0D)
    [byte[]]$clearClipboard = @(0x63)
    [byte[]]$clipboardRoundtrip = @(0x74)
    [byte[]]$layoutToggle = @(0x6C)
    [byte[]]$pointerSpeedToggle = @(0x6D)
    # The category list is not the old three-entry layout: category 7 is
    # WINDOW BEHAVIOR (the DESKTOP page with workspace, keyboard and pointer
    # controls) and category 10 is CLIPBOARD (the APPS page with the
    # ext_data_control clear/roundtrip controls). The Settings window starts
    # in the category directory with category 0 selected.
    for ($step = 0; $step -lt 7; ++$step) {
        $stream.Write($tab, 0, $tab.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 100
    }
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 200
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 200
    $stream.Write($down, 0, $down.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 200
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 300
    $stream.Write($layoutToggle, 0, $layoutToggle.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 200
    $stream.Write($pointerSpeedToggle, 0, $pointerSpeedToggle.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 250
    # Two Tabs unwind Settings' controls -> category directory (the same Tab
    # key acts as "back" outside the directory and avoids the lone-ESC serial
    # ambiguity, where an ESC followed too closely by Tab is decoded as
    # Alt+Tab and cycles window focus). Three more Tabs move the selected
    # category from WINDOW BEHAVIOR (7) to CLIPBOARD (10).
    for ($step = 0; $step -lt 5; ++$step) {
        $stream.Write($tab, 0, $tab.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 100
    }
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 200
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 250
    $stream.Write($clearClipboard, 0, $clearClipboard.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 250
    $stream.Write($clipboardRoundtrip, 0, $clipboardRoundtrip.Length)
    $stream.Flush()
    Write-Output 'Injected PL011 Settings navigation: 7xTab, Enter, Enter, Down, Enter, L, M, 5xTab, Enter, Enter, c, and t.'
}
function Send-SerialWelcomeResize([IO.Stream]$stream) {
    [byte[]]$altF8 = @(0x1B, 0x5B, 0x31, 0x39, 0x3B, 0x33, 0x7E)
    $stream.Write($altF8, 0, $altF8.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    [byte[]]$right = @(0x1B, 0x5B, 0x43)
    $stream.Write($right, 0, $right.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    [byte[]]$enter = @(0x0D)
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Write-Output 'Injected PL011 Alt+F8, Right, and Enter for Welcome resize.'
}
function Send-SerialKeyboardMoveSmoke([IO.Stream]$stream) {
    [byte[]]$altF7 = @(0x1B, 0x5B, 0x31, 0x38, 0x3B, 0x33, 0x7E)
    [byte[]]$right = @(0x1B, 0x5B, 0x43)
    [byte[]]$escape = @(0x1B)
    [byte[]]$down = @(0x1B, 0x5B, 0x42)
    [byte[]]$enter = @(0x0D)
    $stream.Write($altF7, 0, $altF7.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    $stream.Write($right, 0, $right.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    $stream.Write($escape, 0, $escape.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 250
    $stream.Write($altF7, 0, $altF7.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    $stream.Write($down, 0, $down.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Write-Output 'Injected PL011 Alt+F7, Right, Escape, then Alt+F7, Down, Enter.'
}
function Send-SerialAltF10Smoke([IO.Stream]$stream) {
    [byte[]]$altF10 = @(0x1B, 0x5B, 0x32, 0x31, 0x3B, 0x33, 0x7E)
    foreach ($toggle in 1..2) {
        $stream.Write($altF10, 0, $altF10.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 700
    }
    Write-Output 'Injected PL011 Alt+F10 twice to maximize and restore Welcome.'
}
function Send-SerialAltTabSmoke([IO.Stream]$stream, [int]$cycles = 3) {
    [byte[]]$altTab = @(0x1B, 0x09)
    for ($cycle = 0; $cycle -lt $cycles; $cycle++) {
        $stream.Write($altTab, 0, $altTab.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 500
    }
    Write-Output "Injected $cycles PL011 Alt+Tab chord(s); each chord releases Alt."
}
function Send-SerialAltF4Smoke([IO.Stream]$stream) {
    [byte[]]$altF4 = @(0x1B, 0x5B, 0x31, 0x3B, 0x33, 0x53)
    $stream.Write($altF4, 0, $altF4.Length)
    $stream.Flush()
    Write-Output 'Injected PL011 xterm Alt+F4 (CSI 1;3S).'
}
function Send-SerialWelcomeWindowMenuAction([IO.Stream]$stream,
                                            [int]$menuRow = 0) {
    [byte[]]$altF3 = @(0x1B, 0x5B, 0x31, 0x33, 0x3B, 0x33, 0x7E)
    $stream.Write($altF3, 0, $altF3.Length)
    $stream.Flush()
    Start-Sleep -Milliseconds 150
    [byte[]]$down = @(0x1B, 0x5B, 0x42)
    for ($index = 0; $index -le $menuRow; $index++) {
        $stream.Write($down, 0, $down.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 150
    }
    [byte[]]$enter = @(0x0D)
    $stream.Write($enter, 0, $enter.Length)
    $stream.Flush()
    Write-Output "Injected PL011 Alt+F3, $($menuRow + 1) Down key(s), and Enter for window menu row $menuRow."
}
function Read-SerialLog([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream)
        try { return $reader.ReadToEnd() }
        finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
try {
    # Keep this list in sync with the uart0 socket setup above: wait=on blocks
    # QEMU startup until one of these clients connects to the PL011 socket.
    if ($RequireInput -or $RequireUsbHid -or $RequirePointer -or $VirtioInput -or $AppLaunchOnly -or $KeyboardLayoutOnly -or
        $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or
        $AltF10Only -or $AltTabOnly -or $AltF4Only) {
        $connectDeadline = [DateTime]::UtcNow.AddSeconds(15)
        $serialConnected = $false
        while ([DateTime]::UtcNow -lt $connectDeadline -and
               -not $serialConnected) {
            $serialClient = [Net.Sockets.TcpClient]::new()
            try {
                $serialClient.Connect('127.0.0.1', $serialPort)
                $serialConnected = $true
            }
            catch {
                $serialClient.Dispose()
                $serialClient = $null
                if ($process.HasExited) {
                    throw "QEMU exited before its PL011 serial socket accepted a client; see $stderrLog."
                }
                Start-Sleep -Milliseconds 100
            }
        }
        if (-not $serialConnected) {
            throw 'Timed out connecting to QEMU PL011 serial socket.'
        }
        $serialStream = $serialClient.GetStream()
    }
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    $waylandPassed = $false
    $mesaPassed = $false
    $linuxSmokePassed = $false
    $keyboardInjected = $false
    $keyboardPassed = $false
    $composeInjected = $false
    $usbHidKeyboardReady = $false
    $usbHidMouseReady = $false
    $usbHidKeyboardEventDelivered = $false
    $usbHidMouseEventDelivered = $false
    $usbHidMouseInjected = $false
    $usbHidMousePassed = $false
    $pointerInjected = $false
    $pointerPassed = $false
    $virtioInputPassed = $false
    $virtioInputPointerInjected = $false
    $virtioInputWheelInjected = $false
    $relativePointerInjected = $false
    $relativePointerPassed = $false
    $pointerConstraintInjected = $false
    $pointerConstraintPassed = $false
    $dragDropStartInjected = $false
    $dragDropMotionInjected = $false
    $dragDropReleaseInjected = $false
    $dragDropRestoreMoveInjected = $false
    $dragDropRestoreInjected = $false
    $dragDropPassed = $false
    $activationPassed = $false
    $clipboardSourceInjected = $false
    $clipboardFocusInjected = $false
    $clipboardFocusClickInjected = $false
    $clipboardRestoreInjected = $false
    $clipboardPassed = $false
    $primarySelectionMoveInjected = $false
    $primarySelectionFocusInjected = $false
    $primarySelectionRestoreMoveInjected = $false
    $primarySelectionRestoreInjected = $false
    $primarySelectionPassed = $false
    $appLaunchPassed = $false
    $welcomeResizeInjected = $false
    $welcomeResizePassed = $false
    $windowMenuInjected = $false
    $windowMenuMaximizePassed = $false
    $windowMenuRestoreInjected = $false
    $windowMenuMinimizeInjected = $false
    $windowMenuDockRestoreInjected = $false
    $windowMenuDockRestorePassed = $false
    $windowMenuPassed = $false
    $keyboardMoveInjected = $false
    $keyboardMoveCancelPassed = $false
    $keyboardMoveCommitPassed = $false
    $keyboardMovePassed = $false
    $altF10Injected = $false
    $altF10MaximizePassed = $false
    $altF10RestorePassed = $false
    $altF10Passed = $false
    $altTabInjected = $false
    $altTabPassed = $false
    $altTabPrimaryFocusBefore = 0
    $altTabSecondaryFocusBefore = 0
    $altF4SwitcherInjected = $false
    $altF4SecondaryFocusBefore = 0
    $altF4Injected = $false
    $altF4Passed = $false
    $dockLauncherKeyboardInjected = $false
    $dockLauncherKeyboardPassed = $false
    $dockLauncherEscapeInjected = $false
    $dockLauncherEscapePassed = $false
    $settingsFocusSwitchInjected = $false
    $settingsWorkspaceInjected = $false
    $settingsWorkspacePassed = $false
    $settingsKeyboardLayoutPassed = $false
    $settingsPointerSpeedPassed = $false
    $settingsPointerMoveInjected = $false
    $settingsPointerMovePassed = $false
    $settingsClipboardPassed = $false
    $clipboardProviderDockInjected = $false
    $clipboardProviderLaunchCountBefore = 0
    $clipboardProviderInstanceId = ''
    $clipboardExampleInputInjected = $false
    $clipboardExampleCrossClientPassed = $false
    $clipboardDockLaunchInjected = $false
    $clipboardDockActivationPassed = $false
    $clipboardDockLaunchCountBefore = 0
    $clipboardDockActivationCountBefore = 0
    $forceQuitInjected = $false
    $forceQuitInstanceId = ''
    $forceQuitAccepted = $false
    $forceQuitDisconnectedClientCount = 0
    $forceQuitClientDisconnected = $false
    $forceQuitSurfaceReclaimed = $false
    $forceQuitPassed = $false
    $settingsFocusChordSentAt = [DateTime]::MinValue
    $settingsFocusEnterSeenAt = [DateTime]::MinValue
    $kernelFailed = $false
    $smpOnlinePassed = $false
    $smpProgressPassed = $false
    $mesaExitAt = $null
    while ([DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 500
        if ($serialStream -and $serialStream.DataAvailable) {
            $serialBytes = New-Object byte[] 4096
            while ($serialStream.DataAvailable) {
                $serialRead = $serialStream.Read($serialBytes, 0,
                                                  $serialBytes.Length)
                if ($serialRead -le 0) { break }
            }
        }
        $text = Read-SerialLog $log
        $onlineCpuMatch = [regex]::Match(
            $text, 'smp: (\d+) AArch64 CPU\(s\) online')
        $smpOnlinePassed = $onlineCpuMatch.Success -and
            [int]$onlineCpuMatch.Groups[1].Value -eq $CpuCount
        $smpProgressPassed = $CpuCount -eq 1 -or
            $text.Contains("smp pinned progress PASS: $CpuCount CPUs")
        $usbHidKeyboardReady = $text.Contains(
            'CherryUSB HID keyboard interface ready')
        $usbHidMouseReady = $text.Contains(
            'CherryUSB HID mouse interface ready')
        $usbHidKeyboardEventDelivered = $text.Contains(
            'CherryUSB HID keyboard input event delivered')
        $usbHidMouseEventDelivered = $text.Contains(
            'CherryUSB HID mouse input event delivered')
        $usbHidMousePassed = $text.Contains(
            'Wayland AArch64 USB mouse enter/motion/click PASS') -and
            $text.Contains(
            'Wayland AArch64 USB mouse 5-button/vertical-wheel PASS')
        $waylandPassed = $text.Contains('Wayland compositor/client PASS:') -and
            $text.Contains('Wayland xdg_wm_base ping/pong and unresponsive timeout PASS') -and
            $text.Contains('Wayland xdg v7 constrained edges + suspended PASS') -and
            $text.Contains('Wayland xdg v5 version-gated states PASS') -and
            $text.Contains('Wayland xdg v6 version-gated states PASS') -and
            $text.Contains('Wayland multi-surface composition/removal and opaque-region commit/blend PASS') -and
            $text.Contains('Wayland wp_viewporter crop/scale/commit PASS') -and
            $text.Contains('Wayland concurrent surface capacity PASS: 24 surfaces') -and
            $text.Contains('Wayland subsurface sync/stack/position PASS') -and
            $text.Contains('Wayland subsurface-derived geometry/hit-test/origin PASS') -and
            $text.Contains('Wayland multi-frame callback order/commit PASS') -and
            $text.Contains('Wayland surface transforms/scales/offsets/output membership PASS') -and
            $text.Contains('Wayland xdg window geometry commit/origin PASS') -and
            $text.Contains('Wayland xdg-decoration negotiation/render/hit-test/commit-destroy PASS') -and
            $text.Contains('Wayland touch decoration close release/cancel PASS') -and
            $text.Contains('Wayland touch decoration move/resize configure PASS') -and
            $text.Contains('Wayland touch Dock launcher/workspace shell PASS') -and
            $text.Contains('Wayland touch Dock launcher row select PASS') -and
            $text.Contains('Wayland touch window-menu maximize/restore PASS') -and
            $text.Contains('Wayland xdg parent grouping/stacking/unmap/destroy PASS') -and
            $text.Contains('Wayland xdg_wm_dialog modal focus/pointer/unset/destroy PASS') -and
            $text.Contains('Wayland xdg_foreign_v2 handle/revoke/cross-client/destroy PASS') -and
            $text.Contains('Wayland wl_data_device_manager per-client source/device quota and slot-reuse PASS') -and
            $text.Contains('Wayland wp_fractional_scale_v1 preferred_scale=120/lifecycle PASS') -and
            $text.Contains('Wayland xdg minimized hide/focus/Alt+Tab-cycle restore PASS') -and
            $text.Contains('Wayland window cycle creation-order traversal PASS')
        if ($AppLaunchOnly -or $KeyboardLayoutOnly -or $WelcomeResizeOnly -or $WindowMenuOnly -or
            $KeyboardMoveOnly -or $AltF10Only -or $AltTabOnly -or $AltF4Only) {
            $waylandPassed = $text.Contains(
                'AArch64: launched persistent Wayland system compositor') -and
                $text.Contains('Wayland welcome: separate client connected')
        }
        if ($SessionLockBootTest) {
            $waylandPassed = $text.Contains('Wayland session restored locked') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0') -and
                $text.Contains('storage: unique OS data partition mounted writable at /data') -and
                (-not $LinuxSmokeImage -or $text.Contains('Session credential unprivileged access PASS'))
        }
        if ($AltTabOnly -or $AltF4Only) {
            $waylandPassed = $waylandPassed -and
                $text.Contains('AArch64: launched secondary Wayland Dock focus client') -and
                $text.Contains('Wayland Dock windows ready: count=2')
        }
        if ($RequirePointer) {
            $waylandPassed = $text.Contains(
                'Wayland AArch64 serial mouse smoke ready')
        }
        if ($VirtioInput) {
            $virtioInputPassed =
                $text.Contains('virtio-input: pointer ready') -and
                $text.Contains('virtio-input: pointer motion delivered') -and
                $text.Contains('virtio-input: pointer button delivered') -and
                $text.Contains('virtio-input: pointer wheel delivered') -and
                $text.Contains('Wayland AArch64 serial mouse enter/motion/click PASS') -and
                $text.Contains('Wayland AArch64 virtio-input vertical-wheel PASS')
            $waylandPassed = $virtioInputPassed
        }
        $mesaPassed = $text.Contains('Mesa EGL 1.5 softpipe rendered and presented')
        if ($text.Contains('AArch64 Mesa process requested exit_group status=0') -and
            -not $mesaExitAt) { $mesaExitAt = [DateTime]::UtcNow }
        $linuxSmokePassed = $text.Contains('AArch64 Linux mmap + FatFs/lwext4 + Null.sys PASS') -and
            $text.Contains('AArch64 Linux execve argv/envp: PASS')
        $keyboardPassed = $text.Contains(
            'Wayland AArch64 UART key press/release PASS') -and
            $text.Contains(
            'Wayland AArch64 text-input v3 keyboard commit_string/done PASS') -and
            (-not $RequireUsbHid -or $text.Contains(
            'Wayland AArch64 text-input v3 Compose acute-e and preedit lifecycle PASS'))
        $pointerPassed = $text.Contains(
            'Wayland AArch64 serial mouse enter/motion/click PASS') -and
            $text.Contains(
            'Wayland AArch64 pointer cursor role/serial/render/hide PASS') -and
            $text.Contains(
            'Wayland AArch64 relative/absolute pointer scaling PASS') -and
            $text.Contains(
            'Wayland AArch64 pointer constraints lock/relative-motion/hint-warp PASS') -and
            $text.Contains('Wayland xdg_wm_base ping/pong and unresponsive timeout PASS') -and
            $text.Contains('Wayland multi-surface composition/removal and opaque-region commit/blend PASS') -and
            $text.Contains('Wayland ext_data_control_v1 unregistered-client global filter PASS') -and
            $text.Contains('Wayland wp_cursor_shape_v1 runtime acceptance PASS') -and
            $text.Contains('Wayland wl_data_device_manager per-client source/device quota and slot-reuse PASS') -and
            $text.Contains('Wayland wp_fractional_scale_v1 preferred_scale=120/lifecycle PASS')
        $dragDropPassed = $text.Contains(
            'Wayland DnD pointer focus restored PASS')
        $activationPassed =
            $text.Contains('Wayland xdg_activation app_id mismatch rejection PASS') -and
            $text.Contains('Wayland xdg_activation delayed map and focus transfer PASS') -and
            $text.Contains('Wayland xdg_activation single-use token replay rejection PASS')
        $clipboardPassed = $text.Contains(
            'Wayland wl_data_device clipboard selection/SCM_RIGHTS transfer/clear PASS')
        $primarySelectionPassed = $text.Contains(
            'Wayland primary selection serial authorization/SCM_RIGHTS transfer/clear PASS')
        $appLaunchPassed = $text.Contains(
            "Welcome: desktop catalog returned $appCatalogCount entries") -and
            $text.Contains('Welcome: application launch smoke PASS') -and
            $text.Contains('Wayland ext_data_control_v1 Settings catalog capability bind/source/device/selection lifecycle PASS') -and
            $text.Contains('Clipboard Example: privileged clipboard-control global withheld PASS') -and
            $text.Contains(
                'app-manager: launched org.os.system.welcome instance') -and
            $text.Contains(
                'app-manager: launched org.os.example.hello instance') -and
            $text.Contains(
                'app-manager: launched org.os.example.clipboard instance') -and
            ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\)')
        if ($AppLaunchOnly -and -not $dockLauncherKeyboardInjected -and
            $text.Contains('Wayland Dock windows ready: count=1')) {
            Send-SerialDockLauncherKeyboardSmoke $serialStream
            $dockLauncherKeyboardInjected = $true
        }
        if ($AppLaunchOnly -and
            $text.Contains('Wayland Dock keyboard activation handled')) {
            $dockLauncherKeyboardPassed = $true
        }
        if ($AppLaunchOnly -and $dockLauncherKeyboardPassed -and
            -not $dockLauncherEscapeInjected) {
            Send-SerialDockLauncherEscapeSmoke $serialStream
            $dockLauncherEscapeInjected = $true
        }
        if ($AppLaunchOnly -and
            $text.Contains('Wayland Dock keyboard dismissal handled')) {
            $dockLauncherEscapePassed = $true
        }
        if ($AppLaunchOnly -and $appLaunchPassed -and
            -not $clipboardProviderDockInjected -and
            $text.Contains('Clipboard Example: unprivileged standard Wayland data device ready') -and
            $text.Contains("Wayland Dock windows ready: count=$($appCatalogCount + 1) ")) {
            # The launch smoke maps one window per catalog app asynchronously.
            # Wait until all of them are mapped, then launch a fresh
            # no-capability Clipboard Example through the Dock. The compositor
            # auto-activates that new window, so it is both topmost and focused
            # when the user-input key is delivered; no pointer click has to race
            # the cascade of overlapping smoke windows. (A multi-packet serial
            # mouse move can be coalesced while the compositor renders a dozen
            # new windows, leaving the click on an unrelated window.)
            $clipboardProviderLaunchCountBefore = [regex]::Matches(
                $text, 'Wayland Dock launched org.os.example.clipboard instance').Count
            Send-SerialClipboardExampleLaunchSmoke $serialStream
            $clipboardProviderDockInjected = $true
        }
        if ($AppLaunchOnly -and $clipboardProviderDockInjected -and
            -not $clipboardExampleInputInjected) {
            $providerLaunches = [regex]::Matches(
                $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)')
            if ($providerLaunches.Count -gt $clipboardProviderLaunchCountBefore) {
                $clipboardProviderInstanceId = $providerLaunches[
                    $providerLaunches.Count - 1].Groups[1].Value
                if ($text -match ("Desktop Session: auto-activated instance {0} window \d+ \(Clipboard Example\)" -f
                        [regex]::Escape($clipboardProviderInstanceId))) {
                    Send-SerialClipboardProviderInput $serialStream
                    $clipboardExampleInputInjected = $true
                }
            }
        }
        if ($AppLaunchOnly -and $clipboardExampleInputInjected) {
            $providerPublished = $text.Contains(
                'Clipboard Example: standard wl_data_device selection offered after user input')
            $providerSent = $text.Contains(
                'Clipboard Example: sent selected text to another client')
            $settingsReceived = $text.Contains(
                'Wayland ext_data_control_v1 Settings received ordinary clipboard data from an unprivileged Linux app PASS')
            $clipboardExampleCrossClientPassed = $providerPublished -and
                $providerSent -and $settingsReceived
        }
        $clipboardReceiveFinished = $text.Contains(
            'Wayland ext_data_control_v1 Settings received ordinary clipboard data from an unprivileged Linux app PASS') -or
            $text.Contains(
                'Wayland ext_data_control_v1 unprivileged clipboard receive FAIL')
        $settingsKeyboardFocused =
            $text.LastIndexOf('Settings keyboard focus entered') -gt
            $text.LastIndexOf('Settings keyboard focus left')
        if ($settingsKeyboardFocused) {
            if ($settingsFocusEnterSeenAt -eq [DateTime]::MinValue) {
                $settingsFocusEnterSeenAt = [DateTime]::UtcNow
            }
        } else {
            $settingsFocusEnterSeenAt = [DateTime]::MinValue
        }
        $settingsKeyboardSettled = $settingsKeyboardFocused -and
            ([DateTime]::UtcNow - $settingsFocusEnterSeenAt).TotalMilliseconds -ge 2000
        if ((($AppLaunchOnly -and $dockLauncherEscapePassed -and
              $clipboardExampleInputInjected -and $clipboardReceiveFinished) -or
             ($KeyboardLayoutOnly -and
              ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\)') -and
              ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(Clipboard Example\)'))) -and
            -not $settingsFocusSwitchInjected) {
            # Find Settings through the real compositor task-switcher cycle.
            # Walk one chord at a time; do not assume where a launched window
            # sits in the cycle, only that the product cycle reaches every
            # window. The settings client reports keyboard focus
            # asynchronously, so wait a settle interval after each chord and
            # require the latest enter/leave event to be an enter before using
            # the settled window for the Settings controls.
            $settingsFocusChordSentAt = [DateTime]::MinValue
            $settingsFocusSwitchInjected = $true
        }
        if (($AppLaunchOnly -or $KeyboardLayoutOnly) -and
            $settingsFocusSwitchInjected -and -not $settingsWorkspaceInjected -and
            -not $settingsKeyboardFocused -and
            ([DateTime]::UtcNow - $settingsFocusChordSentAt).TotalMilliseconds -ge 2500) {
            Send-SerialAltTabSmoke $serialStream 1
            $settingsFocusChordSentAt = [DateTime]::UtcNow
        }
        if ((($AppLaunchOnly -and $dockLauncherEscapePassed) -or
             ($KeyboardLayoutOnly -and $settingsFocusSwitchInjected)) -and
            -not $settingsWorkspaceInjected -and
            $settingsFocusSwitchInjected -and
            $settingsKeyboardSettled -and
            $text.Contains('Settings Desktop: selected window') -and
            ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\)')) {
            Start-Sleep -Milliseconds 300
            Send-SerialSettingsWorkspaceSmoke $serialStream
            $settingsWorkspaceInjected = $true
        }
        if (($AppLaunchOnly -or $KeyboardLayoutOnly) -and $settingsWorkspaceInjected) {
            $settingsKeyboardLayoutPassed =
                $text.Contains('Settings keyboard: layout switch after key release PASS') -and
                $text.Contains('Wayland keyboard layout changed to English (US, Dvorak)') -and
                [regex]::IsMatch($text,
                    'Settings Wayland XKB keymap received: US-Dvorak PASS \(event=([2-9]|[1-9][0-9]+)\)')
            $settingsPointerSpeedPassed =
                $text.Contains('Settings keyboard: changed system pointer speed') -and
                $text.Contains('Wayland pointer speed changed to 125%')
            if ($AppLaunchOnly -and $settingsPointerSpeedPassed -and
                -not $settingsPointerMoveInjected) {
                Send-AuxSerialMouseMotion $mousePort 4 4 $false
                $settingsPointerMoveInjected = $true
            }
            $settingsPointerMovePassed = $text.Contains(
                'Wayland Settings-driven absolute pointer scaling PASS: speed=125 raw=4,4 scaled=5,5')
            $settingsClipboardPassed = $text.Contains(
                'Settings Clipboard: cleared regular and primary selections without serial PASS') -and
                $text.Contains('Wayland ext_data_control_v1 regular/primary source transfer/receive/clear PASS')
            $movedWindow = [regex]::Match(
                $text, 'Desktop Session: moved window (\d+) from workspace 1 to 2')
            if ($movedWindow.Success -and
                $text.Contains('Settings keyboard: window selection moved next') -and
                $text.Contains('Settings keyboard: move selected window to next workspace')) {
                $movedWindowId = $movedWindow.Groups[1].Value
                foreach ($selection in [regex]::Matches(
                    $text, 'Settings Desktop: selected window (\d+) workspace 2')) {
                    if ($selection.Groups[1].Value -eq $movedWindowId) {
                        $settingsWorkspacePassed = $true
                        break
                    }
                }
            }
        }
        if ($AppLaunchOnly -and $settingsWorkspacePassed -and
            $settingsClipboardPassed -and -not $clipboardDockLaunchInjected) {
            $clipboardDockLaunchCountBefore = [regex]::Matches(
                $text, 'Wayland Dock launched org.os.example.clipboard instance').Count
            $clipboardDockActivationCountBefore = [regex]::Matches(
                $text, 'Desktop Session: auto-activated instance \d+ window \d+ \(Clipboard Example\)').Count
            Send-SerialClipboardExampleLaunchSmoke $serialStream
            $clipboardDockLaunchInjected = $true
        }
        if ($AppLaunchOnly -and $clipboardDockLaunchInjected) {
            $clipboardDockLaunchCount = [regex]::Matches(
                $text, 'Wayland Dock launched org.os.example.clipboard instance').Count
            $clipboardDockActivationCount = [regex]::Matches(
                $text, 'Desktop Session: auto-activated instance \d+ window \d+ \(Clipboard Example\)').Count
            $clipboardDockActivationPassed =
                $clipboardDockLaunchCount -gt $clipboardDockLaunchCountBefore -and
                $clipboardDockActivationCount -gt $clipboardDockActivationCountBefore
        }
        if ($AppLaunchOnly -and $clipboardDockActivationPassed -and
            -not $forceQuitInjected) {
            $clipboardLaunches = [regex]::Matches(
                $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)')
            if ($clipboardLaunches.Count -gt $clipboardDockLaunchCountBefore) {
                $forceQuitInstanceId = $clipboardLaunches[
                    $clipboardLaunches.Count - 1].Groups[1].Value
                Send-SerialWelcomeWindowMenuAction $serialStream 3
                $forceQuitInjected = $true
            }
        }
        if ($forceQuitInjected -and $forceQuitInstanceId) {
            $forceQuitAccepted = $text.Contains(
                "Wayland OS force-quit accepted for app instance $forceQuitInstanceId")
            $forceQuitClientMatch = [regex]::Match(
                $text, ("Wayland OS force-quit disconnected (\d+) client\(s\) for app instance {0}" -f
                    [regex]::Escape($forceQuitInstanceId)))
            if ($forceQuitClientMatch.Success) {
                $forceQuitDisconnectedClientCount =
                    [uint32]$forceQuitClientMatch.Groups[1].Value
            }
            $forceQuitClientDisconnected =
                $forceQuitDisconnectedClientCount -ge 2
            $forceQuitSurfaceReclaimed = $text.Contains(
                "Wayland OS force-quit remaining app surfaces=0 for instance=$forceQuitInstanceId")
            $forceQuitPassed = $forceQuitAccepted -and
                $forceQuitClientDisconnected -and $forceQuitSurfaceReclaimed
        }
        if ($WelcomeResizeOnly -and -not $welcomeResizeInjected -and
            $text.Contains('Wayland welcome: separate client connected')) {
            Send-SerialWelcomeResize $serialStream
            $welcomeResizeInjected = $true
        }
        if ($WelcomeResizeOnly -and
            $text.Contains('Wayland welcome: resized SHM buffer to 336x180') -and
            $text.Contains('Wayland welcome: retired SHM buffer reclaimed 320x180')) {
            $welcomeResizePassed = $true
        }
        if ($WindowMenuOnly -and -not $windowMenuInjected -and
            $text.Contains('Wayland welcome: separate client connected')) {
            Send-SerialWelcomeWindowMenuAction $serialStream
            $windowMenuInjected = $true
        }
        if ($WindowMenuOnly -and
            $text.Contains('Wayland welcome: window maximized')) {
            $windowMenuMaximizePassed = $true
        }
        if ($WindowMenuOnly -and $windowMenuMaximizePassed -and
            -not $windowMenuRestoreInjected) {
            Send-SerialWelcomeWindowMenuAction $serialStream
            $windowMenuRestoreInjected = $true
        }
        if ($WindowMenuOnly -and $windowMenuRestoreInjected -and
            $text.Contains('Wayland welcome: window restored') -and
            $text.Contains('Wayland welcome: resized SHM buffer to 1024x688') -and
            $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
            [regex]::Matches($text,
                'Wayland OS window actions menu opened').Count -ge 2) {
            if (-not $windowMenuMinimizeInjected) {
                Send-SerialWelcomeWindowMenuAction $serialStream 1
                $windowMenuMinimizeInjected = $true
            }
        }
        if ($WindowMenuOnly -and $windowMenuMinimizeInjected -and
            $text.Contains('Wayland OS window actions menu minimized window') -and
            -not $windowMenuDockRestoreInjected -and
            $text -match 'Wayland Dock windows ready: count=1 focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)') {
            Send-AuxSerialDockClick $mousePort ([int]$Matches[1]) `
                ([int]$Matches[2]) ([int]$Matches[3]) ([int]$Matches[4])
            $windowMenuDockRestoreInjected = $true
        }
        if ($WindowMenuOnly -and $windowMenuDockRestoreInjected -and
            $text.Contains('Wayland Dock restored minimized window and focus')) {
            $windowMenuDockRestorePassed = $true
        }
        if ($WindowMenuOnly -and $windowMenuDockRestorePassed -and
            $text.Contains('Wayland welcome: window restored') -and
            $text.Contains('Wayland welcome: resized SHM buffer to 1024x688') -and
            $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
            [regex]::Matches($text,
                'Wayland OS window actions menu opened').Count -ge 3) {
            $windowMenuPassed = $true
        }
        if ($KeyboardMoveOnly -and -not $keyboardMoveInjected -and
            $text.Contains('Wayland welcome: separate client connected')) {
            Start-Sleep -Milliseconds 300
            Send-SerialKeyboardMoveSmoke $serialStream
            $keyboardMoveInjected = $true
        }
        if ($KeyboardMoveOnly -and $keyboardMoveInjected) {
            $moveStarts = [regex]::Matches(
                $text, 'Wayland keyboard move mode entered x=(-?\d+) y=(-?\d+)')
            $moveCancels = [regex]::Matches(
                $text, 'Wayland keyboard move mode cancelled x=(-?\d+) y=(-?\d+)')
            $moveCommits = [regex]::Matches(
                $text, 'Wayland keyboard move mode committed x=(-?\d+) y=(-?\d+)')
            if ($moveStarts.Count -ge 2 -and $moveCancels.Count -ge 1 -and
                $moveCommits.Count -ge 1) {
                $firstX = [int]$moveStarts[0].Groups[1].Value
                $firstY = [int]$moveStarts[0].Groups[2].Value
                $secondX = [int]$moveStarts[1].Groups[1].Value
                $secondY = [int]$moveStarts[1].Groups[2].Value
                $cancelX = [int]$moveCancels[0].Groups[1].Value
                $cancelY = [int]$moveCancels[0].Groups[2].Value
                $commitX = [int]$moveCommits[0].Groups[1].Value
                $commitY = [int]$moveCommits[0].Groups[2].Value
                $keyboardMoveCancelPassed = $firstX -eq $cancelX -and
                    $firstY -eq $cancelY -and $firstX -eq $secondX -and
                    $firstY -eq $secondY
                $keyboardMoveCommitPassed = $commitX -eq $secondX -and
                    $commitY -eq ($secondY + 16)
                $keyboardMovePassed = $keyboardMoveCancelPassed -and
                    $keyboardMoveCommitPassed
            }
        }
        if ($AltF10Only -and -not $altF10Injected -and
            $text.Contains('Wayland welcome: separate client connected')) {
            Start-Sleep -Milliseconds 300
            Send-SerialAltF10Smoke $serialStream
            $altF10Injected = $true
        }
        if ($AltF10Only -and $altF10Injected -and
            $text.Contains('Wayland welcome: window maximized') -and
            $text.Contains('Wayland welcome: resized SHM buffer to 1024x688') -and
            $text.Contains('Wayland welcome: retired SHM buffer reclaimed 320x180')) {
            $altF10MaximizePassed = $true
        }
        if ($AltF10Only -and $altF10Injected -and $altF10MaximizePassed -and
            $text.Contains('Wayland welcome: window restored') -and
            $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
            $text.Contains('Wayland welcome: retired SHM buffer reclaimed 1024x688')) {
            $altF10RestorePassed = $true
            $altF10Passed = $true
            $waylandPassed = $true
        }
        if ($AltTabOnly -and -not $altTabInjected -and
            $text.Contains('Wayland Dock windows ready: count=2') -and
            $text.Contains('Wayland Dock primary keyboard focus PASS')) {
            $altTabPrimaryFocusBefore = [regex]::Matches(
                $text, 'Wayland task switcher client focus enter: role=primary count=\d+').Count
            $altTabSecondaryFocusBefore = [regex]::Matches(
                $text, 'Wayland task switcher client focus enter: role=secondary count=\d+').Count
            Send-SerialAltTabSmoke $serialStream
            $altTabInjected = $true
        }
        if ($AltTabOnly -and $altTabInjected) {
            $cycles = [regex]::Matches(
                $text, 'Wayland task switcher focus cycle PASS').Count
            $dismissals = [regex]::Matches(
                $text, 'Wayland task switcher dismissed on Alt release').Count
            $primaryFocusEntries = [regex]::Matches(
                $text, 'Wayland task switcher client focus enter: role=primary count=\d+').Count
            $secondaryFocusEntries = [regex]::Matches(
                $text, 'Wayland task switcher client focus enter: role=secondary count=\d+').Count
            if ($cycles -ge 3 -and $dismissals -ge 1 -and
                $primaryFocusEntries -ge $altTabPrimaryFocusBefore + 1 -and
                $secondaryFocusEntries -ge $altTabSecondaryFocusBefore + 1) {
                $altTabPassed = $true
                $waylandPassed = $true
            }
        }
        if ($AltF4Only -and -not $altF4SwitcherInjected -and
            $text.Contains('Wayland Dock windows ready: count=2') -and
            $text.Contains('Wayland Dock primary keyboard focus PASS')) {
            $altF4SecondaryFocusBefore = [regex]::Matches(
                $text, 'Wayland task switcher client focus enter: role=secondary count=\d+').Count
            Send-SerialAltTabSmoke $serialStream 1
            $altF4SwitcherInjected = $true
        }
        if ($AltF4Only -and $altF4SwitcherInjected -and -not $altF4Injected -and
            [regex]::Matches($text,
                'Wayland task switcher client focus enter: role=secondary count=\d+').Count -gt
                $altF4SecondaryFocusBefore) {
            Send-SerialAltF4Smoke $serialStream
            $altF4Injected = $true
        }
        if ($AltF4Only -and $altF4Injected -and
            $text.Contains('Wayland Dock secondary received close request') -and
            $text.Contains('Wayland Alt+F4 close and focus restore PASS')) {
            $altF4Passed = $true
            $waylandPassed = $true
        }
        if ($RequireInput -and -not $keyboardInjected -and
            $text.Contains('Wayland AArch64 UART keyboard smoke ready')) {
            [byte[]]$keyBytes = @(0x61)
            $serialStream.Write($keyBytes, 0, $keyBytes.Length)
            $serialStream.Flush()
            $keyboardInjected = $true
        }
        if ($RequireUsbHid -and -not $keyboardInjected -and
            $text.Contains('Wayland AArch64 UART keyboard smoke ready')) {
            # USB enumeration can still be finishing when the input client
            # becomes ready. The tap keeps the key down across several HID
            # polls so a late interface bind cannot miss the press.
            Send-Aarch64QmpUsbKeyboardTap $qmpPort
            $keyboardInjected = $true
        }
        if ($RequireUsbHid -and -not $composeInjected -and
            $text.Contains('Wayland AArch64 Compose text-input smoke ready')) {
            Send-Aarch64QmpComposeSmoke $qmpPort
            $composeInjected = $true
        }
        if ($RequireUsbHid -and -not $usbHidMouseInjected -and
            $usbHidMouseReady -and
            $text.Contains('Wayland AArch64 USB mouse smoke ready')) {
            Send-Aarch64QmpUsbMouseTap $qmpPort
            $usbHidMouseInjected = $true
        }
        if ($RequirePointer -and -not $pointerInjected -and
            $text.Contains('Wayland AArch64 serial mouse smoke ready')) {
            Send-AuxSerialMouseSmoke $mousePort
            $pointerInjected = $true
        }
        if ($VirtioInput -and -not $virtioInputPointerInjected -and
            $text.Contains('virtio-input: pointer ready') -and
            $text.Contains('Wayland AArch64 serial mouse smoke ready')) {
            Send-Aarch64QmpVirtioMouseSmoke $qmpPort
            $virtioInputPointerInjected = $true
        }
        if ($VirtioInput -and -not $virtioInputWheelInjected -and
            $text.Contains('virtio-input: pointer ready') -and
            $text.Contains('Wayland AArch64 virtio-input wheel smoke ready')) {
            Send-Aarch64QmpVirtioWheelSmoke $qmpPort
            $virtioInputWheelInjected = $true
        }
        if ($RequirePointer -and -not $relativePointerInjected -and
            $text.Contains(
                'Wayland AArch64 relative-pointer scaling smoke ready')) {
            # The AArch64 serial mouse parser passes the signed Y delta through.
            Send-AuxSerialMouseMotion $mousePort 4 -4 $false
            $relativePointerInjected = $true
        }
        $relativePointerPassed = $text.Contains(
            'Wayland AArch64 relative/absolute pointer scaling PASS')
        if ($RequirePointer -and -not $pointerConstraintInjected -and
            $text.Contains('Wayland AArch64 locked-pointer smoke ready')) {
            Send-AuxSerialMouseMotion $mousePort 4 -4 $false
            $pointerConstraintInjected = $true
        }
        $pointerConstraintPassed = $text.Contains(
            'Wayland AArch64 pointer constraints lock/relative-motion/hint-warp PASS')
        if ($RequirePointer -and -not $dragDropStartInjected) {
            $dndReady = [regex]::Match($text,
                'Wayland DnD serial ready start_dx=(-?\d+) start_dy=(-?\d+) target_dx=(-?\d+) target_dy=(-?\d+)')
            if ($dndReady.Success) {
                $script:dndStartDx = [int]$dndReady.Groups[1].Value
                $script:dndStartDy = [int]$dndReady.Groups[2].Value
                $script:dndTargetDx = [int]$dndReady.Groups[3].Value
                $script:dndTargetDy = [int]$dndReady.Groups[4].Value
                Write-Output "AArch64 DnD: moving to source by $script:dndStartDx,$script:dndStartDy and pressing left button."
                Send-AuxSerialMouseMotion $mousePort $script:dndStartDx `
                    $script:dndStartDy $false
                Send-AuxSerialMouseMotion $mousePort 0 0 $true
                $dragDropStartInjected = $true
            }
        }
        if ($RequirePointer -and $dragDropStartInjected -and
            -not $dragDropMotionInjected -and
            $text.Contains('Wayland DnD source implicit-grab start PASS')) {
            Write-Output "AArch64 DnD: moving to receiver by $script:dndTargetDx,$script:dndTargetDy while held."
            Send-AuxSerialMouseMotion $mousePort $script:dndTargetDx `
                $script:dndTargetDy $true
            Send-AuxSerialMouseMotion $mousePort 1 0 $true
            $script:dndTargetDx += 1
            $dragDropMotionInjected = $true
        }
        if ($RequirePointer -and $dragDropMotionInjected -and
            -not $dragDropReleaseInjected -and
            $text.Contains('Wayland DnD target accepted COPY')) {
            Send-AuxSerialMouseMotion $mousePort 0 0 $false
            $dragDropReleaseInjected = $true
        }
        if ($RequirePointer -and $dragDropMotionInjected -and
            -not $dragDropRestoreMoveInjected -and
            $text.Contains('Wayland DnD source focus restore ready')) {
            Write-Output 'AArch64 DnD: returning to the source.'
            Send-AuxSerialMouseMotion $mousePort (-$script:dndTargetDx) `
                (-$script:dndTargetDy) $false
            $dragDropRestoreMoveInjected = $true
        }
        if ($RequirePointer -and $dragDropRestoreMoveInjected -and
            -not $dragDropRestoreInjected -and
            $text.Contains('Wayland DnD source pointer arrived')) {
            Send-AuxSerialMouseMotion $mousePort 0 0 $true
            Send-AuxSerialMouseMotion $mousePort 0 0 $false
            $dragDropRestoreInjected = $true
        }
        if ($RequirePointer -and -not $clipboardSourceInjected) {
            $clipboardSourceReady = [regex]::Match($text,
                'Wayland clipboard serial source ready dx=(-?\d+) dy=(-?\d+)')
            if ($clipboardSourceReady.Success) {
                $sourceDx = [int]$clipboardSourceReady.Groups[1].Value
                $sourceDy = [int]$clipboardSourceReady.Groups[2].Value
                Write-Output "AArch64 clipboard: clicking the source by $sourceDx,$sourceDy to create a fresh input serial."
                Send-AuxSerialMouseMotion $mousePort $sourceDx $sourceDy $false
                Send-AuxSerialMouseMotion $mousePort 0 0 $true
                Send-AuxSerialMouseMotion $mousePort 0 0 $false
                $clipboardSourceInjected = $true
            }
        }
        if ($RequirePointer -and -not $clipboardFocusInjected) {
            $clipboardReady = [regex]::Match($text,
                'Wayland clipboard serial ready focus_dx=(-?\d+) focus_dy=(-?\d+)')
            if ($clipboardReady.Success) {
                $focusDx = [int]$clipboardReady.Groups[1].Value
                $focusDy = [int]$clipboardReady.Groups[2].Value
                Write-Output "AArch64 clipboard: moving to receiver by $focusDx,$focusDy."
                Send-AuxSerialMouseMotion $mousePort $focusDx $focusDy $false
                $clipboardFocusInjected = $true
            }
        }
        if ($RequirePointer -and $clipboardFocusInjected -and
            -not $clipboardFocusClickInjected -and
            $text.Contains('Wayland clipboard receiver pointer arrived')) {
            Send-AuxSerialMouseMotion $mousePort 0 0 $true
            Send-AuxSerialMouseMotion $mousePort 0 0 $false
            $clipboardFocusClickInjected = $true
        }
        if ($RequirePointer -and $clipboardFocusInjected -and
            -not $clipboardRestoreInjected -and
            $text.Contains('Wayland clipboard serial restore ready')) {
            $restoreReady = [regex]::Match($text,
                'Wayland clipboard serial restore ready dx=(-?\d+) dy=(-?\d+)')
            if ($restoreReady.Success) {
                $restoreDx = [int]$restoreReady.Groups[1].Value
                $restoreDy = [int]$restoreReady.Groups[2].Value
                Write-Output 'AArch64 clipboard: returning to the source and clicking to verify restored focus.'
                Send-AuxSerialMouseMotion $mousePort $restoreDx $restoreDy $false
                Send-AuxSerialMouseMotion $mousePort 0 0 $true
                Send-AuxSerialMouseMotion $mousePort 0 0 $false
                $clipboardRestoreInjected = $true
            }
        }
        if ($RequirePointer -and -not $primarySelectionMoveInjected) {
            $primaryFocus = [regex]::Match($text,
                'Wayland primary-selection pointer ready dx=(-?\d+) dy=(-?\d+)')
            if ($primaryFocus.Success) {
                $primaryDx = [int]$primaryFocus.Groups[1].Value
                $primaryDy = [int]$primaryFocus.Groups[2].Value
                Write-Output "AArch64 primary selection: moving to receiver by $primaryDx,$primaryDy."
                Send-AuxSerialMouseMotion $mousePort $primaryDx $primaryDy $false
                $primarySelectionMoveInjected = $true
            }
        }
        if ($RequirePointer -and $primarySelectionMoveInjected -and
            -not $primarySelectionFocusInjected -and
            $text.Contains('Wayland primary-selection click ready')) {
            Write-Output 'AArch64 primary selection: clicking the pointer-focused receiver.'
            Send-AuxSerialMouseMotion $mousePort 0 0 $true
            Send-AuxSerialMouseMotion $mousePort 0 0 $false
            $primarySelectionFocusInjected = $true
        }
        if ($RequirePointer -and $primarySelectionFocusInjected -and
            -not $primarySelectionRestoreMoveInjected) {
            $primaryRestore = [regex]::Match($text,
                'Wayland primary-selection restore pointer ready dx=(-?\d+) dy=(-?\d+)')
            if ($primaryRestore.Success) {
                $restoreDx = [int]$primaryRestore.Groups[1].Value
                $restoreDy = [int]$primaryRestore.Groups[2].Value
                Write-Output 'AArch64 primary selection: moving the pointer back to the source.'
                Send-AuxSerialMouseMotion $mousePort $restoreDx $restoreDy $false
                $primarySelectionRestoreMoveInjected = $true
            }
        }
        if ($RequirePointer -and $primarySelectionRestoreMoveInjected -and
            -not $primarySelectionRestoreInjected -and
            $text.Contains('Wayland primary-selection restore click ready')) {
            Write-Output 'AArch64 primary selection: clicking the pointer-focused source.'
            Send-AuxSerialMouseMotion $mousePort 0 0 $true
            Send-AuxSerialMouseMotion $mousePort 0 0 $false
            $primarySelectionRestoreInjected = $true
        }
        if ($text.Contains('AArch64 EL0 fault') -or
            $text.Contains('AArch64 EL1 sync exception') -or
            $text.Contains('!!! KERNEL PANIC')) {
            $kernelFailed = $true
            break
        }
        if ($VirtioInput -and
            ($text.Contains('virtio-input: initialization rejected') -or
             $text.Contains('virtio-input: DMA quiescence failed') -or
             $text.Contains('virtio-input: device fault; resetting') -or
             $text.Contains('boot launch failed for virtio-input-pointer') -or
             $text.Contains('Wayland AArch64 serial mouse delivery failed') -or
             $text.Contains('Wayland AArch64 virtio-input vertical-wheel delivery failed'))) {
            $virtioInputPassed = $false
            $waylandPassed = $false
            break
        }
        $mesaExitGracePassed = -not $RequireMesa -or
            ($mesaExitAt -and ([DateTime]::UtcNow - $mesaExitAt).TotalSeconds -ge 2)
        if (($RequireUsbHid -or $waylandPassed) -and
            (-not $AppLaunchOnly -or
                ($appLaunchPassed -and $dockLauncherKeyboardPassed -and
                 $dockLauncherEscapePassed -and
                 $settingsWorkspacePassed -and
                 $settingsKeyboardLayoutPassed -and
                  $settingsPointerSpeedPassed -and
                 $settingsPointerMoveInjected -and
                 $settingsPointerMovePassed -and
                 $settingsClipboardPassed -and
                 $clipboardExampleCrossClientPassed -and
             $clipboardDockActivationPassed -and
             $forceQuitInjected -and $forceQuitPassed)) -and
            (-not $KeyboardLayoutOnly -or
                ($settingsFocusSwitchInjected -and $settingsWorkspaceInjected -and
                  $settingsKeyboardLayoutPassed -and
                  $settingsPointerSpeedPassed)) -and
            (-not $WelcomeResizeOnly -or $welcomeResizePassed) -and
            (-not $WindowMenuOnly -or $windowMenuPassed) -and
            (-not $KeyboardMoveOnly -or $keyboardMovePassed) -and
            (-not $AltF10Only -or $altF10Passed) -and
            (-not $AltTabOnly -or $altTabPassed) -and
            (-not $AltF4Only -or $altF4Passed) -and
            (-not $RequireMesa -or ($mesaPassed -and $mesaExitAt)) -and
            $mesaExitGracePassed -and
            (-not $RequireInput -or $keyboardPassed) -and
            (-not $RequireUsbHid -or ($keyboardInjected -and $keyboardPassed -and
                $usbHidKeyboardReady -and $usbHidMouseReady -and
                $usbHidKeyboardEventDelivered -and $usbHidMouseInjected -and
                $usbHidMouseEventDelivered -and $usbHidMousePassed)) -and
            (-not $RequirePointer -or ($pointerPassed -and
                $relativePointerInjected -and $relativePointerPassed -and
                $pointerConstraintInjected -and $pointerConstraintPassed -and
                $dragDropStartInjected -and $dragDropMotionInjected -and
                $dragDropRestoreInjected -and $dragDropPassed -and
                $activationPassed -and $clipboardSourceInjected -and
                $clipboardFocusInjected -and
                $clipboardRestoreInjected -and $clipboardPassed -and
                $primarySelectionFocusInjected -and
                $primarySelectionRestoreInjected -and
                $primarySelectionPassed)) -and
            (-not $RequireLinuxSmoke -or $linuxSmokePassed)) { break }
        if ($text.Contains('Wayland registry negotiation failed') -or
            $text.Contains('Wayland keyboard shortcuts inhibitor smoke failed:') -or
            $text.Contains('Wayland frame acceptance failed') -or
            $text.Contains('Wayland xdg parent smoke failed:') -or
            $text.Contains('Wayland xdg parent grouping/stacking failed:') -or
            $text.Contains('Wayland xdg parent unmap reparent failed:') -or
            $text.Contains('Wayland xdg parent destroy reparent failed:') -or
            $text.Contains('Wayland xdg dialog smoke failed:') -or
            $text.Contains('Wayland xdg dialog modal activation failed:') -or
            $text.Contains('Wayland xdg foreign cross-client parent attach failed:') -or
            $text.Contains('Wayland xdg foreign export revocation failed:') -or
            $text.Contains('Wayland xdg foreign exported-surface teardown failed:') -or
            $text.Contains('Wayland xdg foreign smoke failed:') -or
            $text.Contains('Wayland data quota smoke failed:') -or
            $text.Contains('Wayland fractional scale smoke failed:') -or
            $text.Contains('Wayland xdg minimize precondition failed:') -or
            $text.Contains('Wayland xdg minimize hide/focus transfer failed:') -or
            $text.Contains('Wayland xdg minimize task-switcher restore failed:') -or
            $text.Contains('Wayland xdg minimized smoke failed:') -or
            $text.Contains('Wayland window cycle order failed:') -or
            $text.Contains('Wayland xdg-decoration smoke failed:') -or
            $text.Contains('Wayland xdg decoration rendering/hit-test failed:') -or
            $text.Contains('Wayland xdg decoration destroy applied before surface commit:') -or
            $text.Contains('Wayland subsurface-derived geometry/hit-test failed:') -or
            $text.Contains('Wayland subsurface implicit geometry teardown failed:') -or
            (($text.Contains('Wayland xdg window geometry')) -and
                $text.Contains('failed:')) -or
            $text.Contains('Wayland wp_viewporter crop/scale failed:') -or
            $text.Contains('Wayland wp_viewporter crop/scale cleanup failed:') -or
            $text.Contains('Wayland overlay composition failed') -or
            $text.Contains('Wayland overlay removal failed') -or
            $text.Contains('Wayland server initialization failed') -or
            ($AppLaunchOnly -and
                $text.Contains('Wayland Settings-driven absolute pointer scaling failed:')) -or
            (($RequireInput -or $RequireUsbHid) -and (
                $text.Contains('Wayland AArch64 keyboard focus/keymap failed:') -or
                $text.Contains('Wayland AArch64 UART keyboard delivery failed:') -or
                $text.Contains('Wayland AArch64 text-input focus/enable setup failed:') -or
                $text.Contains('Wayland AArch64 text-input key commit failed:') -or
                ($RequireUsbHid -and $text.Contains('Wayland AArch64 Compose text-input failed:')))) -or
            ($RequirePointer -and (
                $text.Contains('Wayland AArch64 pointer seat setup failed:') -or
                $text.Contains('Wayland AArch64 serial mouse delivery failed:') -or
                $text.Contains('Wayland AArch64 relative/absolute pointer scaling failed:') -or
                $text.Contains('Wayland AArch64 pointer cursor runtime acceptance failed') -or
                $text.Contains('Wayland AArch64 pointer constraints runtime acceptance failed') -or
            $text.Contains('Wayland cursor shape smoke failed:') -or
                $text.Contains('Wayland AArch64 drag-and-drop runtime acceptance failed') -or
                $text.Contains('Wayland AArch64 xdg_activation runtime acceptance failed') -or
                $text.Contains('Wayland AArch64 clipboard runtime acceptance failed') -or
                $text.Contains('Wayland clipboard debug stage=') -or
                $text.Contains('Wayland AArch64 primary-selection runtime acceptance failed') -or
                $text.Contains('Wayland primary-selection debug stage') -or
                $text.Contains('Wayland xdg_activation smoke failed:') -or
                $text.Contains('Wayland DnD failed:'))) -or
            (($RequireLinuxSmoke -or $RequireMesa) -and
                ($text.Contains('AArch64 Linux syscall subset FAIL') -or
                 $text.Contains('AArch64 Linux robust-list exit cleanup: FAIL'))) -or
            ($RequireMesa -and ($text.Contains('AArch64 mmap process limit:') -or
                $text.Contains('AArch64 mmap request exceeds per-call cap:') -or
                $text.Contains('__ensure(!mlibc::sysdep<AnonAllocate>(size, &ptr)) failed'))) -or
            ($RequireMesa -and (
                $text.Contains('Mesa EGL demo: surfaceless EGL initialization failed') -or
                $text.Contains('Mesa demo: pbuffer failed') -or
                $text.Contains('Mesa demo: context failed')))) { break }
        if ($process.HasExited) { break }
    }
    if (($RequireUsbHid -or $waylandPassed) -and
        (-not $AppLaunchOnly -or
            ($appLaunchPassed -and $dockLauncherKeyboardPassed -and
             $dockLauncherEscapePassed -and $settingsWorkspacePassed -and
              $settingsKeyboardLayoutPassed -and $settingsPointerSpeedPassed -and
              $settingsPointerMoveInjected -and $settingsPointerMovePassed -and
              $settingsClipboardPassed -and
             $clipboardExampleCrossClientPassed -and
             $clipboardDockActivationPassed -and
             $forceQuitInjected -and $forceQuitPassed)) -and
        (-not $KeyboardLayoutOnly -or
            ($settingsFocusSwitchInjected -and $settingsWorkspaceInjected -and
             $settingsKeyboardLayoutPassed -and
             $settingsPointerSpeedPassed)) -and
        (-not $WelcomeResizeOnly -or $welcomeResizePassed) -and
        (-not $WindowMenuOnly -or $windowMenuPassed) -and
        (-not $KeyboardMoveOnly -or $keyboardMovePassed) -and
        (-not $AltF10Only -or $altF10Passed) -and
        (-not $AltTabOnly -or $altTabPassed) -and
        (-not $AltF4Only -or $altF4Passed) -and
        (-not $RequireMesa -or ($mesaPassed -and $mesaExitAt)) -and
        (-not $RequireInput -or $keyboardPassed) -and
        (-not $RequireUsbHid -or ($keyboardInjected -and $keyboardPassed -and
            $usbHidKeyboardReady -and $usbHidMouseReady -and
            $usbHidKeyboardEventDelivered -and $usbHidMouseInjected -and
            $usbHidMouseEventDelivered -and $usbHidMousePassed)) -and
        (-not $RequirePointer -or ($pointerPassed -and
            $relativePointerInjected -and $relativePointerPassed -and
            $pointerConstraintInjected -and $pointerConstraintPassed -and
            $dragDropStartInjected -and $dragDropMotionInjected -and
            $dragDropRestoreInjected -and $dragDropPassed -and
            $activationPassed -and $clipboardSourceInjected -and
            $clipboardFocusInjected -and
            $clipboardRestoreInjected -and $clipboardPassed -and
            $primarySelectionFocusInjected -and
            $primarySelectionRestoreInjected -and
            $primarySelectionPassed)) -and
        (-not $RequireLinuxSmoke -or $linuxSmokePassed) -and
        $smpOnlinePassed -and $smpProgressPassed -and -not $kernelFailed -and -not $process.HasExited) {
        # The boot-launched compositor can report its PASS marker immediately
        # before its process-exit path runs. Keep QEMU alive briefly so a
        # post-acceptance kernel fault cannot be hidden by the marker.
        Start-Sleep -Seconds 3
        $text = Read-SerialLog $log
        if ($text.Contains('AArch64 EL0 fault') -or
            $text.Contains('AArch64 EL1 sync exception') -or
            $text.Contains('!!! KERNEL PANIC')) {
            $kernelFailed = $true
        }
    }
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $serial = Read-SerialLog $log
    Write-Output $serial
    if ($kernelFailed -or
        -not ($smpOnlinePassed -and $smpProgressPassed -and ($RequireUsbHid -or $waylandPassed) -and
            (-not $AppLaunchOnly -or
            ($appLaunchPassed -and $dockLauncherKeyboardPassed -and
             $dockLauncherEscapePassed -and $settingsWorkspacePassed -and
              $settingsKeyboardLayoutPassed -and $settingsPointerSpeedPassed -and
              $settingsPointerMoveInjected -and $settingsPointerMovePassed -and
              $settingsClipboardPassed -and
             $clipboardExampleCrossClientPassed -and
             $clipboardDockActivationPassed -and
             $forceQuitInjected -and $forceQuitPassed)) -and
            (-not $KeyboardLayoutOnly -or
                ($settingsFocusSwitchInjected -and $settingsWorkspaceInjected -and
                  $settingsKeyboardLayoutPassed -and
                  $settingsPointerSpeedPassed)) -and
            (-not $WelcomeResizeOnly -or $welcomeResizePassed) -and
            (-not $WindowMenuOnly -or $windowMenuPassed) -and
            (-not $KeyboardMoveOnly -or $keyboardMovePassed) -and
            (-not $AltF10Only -or $altF10Passed) -and
            (-not $AltTabOnly -or $altTabPassed) -and
            (-not $AltF4Only -or $altF4Passed) -and
            (-not $RequireMesa -or $mesaPassed) -and
            (-not $RequireInput -or ($keyboardInjected -and $keyboardPassed)) -and
            (-not $RequireUsbHid -or ($keyboardInjected -and $keyboardPassed -and
                $usbHidKeyboardReady -and $usbHidMouseReady -and
                $usbHidKeyboardEventDelivered -and $usbHidMouseInjected -and
                $usbHidMouseEventDelivered -and $usbHidMousePassed)) -and
            (-not $RequirePointer -or ($pointerInjected -and $pointerPassed -and
                $relativePointerInjected -and $relativePointerPassed -and
                $pointerConstraintInjected -and $pointerConstraintPassed -and
                $dragDropStartInjected -and $dragDropMotionInjected -and
                $dragDropRestoreInjected -and $dragDropPassed -and
                $activationPassed -and $clipboardSourceInjected -and
                $clipboardFocusInjected -and
                $clipboardRestoreInjected -and $clipboardPassed -and
                $primarySelectionFocusInjected -and
                $primarySelectionRestoreInjected -and
                $primarySelectionPassed)) -and
            (-not $RequireLinuxSmoke -or $linuxSmokePassed))) {
        throw "AArch64 acceptance failed or timed out (CPUs=$CpuCount, SMP=$smpOnlinePassed, Wayland=$waylandPassed, WelcomeResizeInjected=$welcomeResizeInjected, WelcomeResize=$welcomeResizePassed, WindowMenuInjected=$windowMenuInjected, WindowMenuMaximize=$windowMenuMaximizePassed, WindowMenuRestoreInjected=$windowMenuRestoreInjected, WindowMenuMinimizeInjected=$windowMenuMinimizeInjected, WindowMenuDockRestoreInjected=$windowMenuDockRestoreInjected, WindowMenuDockRestore=$windowMenuDockRestorePassed, WindowMenu=$windowMenuPassed, KeyboardMoveInjected=$keyboardMoveInjected, KeyboardMoveCancel=$keyboardMoveCancelPassed, KeyboardMoveCommit=$keyboardMoveCommitPassed, KeyboardMove=$keyboardMovePassed, AltF10Injected=$altF10Injected, AltF10Maximize=$altF10MaximizePassed, AltF10Restore=$altF10RestorePassed, AltF10=$altF10Passed, AltTabInjected=$altTabInjected, AltTab=$altTabPassed, AltF4SwitcherInjected=$altF4SwitcherInjected, AltF4Injected=$altF4Injected, AltF4=$altF4Passed, Mesa=$mesaPassed, LinuxSmoke=$linuxSmokePassed, AppLaunch=$appLaunchPassed, DockKeyboardInjected=$dockLauncherKeyboardInjected, DockKeyboard=$dockLauncherKeyboardPassed, DockEscapeInjected=$dockLauncherEscapeInjected, DockEscape=$dockLauncherEscapePassed, SettingsWorkspaceInjected=$settingsWorkspaceInjected, SettingsWorkspace=$settingsWorkspacePassed, SettingsKeyboardLayout=$settingsKeyboardLayoutPassed, SettingsFocusSwitchInjected=$settingsFocusSwitchInjected, ProviderInputInjected=$clipboardExampleInputInjected, ClipboardCrossClient=$clipboardExampleCrossClientPassed, DockClipboardLaunchInjected=$clipboardDockLaunchInjected, DockClipboardActivation=$clipboardDockActivationPassed, KeyboardInjected=$keyboardInjected, Keyboard=$keyboardPassed, PointerInjected=$pointerInjected, Pointer=$pointerPassed, DnD=$dragDropPassed, Activation=$activationPassed, ClipboardSourceInjected=$clipboardSourceInjected, ClipboardFocusInjected=$clipboardFocusInjected, ClipboardRestoreInjected=$clipboardRestoreInjected, Clipboard=$clipboardPassed, PrimaryFocusInjected=$primarySelectionFocusInjected, PrimaryRestoreInjected=$primarySelectionRestoreInjected, PrimarySelection=$primarySelectionPassed, UsbHidMouseInjected=$usbHidMouseInjected, UsbHidMouseEventDelivered=$usbHidMouseEventDelivered, UsbHidMouse=$usbHidMousePassed, VirtioInput=$VirtioInput, VirtioInputPassed=$virtioInputPassed, KernelFailed=$kernelFailed); inspect $log (QEMU stderr: $stderrLog)"
    }
    if ($RequireUsbHid) {
        Write-Output "AArch64 USB HID keyboard and five-button/vertical-wheel USB mouse-to-Wayland pointer QEMU acceptance passed; serial log: $log"
    } elseif ($VirtioInput) {
        Write-Output "AArch64 Wayland VirtIO-input relative-mouse and vertical-wheel QEMU acceptance passed; serial log: $log"
    } elseif ($AltF4Only) {
        Write-Output "AArch64 Wayland Alt+F4 close/focus-restore QEMU acceptance passed; serial log: $log"
    } elseif ($AltTabOnly) {
        Write-Output "AArch64 Wayland Alt+Tab focus-cycle QEMU acceptance passed; serial log: $log"
    } elseif ($AltF10Only) {
        Write-Output "AArch64 Wayland Alt+F10 maximize/restore QEMU acceptance passed; serial log: $log"
    } elseif ($KeyboardMoveOnly) {
        Write-Output "AArch64 Wayland keyboard window-move QEMU acceptance passed; serial log: $log"
    } elseif ($WindowMenuOnly) {
        Write-Output "AArch64 Wayland Welcome window menu QEMU acceptance passed; serial log: $log"
    } elseif ($WelcomeResizeOnly) {
        Write-Output "AArch64 Wayland Welcome resize QEMU acceptance passed; serial log: $log"
    } elseif ($KeyboardLayoutOnly) {
        Write-Output "AArch64 Wayland Settings keyboard layout, pointer speed, and dynamic XKB keymap QEMU acceptance passed; serial log: $log"
    } elseif ($AppLaunchOnly) {
        if (-not $settingsWorkspacePassed) {
            throw "AArch64 Settings keyboard workspace acceptance did not pass (Injected=$settingsWorkspaceInjected); inspect $log"
        }
        if (-not $settingsKeyboardLayoutPassed) {
            throw "AArch64 Settings keyboard layout/keymap update acceptance did not pass; inspect $log"
        }
        if (-not $settingsPointerSpeedPassed) {
            throw "AArch64 Settings pointer-speed IPC/persistence did not pass; inspect $log"
        }
        if (-not $settingsPointerMoveInjected -or -not $settingsPointerMovePassed) {
            throw "AArch64 Settings-driven absolute pointer scaling did not pass (Injected=$settingsPointerMoveInjected); inspect $log"
        }
        if (-not $settingsClipboardPassed) {
            throw "AArch64 Settings ext_data_control_v1 regular/primary data roundtrip did not pass; inspect $log"
        }
        if (-not $clipboardExampleCrossClientPassed) {
            throw "AArch64 Clipboard Example to Settings cross-client clipboard transfer did not pass (ProviderInputInjected=$clipboardExampleInputInjected); inspect $log"
        }
        if (-not $clipboardDockActivationPassed) {
            throw "AArch64 Dock launch did not focus the no-capability Clipboard Example (LaunchInjected=$clipboardDockLaunchInjected); inspect $log"
        }
        if (-not $forceQuitPassed) {
            throw "AArch64 Force Quit did not terminate the multi-connection no-capability Clipboard Example and reclaim its window surface (Injected=$forceQuitInjected, Accepted=$forceQuitAccepted, DisconnectedClients=$forceQuitDisconnectedClientCount, Reclaimed=$forceQuitSurfaceReclaimed); inspect $log"
        }
        Write-Output "AArch64 Wayland app launch, Settings, cross-client clipboard, Dock activation, and Force Quit QEMU acceptance passed; serial log: $log"
    } elseif ($RequirePointer) {
        Write-Output "AArch64 Wayland serial mouse, set_cursor, relative-pointer scaling, pointer constraints, drag-and-drop, clipboard, primary selection, and activation QEMU acceptance passed; serial log: $log"
    } elseif ($RequireInput) {
        Write-Output "AArch64 Wayland UART keyboard QEMU acceptance passed; serial log: $log"
    } elseif ($RequireMesa) {
        Write-Output "AArch64 Wayland and Mesa QEMU acceptance passed; serial log: $log"
    } elseif ($RequireLinuxSmoke) {
        Write-Output "AArch64 Wayland and Linux smoke QEMU acceptance passed; serial log: $log"
    } else {
        Write-Output "AArch64 Wayland QEMU acceptance passed; serial log: $log"
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    if ($serialStream) { $serialStream.Dispose() }
    if ($serialClient) { $serialClient.Dispose() }
    if ($stderrTask) {
        try {
            [IO.File]::WriteAllText($stderrLog, $stderrTask.GetAwaiter().GetResult())
        } catch {
            Write-Warning "Could not record QEMU stderr to ${stderrLog}: $($_.Exception.Message)"
        }
    }
}
