param(
    [Parameter(Mandatory = $true)][string]$KernelImage,
    [string]$BaseEsp = 'esp_aarch64',
    [ValidateRange(2, 8)][int]$CpuCount = 4,
    [ValidateRange(1, 10)][int]$Boots = 3,
    [ValidateRange(30, 300)][int]$WaitSeconds = 120,
    [string]$Qemu = 'C:/Program Files/qemu/qemu-system-aarch64.exe',
    [string]$Firmware = 'C:/Program Files/qemu/share/edk2-aarch64-code.fd'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$run = [IO.Path]::GetFullPath("build/aarch64-smp/$([DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))")
$boot = Join-Path $run 'boot'
if (Test-Path -LiteralPath $run) { throw 'Test directory already exists' }
New-Item -ItemType Directory -Path $boot | Out-Null
Get-ChildItem -LiteralPath $BaseEsp -Force |
    Copy-Item -Destination $boot -Recurse -Force
Copy-Item -LiteralPath $KernelImage -Destination (Join-Path $boot 'kernel.elf') -Force

$dtb = Join-Path $boot 'virt.dtb'
$dtbArguments = @('-machine', "virt,gic-version=2,iommu=smmuv3,dumpdtb=$dtb",
    '-cpu', 'cortex-a72', '-m', '512', '-smp', $CpuCount.ToString(),
    '-netdev', 'user,id=net0', '-device', 'virtio-net-device,netdev=net0',
    '-display', 'none', '-nodefaults', '-chardev', 'null,id=uart0',
    '-serial', 'chardev:uart0', '-chardev', 'msmouse,id=waylandmouse',
    '-serial', 'chardev:waylandmouse')
& $Qemu @dtbArguments
if ($LASTEXITCODE -or -not (Test-Path -LiteralPath $dtb)) {
    throw 'Could not generate the QEMU device tree'
}
$config = Join-Path $boot 'limine.conf'
$template = Join-Path $run 'limine-template.conf'
$configText = [IO.File]::ReadAllText($config) -replace '#[0-9a-fA-F]{128}', ''
[IO.File]::WriteAllText($template, $configText, [Text.UTF8Encoding]::new($false))
& node 'scripts/make-limine-config.js' $template $boot $config
if ($LASTEXITCODE) { throw 'Could not generate the isolated Limine configuration' }

for ($index = 1; $index -le $Boots; ++$index) {
    $log = Join-Path $run "serial-$index.log"
    $stderr = Join-Path $run "qemu-$index-stderr.log"
    $arguments = @('-machine', 'virt,gic-version=2,iommu=smmuv3',
        '-cpu', 'cortex-a72', '-m', '512', '-smp', $CpuCount.ToString(),
        '-device', 'ramfb,id=video0', '-drive', "if=pflash,format=raw,readonly=on,file=$Firmware",
        '-drive', "format=raw,file=fat:rw:$boot", '-netdev', 'user,id=net0',
        '-device', 'virtio-net-device,netdev=net0', '-serial', "file:$log",
        '-chardev', 'msmouse,id=waylandmouse', '-serial', 'chardev:waylandmouse',
        '-display', 'none', '-monitor', 'none', '-no-reboot', '-no-shutdown')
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
    $process = [Diagnostics.Process]::Start($start)
    $errorTask = $process.StandardError.ReadToEndAsync()
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    $passed = $false
    try {
        while (-not $process.HasExited -and [DateTime]::UtcNow -lt $deadline) {
            if (Test-Path -LiteralPath $log) {
                try {
                    $stream = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
                    try {
                        $reader = [IO.StreamReader]::new($stream)
                        try { $serial = $reader.ReadToEnd() } finally { $reader.Dispose() }
                    } finally { $stream.Dispose() }
                    if ($serial -match 'KERNEL PANIC|kernel panic') { break }
                    if ($serial.Contains("smp: $CpuCount AArch64 CPU(s) online") -and
                        $serial.Contains("smp migration PASS: $($CpuCount * 2) switches") -and
                        $serial.Contains("smp pinned progress PASS: $CpuCount CPUs") -and
                        $serial.Contains('storage: AArch64 VFS mount table sealed')) {
                        $passed = $true
                        break
                    }
                } catch [IO.IOException] { }
            }
            [void]$process.WaitForExit(250)
        }
    } finally {
        if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
        [IO.File]::WriteAllText($stderr, $errorTask.GetAwaiter().GetResult())
    }
    if (-not $passed) { throw "AArch64 SMP boot $index failed. Inspect $log and $stderr" }
    Write-Output "PASS AArch64 $CpuCount-CPU SMP boot $index. Serial log $log"
}
