param(
    [Parameter(Mandatory = $true)][string]$KernelImage,
    [string]$BootArtifacts = 'esp',
    [ValidateSet('tcg', 'whpx')][string]$Accel = 'tcg',
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [string]$LLVM = 'C:\Program Files\LLVM\bin',
    [ValidateRange(30, 300)][int]$WaitSeconds = 120
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$out = [IO.Path]::GetFullPath("build/nvme-msix-routes/$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))")
$boot = Join-Path $out 'boot'
New-Item -ItemType Directory -Force (Join-Path $boot 'EFI/BOOT') | Out-Null
function Copy-BootFile([string]$Source, [string]$Destination) {
    if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
        throw "Missing boot artifact $Source"
    }
    Copy-Item -LiteralPath $Source -Destination $Destination
}
foreach ($file in @('root.elf', 'supervisor.elf', 'driver-control-service.elf',
                     'linux-smoke.elf', 'osapp-hello.elf', 'boot-fat12.img', 'boot-ext2.img',
                     'driver-uart.bin', 'driver-uart.manifest',
                     'windows-pe-smoke.exe', 'windows-pe-smoke-dll.dll',
                     'windows-pe-msvcrt-smoke.exe', 'windows-pe-win32-smoke.exe',
                     'kernel32.dll', 'msvcrt.dll')) {
    Copy-BootFile (Join-Path $BootArtifacts $file) (Join-Path $boot $file)
}
Copy-BootFile (Join-Path $BootArtifacts 'EFI/BOOT/BOOTX64.EFI') (Join-Path $boot 'EFI/BOOT/BOOTX64.EFI')
Copy-BootFile $KernelImage (Join-Path $boot 'kernel.elf')
$compile = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=small',
    '-mno-red-zone', '-mstackrealign', '-mno-mmx', '-mno-avx', '-nostdlib',
    '-Ikernel/include', '-DNVME_TEST_MSIX_ROUTES=1', '-c', 'kernel/user/nvme_read_test.c',
    '-o', (Join-Path $out 'probe.o'))
& (Join-Path $LLVM 'clang.exe') @compile
if ($LASTEXITCODE) { throw 'NVMe MSI-X probe compilation failed' }
& (Join-Path $LLVM 'ld.lld.exe') '-T' 'kernel/user/user.ld' '-o' (Join-Path $boot 'nvme-probe.elf') (Join-Path $out 'probe.o')
if ($LASTEXITCODE) { throw 'NVMe MSI-X probe link failed' }
& node 'scripts/make-driver-manifest.js' 'config/driver-nvme-read-test.json' (Join-Path $boot 'nvme-probe.manifest')
if ($LASTEXITCODE) { throw 'NVMe MSI-X manifest generation failed' }
$template = Join-Path $out 'limine-template.conf'
@'
timeout: 0
/kernel
    protocol: limine
    path: boot():/kernel.elf
    module_path: boot():/root.elf
    module_string: user:root
    module_path: boot():/supervisor.elf
    module_string: user:supervisor
    module_path: boot():/driver-control-service.elf
    module_string: user:driver-control
    module_path: boot():/linux-smoke.elf
    module_string: linux:smoke
    module_path: boot():/osapp-hello.elf
    module_string: osapp:hello
    module_path: boot():/boot-fat12.img
    module_string: fs:fat-demo
    module_path: boot():/boot-ext2.img
    module_string: fs:ext-demo
    module_path: boot():/driver-uart.bin
    module_string: driver:uart-echo
    module_path: boot():/driver-uart.manifest
    module_string: manifest:driver:uart-echo
    module_path: boot():/windows-pe-smoke.exe
    module_string: windows:pe-smoke
    module_path: boot():/windows-pe-smoke-dll.dll
    module_string: windows:pe-smoke-dll
    module_path: boot():/windows-pe-msvcrt-smoke.exe
    module_string: windows:pe-msvcrt-smoke
    module_path: boot():/windows-pe-win32-smoke.exe
    module_string: windows:pe-win32-smoke
    module_path: boot():/kernel32.dll
    module_string: windows:kernel32
    module_path: boot():/msvcrt.dll
    module_string: windows:msvcrt
    module_path: boot():/nvme-probe.elf
    module_string: driver:nvme-read-test
    module_path: boot():/nvme-probe.manifest
    module_string: manifest:driver:nvme-read-test
'@ | Set-Content -LiteralPath $template -Encoding ascii
& node 'scripts/make-limine-config.js' $template $boot (Join-Path $boot 'limine.conf')
if ($LASTEXITCODE) { throw 'Limine configuration generation failed' }

$log = Join-Path $out 'serial.log'
$stderr = Join-Path $out 'qemu-stderr.log'
$firmware = Join-Path (Split-Path $Qemu) 'share/edk2-x86_64-code.fd'
$disk = [IO.Path]::GetFullPath('build/ext2-demo.img')
$arguments = @('-accel', $Accel, '-machine', 'q35', '-m', '512', '-smp', '4',
    '-device', 'intel-iommu', '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-drive', "if=none,id=nvme-disk,format=raw,readonly=on,file=$disk",
    '-device', 'nvme,id=nvme0,serial=osnvme0001,bus=rp2,max_ioqpairs=4,msix_qsize=5',
    '-device', 'nvme-ns,drive=nvme-disk,bus=nvme0,nsid=1',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmware",
    '-drive', "if=none,id=bootfat,format=raw,readonly=on,file=fat:$boot",
    '-device', 'virtio-blk-pci,drive=bootfat', '-serial', "file:$log", '-serial', 'null',
    '-display', 'none', '-no-reboot', '-no-shutdown', '-L', (Split-Path $firmware))
$start = [Diagnostics.ProcessStartInfo]::new($Qemu)
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
$start.RedirectStandardError = $true
if ($start.PSObject.Properties.Name -contains 'ArgumentList') {
    foreach ($argument in $arguments) { [void]$start.ArgumentList.Add($argument) }
} else {
    $start.Arguments = ($arguments | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    }) -join ' '
}
function Read-Serial {
    if (-not (Test-Path -LiteralPath $log)) { return '' }
    try {
        $stream = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
        try {
            $reader = [IO.StreamReader]::new($stream)
            try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
        } finally { $stream.Dispose() }
    } catch [IO.IOException] { return '' }
}
$process = [Diagnostics.Process]::Start($start)
$errorTask = $process.StandardError.ReadToEndAsync()
$deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
try {
    while (-not $process.HasExited -and [DateTime]::UtcNow -lt $deadline) {
        $serial = Read-Serial
        if ($serial.Contains('NVMe MSI-X message 1 interrupt and DMA read PASS') -or
            $serial.Contains('KERNEL PANIC') -or $serial.Contains('NVMe test:')) { break }
        [void]$process.WaitForExit(250)
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    [IO.File]::WriteAllText($stderr, $errorTask.GetAwaiter().GetResult())
}
$serial = Read-Serial
if ($serial.Contains('KERNEL PANIC') -or $serial.Contains('NVMe test:') -or
    -not $serial.Contains('NVMe MSI-X message 1 interrupt and DMA read PASS')) {
    throw "NVMe MSI-X probe failed. Serial log $log; QEMU stderr $stderr"
}
Write-Output "PASS NVMe MSI-X message 1 interrupt and DMA read. Serial log $log"
