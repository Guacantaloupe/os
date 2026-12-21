param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 1024,
    [ValidateRange(1, 600)][int]$WaitSeconds = 240,
    [ValidateRange(0, 120)][int]$PostPassSeconds = 0,
    [string]$BaseEsp = 'esp',
    [ValidatePattern('^[A-Za-z0-9_-]{1,64}$')][string]$StageLabel,
    [switch]$RequireMesa,
    [switch]$RequireDpdkEal,
    [switch]$RequireCherryUsbPosix,
    [switch]$DockOnly,
    [switch]$AltF4Only,
    [switch]$AltTabOnly,
    [switch]$AltF10Only,
    [switch]$AppLaunchOnly,
    [switch]$TextInputOnly,
    [switch]$PointerSpeedOnly,
    [switch]$WaylandOnly,
    [switch]$WelcomeResizeOnly,
    [switch]$WindowMenuOnly,
    [switch]$KeyboardMoveOnly,
    [switch]$CherryUsbOnly,
    [switch]$MesaOnly,
    [switch]$SdlOnly,
    [switch]$VirtioGpu,
    [switch]$SimulateGpuHotplug,
    [switch]$VirtioSound,
    [ValidateSet('none', 'dsound', 'sdl', 'alsa', 'pa', 'pipewire', 'coreaudio')]
    [string]$AudioBackend = 'none',
    [switch]$VirtioVgaFramebuffer,
    [switch]$ShowDisplay,
    [switch]$DebugFaultCpu
)
$ErrorActionPreference = 'Stop'
if ($VirtioGpu -and $VirtioVgaFramebuffer) {
    throw '-VirtioGpu and -VirtioVgaFramebuffer use the same PCIe root port; choose one.'
}
if ($SimulateGpuHotplug -and -not $VirtioGpu) {
    throw '-SimulateGpuHotplug requires -VirtioGpu.'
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
    -Pattern '^#define OS_GENERATED_OSAPP_CATALOG_X86_64_COUNT (\d+)U$' |
    Select-Object -First 1
if (-not $packageCountLine) {
    throw "Could not determine the x86-64 packaged app count from $generatedAppCatalogHeader."
}
$appCatalogCount = $appCatalogBaseCount + [int]$packageCountLine.Matches[0].Groups[1].Value
if ($appCatalogCount -lt 1) {
    throw "Could not determine the built-in app count from $appCatalogHeader."
}
if ($DockOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or $PointerSpeedOnly -or $WaylandOnly -or $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or $CherryUsbOnly -or $MesaOnly -or $SdlOnly) {
    if (@([bool]$DockOnly, [bool]$AltF4Only, [bool]$AltTabOnly, [bool]$AltF10Only, [bool]$AppLaunchOnly, [bool]$TextInputOnly, [bool]$PointerSpeedOnly, [bool]$WaylandOnly, [bool]$WelcomeResizeOnly, [bool]$WindowMenuOnly, [bool]$KeyboardMoveOnly, [bool]$CherryUsbOnly, [bool]$MesaOnly, [bool]$SdlOnly).Where({ $_ }).Count -gt 1) {
        throw '-DockOnly, -AltF4Only, -AltTabOnly, -AltF10Only, -AppLaunchOnly, -TextInputOnly, -PointerSpeedOnly, -WaylandOnly, -WelcomeResizeOnly, -WindowMenuOnly, -KeyboardMoveOnly, -CherryUsbOnly, -MesaOnly, and -SdlOnly are mutually exclusive.'
    }
    if (($DockOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or $PointerSpeedOnly -or $WaylandOnly -or $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly) -and $RequireMesa) {
        throw '-DockOnly, -AltF4Only, -AltTabOnly, -AltF10Only, -AppLaunchOnly, -TextInputOnly, -PointerSpeedOnly, -WaylandOnly, -WelcomeResizeOnly, -WindowMenuOnly, and -KeyboardMoveOnly cannot be combined with -RequireMesa.'
    }
    if ($SdlOnly -and $RequireMesa) {
        throw '-SdlOnly cannot be combined with -RequireMesa.'
    }
    if ($CherryUsbOnly -and $RequireMesa) {
        throw '-CherryUsbOnly cannot be combined with -RequireMesa.'
    }
    if ($CherryUsbOnly) { $RequireCherryUsbPosix = $true }
    if ($MesaOnly) { $RequireMesa = $true }
}
$profile = if ($DockOnly) { 'wayland-dock' } elseif ($AltF4Only) { 'wayland-alt-f4' } elseif ($AltTabOnly) { 'wayland-alt-tab' } elseif ($AltF10Only) { 'wayland-alt-f10' } elseif ($AppLaunchOnly) { 'wayland-app-launch' } elseif ($TextInputOnly) { 'wayland-text-input' } elseif ($PointerSpeedOnly) { 'wayland-pointer-speed' } elseif ($WaylandOnly) { 'wayland-only' } elseif ($WelcomeResizeOnly) { 'wayland-welcome-resize' } elseif ($WindowMenuOnly) { 'wayland-window-menu' } elseif ($KeyboardMoveOnly) { 'wayland-keyboard-move' } elseif ($CherryUsbOnly) {
    'cherryusb-only'
} elseif ($MesaOnly) { 'mesa-only' } elseif ($SdlOnly) {
    'sdl-only'
} else { 'wayland-qemu' }
if ($SimulateGpuHotplug) { $profile = 'wayland-gpu-hotplug' }
$stageName = if ($StageLabel) { "$profile-$StageLabel-esp" } else { "$profile-esp" }
$bootRoot = Join-Path $repoRoot "build/$stageName"
$sourceBootRoot = if ([IO.Path]::IsPathRooted($BaseEsp)) {
    [IO.Path]::GetFullPath($BaseEsp)
} else {
    [IO.Path]::GetFullPath((Join-Path $repoRoot $BaseEsp))
}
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
    if (-not $resolvedBootRoot.StartsWith($resolvedBuildRoot + [IO.Path]::DirectorySeparatorChar,
                                           [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to replace staging path outside build/: $resolvedBootRoot"
    }
    Remove-Item -LiteralPath $resolvedBootRoot -Recurse -Force
}
New-Item -ItemType Directory -Path $bootRoot | Out-Null
Get-ChildItem -LiteralPath $sourceBootRoot -Force |
    Copy-Item -Destination $bootRoot -Recurse -Force
$uefiStartup = Join-Path $bootRoot 'startup.nsh'
Set-Content -LiteralPath $uefiStartup `
    -Value 'FS0:\EFI\BOOT\BOOTX64.EFI' -Encoding ascii
$builtWaylandCompositor = Join-Path $repoRoot 'build/os-wayland-framebuffer-demo.elf'
$builtWaylandWelcome = Join-Path $repoRoot 'build/os-wayland-welcome.elf'
$builtWaylandInputMethod = Join-Path $repoRoot 'build/os-wayland-input-method.elf'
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
    Write-Output 'Staged current x86-64 Wayland compositor and Welcome build outputs.'
}

$templatePath = Join-Path $repoRoot "build/$profile-limine.template"
$configLines = @((Get-Content -LiteralPath (Join-Path $bootRoot 'limine.conf')) |
    ForEach-Object { $_ -replace '#[0-9a-fA-F]{128}', '' })
$skipLines = [Collections.Generic.HashSet[int]]::new()
for ($i = 0; $i -lt $configLines.Count; $i++) {
    $excludePattern = if ($DockOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or $PointerSpeedOnly -or $KeyboardMoveOnly) {
        $profileModules = 'user:os-(?:wayland-demo|mesa-demo|sdl3-demo)'
        if (-not $RequireDpdkEal) {
            $profileModules += '|linux:dpdk-eal-smoke'
        }
        if (-not $RequireCherryUsbPosix) {
            $profileModules += '|linux:cherryusb-posix-smoke'
        }
        '^\s*module_string:\s*(?:' + $profileModules + ')\s*$'
    } elseif ($WaylandOnly) {
        $profileModules = 'user:os-(?:wayland-compositor|mesa-demo|sdl3-demo)'
        if (-not $RequireDpdkEal) {
            $profileModules += '|linux:dpdk-eal-smoke'
        }
        if (-not $RequireCherryUsbPosix) {
            $profileModules += '|linux:cherryusb-posix-smoke'
        }
        '^\s*module_string:\s*(?:' + $profileModules + ')\s*$'
    } elseif ($WelcomeResizeOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|wayland-compositor|mesa-demo|sdl3-demo)\s*$'
    } elseif ($WindowMenuOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|mesa-demo|sdl3-demo)\s*$'
    } elseif ($CherryUsbOnly) {
        $profileModules = 'user:os-(?:wayland-demo|wayland-compositor|mesa-demo|sdl3-demo)'
        if (-not $RequireDpdkEal) {
            $profileModules += '|linux:dpdk-eal-smoke'
        }
        '^\s*module_string:\s*(?:' + $profileModules + ')\s*$'
    } elseif ($MesaOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|wayland-compositor|sdl3-demo)\s*$'
    } elseif ($SdlOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|wayland-compositor|mesa-demo)\s*$'
    } else {
        '^\s*module_string:\s*user:os-wayland-compositor\s*$'
    }
    if ($configLines[$i] -match $excludePattern) {
        if ($i -eq 0 -or $configLines[$i - 1] -notmatch '^\s*module_path:') {
            throw "Could not pair framebuffer demo module entry at limine.conf line $($i + 1)."
        }
        [void]$skipLines.Add($i - 1)
        [void]$skipLines.Add($i)
    }
}
$templateLines = for ($i = 0; $i -lt $configLines.Count; $i++) {
    if (-not $skipLines.Contains($i)) { $configLines[$i] }
}
# The default acceptance run exercises the standalone protocol smoke, then
# releases the framebuffer for Mesa. Desktop interaction profiles use the
# persistent compositor and its separate clients.
$sessionWaylandProfile = $DockOnly -or $AltF4Only -or $AltTabOnly -or
    $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or
    $PointerSpeedOnly -or $WindowMenuOnly -or $KeyboardMoveOnly
if ($sessionWaylandProfile) {
    foreach ($module in @(
        @{ File = 'os-wayland-compositor.elf'; Id = 'user:os-wayland-compositor' },
        @{ File = 'os-wayland-welcome.elf'; Id = 'user:os-wayland-welcome' },
        @{ File = 'os-wayland-input-method.elf'; Id = 'user:os-wayland-input-method' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
                -PathType Leaf)) {
            throw "Wayland session profile requires boot module $($module.File)."
        }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
} elseif (-not ($CherryUsbOnly -or $MesaOnly -or $SdlOnly)) {
    $module = @{ File = 'os-wayland-framebuffer-demo.elf'; Id = 'user:os-wayland-demo' }
    if (-not ($templateLines -contains "module_string: $($module.Id)")) {
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
                -PathType Leaf)) {
            throw "Wayland direct-demo profile requires boot module $($module.File)."
        }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($sessionWaylandProfile -or $WaylandOnly -or $WelcomeResizeOnly -or
    $WindowMenuOnly) {
    foreach ($module in @(
        @{ File = 'mlibc-ld.so'; Id = 'lib:ld.so' },
        @{ File = 'mlibc-libc.so'; Id = 'lib:libc.so' },
        @{ File = 'mlibc-libpthread.so'; Id = 'lib:libpthread.so' },
        @{ File = 'mlibc-libm.so'; Id = 'lib:libm.so' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
                -PathType Leaf)) {
            throw "Wayland profile requires runtime module $($module.File)."
        }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($VirtioGpu) {
    & 'scripts/build-virtio-gpu-driver.ps1' -SimulateHotplug:$SimulateGpuHotplug
    if ($LASTEXITCODE) { throw 'Could not build the opt-in VirtIO-GPU driver.' }
    $gpuBuildRoot = if ($SimulateGpuHotplug) {
        'build/virtio-gpu-hotplug-test-x86_64'
    } else { 'build/virtio-gpu-x86_64' }
    foreach ($artifact in @(
        @{ Source = (Join-Path $gpuBuildRoot 'virtio-gpu-2d.elf'); File = 'driver-virtio-gpu-2d.elf' },
        @{ Source = (Join-Path $gpuBuildRoot 'virtio-gpu-2d.manifest'); File = 'driver-virtio-gpu-2d.manifest' }
    )) {
        if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
            throw "VirtIO-GPU build did not produce $($artifact.Source)."
        }
        Copy-Item -LiteralPath $artifact.Source `
            -Destination (Join-Path $bootRoot $artifact.File) -Force
    }
    foreach ($module in @(
        @{ File = 'driver-virtio-gpu-2d.elf'; Id = 'driver:virtio-gpu-2d-x86_64' },
        @{ File = 'driver-virtio-gpu-2d.manifest'; Id = 'manifest:driver:virtio-gpu-2d-x86_64' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($VirtioSound) {
    & 'scripts/build-virtio-sound-driver.ps1'
    if ($LASTEXITCODE) { throw 'Could not build the opt-in VirtIO-Sound driver.' }
    foreach ($artifact in @(
        @{ Source = 'build/virtio-sound-x86_64/virtio-sound-output.bin'; File = 'driver-virtio-sound-output.bin' },
        @{ Source = 'build/virtio-sound-x86_64/virtio-sound-output.manifest'; File = 'driver-virtio-sound-output.manifest' }
    )) {
        if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
            throw "VirtIO-Sound build did not produce $($artifact.Source)."
        }
        Copy-Item -LiteralPath $artifact.Source `
            -Destination (Join-Path $bootRoot $artifact.File) -Force
    }
    foreach ($module in @(
        @{ File = 'driver-virtio-sound-output.bin'; Id = 'driver:virtio-sound-output-x86_64' },
        @{ File = 'driver-virtio-sound-output.manifest'; Id = 'manifest:driver:virtio-sound-output-x86_64' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($DockOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $KeyboardMoveOnly) {
    $templateLines += 'module_path: boot():/os-wayland-welcome.elf'
    $templateLines += 'module_string: user:os-wayland-welcome-dock-secondary'
}
if ($AppLaunchOnly -or $TextInputOnly -or $PointerSpeedOnly) {
    $templateLines += 'module_path: boot():/os-wayland-welcome.elf'
    $templateLines += 'module_string: user:os-wayland-app-launch-smoke'
}
$requiredPeSmokeModules = @(
    @{ File = 'windows-pe-smoke.exe'; Id = 'windows:pe-smoke' },
    @{ File = 'windows-pe-smoke-dll.dll'; Id = 'windows:pe-smoke-dll' },
    @{ File = 'windows-pe-win32-smoke.exe'; Id = 'windows:pe-win32-smoke' },
    @{ File = 'kernel32.dll'; Id = 'windows:kernel32' },
    @{ File = 'msvcrt.dll'; Id = 'windows:msvcrt' },
    @{ File = 'windows-pe-msvcrt-smoke.exe'; Id = 'windows:pe-msvcrt-smoke' }
)
foreach ($module in $requiredPeSmokeModules) {
    if ($templateLines -contains "module_string: $($module.Id)") { continue }
    if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
            -PathType Leaf)) {
        throw "Wayland profile requires the kernel PE smoke module $($module.File)."
    }
    $templateLines += "module_path: boot():/$($module.File)"
    $templateLines += "module_string: $($module.Id)"
}
Set-Content -LiteralPath $templatePath -Value $templateLines -Encoding ascii
& node 'scripts/make-limine-config.js' $templatePath $bootRoot `
    (Join-Path $bootRoot 'limine.conf')
if ($LASTEXITCODE) { throw 'Could not generate the Wayland QEMU test configuration.' }
& node 'scripts/verify-limine-config.js' $bootRoot
if ($LASTEXITCODE) {
    throw 'x86-64 ESP Limine paths are stale; rebuild hashes before QEMU acceptance.'
}
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$logName = if ($AppLaunchOnly) {
    'qemu-x86-wayland-app-launch.log'
} elseif ($SimulateGpuHotplug) {
    'qemu-x86-wayland-gpu-hotplug.log'
} elseif ($TextInputOnly) {
    'qemu-x86-wayland-text-input.log'
} elseif ($PointerSpeedOnly) {
    'qemu-x86-wayland-pointer-speed.log'
} else {
    'qemu-x86-wayland.log'
}
$log = Join-Path $repoRoot "build/$logName"
$portProbe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$portProbe.Start()
$qmpPort = ([Net.IPEndPoint]$portProbe.LocalEndpoint).Port
$portProbe.Stop()
$cpuArguments = if ($RequireDpdkEal) { @('-cpu', 'Westmere') } else { @() }
$arguments = @(
    '-machine', 'q35', '-m', $MemoryMiB.ToString(), '-smp', '4'
) + $cpuArguments + @(
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2',
    '-drive', 'if=none,id=ahci-disk,format=raw,file=build/ext2-demo.img',
    '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
    '-drive', "format=raw,file=fat:rw:$bootRoot",
    '-qmp', "tcp:127.0.0.1:$qmpPort,server=on,wait=off",
    '-serial', "file:$log", '-serial', 'null',
    '-no-reboot', '-no-shutdown')
if ($ShowDisplay) {
    $arguments += @('-display', 'gtk')
} else {
    $arguments += @('-display', 'none')
}
if ($VirtioVgaFramebuffer) {
    # Use VirtIO VGA as the firmware-selected primary display. The OS continues
    # through its existing Limine framebuffer ABI; this is a scanout path, not
    # a guest VirtIO-GPU command-queue or 3D acceleration driver.
    $arguments += @(
        '-vga', 'none',
        '-device', 'pcie-root-port,id=rp3,chassis=3,slot=3',
        '-device', 'virtio-vga,bus=rp3'
    )
}
if ($VirtioGpu) {
    # This is the explicit opt-in path: stage the isolated driver and manifest
    # above, then expose the VirtIO function behind its own IOMMU root port.
    $arguments += @(
        '-device', 'pcie-root-port,id=rp3,chassis=3,slot=3',
        '-device', 'virtio-gpu-pci,bus=rp3,iommu_platform=on,vectors=0'
    )
}
if ($VirtioSound) {
    # The null backend is portable and still exercises device-to-backend PCM
    # consumption. Choose a host-supported QEMU backend for audible output.
    $arguments += @(
        '-audiodev', "$AudioBackend,id=os_audio",
        '-device', 'pcie-root-port,id=rp4,chassis=4,slot=4',
        '-device', 'virtio-sound-pci,audiodev=os_audio,bus=rp4,iommu_platform=on'
    )
}
if ($DebugFaultCpu) {
    $arguments += @(
        '-d', 'cpu',
        '-D', 'build/qemu-x86-fault-cpu.log',
        '-dfilter', '0x100417d00+0x100,0x100418000+0x100')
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
Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
$process = [Diagnostics.Process]::Start($start)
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
function Test-VirtioGpuHotplug([string]$text) {
    $initial = [regex]::Match($text,
        'Wayland compositor service: GPU output endpoint active \((\d+x\d+)\)')
    if (-not $initial.Success) { return $false }
    $position = 0
    foreach ($marker in @(
        'virtio-gpu: display disconnected',
        'Wayland compositor service: GPU output suspended',
        'Wayland compositor service: GPU output configuration applied (1024x768)',
        "Wayland compositor service: GPU output configuration applied ($($initial.Groups[1].Value))"
    )) {
        $position = $text.IndexOf($marker, $position, [StringComparison]::Ordinal)
        if ($position -lt 0) { return $false }
        $position += $marker.Length
    }
    return $true
}
function Send-QmpEvents([int]$port, $events, [string]$commandId) {
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.ReceiveTimeout = 4000
        $client.SendTimeout = 4000
        $client.Connect([Net.IPAddress]::Loopback, $port)
        $stream = $client.GetStream()
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $false, 1024, $true)
        $writer = [IO.StreamWriter]::new($stream, [Text.Encoding]::UTF8, 1024, $true)
        $writer.NewLine = "`r`n"
        $writer.AutoFlush = $true
        if (-not $reader.ReadLine()) { throw 'QMP greeting was empty' }
        $writer.WriteLine('{"execute":"qmp_capabilities","id":"caps"}')
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne 'caps'))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "QMP capability negotiation failed: $reply"
        }
        $request = @{ execute = 'input-send-event'; arguments = @{ events = $events }; id = $commandId } |
            ConvertTo-Json -Compress -Depth 8
        $writer.WriteLine($request)
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne $commandId))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "QMP input injection failed: $reply"
        }
    } finally {
        if ($writer) { $writer.Dispose() }
        if ($reader) { $reader.Dispose() }
        $client.Dispose()
    }
}
function Send-QmpPointerSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 325 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 165 } }
    ) 'motion'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 25 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 35 } }
    ) 'motion-in-region'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'button-up'
    Write-Output 'QMP injected relative mouse motion and left click.'
}
function Send-QmpDockClick([int]$port, [int]$pointerX, [int]$pointerY,
                           [int]$screenWidth, [int]$screenHeight,
                           [int]$windowCount, [int]$focusedIndex) {
    $left = if ($screenWidth -ge 120) { 58 } elseif ($screenWidth -ge 48) { 32 } else { $screenWidth }
    $available = if ($screenWidth -gt ($left + 8)) {
        $screenWidth - $left - 8
    } else { 0 }
    if ($windowCount -lt 2 -or $focusedIndex -lt 0 -or
        $focusedIndex -ge $windowCount -or $screenHeight -le 0) {
        throw 'Dock focus smoke requires at least two ready windows and a focused item.'
    }
    $gap = if ($windowCount -gt 1) { 4 } else { 0 }
    $totalGaps = ($windowCount - 1) * $gap
    $buttonWidth = if ($available -gt $totalGaps) {
        [int][Math]::Truncate(($available - $totalGaps) / $windowCount)
    } else { 1 }
    $buttonWidth = [Math]::Min(144, $buttonWidth)
    if ($buttonWidth -le 0) {
        throw 'Dock geometry is empty; cannot inject a Dock click.'
    }
    $totalWidth = $windowCount * $buttonWidth + $totalGaps
    $startX = $left + [int][Math]::Truncate(
        [Math]::Max(0, $available - $totalWidth) / 2)
    $targetIndex = if ($focusedIndex -eq 0) { 1 } else { 0 }
    $targetX = $startX + $targetIndex * ($buttonWidth + $gap) +
        [int][Math]::Truncate($buttonWidth / 2)
    $barHeight = if ($screenHeight -lt 120) {
        if ($screenHeight -lt 32) { $screenHeight } else { 28 }
    } elseif ($screenHeight -lt 240) { 36 } else { 48 }
    $targetY = $screenHeight - [int][Math]::Truncate($barHeight / 2)
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $deltaX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "dock-motion-$([Guid]::NewGuid().ToString('N'))"
        $deltaX -= $stepX
        $deltaY -= $stepY
        Start-Sleep -Milliseconds 120
    }
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'dock-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'dock-button-up'
    Start-Sleep -Milliseconds 150
    $script:lastQmpPointerX = $targetX
    $script:lastQmpPointerY = $targetY
    Write-Output "QMP clicked Dock item $targetIndex of $windowCount at ($targetX,$targetY)."
}
function Send-QmpCoordinateClick([int]$port, [int]$pointerX, [int]$pointerY,
                                 [int]$targetX, [int]$targetY,
                                 [string]$name) {
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $deltaX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "$name-motion-$([Guid]::NewGuid().ToString('N'))"
        $deltaX -= $stepX
        $deltaY -= $stepY
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) "$name-down"
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) "$name-up"
    Start-Sleep -Milliseconds 150
    $script:lastQmpPointerX = $targetX
    $script:lastQmpPointerY = $targetY
}
function Send-QmpFocusSettings([int]$port, [string]$serialLog,
                               [int]$settingsX, [int]$settingsY) {
    $text = Read-SerialLog $serialLog
    $enteredAt = $text.LastIndexOf('Settings keyboard focus entered',
        [StringComparison]::Ordinal)
    $leftAt = $text.LastIndexOf('Settings keyboard focus left',
        [StringComparison]::Ordinal)
    if ($enteredAt -le $leftAt) {
        Send-QmpCoordinateClick $port $script:lastQmpPointerX `
            $script:lastQmpPointerY ($settingsX + 296) `
            ($settingsY + 10) 'settings-exposed-focus'
        Start-Sleep -Milliseconds 350
        $text = Read-SerialLog $serialLog
        $enteredAt = $text.LastIndexOf('Settings keyboard focus entered',
            [StringComparison]::Ordinal)
        $leftAt = $text.LastIndexOf('Settings keyboard focus left',
            [StringComparison]::Ordinal)
    }
    if ($enteredAt -le $leftAt) {
        throw 'Settings exposed-content click did not transfer keyboard focus.'
    }
    Write-Output 'QMP focused Settings through its exposed client area.'
}
function Send-QmpWorkspaceControlSmoke([int]$port, [int]$pointerX,
                                       [int]$pointerY, [int]$settingsX,
                                       [int]$settingsY, [string]$serialLog) {
    if ($script:lastQmpPointerX -ge 0 -and $script:lastQmpPointerY -ge 0) {
        $pointerX = $script:lastQmpPointerX
        $pointerY = $script:lastQmpPointerY
    }
    Send-QmpFocusSettings $port $serialLog $settingsX $settingsY
    $pointerX = $script:lastQmpPointerX
    $pointerY = $script:lastQmpPointerY
    Send-QmpCoordinateClick $port $pointerX $pointerY `
        ($settingsX + 250) ($settingsY + 37) 'settings-desktop-tab'
    Send-QmpCoordinateClick $port ($settingsX + 250) ($settingsY + 37) `
        ($settingsX + 230) ($settingsY + 94) 'settings-next-window'
    Send-QmpCoordinateClick $port ($settingsX + 230) ($settingsY + 94) `
        ($settingsX + 250) ($settingsY + 122) 'settings-move-next-workspace'
    Send-QmpCoordinateClick $port ($settingsX + 250) ($settingsY + 122) `
        ($settingsX + 80) ($settingsY + 153) 'settings-keyboard-layout'
    Send-QmpCoordinateClick $port ($settingsX + 80) ($settingsY + 153) `
        ($settingsX + 160) ($settingsY + 37) 'settings-apps-tab'
    Write-Output "QMP moved the selected window and opened the Settings apps page at ($settingsX,$settingsY)."
}
function Send-QmpSettingsClipboardTest([int]$port, [int]$settingsX,
                                       [int]$settingsY, [string]$serialLog) {
    Send-QmpFocusSettings $port $serialLog $settingsX $settingsY
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($settingsX + 160) ($settingsY + 122) `
        'settings-clipboard-clear'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($settingsX + 212) ($settingsY + 122) `
        'settings-clipboard-roundtrip'
    Write-Output "QMP cleared the existing Settings selection and ran clipboard controls at ($settingsX,$settingsY)."
}
function Send-QmpPointerSpeedSmoke([int]$port, [int]$settingsX,
                                   [int]$settingsY, [int]$providerX) {
    $raiseOffsetX = if ($providerX -gt $settingsX) { 8 } else { 310 }
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($settingsX + $raiseOffsetX) ($settingsY + 90) `
        'settings-pointer-speed-focus'
    Send-QmpCoordinateClick $port ($settingsX + $raiseOffsetX) ($settingsY + 90) `
        ($settingsX + 250) ($settingsY + 37) 'settings-pointer-speed-desktop'
    Send-QmpCoordinateClick $port ($settingsX + 250) ($settingsY + 37) `
        ($settingsX + 80) ($settingsY + 171) 'settings-pointer-speed'
    Write-Output "QMP opened Settings Desktop and changed the pointer-speed preset at ($settingsX,$settingsY)."
}
function Send-QmpDockLauncherSmoke([int]$port, [int]$pointerX,
                                  [int]$pointerY, [int]$screenWidth,
                                  [int]$screenHeight, [int]$row = 1) {
    $barHeight = if ($screenHeight -lt 120) {
        if ($screenHeight -lt 32) { $screenHeight } else { 28 }
    } elseif ($screenHeight -lt 240) { 36 } else { 48 }
    $dockTop = $screenHeight - $barHeight
    $launcherX = if ($screenWidth -ge 120) { 32 } elseif ($screenWidth -ge 48) { 16 } else { [int][Math]::Truncate($screenWidth / 2) }
    $launcherY = $dockTop + [int][Math]::Truncate($barHeight / 2)
    Send-QmpCoordinateClick $port $pointerX $pointerY $launcherX $launcherY 'dock-launcher-open'

    $menuHeight = 4 + 24 + ($appCatalogCount * 24)
    $menuY = if ($dockTop -gt ($menuHeight + 4)) {
        $dockTop - $menuHeight - 4
    } else { 0 }
    $menuWidth = [Math]::Min(208, $screenWidth)
    $menuX = if ($screenWidth -gt ($menuWidth + 16)) { 8 } else { 0 }
    $itemX = $menuX + [int][Math]::Truncate($menuWidth / 2)
    $itemY = $menuY + 2 + 24 + ($row * 24) + 12
    Send-QmpCoordinateClick $port $launcherX $launcherY $itemX $itemY "dock-launcher-row-$row"
    Write-Output "QMP opened the OS Dock launcher and selected row $row at ($itemX,$itemY)."
}
function Send-QmpDockLauncherKeyboardSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-meta-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'spc' } } }
    ) 'dock-launcher-space-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'spc' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-hotkey-up'
    foreach ($index in 1..2) {
        Start-Sleep -Milliseconds 100
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'down' } } }
        ) "dock-launcher-down-$index"
        Start-Sleep -Milliseconds 100
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'down' } } }
        ) "dock-launcher-down-up-$index"
    }
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'dock-launcher-enter-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'dock-launcher-enter-up'
    Write-Output 'QMP opened the OS Dock with Super+Space and selected Hello OS by keyboard.'
}
function Send-QmpDockLauncherEscapeSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-escape-meta-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'spc' } } }
    ) 'dock-launcher-escape-space-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'spc' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-escape-hotkey-up'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'dock-launcher-escape-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'dock-launcher-escape-up'
    Write-Output 'QMP reopened the OS Dock with Super+Space and dismissed it with Escape.'
}
function Send-QmpWheelSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'wheel-up' } }
    ) 'wheel-up-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'wheel-up' } }
    ) 'wheel-up-release'
    Write-Output 'QMP injected a vertical wheel-up event.'
}
function Send-QmpExplorerSmoke([int]$port) {
    foreach ($button in @('side', 'extra')) {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $true; button = $button } }
        ) "explorer-$button-down"
        Start-Sleep -Milliseconds 80
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = $button } }
        ) "explorer-$button-up"
        Start-Sleep -Milliseconds 80
    }
    foreach ($button in @('wheel-left', 'wheel-right')) {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $true; button = $button } }
        ) "explorer-$button-down"
        Start-Sleep -Milliseconds 80
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = $button } }
        ) "explorer-$button-up"
        Start-Sleep -Milliseconds 80
    }
    Write-Output 'QMP injected Explorer side/extra buttons and left/right wheel events.'
}
function Send-QmpClipboardFocusClick([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'clipboard-consumer-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'clipboard-consumer-up'
    Write-Output 'QMP focused the clipboard consumer window.'
}
function Send-QmpClipboardSourceFocus([int]$port, [int]$dx, [int]$dy) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = $dx } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = $dy } }
    ) 'clipboard-source-serial-motion'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'clipboard-source-serial-down'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'clipboard-source-serial-up'
    Write-Output 'QMP created a fresh clipboard-selection input serial.'
}
function Send-QmpClipboardRestore([int]$port, [int]$dx, [int]$dy) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = $dx } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = $dy } }
    ) 'clipboard-source-motion'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'clipboard-source-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'clipboard-source-up'
    Write-Output 'QMP restored focus to the clipboard source window.'
}
function Send-QmpRelativeMove([int]$port, [int]$dx, [int]$dy,
                              [string]$name) {
    $remainingX = $dx
    $remainingY = $dy
    $step = 0
    while ($remainingX -ne 0 -or $remainingY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $remainingX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $remainingY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "$name-motion-$step"
        $remainingX -= $stepX
        $remainingY -= $stepY
        $step++
        Start-Sleep -Milliseconds 120
    }
}
function Send-QmpLeftButtonDown([int]$port, [string]$name) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) "$name-down"
}
function Send-QmpLeftButtonUp([int]$port, [string]$name) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) "$name-up"
}
function Send-QmpLeftClick([int]$port, [string]$name) {
    Send-QmpLeftButtonDown $port $name
    Start-Sleep -Milliseconds 160
    Send-QmpLeftButtonUp $port $name
}
function Send-QmpDragDropSmoke([int]$port, [int]$startDx, [int]$startDy,
                               [int]$targetDx, [int]$targetDy, [string]$serialLog) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = $startDx } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = $startDy } }
    ) 'dnd-source-motion'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'dnd-source-button-down'
    Start-Sleep -Milliseconds 400
    $halfX = [int][math]::Truncate($targetDx / 2)
    $halfY = [int][math]::Truncate($targetDy / 2)
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = $halfX } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = $halfY } }
    ) 'dnd-target-enter'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = ($targetDx - $halfX) } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = ($targetDy - $halfY) } }
    ) 'dnd-target-motion'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 2 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 2 } }
    ) 'dnd-target-in-window-motion'
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    $accepted = $false
    try {
        while ([DateTime]::UtcNow -lt $deadline) {
            if ((Read-SerialLog $serialLog).Contains('Wayland DnD target accepted COPY')) {
                $accepted = $true
                break
            }
            Start-Sleep -Milliseconds 100
        }
    } finally {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
        ) 'dnd-target-button-up'
    }
    if (-not $accepted) { throw 'The Wayland drag target did not accept COPY.' }
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while (-not (Read-SerialLog $serialLog).Contains('Wayland DnD source focus restore ready')) {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Wayland drag restore did not start.' }
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = (-$targetDx) } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = (-$targetDy) } }
    ) 'dnd-source-restore-motion'
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while (-not (Read-SerialLog $serialLog).Contains('Wayland DnD source pointer arrived')) {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Wayland drag source pointer did not arrive.' }
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'dnd-source-restore-down'
    Start-Sleep -Milliseconds 800
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'dnd-source-restore-up'
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while (-not (Read-SerialLog $serialLog).Contains('Wayland DnD pointer focus restored PASS')) {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Wayland drag source focus was not restored.' }
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = (-$startDx) } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = (-$startDy) } }
    ) 'dnd-original-pointer-restore'
    Write-Output 'QMP injected a Wayland drag-and-drop gesture and restored source focus.'
}
function Send-QmpMoveSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'move-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 35 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 24 } }
    ) 'move-drag'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'move-button-up'
    Write-Output 'QMP injected an xdg_toplevel drag.'
}
function Send-QmpResizeSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'resize-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 40 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 30 } }
    ) 'resize-drag'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'resize-button-up'
    Write-Output 'QMP injected an xdg_toplevel resize drag.'
}
function Send-QmpSubsurfacePointerSmoke([int]$port, [int]$pointerX,
                                        [int]$pointerY, [int]$targetX,
                                        [int]$targetY) {
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    $step = 0
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $deltaX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "subsurface-pointer-motion-$step"
        $deltaX -= $stepX
        $deltaY -= $stepY
        $step++
        Start-Sleep -Milliseconds 120
    }
    Write-Output "QMP moved the pointer from $pointerX,$pointerY into subsurface $targetX,$targetY."
}
function Send-QmpDecorationCloseSmoke([int]$port, [int]$pointerX,
                                      [int]$pointerY, [int]$targetX,
                                      [int]$targetY) {
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    $step = 0
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $deltaX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "decoration-close-motion-$step"
        $deltaX -= $stepX
        $deltaY -= $stepY
        $step++
        Start-Sleep -Milliseconds 120
    }
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'decoration-close-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'decoration-close-up'
    Write-Output "QMP clicked the OS decoration close control at $targetX,$targetY."
}
function Send-QmpPopupDismiss([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 250 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 200 } }
    ) 'popup-outside-motion'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'popup-outside-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'popup-outside-button-up'
    Write-Output 'QMP injected an outside click to dismiss the grabbed popup.'
}
function Send-QmpKeyboardSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'a' } } }
    ) 'key-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'a' } } }
    ) 'key-up'
    Write-Output 'QMP injected the A key press/release.'
}
function Send-QmpComposeSmoke([int]$port) {
    Send-QmpKeyTap $port 'compose' 'text-compose-start'
    Send-QmpKeyTap $port 'apostrophe' 'text-compose-acute'
    Send-QmpKeyTap $port 'e' 'text-compose-e'
    Write-Output 'QMP injected Compose, apostrophe, and E for the text-input smoke.'
}
function Send-QmpKeyTap([int]$port, [string]$qcode, [string]$label) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-down"
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-up"
    Start-Sleep -Milliseconds 100
}
function Send-QmpKeyboardLockSmoke([int]$port) {
    Send-QmpKeyTap $port 'num_lock' 'keypad-num-lock-on'
    Send-QmpKeyTap $port 'kp_7' 'keypad-num-lock-seven'
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'shift' } } }
    ) 'keypad-shift-down'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port 'kp_7' 'keypad-shift-seven'
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'shift' } } }
    ) 'keypad-shift-up'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port 'num_lock' 'keypad-num-lock-off'
    Send-QmpKeyTap $port 'kp_7' 'keypad-navigation-seven'
    Send-QmpKeyTap $port 'scroll_lock' 'keypad-scroll-lock-on'
    Send-QmpKeyTap $port 'scroll_lock' 'keypad-scroll-lock-off'
    Write-Output 'QMP injected Num Lock, Scroll Lock, KP7, and Shift+KP7 transitions.'
}
function Send-QmpAltF4([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-f4-alt-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f4' } } }
    ) 'alt-f4-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f4' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-f4-up'
    Write-Output 'QMP injected Alt+F4.'
}
function Send-QmpAltTab([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-tab-alt-down'
    Start-Sleep -Milliseconds 150
    for ($cycle = 0; $cycle -lt 3; $cycle++) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'tab' } } }
        ) "alt-tab-cycle-$cycle-down"
        Start-Sleep -Milliseconds 120
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'tab' } } }
        ) "alt-tab-cycle-$cycle-up"
        Start-Sleep -Milliseconds 300
    }
    Start-Sleep -Milliseconds 500
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-tab-alt-up'
    Write-Output 'QMP cycled three windows with Alt+Tab and released Alt.'
}
function Send-QmpAltF10([int]$port) {
    foreach ($toggle in 1..2) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } },
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f10' } } }
        ) "alt-f10-$toggle-down"
        Start-Sleep -Milliseconds 150
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f10' } } },
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
        ) "alt-f10-$toggle-up"
        Start-Sleep -Milliseconds 500
    }
    Write-Output 'QMP toggled the OS window manager maximize shortcut twice.'
}
function Send-QmpWelcomeResize([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-resize-alt-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f8' } } }
    ) 'welcome-resize-f8-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f8' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-resize-hotkey-up'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'welcome-resize-right-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'welcome-resize-right-up'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-resize-enter-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-resize-enter-up'
    Write-Output 'QMP requested a keyboard resize of the Welcome window.'
}
function Send-QmpWelcomeWindowMenuAction([int]$port, [int]$menuRow = 0) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-window-menu-alt-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f3' } } }
    ) 'welcome-window-menu-f3-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f3' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-window-menu-hotkey-up'
    Start-Sleep -Milliseconds 100
    for ($index = 0; $index -le $menuRow; $index++) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'down' } } }
        ) "welcome-window-menu-down-$index-down"
        Start-Sleep -Milliseconds 100
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'down' } } }
        ) "welcome-window-menu-down-$index-up"
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-window-menu-enter-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-window-menu-enter-up'
    Write-Output "QMP opened the OS window menu and selected row $menuRow."
}
function Send-QmpMinimizedDockRestore([int]$port, [int]$pointerX,
                                     [int]$pointerY, [int]$screenWidth,
                                     [int]$screenHeight) {
    if ($screenWidth -le 0 -or $screenHeight -le 0) {
        throw 'Minimized-window Dock restore requires a nonempty output.'
    }
    $left = if ($screenWidth -ge 120) { 58 } elseif ($screenWidth -ge 48) { 32 } else { $screenWidth }
    $available = if ($screenWidth -gt ($left + 8)) {
        $screenWidth - $left - 8
    } else { 0 }
    if ($available -le 0) {
        throw 'Minimized-window Dock restore has no available button area.'
    }
    $buttonWidth = [Math]::Min(144, $available)
    $startX = $left + [int][Math]::Truncate(
        [Math]::Max(0, $available - $buttonWidth) / 2)
    $targetX = $startX + [int][Math]::Truncate($buttonWidth / 2)
    $barHeight = if ($screenHeight -lt 120) {
        if ($screenHeight -lt 32) { $screenHeight } else { 28 }
    } elseif ($screenHeight -lt 240) { 36 } else { 48 }
    $targetY = $screenHeight - [int][Math]::Truncate($barHeight / 2)
    Send-QmpCoordinateClick $port $pointerX $pointerY $targetX $targetY `
        'minimized-window-dock-restore'
    Write-Output "QMP clicked the minimized Welcome Dock item at $targetX,$targetY."
}
function Send-QmpKeyboardMoveSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f7' } } }
    ) 'keyboard-move-cancel-hotkey-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f7' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'keyboard-move-cancel-hotkey-up'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'keyboard-move-cancel-right-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'keyboard-move-cancel-right-up'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'keyboard-move-cancel-escape-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'keyboard-move-cancel-escape-up'
    Start-Sleep -Milliseconds 250

    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f7' } } }
    ) 'keyboard-move-commit-hotkey-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f7' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'keyboard-move-commit-hotkey-up'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'down' } } }
    ) 'keyboard-move-commit-down-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'down' } } }
    ) 'keyboard-move-commit-down-up'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'keyboard-move-commit-enter-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'keyboard-move-commit-enter-up'
    Write-Output 'QMP canceled and committed OS keyboard window moves.'
}
try {
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    $waylandPassed = $false
$sdlPassed = $false
    $mesaPassed = $false
    $dpdkEalPassed = $false
    $cherryUsbPosixPassed = $false
    $pointerInjected = $false
    $pointerAxisInjected = $false
    $pointerExplorerInjected = $false
    $clipboardSourceInjected = $false
    $clipboardFocusInjected = $false
    $clipboardFocusClickInjected = $false
    $clipboardRestoreInjected = $false
    $primarySelectionMoveInjected = $false
    $primarySelectionFocusInjected = $false
    $primarySelectionRestoreMoveInjected = $false
    $primarySelectionRestoreInjected = $false
    $dragDropInjected = $false
    $moveInjected = $false
    $resizeInjected = $false
    $subsurfacePointerInjected = $false
    $decorationCloseInjected = $false
    $decorationClosePassed = $false
    $popupPressInjected = $false
    $popupDismissInjected = $false
    $keyboardInjected = $false
    $composeInjected = $false
    $desktopInputComposeInjected = $false
    $desktopInputWelcomeClickInjected = $false
    $desktopInputApostropheInjected = $false
    $desktopInputEInjected = $false
    $desktopInputPopupRendered = $false
    $desktopInputPreeditPassed = $false
    $desktopInputCommitPassed = $false
    $desktopInputPopupHidden = $false
    $desktopInputPassed = $false
    $keyboardLockInjected = $false
    $dockClickInjected = $false
    $dockClickPassed = $false
    $dockFocusPassed = $false
    $dockLauncherClickInjected = $false
    $dockLauncherPassed = $false
    $dockLauncherKeyboardInjected = $false
    $dockLauncherKeyboardPassed = $false
    $dockLauncherEscapeInjected = $false
    $dockLauncherEscapePassed = $false
    $altF4Injected = $false
    $altF4Passed = $false
    $altTabInjected = $false
    $altTabPassed = $false
    $altTabFocusEntriesBefore = 0
    $altF10Injected = $false
    $altF10MaximizePassed = $false
    $altF10RestorePassed = $false
    $altF10Passed = $false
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
    $appLaunchPassed = $false
    $workspaceInjected = $false
    $workspacePassed = $false
    $settingsClipboardPassed = $false
    $settingsKeyboardLayoutPassed = $false
    $settingsPointerSpeedPassed = $false
    $settingsPointerSpeedInjected = $false
    $settingsCrossClientPassed = $false
    $clipboardProviderClickInjected = $false
    $clipboardProviderClickAttemptCount = 0
    $settingsClipboardTestInjected = $false
    $clipboardDockLaunchInjected = $false
    $clipboardDockActivationPassed = $false
    $clipboardDockLaunchCountBefore = 0
    $clipboardDockWithheldCountBefore = 0
    $forceQuitInjected = $false
    $forceQuitInstanceId = ''
    $forceQuitAccepted = $false
    $forceQuitDisconnectedClientCount = 0
    $forceQuitClientDisconnected = $false
    $forceQuitSurfaceReclaimed = $false
    $forceQuitPassed = $false
    $script:lastQmpPointerX = -1
    $script:lastQmpPointerY = -1
    $dockTargetIndex = -1
    $kernelFailed = $false
    $portIoSandboxPassed = $false
    $smpProgressPassed = $false
    $dpdkEalFailed = $false
    $virtioGpuInitPassed = $false
    $virtioGpuProviderPassed = $false
    $virtioGpuPresentPassed = $false
    $virtioGpuHotplugPassed = -not $SimulateGpuHotplug
    while ([DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 500
        if (Test-Path -LiteralPath $log) {
            $text = Read-SerialLog $log
            $smpProgressPassed = $text.Contains('smp pinned progress PASS: 4 CPUs')
            if ($VirtioGpu) {
                $virtioGpuInitPassed = $text.Contains(
                    'virtio-gpu: 2D control queue ready')
                $virtioGpuProviderPassed = $text.Contains(
                    'Wayland compositor service: GPU output endpoint active')
                $virtioGpuPresentPassed = $text.Contains(
                    'virtio-gpu: first frame presented')
                if ($SimulateGpuHotplug) {
                    $virtioGpuHotplugPassed = Test-VirtioGpuHotplug $text
                }
            }
            $settingsClipboardPassed = $text.Contains(
                'Settings Clipboard: cleared regular and primary selections without serial PASS') -and
                $text.Contains('Wayland ext_data_control_v1 regular/primary source transfer/receive/clear PASS')
            $settingsCrossClientPassed = $text.Contains(
                'Wayland ext_data_control_v1 Settings received ordinary clipboard data from an unprivileged Linux app PASS')
            $settingsClipboardPassed = $settingsClipboardPassed -and
                $settingsCrossClientPassed
            $settingsKeyboardLayoutPassed =
                $text.Contains('Settings Wayland XKB keymap received: US PASS (event=1)') -and
                $text.Contains('Wayland keyboard layout changed to English (US, Dvorak)') -and
                [regex]::IsMatch($text,
                    'Settings Wayland XKB keymap received: US-Dvorak PASS \(event=([2-9]|[1-9][0-9]+)\)')
            $settingsPointerSpeedPassed = $text.Contains(
                'Wayland pointer speed changed to 125%')
            if ($text.Contains('KERNEL PANIC') -or
                $text.Contains('kernel panic')) {
                $kernelFailed = $true
                break
            }
            if ($text.Contains('USER FAULT') -and
                $text.Contains('after linux-wayland-framebuffer')) {
                break
            }
            if (($DockOnly -or $AltF4Only) -and -not $dockClickInjected -and
                $text -match 'Wayland Dock windows ready: count=2 focused=(-?\d+) pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)') {
                $focusedIndex = [int]$Matches[1]
                if ($AltF4Only) {
                    $dockTargetIndex = 1
                    if ($focusedIndex -eq 1) {
                        $dockFocusPassed = $true
                    } else {
                        Send-QmpDockClick $qmpPort ([int]$Matches[2]) `
                            ([int]$Matches[3]) ([int]$Matches[4]) `
                            ([int]$Matches[5]) 2 $focusedIndex
                    }
                } else {
                    $dockTargetIndex = if ($focusedIndex -eq 0) { 1 } else { 0 }
                    Send-QmpDockClick $qmpPort ([int]$Matches[2]) `
                        ([int]$Matches[3]) ([int]$Matches[4]) `
                        ([int]$Matches[5]) 2 $focusedIndex
                }
                $dockClickInjected = $true
            }
            if ($PointerSpeedOnly -and $script:lastQmpPointerX -lt 0 -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                $script:lastQmpPointerX = [int]$Matches[3]
                $script:lastQmpPointerY = [int]$Matches[4]
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $script:lastQmpPointerX -lt 0 -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                $script:lastQmpPointerX = [int]$Matches[3]
                $script:lastQmpPointerY = [int]$Matches[4]
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and -not $desktopInputWelcomeClickInjected -and
                $script:lastQmpPointerX -ge 0 -and
                $text.Contains('Wayland input method service activated')) {
                $welcomeBounds = [regex]::Match($text,
                    'Desktop Session: auto-activated instance \d+ window \d+ \(Welcome to your OS\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
                if ($welcomeBounds.Success) {
                    $welcomeX = [int]$welcomeBounds.Groups[1].Value
                    $welcomeY = [int]$welcomeBounds.Groups[2].Value
                    Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                        $script:lastQmpPointerY ($welcomeX + 12) `
                        ($welcomeY + 12) 'welcome-window-raise'
                    Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                        $script:lastQmpPointerY ($welcomeX + 50) `
                        ($welcomeY + 124) 'welcome-text-input-focus'
                    $desktopInputWelcomeClickInjected = $true
                    Write-Output 'QMP focused the Welcome text-input line.'
                }
            }
            if ($AppLaunchOnly -and $desktopInputPassed -and
                -not $dockLauncherClickInjected -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                if ($script:lastQmpPointerX -lt 0 -or
                    $script:lastQmpPointerY -lt 0) {
                    $script:lastQmpPointerX = [int]$Matches[3]
                    $script:lastQmpPointerY = [int]$Matches[4]
                }
                Send-QmpDockLauncherSmoke $qmpPort `
                    $script:lastQmpPointerX $script:lastQmpPointerY `
                    ([int]$Matches[1]) ([int]$Matches[2])
                $dockLauncherClickInjected = $true
            }
            $clipboardProviderSelectionPublished = $text.Contains(
                'Clipboard Example: standard wl_data_device selection offered after user input')
            if ($AppLaunchOnly -and $desktopInputPassed -and
                -not $clipboardProviderSelectionPublished -and
                $clipboardProviderClickAttemptCount -lt 3 -and
                $script:lastQmpPointerX -ge 0 -and
                $text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(Clipboard Example\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)') {
                $providerX = [int]$Matches[1]
                $providerY = [int]$Matches[2]
                $clickX = $providerX + 160
                $clickY = $providerY + 90
                Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                    $script:lastQmpPointerY ($providerX + 296) `
                    ($providerY + 10) 'clipboard-example-exposed-focus'
                Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                    $script:lastQmpPointerY $clickX $clickY `
                    'clipboard-example-centered-source'
                $clipboardProviderClickAttemptCount++
                $clipboardProviderClickInjected = $true
                Write-Output "QMP raised Clipboard Example through its exposed client area and requested a selection at ($clickX,$clickY), attempt $clipboardProviderClickAttemptCount."
            }
            if ($WelcomeResizeOnly -and -not $welcomeResizeInjected -and
                $text.Contains('Wayland welcome: separate client connected')) {
                Send-QmpWelcomeResize $qmpPort
                $welcomeResizeInjected = $true
            }
            if ($WindowMenuOnly -and -not $windowMenuInjected -and
                $text.Contains('Wayland welcome: separate client connected')) {
                Send-QmpWelcomeWindowMenuAction $qmpPort
                $windowMenuInjected = $true
            }
            if ($KeyboardMoveOnly -and -not $keyboardMoveInjected -and
                $text.Contains('Wayland Dock windows ready: count=2')) {
                Send-QmpKeyboardMoveSmoke $qmpPort
                $keyboardMoveInjected = $true
            }
            if ($RequireDpdkEal -and
                ($text.Contains('DPDK EAL init failed:') -or
                 $text.Contains('DPDK runtime directory creation failed:') -or
                 ($text.Contains('USER FAULT invalid opcode') -and
                  $text.Contains('after linux-dpdk-eal')))) {
                $dpdkEalFailed = $true
                break
            }
            if ($RequireCherryUsbPosix -and
                ($text.Contains('CherryUSB POSIX OSAL smoke failed:') -or
                 $text.Contains('CherryUSB POSIX waiter did not start:'))) {
                break
            }
            if ($text.Contains('USER FAULT general protection') -and
                $text.Contains('after driver-portio-deny-selftest') -and
                $text.Contains('rip=400006') -and
                $text.Contains('driver isolation unauthorized port-I/O group teardown PASS')) {
                $portIoSandboxPassed = $true
            }
        if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $pointerInjected -and
                $text.Contains('Wayland pointer smoke ready')) {
                Send-QmpPointerSmoke $qmpPort
                $pointerInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $pointerAxisInjected -and
                $text.Contains('Wayland pointer axis wheel smoke ready')) {
                Send-QmpWheelSmoke $qmpPort
                $pointerAxisInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $pointerExplorerInjected -and
                $text.Contains('Wayland Explorer pointer smoke ready')) {
                Send-QmpExplorerSmoke $qmpPort
                $pointerExplorerInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $clipboardSourceInjected) {
                $clipboardSourceReady = [regex]::Match($text,
                    'Wayland clipboard serial source ready dx=(-?\d+) dy=(-?\d+)')
                if ($clipboardSourceReady.Success) {
                    Send-QmpClipboardSourceFocus $qmpPort `
                        ([int]$clipboardSourceReady.Groups[1].Value) `
                        ([int]$clipboardSourceReady.Groups[2].Value)
                    $clipboardSourceInjected = $true
                }
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $clipboardFocusInjected) {
                $clipboardReady = [regex]::Match($text,
                    'Wayland clipboard consumer focus smoke ready dx=(-?\d+) dy=(-?\d+)')
                if ($clipboardReady.Success) {
                    Send-QmpRelativeMove $qmpPort `
                        ([int]$clipboardReady.Groups[1].Value) `
                        ([int]$clipboardReady.Groups[2].Value) 'clipboard-consumer'
                    $clipboardFocusInjected = $true
                }
            }
            if ($clipboardFocusInjected -and -not $clipboardFocusClickInjected -and
                $text.Contains('Wayland clipboard receiver pointer arrived')) {
                Send-QmpClipboardFocusClick $qmpPort
                $clipboardFocusClickInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $clipboardRestoreInjected) {
                $clipboardRestore = [regex]::Match($text,
                    'Wayland clipboard source focus restore ready dx=(-?\d+) dy=(-?\d+)')
                if ($clipboardRestore.Success) {
                    Send-QmpClipboardRestore $qmpPort `
                        ([int]$clipboardRestore.Groups[1].Value) `
                        ([int]$clipboardRestore.Groups[2].Value)
                    $clipboardRestoreInjected = $true
                }
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $primarySelectionMoveInjected) {
                $primaryFocus = [regex]::Match($text,
                    'Wayland primary-selection pointer ready dx=(-?\d+) dy=(-?\d+)')
                if ($primaryFocus.Success) {
                    Send-QmpRelativeMove $qmpPort `
                        ([int]$primaryFocus.Groups[1].Value) `
                        ([int]$primaryFocus.Groups[2].Value) `
                        'primary-selection-receiver'
                    $primarySelectionMoveInjected = $true
                    Write-Output 'QMP moved to the primary-selection receiver.'
                }
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                $primarySelectionMoveInjected -and -not $primarySelectionFocusInjected -and
                $text.Contains('Wayland primary-selection click ready')) {
                Send-QmpLeftClick $qmpPort 'primary-selection-receiver'
                $primarySelectionFocusInjected = $true
                Write-Output 'QMP clicked the pointer-focused primary-selection receiver.'
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $primarySelectionRestoreMoveInjected) {
                $primaryRestore = [regex]::Match($text,
                    'Wayland primary-selection restore pointer ready dx=(-?\d+) dy=(-?\d+)')
                if ($primaryRestore.Success) {
                    Send-QmpRelativeMove $qmpPort `
                        ([int]$primaryRestore.Groups[1].Value) `
                        ([int]$primaryRestore.Groups[2].Value) `
                        'primary-selection-source-restore'
                    $primarySelectionRestoreMoveInjected = $true
                    Write-Output 'QMP moved the pointer back to the primary-selection source.'
                }
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                $primarySelectionRestoreMoveInjected -and -not $primarySelectionRestoreInjected -and
                $text.Contains('Wayland primary-selection restore click ready')) {
                Send-QmpLeftClick $qmpPort 'primary-selection-source-restore'
                $primarySelectionRestoreInjected = $true
                Write-Output 'QMP restored keyboard focus to the primary-selection source.'
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $dragDropInjected -and
                $text -match 'Wayland DnD QMP ready start_dx=(-?\d+) start_dy=(-?\d+) target_dx=(-?\d+) target_dy=(-?\d+)') {
                Send-QmpDragDropSmoke $qmpPort ([int]$Matches[1]) ([int]$Matches[2]) ([int]$Matches[3]) ([int]$Matches[4]) $log
                $dragDropInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $moveInjected -and
                $text.Contains('Wayland interactive move smoke ready')) {
                Send-QmpMoveSmoke $qmpPort
                $moveInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $resizeInjected -and
                $text.Contains('Wayland interactive resize smoke ready')) {
                Send-QmpResizeSmoke $qmpPort
                $resizeInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $subsurfacePointerInjected -and
                $text -match 'Wayland subsurface pointer smoke ready pointer_x=(-?\d+) pointer_y=(-?\d+) target_x=(-?\d+) target_y=(-?\d+)') {
                Send-QmpSubsurfacePointerSmoke $qmpPort `
                    ([int]$Matches[1]) ([int]$Matches[2]) `
                    ([int]$Matches[3]) ([int]$Matches[4])
                $subsurfacePointerInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $decorationCloseInjected -and
                $text -match 'Wayland decoration close QMP ready pointer_x=(-?\d+) pointer_y=(-?\d+) target_x=(-?\d+) target_y=(-?\d+)') {
                Send-QmpDecorationCloseSmoke $qmpPort `
                    ([int]$Matches[1]) ([int]$Matches[2]) `
                    ([int]$Matches[3]) ([int]$Matches[4])
                $decorationCloseInjected = $true
            }
            if ($text.Contains('Wayland decoration close button delivered xdg_toplevel.close PASS')) {
                $decorationClosePassed = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                -not $popupPressInjected -and
                $text.Contains('Wayland popup input serial ready')) {
                Send-QmpLeftButtonDown $qmpPort 'wayland-popup-grab-serial'
                $popupPressInjected = $true
                Write-Output 'QMP held a fresh pointer press for the popup grab request.'
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                -not $popupDismissInjected -and
                $text.Contains('Wayland popup grab ready')) {
                if ($popupPressInjected) {
                    Send-QmpLeftButtonUp $qmpPort 'wayland-popup-grab-serial'
                    Start-Sleep -Milliseconds 120
                }
                Send-QmpPopupDismiss $qmpPort
                $popupDismissInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $keyboardInjected -and
                $text.Contains('Wayland keyboard smoke ready')) {
                Send-QmpKeyboardSmoke $qmpPort
                $keyboardInjected = $true
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $desktopInputWelcomeClickInjected -and
                -not $desktopInputComposeInjected -and
                $text.Contains('Welcome text-input v3 focus entered') -and
                $text.Contains('Wayland input method service activated')) {
                Start-Sleep -Milliseconds 200
                Send-QmpKeyTap $qmpPort 'compose' 'desktop-text-compose-start'
                $desktopInputComposeInjected = $true
                Write-Output 'QMP injected Compose into the focused Welcome text field.'
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $desktopInputComposeInjected -and
                -not $desktopInputApostropheInjected -and
                $text.Contains('Wayland input-method popup cursor-anchored render PASS')) {
                $desktopInputPopupRendered = $true
                Send-QmpKeyTap $qmpPort 'apostrophe' 'desktop-text-compose-acute'
                $desktopInputApostropheInjected = $true
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $desktopInputApostropheInjected -and
                -not $desktopInputEInjected -and
                $text.Contains('Welcome text-input Compose first-key preedit PASS')) {
                $desktopInputPreeditPassed = $true
                Send-QmpKeyTap $qmpPort 'e' 'desktop-text-compose-e'
                $desktopInputEInjected = $true
            }
            if ($AppLaunchOnly -or $TextInputOnly) {
                $desktopInputPopupRendered = $desktopInputPopupRendered -or
                    $text.Contains('Wayland input-method popup cursor-anchored render PASS')
                $desktopInputPreeditPassed = $desktopInputPreeditPassed -or
                    $text.Contains('Welcome text-input Compose first-key preedit PASS')
                $desktopInputCommitPassed = $text.Contains(
                    'Welcome text-input committed UTF-8 acute-e PASS')
                $desktopInputPopupHidden = $text.Contains(
                    'Wayland input-method popup hide after commit PASS')
                $desktopInputPassed = $desktopInputComposeInjected -and
                    $desktopInputApostropheInjected -and $desktopInputEInjected -and
                    $desktopInputPopupRendered -and $desktopInputPreeditPassed -and
                    $desktopInputCommitPassed -and $desktopInputPopupHidden
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                -not $composeInjected -and
                $text.Contains('Wayland Compose text-input smoke ready')) {
                Send-QmpComposeSmoke $qmpPort
                $composeInjected = $true
            }
            if (-not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $keyboardLockInjected -and
                $text.Contains('Wayland keyboard lock/keypad smoke ready')) {
                Send-QmpKeyboardLockSmoke $qmpPort
                $keyboardLockInjected = $true
            }
            if ($text.Contains('Wayland compositor/client PASS:') -and
                $text.Contains('Wayland xdg_wm_base ping/pong and unresponsive timeout PASS') -and
                $text.Contains('Wayland xdg v7 constrained edges + suspended PASS') -and
                $text.Contains('Wayland xdg v5 version-gated states PASS') -and
                $text.Contains('Wayland xdg v6 version-gated states PASS') -and
                $text.Contains('Wayland wl_data_device clipboard selection/SCM_RIGHTS transfer/clear PASS') -and
                $text.Contains('Wayland primary selection serial authorization/SCM_RIGHTS transfer/clear PASS') -and
                $text.Contains('Wayland wl_data_device drag-and-drop COPY receive/finish PASS') -and
                $text.Contains('Wayland xdg_activation app_id mismatch rejection PASS') -and
                $text.Contains('Wayland xdg_activation delayed map and focus transfer PASS') -and
                $text.Contains('Wayland xdg_activation single-use token replay rejection PASS') -and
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
                $text.Contains('Wayland ext_data_control_v1 unregistered-client global filter PASS') -and
                $text.Contains('Wayland wp_cursor_shape_v1 runtime acceptance PASS') -and
                $text.Contains('Wayland wl_data_device_manager per-client source/device quota and slot-reuse PASS') -and
                $text.Contains('Wayland wp_fractional_scale_v1 preferred_scale=120/lifecycle PASS') -and
                $text.Contains('Wayland xdg minimized hide/focus/Alt+Tab-cycle restore PASS') -and
                $text.Contains('Wayland pointer constraints lock/unlock hint warp/no-relative-motion PASS') -and
                $decorationClosePassed -and
                $text.Contains('Wayland subsurface pointer focus PASS') -and
                $text.Contains('Wayland pointer cursor role/serial/render/hide PASS') -and
                $text.Contains('Wayland pointer enter and button delivery PASS') -and
                $text.Contains('Wayland legacy v5 axis_discrete order PASS') -and
                $text.Contains('Wayland pointer axis wheel/value120/frame PASS') -and
                $text.Contains('Wayland legacy v5 Explorer buttons/horizontal discrete PASS') -and
                $text.Contains('Wayland Explorer side buttons and horizontal wheel PASS') -and
                $text.Contains('Wayland input region hit-test PASS') -and
                $text.Contains('Wayland popup grab/outside-click dismissal PASS') -and
                $text.Contains('Wayland xdg_toplevel interactive move PASS') -and
                $text.Contains('Wayland xdg_toplevel interactive resize PASS') -and
                $text.Contains('Wayland late keyboard resource focus resync PASS') -and
                $text.Contains('Wayland XKB keymap, focus, key press/release PASS') -and
                $text.Contains('Wayland text-input v3 keyboard commit_string/done PASS') -and
                $text.Contains('Wayland text-input v3 Compose acute-e and preedit lifecycle PASS')) {
                if (-not $keyboardLockInjected -or
                    -not $text.Contains('Wayland XKB lock modifiers and Num Lock/Shift keypad text PASS')) {
                    throw 'Wayland Num Lock/Scroll Lock keypad input acceptance did not pass.'
                }
                $waylandPassed = $true
            }
            if ($DockOnly -and $text.Contains('Wayland dock activation handled')) {
                $dockClickPassed = $true
            }
            if (($DockOnly -or $AltF4Only) -and $dockTargetIndex -eq 1 -and
                $text.Contains('Wayland Dock secondary keyboard focus PASS')) {
                $dockFocusPassed = $true
            } elseif ($DockOnly -and $dockTargetIndex -eq 0 -and
                $text.Contains('Wayland Dock primary keyboard focus PASS')) {
                $dockFocusPassed = $true
            }
            if ($DockOnly -and $dockClickPassed -and $dockFocusPassed) {
                $waylandPassed = $true
            }
            if ($AltF4Only -and $dockFocusPassed -and -not $altF4Injected) {
                Send-QmpAltF4 $qmpPort
                $altF4Injected = $true
            }
            if ($AltF4Only -and
                $text.Contains('Wayland Dock secondary received close request') -and
                $text.Contains('Wayland Alt+F4 close and focus restore PASS')) {
                $altF4Passed = $true
                $waylandPassed = $true
            }
            if ($AltTabOnly -and -not $altTabInjected -and
                $text.Contains('Wayland Dock windows ready: count=2')) {
                $altTabFocusEntriesBefore = [regex]::Matches(
                    $text, 'Wayland task switcher client focus enter: role=(?:primary|secondary) count=\d+').Count
                Send-QmpAltTab $qmpPort
                $altTabInjected = $true
            }
            if ($AltF10Only -and -not $altF10Injected -and
                $text.Contains('Wayland Dock windows ready: count=2')) {
                Send-QmpAltF10 $qmpPort
                $altF10Injected = $true
            }
            if ($AltF10Only -and $altF10Injected -and
                $text.Contains('Wayland welcome: window maximized') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 1280x752') -and
                $text.Contains('Wayland welcome: retired SHM buffer reclaimed 320x180')) {
                $altF10MaximizePassed = $true
            }
            if ($AltF10Only -and $altF10Injected -and
                $text.Contains('Wayland welcome: window restored') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
                $text.Contains('Wayland welcome: retired SHM buffer reclaimed 1280x752') -and
                $altF10MaximizePassed) {
                $altF10RestorePassed = $true
                $altF10Passed = $true
                $waylandPassed = $true
            }
            if ($AltTabOnly -and $altTabInjected) {
                $cycles = [regex]::Matches(
                    $text, 'Wayland task switcher focus cycle PASS').Count
                $focusEntries = [regex]::Matches(
                    $text, 'Wayland task switcher client focus enter: role=(?:primary|secondary) count=\d+').Count
                $dismissals = [regex]::Matches(
                    $text, 'Wayland task switcher dismissed on Alt release').Count
                if ($cycles -ge 3 -and
                    $focusEntries -ge $altTabFocusEntriesBefore + 3 -and
                    $dismissals -ge 1) {
                    $altTabPassed = $true
                    $waylandPassed = $true
                }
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
                    if ($keyboardMoveCancelPassed -and $keyboardMoveCommitPassed) {
                        $keyboardMovePassed = $true
                        $waylandPassed = $true
                    }
                }
            }
            if ($AppLaunchOnly -and $text.Contains('Wayland Dock launched org.os.example.hello')) {
                $dockLauncherPassed = $true
            }
            if ($AppLaunchOnly -and $dockLauncherPassed -and
                -not $dockLauncherKeyboardInjected) {
                Send-QmpDockLauncherKeyboardSmoke $qmpPort
                $dockLauncherKeyboardInjected = $true
            }
            if ($AppLaunchOnly -and
                $text.Contains('Wayland Dock keyboard activation handled')) {
                $dockLauncherKeyboardPassed = $true
            }
            if ($AppLaunchOnly -and $dockLauncherKeyboardPassed -and
                -not $dockLauncherEscapeInjected) {
                Send-QmpDockLauncherEscapeSmoke $qmpPort
                $dockLauncherEscapeInjected = $true
            }
            if ($AppLaunchOnly -and
                $text.Contains('Wayland Dock keyboard dismissal handled')) {
                $dockLauncherEscapePassed = $true
            }
            if ($AppLaunchOnly -and $dockLauncherEscapePassed -and
                -not $workspaceInjected -and
                $text.Contains('Settings Desktop: selected window') -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)') {
                $screenWidth = [int]$Matches[1]
                $screenHeight = [int]$Matches[2]
                $settingsBounds = [regex]::Match($text,
                    'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
                if (-not $settingsBounds.Success) {
                    continue
                }
                $settingsX = [int]$settingsBounds.Groups[1].Value
                $settingsY = [int]$settingsBounds.Groups[2].Value
                $barHeight = if ($screenHeight -lt 120) {
                    if ($screenHeight -lt 32) { $screenHeight } else { 28 }
                } elseif ($screenHeight -lt 240) { 36 } else { 48 }
                $dockTop = $screenHeight - $barHeight
                $menuHeight = 4 + 24 + ($appCatalogCount * 24)
                $menuY = if ($dockTop -gt ($menuHeight + 4)) {
                    $dockTop - $menuHeight - 4
                } else { 0 }
                $menuWidth = [Math]::Min(208, $screenWidth)
                $menuX = if ($screenWidth -gt ($menuWidth + 16)) { 8 } else { 0 }
                $pointerX = $menuX + [int][Math]::Truncate($menuWidth / 2)
                $pointerY = $menuY + 2 + 24 + 24 + 12
                Send-QmpWorkspaceControlSmoke $qmpPort $pointerX `
                    $pointerY $settingsX $settingsY $log
                $workspaceInjected = $true
            }
            if ($AppLaunchOnly -and $workspaceInjected) {
                $movedWindow = [regex]::Match(
                    $text, 'Desktop Session: moved window (\d+) from workspace 1 to 2')
                if ($movedWindow.Success) {
                    $movedWindowId = $movedWindow.Groups[1].Value
                    foreach ($selection in [regex]::Matches(
                        $text, 'Settings Desktop: selected window (\d+) workspace 2')) {
                        if ($selection.Groups[1].Value -eq $movedWindowId) {
                            $workspacePassed = $true
                            break
                        }
                    }
                }
            }
            if ($AppLaunchOnly -and $workspaceInjected -and
                $settingsCrossClientPassed -and
                -not $settingsClipboardTestInjected) {
                if ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)') {
                    $settingsX = [int]$Matches[1]
                    $settingsY = [int]$Matches[2]
                    Send-QmpSettingsClipboardTest $qmpPort `
                        $settingsX $settingsY $log
                    $settingsClipboardTestInjected = $true
                }
            }
            if ($AppLaunchOnly -and $workspacePassed -and
                $settingsClipboardPassed -and
                -not $clipboardDockLaunchInjected -and
                $script:lastQmpPointerX -ge 0 -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)') {
                $clipboardDockLaunchCountBefore = [regex]::Matches(
                    $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)').Count
                $clipboardDockWithheldCountBefore = [regex]::Matches(
                    $text, 'Clipboard Example: privileged clipboard-control global withheld PASS').Count
                Send-QmpDockLauncherSmoke $qmpPort $script:lastQmpPointerX `
                    $script:lastQmpPointerY ([int]$Matches[1]) `
                    ([int]$Matches[2]) 3
                $clipboardDockLaunchInjected = $true
            }
            if ($AppLaunchOnly -and $clipboardDockLaunchInjected) {
                $dockClipboardLaunches = [regex]::Matches(
                    $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)')
                $dockClipboardWithheldCount = [regex]::Matches(
                    $text, 'Clipboard Example: privileged clipboard-control global withheld PASS').Count
                if ($dockClipboardLaunches.Count -gt $clipboardDockLaunchCountBefore) {
                    $instanceId = $dockClipboardLaunches[
                        $dockClipboardLaunches.Count - 1].Groups[1].Value
                    $activationPattern = "Desktop Session: auto-activated instance $instanceId window \d+ \(Clipboard Example\)"
                    $clipboardDockActivationPassed =
                        [regex]::IsMatch($text, $activationPattern) -and
                        $dockClipboardWithheldCount -gt $clipboardDockWithheldCountBefore
                }
            }
            if ($AppLaunchOnly -and $clipboardDockActivationPassed -and
                -not $forceQuitInjected) {
                $dockClipboardLaunches = [regex]::Matches(
                    $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)')
                if ($dockClipboardLaunches.Count -gt $clipboardDockLaunchCountBefore) {
                    $forceQuitInstanceId = $dockClipboardLaunches[
                        $dockClipboardLaunches.Count - 1].Groups[1].Value
                    Send-QmpWelcomeWindowMenuAction $qmpPort 3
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
                    "Wayland app window surface resource reclaimed instance=$forceQuitInstanceId")
                $forceQuitPassed = $forceQuitAccepted -and
                    $forceQuitClientDisconnected -and $forceQuitSurfaceReclaimed
            }
            if ($PointerSpeedOnly -and -not $settingsPointerSpeedInjected -and
                $script:lastQmpPointerX -ge 0) {
                $settingsBounds = [regex]::Match($text,
                    'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=(-?\d+) y=(-?\d+)')
                $providerBounds = [regex]::Match($text,
                    'Desktop Session: auto-activated instance \d+ window \d+ \(Clipboard Example\) bounds x=(-?\d+)')
                if ($settingsBounds.Success -and $providerBounds.Success) {
                    Send-QmpPointerSpeedSmoke $qmpPort `
                        ([int]$settingsBounds.Groups[1].Value) `
                        ([int]$settingsBounds.Groups[2].Value) `
                        ([int]$providerBounds.Groups[1].Value)
                    $settingsPointerSpeedInjected = $true
                }
            }
            if ($AppLaunchOnly -and
                $text.Contains("Welcome: desktop catalog returned $appCatalogCount entries") -and
                $text.Contains('Welcome: application launch smoke PASS') -and
                $text.Contains('Wayland ext_data_control_v1 Settings catalog capability bind/source/device/selection lifecycle PASS') -and
                $text.Contains('Clipboard Example: privileged clipboard-control global withheld PASS') -and
                $text.Contains('app-manager: launched org.os.system.welcome instance') -and
                $text.Contains('app-manager: launched org.os.example.hello instance') -and
                $text.Contains('app-manager: launched org.os.example.clipboard instance') -and
                $desktopInputPassed -and
                ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\)') -and
                $dockLauncherPassed -and $dockLauncherKeyboardPassed -and
                $dockLauncherEscapePassed) {
                $appLaunchPassed = $true
                $waylandPassed = $true
            }
            if ($WelcomeResizeOnly -and
                $text.Contains('Wayland welcome: resized SHM buffer to 336x180') -and
                $text.Contains('Wayland welcome: retired SHM buffer reclaimed 320x180')) {
                $welcomeResizePassed = $true
            }
            if ($WindowMenuOnly -and
                $text.Contains('Wayland welcome: window maximized')) {
                $windowMenuMaximizePassed = $true
            }
            if ($WindowMenuOnly -and $windowMenuMaximizePassed -and
                -not $windowMenuRestoreInjected) {
                Send-QmpWelcomeWindowMenuAction $qmpPort
                $windowMenuRestoreInjected = $true
            }
            if ($WindowMenuOnly -and $windowMenuRestoreInjected -and
                $text.Contains('Wayland welcome: window restored') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 1280x752') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
                [regex]::Matches($text,
                    'Wayland OS window actions menu opened').Count -ge 2) {
                if (-not $windowMenuMinimizeInjected) {
                    Send-QmpWelcomeWindowMenuAction $qmpPort 1
                    $windowMenuMinimizeInjected = $true
                }
            }
            if ($WindowMenuOnly -and $windowMenuMinimizeInjected -and
                $text.Contains('Wayland OS window actions menu minimized window') -and
                -not $windowMenuDockRestoreInjected -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                Send-QmpMinimizedDockRestore $qmpPort ([int]$Matches[3]) `
                    ([int]$Matches[4]) ([int]$Matches[1]) ([int]$Matches[2])
                $windowMenuDockRestoreInjected = $true
            }
            if ($WindowMenuOnly -and $windowMenuDockRestoreInjected -and
                $text.Contains('Wayland Dock restored minimized window and focus')) {
                $windowMenuDockRestorePassed = $true
            }
            if ($WindowMenuOnly -and $windowMenuDockRestorePassed -and
                $text.Contains('Wayland welcome: window restored') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 1280x752') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
                [regex]::Matches($text,
                    'Wayland OS window actions menu opened').Count -ge 3) {
                $windowMenuPassed = $true
            }
            if ($text.Contains('Mesa EGL 1.5 softpipe rendered and presented')) {
                $mesaPassed = $true
            }
            if ($text.Contains('SDL3 framebuffer drawing and presentation PASS')) {
                $sdlPassed = $true
            }
            if ($text.Contains('DPDK EAL init/lcore/worker/cleanup PASS')) {
                $dpdkEalPassed = $true
            }
            if ($text.Contains('CherryUSB POSIX OSAL thread/semaphore/mutex/mq/timer PASS')) {
                $cherryUsbPosixPassed = $true
            }
            $profilePassed = if ($VirtioGpu) {
                $virtioGpuInitPassed -and $virtioGpuProviderPassed -and
                    $virtioGpuPresentPassed -and $virtioGpuHotplugPassed
            } elseif ($WelcomeResizeOnly) {
                $welcomeResizePassed
            } elseif ($WindowMenuOnly) {
                $windowMenuPassed
            } elseif ($KeyboardMoveOnly) {
                $keyboardMovePassed
            } elseif ($AltF10Only) {
                $altF10Passed
            } elseif ($AppLaunchOnly) {
                $appLaunchPassed -and $workspacePassed -and
                    $settingsClipboardPassed -and $settingsKeyboardLayoutPassed -and
                    $clipboardDockActivationPassed -and
                    $forceQuitInjected -and $forceQuitPassed
            } elseif ($TextInputOnly) {
                $desktopInputPassed
            } elseif ($PointerSpeedOnly) {
                $settingsPointerSpeedInjected -and $settingsPointerSpeedPassed
            } else {
                $MesaOnly -or $SdlOnly -or $CherryUsbOnly -or $waylandPassed
            }
            if ($profilePassed -and $portIoSandboxPassed -and $smpProgressPassed -and
                 (-not $VirtioGpu -or ($virtioGpuInitPassed -and
                    $virtioGpuProviderPassed -and $virtioGpuPresentPassed)) -and
                 (-not $SdlOnly -or $sdlPassed) -and
                 (-not $RequireMesa -or $mesaPassed) -and
                 (-not $RequireDpdkEal -or $dpdkEalPassed) -and
                 (-not $RequireCherryUsbPosix -or $cherryUsbPosixPassed)) { break }
            if ($text.Contains('Wayland compositor/client FAIL') -or
                $text.Contains('Wayland pointer constraint hint smoke failed') -or
                $text.Contains('Wayland locked-pointer hint warp failed:') -or
                $text.Contains('Wayland pointer axis wheel delivery failed:') -or
                $text.Contains('Wayland Explorer side-button/horizontal-wheel delivery failed:') -or
                $text.Contains('Wayland wp_viewporter crop/scale failed:') -or
                $text.Contains('Wayland wp_viewporter crop/scale cleanup failed:') -or
                $text.Contains('Wayland subsurface synchronization/stacking failed') -or
                $text.Contains('Wayland subsurface-derived geometry/hit-test failed:') -or
                $text.Contains('Wayland subsurface implicit geometry teardown failed:') -or
                $text.Contains('Wayland xdg window geometry') -and $text.Contains('failed:') -or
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
                $text.Contains('Wayland cursor shape smoke failed:') -or
                $text.Contains('Wayland data quota smoke failed:') -or
                $text.Contains('Wayland fractional scale smoke failed:') -or
                $text.Contains('Wayland xdg minimize precondition failed:') -or
                $text.Contains('Wayland xdg minimize hide/focus transfer failed:') -or
                $text.Contains('Wayland xdg minimize task-switcher restore failed:') -or
                $text.Contains('Wayland xdg minimized smoke failed:') -or
                $text.Contains('Wayland xdg-decoration smoke failed:') -or
                $text.Contains('Wayland xdg decoration rendering/hit-test failed:') -or
                $text.Contains('Wayland xdg decoration destroy applied before surface commit:') -or
                $text.Contains('Wayland decoration close button did not deliver xdg_toplevel.close') -or
                $text.Contains('Wayland subsurface pointer focus failed:') -or
                $text.Contains('Wayland synchronized subsurface commit escaped parent:') -or
                $text.Contains('Wayland synchronized subsurface apply failed:') -or
                $text.Contains('Wayland subsurface place_below failed:') -or
                $text.Contains('Wayland subsurface place_above/position failed:') -or
                $text.Contains('Wayland pointer cursor presentation failed:') -or
                $text.Contains('Wayland pointer cursor hide failed:') -or
                $text.Contains('Wayland pointer event delivery failed') -or
                $text.Contains('Wayland xdg_toplevel interactive move failed:') -or
                $text.Contains('Wayland xdg_toplevel interactive resize configure failed:') -or
                $text.Contains('Wayland resized SHM buffer allocation failed:') -or
                $text.Contains('Wayland resized surface commit failed:') -or
                $text.Contains('Wayland resized surface acceptance failed:') -or
                $text.Contains('Wayland popup grab request failed') -or
                $text.Contains('Wayland popup outside-click dismissal timed out') -or
                $text.Contains('Wayland drag-and-drop runtime acceptance failed') -or
                $text.Contains('Wayland primary-selection debug stage') -or
                $text.Contains('Wayland primary-selection runtime acceptance failed') -or
                $text.Contains('Wayland keyboard event delivery failed') -or
                $text.Contains('Wayland late keyboard resource focus resync failed') -or
                $text.Contains('Wayland transparent overlay setup failed') -or
                $text.Contains('Wayland alpha overlay commit failed') -or
                $text.Contains('Wayland ARGB alpha blend failed') -or
                $text.Contains('Wayland opaque-region probe coordinates are outside the overlay/output') -or
                $text.Contains('Wayland opaque-region changed before surface commit') -or
                $text.Contains('Wayland opaque-region commit frame failed') -or
                $text.Contains('Wayland opaque-region composition failed') -or
                $text.Contains('Wayland opaque-region removal changed before surface commit') -or
                $text.Contains('Wayland opaque-region removal frame failed') -or
                $text.Contains('Wayland opaque-region removal did not restore alpha blending') -or
                $text.Contains('Wayland overlay removal failed') -or
                $text.Contains('Wayland xdg ping smoke client setup failed') -or
                $text.Contains('Wayland responsive xdg_wm_base disconnected during ping timeout smoke') -or
                $text.Contains('Wayland xdg_wm_base valid pong roundtrip failed') -or
                $text.Contains('Wayland xdg_wm_base ping timeout failed') -or
                $text.Contains('Wayland xdg_wm_base unresponsive timeout did not arrive') -or
                $text.Contains('Wayland registry negotiation failed') -or
                $text.Contains('Wayland clipboard selection/data transfer failed') -or
                $text.Contains('Wayland drag-and-drop runtime acceptance failed') -or
                $text.Contains('Wayland text-input key commit failed:') -or
                $text.Contains('Wayland Compose text-input failed:') -or
                $text.Contains('Wayland Num Lock/keypad smoke failed:') -or
                $text.Contains('Wayland frame acceptance failed')) { break }
        }
        if ($process.HasExited) { break }
    }
    $profilePassed = if ($VirtioGpu) {
        $virtioGpuInitPassed -and $virtioGpuProviderPassed -and
            $virtioGpuPresentPassed -and $virtioGpuHotplugPassed
    } elseif ($WelcomeResizeOnly) {
        $welcomeResizePassed
    } elseif ($WindowMenuOnly) {
        $windowMenuPassed
    } elseif ($KeyboardMoveOnly) {
        $keyboardMovePassed
    } elseif ($AltF10Only) {
        $altF10Passed
    } elseif ($AppLaunchOnly) {
        $appLaunchPassed -and $workspacePassed -and
            $settingsClipboardPassed -and $settingsKeyboardLayoutPassed -and
            $clipboardDockActivationPassed -and
            $forceQuitInjected -and $forceQuitPassed
    } elseif ($TextInputOnly) {
        $desktopInputPassed
    } elseif ($PointerSpeedOnly) {
        $settingsPointerSpeedInjected -and $settingsPointerSpeedPassed
    } else {
        $MesaOnly -or $SdlOnly -or $CherryUsbOnly -or $waylandPassed
    }
    $virtioGpuPassed = -not $VirtioGpu -or ($virtioGpuInitPassed -and
        $virtioGpuProviderPassed -and $virtioGpuPresentPassed -and $virtioGpuHotplugPassed)
    $passed = $profilePassed -and $portIoSandboxPassed -and $smpProgressPassed -and
        $virtioGpuPassed -and
        (-not $SdlOnly -or $sdlPassed) -and
        (-not $RequireMesa -or $mesaPassed) -and
        (-not $RequireDpdkEal -or $dpdkEalPassed) -and
        (-not $RequireCherryUsbPosix -or $cherryUsbPosixPassed)
    if ($passed -and $PostPassSeconds -gt 0) {
        Start-Sleep -Seconds $PostPassSeconds
        $postPassText = Read-SerialLog $log
        if ($postPassText.Contains('KERNEL PANIC') -or
            $postPassText.Contains('kernel panic')) {
            $kernelFailed = $true
            $passed = $false
        }
    }
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $serial = Read-SerialLog $log
    Write-Output $serial
    if (-not $passed) {
        if ($VirtioGpu -and -not $virtioGpuPassed) {
            throw "VirtIO-GPU QEMU acceptance failed (Initialized=$virtioGpuInitPassed, CompositorProvider=$virtioGpuProviderPassed, FirstFramePresented=$virtioGpuPresentPassed, Hotplug=$virtioGpuHotplugPassed); inspect $log"
        }
        if (($AppLaunchOnly -or $TextInputOnly) -and -not $desktopInputPassed) {
            throw "Wayland desktop input-method acceptance failed (Compose=$desktopInputComposeInjected, Popup=$desktopInputPopupRendered, Preedit=$desktopInputPreeditPassed, Commit=$desktopInputCommitPassed, Hidden=$desktopInputPopupHidden); inspect $log"
        }
        if ($TextInputOnly) {
            throw "Wayland text-input-only QEMU acceptance failed (Input=$desktopInputPassed, PortIoSandbox=$portIoSandboxPassed); inspect $log"
        }
        if ($PointerSpeedOnly) {
            throw "Wayland pointer-speed QEMU acceptance failed (Injected=$settingsPointerSpeedInjected, Changed=$settingsPointerSpeedPassed); inspect $log"
        }
        if ($AltF10Only) {
            throw "Wayland Alt+F10 maximize/restore acceptance failed (Injected=$altF10Injected, Maximize=$altF10MaximizePassed, Restore=$altF10RestorePassed); inspect $log"
        }
        if ($KeyboardMoveOnly) {
            throw "Wayland keyboard move acceptance failed (Injected=$keyboardMoveInjected, Cancel=$keyboardMoveCancelPassed, Commit=$keyboardMoveCommitPassed); inspect $log"
        }
        throw "Framebuffer QEMU acceptance failed or timed out (Wayland=$waylandPassed, WelcomeResizeInjected=$welcomeResizeInjected, WelcomeResizePassed=$welcomeResizePassed, WindowMenuInjected=$windowMenuInjected, WindowMenuMaximize=$windowMenuMaximizePassed, WindowMenuRestoreInjected=$windowMenuRestoreInjected, WindowMenuMinimizeInjected=$windowMenuMinimizeInjected, WindowMenuDockRestoreInjected=$windowMenuDockRestoreInjected, WindowMenuDockRestore=$windowMenuDockRestorePassed, WindowMenu=$windowMenuPassed, DockClickInjected=$dockClickInjected, DockClickPassed=$dockClickPassed, DockFocusPassed=$dockFocusPassed, AltF4Injected=$altF4Injected, AltF4Passed=$altF4Passed, AltTabInjected=$altTabInjected, AltTabPassed=$altTabPassed, DockTarget=$dockTargetIndex, DockLauncherClickInjected=$dockLauncherClickInjected, DockLauncherPassed=$dockLauncherPassed, DockLauncherKeyboardInjected=$dockLauncherKeyboardInjected, DockLauncherKeyboardPassed=$dockLauncherKeyboardPassed, DockLauncherEscapeInjected=$dockLauncherEscapeInjected, DockLauncherEscapePassed=$dockLauncherEscapePassed, WorkspaceInjected=$workspaceInjected, WorkspacePassed=$workspacePassed, SDL3=$sdlPassed, DPDK EAL=$dpdkEalPassed, CherryUSB POSIX=$cherryUsbPosixPassed, DPDK EAL failed=$dpdkEalFailed, PointerInjected=$pointerInjected, PointerAxisInjected=$pointerAxisInjected, PointerExplorerInjected=$pointerExplorerInjected, ClipboardSourceInjected=$clipboardSourceInjected, ClipboardFocusInjected=$clipboardFocusInjected, ClipboardRestoreInjected=$clipboardRestoreInjected, DragDropInjected=$dragDropInjected, MoveInjected=$moveInjected, ResizeInjected=$resizeInjected, SubsurfacePointerInjected=$subsurfacePointerInjected, PopupDismissInjected=$popupDismissInjected, KeyboardInjected=$keyboardInjected, PortIoSandbox=$portIoSandboxPassed, KernelFailed=$kernelFailed, Mesa=$mesaPassed, RequireMesa=$RequireMesa, RequireDpdkEal=$RequireDpdkEal, RequireCherryUsbPosix=$RequireCherryUsbPosix); inspect $log"
    }
    if ($AltF10Only) {
        if (-not $altF10Passed) {
            throw "Wayland Alt+F10 maximize/restore acceptance did not pass; inspect $log"
        }
        Write-Output "Wayland Alt+F10 maximize/restore QEMU acceptance passed; serial log: $log"
    } elseif ($KeyboardMoveOnly) {
        if (-not $keyboardMovePassed) {
            throw "Wayland keyboard window-move cancel/commit acceptance did not pass; inspect $log"
        }
        Write-Output "Wayland keyboard window-move QEMU acceptance passed; serial log: $log"
    } elseif ($WindowMenuOnly) {
        if (-not $windowMenuPassed) {
            throw "Wayland Welcome OS window menu maximize/restore did not pass; inspect $log"
        }
        Write-Output "Wayland Welcome window menu QEMU acceptance passed; serial log: $log"
    } elseif ($WelcomeResizeOnly) {
        if (-not $welcomeResizePassed) {
            throw "Wayland Welcome dynamic resize did not pass; inspect $log"
        }
        Write-Output "Wayland Welcome resize QEMU acceptance passed; serial log: $log"
    } elseif ($AltF4Only) {
        if (-not $altF4Passed) {
            throw "Wayland Alt+F4 close/focus handoff did not pass; inspect $log"
        }
        Write-Output "Wayland Alt+F4 QEMU acceptance passed; serial log: $log"
    } elseif ($AltTabOnly) {
        if (-not $altTabPassed) {
            throw "Wayland Alt+Tab focus cycling/dismissal did not pass; inspect $log"
        }
        Write-Output "Wayland Alt+Tab QEMU acceptance passed; serial log: $log"
    } elseif ($DockOnly) {
        Write-Output "Wayland Dock QEMU acceptance passed; serial log: $log"
    } elseif ($AppLaunchOnly) {
        if (-not $appLaunchPassed) {
            throw "Wayland app launch smoke did not pass; inspect $log"
        }
        if (-not $desktopInputPassed) {
            throw "Wayland persistent-desktop input-method popup/preedit/commit acceptance did not pass (Compose=$desktopInputComposeInjected, Popup=$desktopInputPopupRendered, Preedit=$desktopInputPreeditPassed, Commit=$desktopInputCommitPassed, Hidden=$desktopInputPopupHidden); inspect $log"
        }
        if (-not $workspacePassed) {
            throw "Settings workspace move QEMU acceptance did not pass (Injected=$workspaceInjected); inspect $log"
        }
        if (-not $settingsClipboardPassed) {
            throw "Settings ext_data_control_v1 regular/primary data roundtrip did not pass; inspect $log"
        }
        if (-not $settingsKeyboardLayoutPassed) {
            throw "Settings keyboard layout and dynamic XKB keymap update did not pass; inspect $log"
        }
        if (-not $clipboardDockActivationPassed) {
            throw "Dock launch did not activate the no-capability Clipboard Example (LaunchInjected=$clipboardDockLaunchInjected); inspect $log"
        }
        if (-not $forceQuitPassed) {
            throw "Wayland Force Quit did not terminate the multi-connection no-capability Clipboard Example and reclaim its window surface (Injected=$forceQuitInjected, Accepted=$forceQuitAccepted, DisconnectedClients=$forceQuitDisconnectedClientCount, Reclaimed=$forceQuitSurfaceReclaimed); inspect $log"
        }
        Write-Output "Wayland app launch, desktop input-method popup, Settings workspace/layout, clipboard control, Dock activation, and Force Quit QEMU acceptance passed; serial log: $log"
    } elseif ($TextInputOnly) {
        if (-not $desktopInputPassed) {
            throw "Wayland persistent-desktop input-method popup/preedit/commit acceptance did not pass (Compose=$desktopInputComposeInjected, Popup=$desktopInputPopupRendered, Preedit=$desktopInputPreeditPassed, Commit=$desktopInputCommitPassed, Hidden=$desktopInputPopupHidden); inspect $log"
        }
        Write-Output "Wayland persistent-desktop input-method popup, preedit, UTF-8 commit, and popup dismissal acceptance passed; serial log: $log"
    } elseif ($PointerSpeedOnly) {
        Write-Output "Wayland Settings pointer-speed QEMU acceptance passed; serial log: $log"
    } elseif ($SdlOnly) {
        Write-Output "SDL3 framebuffer QEMU acceptance passed; serial log: $log"
    } elseif ($CherryUsbOnly) {
        Write-Output "CherryUSB POSIX OSAL QEMU acceptance passed; serial log: $log"
    } elseif ($MesaOnly) {
        Write-Output "Mesa EGL QEMU acceptance passed; serial log: $log"
    } elseif ($SimulateGpuHotplug) {
        Write-Output "VirtIO-GPU simulated disconnect, resize and restore passed; serial log: $log"
    } elseif ($VirtioGpu) {
        Write-Output "Wayland and VirtIO-GPU initialization/provider/first-frame QEMU acceptance passed; serial log: $log"
    } elseif ($RequireMesa) {
        Write-Output "Wayland and Mesa QEMU acceptance passed; serial log: $log"
    } elseif ($RequireDpdkEal -and $RequireCherryUsbPosix) {
        Write-Output "Wayland, DPDK EAL, and CherryUSB POSIX OSAL QEMU acceptance passed; serial log: $log"
    } elseif ($RequireDpdkEal) {
        Write-Output "Wayland and DPDK EAL QEMU acceptance passed; serial log: $log"
    } elseif ($RequireCherryUsbPosix) {
        Write-Output "Wayland and CherryUSB POSIX OSAL QEMU acceptance passed; serial log: $log"
    } else {
        Write-Output "Wayland QEMU acceptance passed; Mesa=$mesaPassed (not required); serial log: $log"
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
}

